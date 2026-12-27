/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Model-based limiter for the PWM5 controller.
 *
 * The board's own current measurement is not trusted to drive a limiter
 * (its ground reference moves with the load), so, like the LED strip
 * limiter, this one estimates from what is known: each output's load
 * current at full duty (measured once per installation), the duties, and
 * where in the PWM period each output switches. It scales all outputs down
 * together, which keeps every light's colour.
 *
 * Three limits:
 * - total average current: the supply, fuse and board;
 * - per-output RMS current: the MOSFET, shunt and copper heat with I^2;
 * - ripple current in the input capacitors: the AC part of the summed
 *   output current. This is what the staggered switching reduces, and what
 *   the capacitors' ripple rating bounds.
 *
 * No Zephyr dependencies, so it runs in the host tests.
 */

#ifndef ZEPHOME_PWM5_LIMIT_H_
#define ZEPHOME_PWM5_LIMIT_H_

#include <zephome/pwm5_proto.h>

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

struct pwm5_limit_config {
	/* Current each output's LEDs draw at 100 % duty, in mA. */
	float load_ma[PWM5_CHANNELS];
	/* Where each output's PWM period starts within the frame, 0..1. */
	float phase[PWM5_CHANNELS];
	/* Trail-aligned: on until the period end (lead: on from its start). */
	bool trail[PWM5_CHANNELS];
	/* 0 disables a limit. */
	float max_total_ma;
	float max_channel_ma;
	float max_ripple_ma;
};

/* Average of the summed output current for duties 0..1. */
float pwm5_average_ma(const struct pwm5_limit_config *cfg, const float duty[PWM5_CHANNELS]);
/* RMS of the AC part of the summed output current: what the input
 * capacitors carry if the supply delivers only the average. */
float pwm5_ripple_ma(const struct pwm5_limit_config *cfg, const float duty[PWM5_CHANNELS]);
/* The largest scale <= 1 that keeps the scaled duties within every limit. */
float pwm5_limit(const struct pwm5_limit_config *cfg, const float duty[PWM5_CHANNELS]);

#ifdef __cplusplus
}
#endif

#endif /* ZEPHOME_PWM5_LIMIT_H_ */
