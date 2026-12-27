/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * PWM5 coprocessor logic with no hardware access, so it runs in the host
 * tests: the per-period duty generator (ramp, dither, minimum pulse), the
 * unit conversions and the protection state machine.
 */

#ifndef PWM5_CORE_H_
#define PWM5_CORE_H_

#include <zephome/pwm5_proto.h>

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------ generator */

/* Duties are held in timer ticks with 16 fractional bits ("q"). */
#define PWM5_Q_FULL ((uint32_t)PWM5_PERIOD_TICKS << 16)

struct pwm5_gen_channel {
	/* Duty now, where the ramp is going, and its step per period. */
	uint32_t pos;
	uint32_t target;
	int32_t step;
	/* Periods left on this channel's ramp. */
	uint32_t ramp_left;
	/* Error carried to the next period. */
	uint32_t acc;
};

struct pwm5_gen {
	struct pwm5_gen_channel ch[PWM5_CHANNELS];
	/* Minimum pulse in ticks, and as q. */
	uint16_t min_ticks;
	uint32_t min_q;
};

/* 0..65535 to q, scaled by scale (32768 = 1). */
uint32_t pwm5_duty_to_q(uint16_t duty, uint16_t scale);
uint16_t pwm5_q_to_duty(uint32_t q);
/* Pulse width to timer ticks, rounded up, at most a tenth of the period. */
uint16_t pwm5_ns_to_ticks(uint16_t ns);

void pwm5_gen_init(struct pwm5_gen *gen, uint16_t min_pulse_ns);
/* New targets, reached linearly over ramp_periods PWM periods (0: at once).
 * A channel whose target doesn't change keeps the ramp it is on: two lights
 * share the board, and one's frame must not stretch the other's ramp.
 * Call with the PWM interrupt masked. */
void pwm5_gen_set(struct pwm5_gen *gen, const uint32_t target_q[PWM5_CHANNELS], uint32_t ramp_periods);

/*
 * One PWM period: advances the ramp and returns each channel's on-time in
 * ticks (0..PWM5_PERIOD_TICKS). Called from the timer interrupt.
 *
 * The timer resolves 1920 steps. A first-order sigma-delta carries each
 * period's rounding error into the next, so the average over a few periods
 * is the 27-bit duty: the error pattern repeats at 25 kHz / 2^n, far above
 * anything visible.
 *
 * Below the minimum pulse the MOSFET doesn't switch cleanly, so there the
 * generator sends pulses of exactly that width on a share of the periods
 * (pulse density), which keeps the average right down to zero.
 */
static inline void pwm5_gen_step(struct pwm5_gen *gen, uint16_t ticks[PWM5_CHANNELS])
{
	for (int i = 0; i < PWM5_CHANNELS; i++) {
		struct pwm5_gen_channel *ch = &gen->ch[i];

		if (ch->ramp_left) {
			if (--ch->ramp_left == 0) {
				ch->pos = ch->target;
			} else {
				ch->pos += (uint32_t)ch->step;
			}
		}

		const uint32_t pos = ch->pos;

		if (pos >= gen->min_q) {
			const uint32_t acc = (ch->acc & 0xffff) + (pos & 0xffff);

			ticks[i] = (uint16_t)((pos >> 16) + (acc >> 16));
			ch->acc = acc & 0xffff;
		} else if (pos == 0) {
			ticks[i] = 0;
			ch->acc = 0;
		} else {
			uint32_t acc = ch->acc + pos;

			if (acc >= gen->min_q) {
				acc -= gen->min_q;
				ticks[i] = gen->min_ticks;
			} else {
				ticks[i] = 0;
			}
			ch->acc = acc;
		}
	}
}

/* ----------------------------------------------------------- measurement */

/* 12-bit ADC counts (3.3 V reference) to physical units, for a board
 * revision (PWM5_BOARD_REV_*). */
/* 10 mOhm shunt x gain 23 = 0.23 V/A on rev 0.1, x 20 = 0.2 V/A on rev 0.3. */
uint16_t pwm5_counts_to_ma(uint16_t counts, uint8_t board_rev);
/* Divider 100k / 10k on rev 0.1, 180k / 10k on rev 0.3. */
uint16_t pwm5_counts_to_vin_mv(uint16_t counts, uint8_t board_rev);
/* Thermistors on a revision: 1 or PWM5_MAX_NTCS. */
int pwm5_ntc_count(uint8_t board_rev);
/* 10k B3950 NTC to 3.3 V, 10k to ground: 0.1 degC. *fault is set when the
 * reading is outside what a working thermistor gives. */
int16_t pwm5_counts_to_temp_dc(uint16_t counts, bool *fault);

/* ------------------------------------------------------------ protection */

struct pwm5_protect {
	struct pwm5_config cfg;
	/* Filtered ADC counts x 16. */
	uint32_t current_f[PWM5_CHANNELS];
	uint32_t zero_f[PWM5_CHANNELS];
	uint32_t vin_f;
	uint32_t temp_f[PWM5_MAX_NTCS];
	bool primed;
	/* ms all outputs have been off; the zero offset is learnt after a while. */
	uint16_t off_ms;
	uint16_t over_ms[PWM5_CHANNELS];
	uint16_t over_total_ms;
	uint16_t faults;
	uint16_t scale;
};

struct pwm5_samples {
	uint16_t current[PWM5_CHANNELS];
	uint16_t vin;
	/* The first pwm5_ntc_count() entries are read. */
	uint16_t ntc[PWM5_MAX_NTCS];
	/* The hardware overcurrent trip is active (rev 0.3, DRIVE_OK low).
	 * Always false on rev 0.1. */
	bool hw_trip;
};

void pwm5_protect_init(struct pwm5_protect *p, const struct pwm5_config *cfg);
/* Call every millisecond with fresh ADC counts. all_off: every output's
 * duty is zero. Updates faults and scale. */
void pwm5_protect_tick(struct pwm5_protect *p, const struct pwm5_samples *s, bool all_off);
void pwm5_protect_clear(struct pwm5_protect *p);
/* Fills the measurement fields of a status message. */
void pwm5_protect_status(const struct pwm5_protect *p, struct pwm5_status *st);

/* The scale to apply to the outputs now: 0 while a fault is latched. */
static inline uint16_t pwm5_protect_scale(const struct pwm5_protect *p)
{
	return (p->faults & PWM5_FAULT_LATCHED_MASK) ? 0 : p->scale;
}

/* Sane limits for a configuration received from the host. */
void pwm5_config_default(struct pwm5_config *cfg);
void pwm5_config_sanitize(struct pwm5_config *cfg);

#ifdef __cplusplus
}
#endif

#endif /* PWM5_CORE_H_ */
