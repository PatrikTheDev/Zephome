/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include "core.h"

#include <string.h>

/* ------------------------------------------------------------ generator */

uint32_t pwm5_duty_to_q(uint16_t duty, uint16_t scale)
{
	const uint32_t d = scale >= 32768 ? duty : ((uint32_t)duty * scale) >> 15;
	const uint32_t whole = d * PWM5_PERIOD_TICKS;

	/* d * (1920 << 16) / 65535, without 64-bit maths. */
	return whole + (whole + 32767) / 65535;
}

uint16_t pwm5_q_to_duty(uint32_t q)
{
	const uint32_t d = q / PWM5_PERIOD_TICKS;

	return d > 65535 ? 65535 : (uint16_t)d;
}

uint16_t pwm5_ns_to_ticks(uint16_t ns)
{
	/* 48 ticks per microsecond. */
	uint32_t ticks = ((uint32_t)ns * 48 + 999) / 1000;

	if (ticks < 1) {
		ticks = 1;
	}
	if (ticks > PWM5_PERIOD_TICKS / 10) {
		ticks = PWM5_PERIOD_TICKS / 10;
	}
	return (uint16_t)ticks;
}

void pwm5_gen_init(struct pwm5_gen *gen, uint16_t min_pulse_ns)
{
	memset(gen, 0, sizeof(*gen));
	gen->min_ticks = pwm5_ns_to_ticks(min_pulse_ns);
	gen->min_q = (uint32_t)gen->min_ticks << 16;
}

void pwm5_gen_set(struct pwm5_gen *gen, const uint32_t target_q[PWM5_CHANNELS], uint32_t ramp_periods)
{
	for (int i = 0; i < PWM5_CHANNELS; i++) {
		struct pwm5_gen_channel *ch = &gen->ch[i];
		const uint32_t target = target_q[i] > PWM5_Q_FULL ? PWM5_Q_FULL : target_q[i];

		if (ramp_periods == 0) {
			ch->target = target;
			ch->pos = target;
			ch->step = 0;
			ch->ramp_left = 0;
		} else if (target != ch->target) {
			ch->target = target;
			ch->step = ((int32_t)target - (int32_t)ch->pos) / (int32_t)ramp_periods;
			ch->ramp_left = ramp_periods;
		}
	}
}

/* ----------------------------------------------------------- measurement */

uint16_t pwm5_counts_to_ma(uint16_t counts, uint8_t board_rev)
{
	/* counts / 4095 * 3.3 V / 0.23 V/A = counts * 3.5036 mA, or
	 * / 0.2 V/A = counts * 4.0293 mA (16.5 A full scale). */
	const uint32_t gain = board_rev == PWM5_BOARD_REV_0_3 ? 20u : 23u;

	return (uint16_t)(((uint32_t)counts * 3300u * 100u) / (4095u * gain));
}

uint16_t pwm5_counts_to_vin_mv(uint16_t counts, uint8_t board_rev)
{
	const uint32_t ratio = board_rev == PWM5_BOARD_REV_0_3 ? 19u : 11u;
	const uint32_t mv = ((uint32_t)counts * 3300u * ratio) / 4095u;

	return mv > 65535u ? 65535u : (uint16_t)mv;
}

int pwm5_ntc_count(uint8_t board_rev)
{
	return board_rev == PWM5_BOARD_REV_0_3 ? PWM5_MAX_NTCS : 1;
}

int16_t pwm5_counts_to_temp_dc(uint16_t counts, bool *fault)
{
	/* ADC counts at -40, -30, ... 130 degC. */
	static const uint16_t table[] = { 99,	195,  355,  600,  939,	1357, 1817, 2270, 2676,
					  3014, 3280, 3482, 3633, 3745, 3828, 3889, 3935, 3969 };
	const int n = (int)(sizeof(table) / sizeof(table[0]));

	*fault = counts < 60 || counts > 4000;
	if (counts <= table[0]) {
		return -400;
	}
	for (int i = 1; i < n; i++) {
		if (counts <= table[i]) {
			const int span = table[i] - table[i - 1];

			return (int16_t)(-400 + (i - 1) * 100 + ((counts - table[i - 1]) * 100 + span / 2) / span);
		}
	}
	return 1300;
}

/* ------------------------------------------------------------ protection */

/* Zero offsets are learnt once everything has been off this long, and are
 * believed up to this size (about 1 A): the amplifiers' offset, not a
 * leaking channel. */
#define ZERO_AFTER_MS 200
#define ZERO_MAX_COUNTS 300

void pwm5_config_default(struct pwm5_config *cfg)
{
	memset(cfg, 0, sizeof(*cfg));
	cfg->min_pulse_ns = 250;
	cfg->trip_ms = 50;
	cfg->temp_throttle_c = 80;
	cfg->temp_off_c = 100;
	cfg->board_rev = PWM5_BOARD_REV_0_1;
}

void pwm5_config_sanitize(struct pwm5_config *cfg)
{
	cfg->trail_mask &= (1u << PWM5_CHANNELS) - 1;
	if (cfg->board_rev != PWM5_BOARD_REV_0_3) {
		/* Anything unknown is treated as the board with nothing extra. */
		cfg->board_rev = PWM5_BOARD_REV_0_1;
	}
	if (cfg->min_pulse_ns > 4000) {
		cfg->min_pulse_ns = 4000;
	}
	if (cfg->trip_ms == 0) {
		cfg->trip_ms = 1;
	}
	if (cfg->temp_throttle_c < 40) {
		cfg->temp_throttle_c = 40;
	}
	if (cfg->temp_throttle_c > 100) {
		cfg->temp_throttle_c = 100;
	}
	if (cfg->temp_off_c <= cfg->temp_throttle_c) {
		cfg->temp_off_c = (int8_t)(cfg->temp_throttle_c + 5);
	}
	if (cfg->temp_off_c > 110) {
		cfg->temp_off_c = 110;
	}
}

void pwm5_protect_init(struct pwm5_protect *p, const struct pwm5_config *cfg)
{
	memset(p, 0, sizeof(*p));
	p->cfg = *cfg;
	p->scale = 32768;
}

void pwm5_protect_clear(struct pwm5_protect *p)
{
	p->faults &= (uint16_t)~PWM5_FAULT_LATCHED_MASK;
	memset(p->over_ms, 0, sizeof(p->over_ms));
	p->over_total_ms = 0;
}

static uint16_t channel_counts(const struct pwm5_protect *p, int ch)
{
	return p->current_f[ch] > p->zero_f[ch] ? (uint16_t)((p->current_f[ch] - p->zero_f[ch]) >> 4) : 0;
}

static void filter(uint32_t *f, uint16_t sample, int shift, bool prime)
{
	const int32_t x = (int32_t)sample << 4;

	if (prime) {
		*f = (uint32_t)x;
	} else {
		*f = (uint32_t)((int32_t)*f + (x - (int32_t)*f) / (1 << shift));
	}
}

void pwm5_protect_tick(struct pwm5_protect *p, const struct pwm5_samples *s, bool all_off)
{
	const bool prime = !p->primed;

	p->primed = true;
	for (int i = 0; i < PWM5_CHANNELS; i++) {
		filter(&p->current_f[i], s->current[i], 3, prime);
	}
	filter(&p->vin_f, s->vin, 4, prime);

	const uint8_t rev = p->cfg.board_rev;
	const int ntcs = pwm5_ntc_count(rev);

	for (int i = 0; i < ntcs; i++) {
		filter(&p->temp_f[i], s->ntc[i], 6, prime);
	}

	if (s->hw_trip) {
		p->faults |= PWM5_FAULT_HW_TRIP;
	}

	if (!all_off) {
		p->off_ms = 0;
	} else if (p->off_ms < ZERO_AFTER_MS) {
		p->off_ms++;
	} else {
		for (int i = 0; i < PWM5_CHANNELS; i++) {
			uint32_t zero = p->current_f[i];

			if (zero > (ZERO_MAX_COUNTS << 4)) {
				zero = ZERO_MAX_COUNTS << 4;
			}
			p->zero_f[i] = (uint32_t)((int32_t)p->zero_f[i] + ((int32_t)zero - (int32_t)p->zero_f[i]) / 16);
		}
	}

	/* Overcurrent. */
	uint32_t total = 0;

	for (int i = 0; i < PWM5_CHANNELS; i++) {
		const uint16_t ma = pwm5_counts_to_ma(channel_counts(p, i), rev);

		total += ma;
		if (p->cfg.trip_channel_ma && ma > p->cfg.trip_channel_ma) {
			if (++p->over_ms[i] >= p->cfg.trip_ms) {
				p->faults |= PWM5_FAULT_OVERCURRENT(i);
			}
		} else {
			p->over_ms[i] = 0;
		}
	}
	if (p->cfg.trip_total_ma && total > p->cfg.trip_total_ma) {
		if (++p->over_total_ms >= p->cfg.trip_ms) {
			p->faults |= PWM5_FAULT_OVERCURRENT_TOTAL;
		}
	} else {
		p->over_total_ms = 0;
	}

	/* Temperature: the hottest thermistor that reads sensibly. */
	bool ntc_fault = false;
	bool any_valid = false;
	int16_t temp_dc = -400;

	for (int i = 0; i < ntcs; i++) {
		bool fault;
		const int16_t t = pwm5_counts_to_temp_dc((uint16_t)(p->temp_f[i] >> 4), &fault);

		if (fault) {
			ntc_fault = true;
		} else if (!any_valid || t > temp_dc) {
			temp_dc = t;
			any_valid = true;
		}
	}

	const int32_t throttle_dc = p->cfg.temp_throttle_c * 10;
	const int32_t off_dc = p->cfg.temp_off_c * 10;

	p->faults &= (uint16_t)~(PWM5_FAULT_THROTTLED | PWM5_FAULT_NTC);
	if (ntc_fault) {
		/* A thermistor without a reading: say so, and go by the others. */
		p->faults |= PWM5_FAULT_NTC;
	}
	if (!any_valid) {
		/* No reading at all: don't throttle on nothing. */
		p->scale = 32768;
	} else if (temp_dc <= throttle_dc) {
		p->scale = 32768;
	} else if (temp_dc >= off_dc) {
		p->scale = 0;
		p->faults |= PWM5_FAULT_OVERTEMP | PWM5_FAULT_THROTTLED;
	} else {
		p->scale = (uint16_t)(((off_dc - temp_dc) * 32768) / (off_dc - throttle_dc));
		p->faults |= PWM5_FAULT_THROTTLED;
	}
}

void pwm5_protect_status(const struct pwm5_protect *p, struct pwm5_status *st)
{
	const uint8_t rev = p->cfg.board_rev;
	bool ntc_fault;

	for (int i = 0; i < PWM5_CHANNELS; i++) {
		st->current_ma[i] = pwm5_counts_to_ma(channel_counts(p, i), rev);
	}
	st->vin_mv = pwm5_counts_to_vin_mv((uint16_t)(p->vin_f >> 4), rev);
	for (int i = 0; i < PWM5_MAX_NTCS; i++) {
		st->temp_dc[i] = i < pwm5_ntc_count(rev)
					 ? pwm5_counts_to_temp_dc((uint16_t)(p->temp_f[i] >> 4), &ntc_fault)
					 : PWM5_TEMP_NONE;
	}
	st->faults = p->faults;
	st->scale = pwm5_protect_scale(p);
}
