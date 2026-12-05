/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Current limiter, like WLED's automatic brightness limiter: estimates the
 * strip's supply current from the channel outputs and scales all channels
 * down together (keeping the colour) when the estimate would exceed the
 * budget. It is an estimate, so budget with headroom below the supply's
 * rating, and measure the strip once to check the per-channel currents.
 */

#pragma once

#include <zephome/light/color.h>

namespace zephome::light {

struct PowerConfig {
	int pixels = 0;
	/* Supply current of one pixel's channel at full drive, in mA. */
	std::array<float, kNumChannels> channel_ma{};
	/* Supply current of one pixel with all channels off, in mA. */
	float idle_ma = 0.0f;
	/* Budget for the whole strip in mA; 0 disables the limiter. */
	float max_ma = 0.0f;
};

/* Estimated strip current for linear channel outputs (0..1, the same on
 * every pixel), in mA. */
float EstimateCurrent(const Mix &output, const PowerConfig &config);

/* Scales output down to fit the budget. Returns the scale applied (1 when
 * within budget). */
float LimitCurrent(Mix &output, const PowerConfig &config);

} // namespace zephome::light
