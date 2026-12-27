/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include "pwm5_limit.h"

#include <math.h>

static float frac(float x)
{
	return x - floorf(x);
}

static float clamp01(float x)
{
	return x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x;
}

float pwm5_average_ma(const struct pwm5_limit_config *cfg, const float duty[PWM5_CHANNELS])
{
	float sum = 0.0f;

	for (int i = 0; i < PWM5_CHANNELS; i++) {
		sum += cfg->load_ma[i] * clamp01(duty[i]);
	}
	return sum;
}

float pwm5_ripple_ma(const struct pwm5_limit_config *cfg, const float duty[PWM5_CHANNELS])
{
	/* The summed current is piecewise constant: it only changes where an
	 * output switches. Cut the period at every edge and integrate. */
	float start[PWM5_CHANNELS];
	float width[PWM5_CHANNELS];
	float cut[2 * PWM5_CHANNELS + 2];
	int cuts = 0;

	cut[cuts++] = 0.0f;
	for (int i = 0; i < PWM5_CHANNELS; i++) {
		width[i] = cfg->load_ma[i] > 0.0f ? clamp01(duty[i]) : 0.0f;
		start[i] = frac(cfg->trail[i] ? cfg->phase[i] - width[i] : cfg->phase[i]);
		if (width[i] > 0.0f && width[i] < 1.0f) {
			cut[cuts++] = start[i];
			cut[cuts++] = frac(start[i] + width[i]);
		}
	}
	cut[cuts++] = 1.0f;

	/* Insertion sort: at most 12 entries. */
	for (int i = 1; i < cuts; i++) {
		const float v = cut[i];
		int j = i - 1;

		while (j >= 0 && cut[j] > v) {
			cut[j + 1] = cut[j];
			j--;
		}
		cut[j + 1] = v;
	}

	float mean = 0.0f;
	float mean_sq = 0.0f;

	for (int s = 0; s + 1 < cuts; s++) {
		const float len = cut[s + 1] - cut[s];

		if (len <= 0.0f) {
			continue;
		}

		const float mid = cut[s] + len * 0.5f;
		float current = 0.0f;

		for (int i = 0; i < PWM5_CHANNELS; i++) {
			if (width[i] >= 1.0f || (width[i] > 0.0f && frac(mid - start[i]) < width[i])) {
				current += cfg->load_ma[i];
			}
		}
		mean += current * len;
		mean_sq += current * current * len;
	}

	const float var = mean_sq - mean * mean;

	return var > 0.0f ? sqrtf(var) : 0.0f;
}

static float ripple_at(const struct pwm5_limit_config *cfg, const float duty[PWM5_CHANNELS], float scale)
{
	float scaled[PWM5_CHANNELS];

	for (int i = 0; i < PWM5_CHANNELS; i++) {
		scaled[i] = duty[i] * scale;
	}
	return pwm5_ripple_ma(cfg, scaled);
}

float pwm5_limit(const struct pwm5_limit_config *cfg, const float duty[PWM5_CHANNELS])
{
	float scale = 1.0f;

	if (cfg->max_total_ma > 0.0f) {
		const float total = pwm5_average_ma(cfg, duty);

		if (total > cfg->max_total_ma) {
			scale = cfg->max_total_ma / total;
		}
	}

	if (cfg->max_channel_ma > 0.0f) {
		for (int i = 0; i < PWM5_CHANNELS; i++) {
			const float d = clamp01(duty[i]);

			/* RMS of a pulse train: load x sqrt(duty). */
			if (d > 0.0f && cfg->load_ma[i] > cfg->max_channel_ma) {
				const float r = cfg->max_channel_ma / cfg->load_ma[i];

				if (r * r / d < scale) {
					scale = r * r / d;
				}
			}
		}
	}

	if (cfg->max_ripple_ma <= 0.0f || ripple_at(cfg, duty, scale) <= cfg->max_ripple_ma) {
		return scale;
	}

	/* Ripple is not monotonic in the scale (an output at 100 % has none),
	 * so walk down to the first scale that fits, then close in on the
	 * boundary above it. Zero always fits. */
	enum { STEPS = 64, REFINE = 8 };
	float ok = 0.0f;
	float bad = scale;

	for (int k = STEPS - 1; k > 0; k--) {
		const float s = scale * (float)k / STEPS;

		if (ripple_at(cfg, duty, s) <= cfg->max_ripple_ma) {
			ok = s;
			break;
		}
		bad = s;
	}
	for (int i = 0; i < REFINE; i++) {
		const float mid = (ok + bad) * 0.5f;

		if (ripple_at(cfg, duty, mid) <= cfg->max_ripple_ma) {
			ok = mid;
		} else {
			bad = mid;
		}
	}
	return ok;
}
