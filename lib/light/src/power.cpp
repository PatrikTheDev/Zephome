/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephome/light/power.h>

#include <algorithm>

namespace zephome::light {

float EstimateCurrent(const Mix &output, const PowerConfig &config)
{
	float per_pixel = config.idle_ma;

	for (int c = 0; c < kNumChannels; c++) {
		per_pixel += output[c] * config.channel_ma[c];
	}
	return per_pixel * static_cast<float>(config.pixels);
}

float LimitCurrent(Mix &output, const PowerConfig &config)
{
	if (config.max_ma <= 0.0f) {
		return 1.0f;
	}

	const float idle = config.idle_ma * static_cast<float>(config.pixels);
	const float driven = EstimateCurrent(output, config) - idle;

	if (idle + driven <= config.max_ma || driven <= 0.0f) {
		return 1.0f;
	}

	const float scale = std::max(0.0f, (config.max_ma - idle) / driven);

	for (float &v : output) {
		v *= scale;
	}
	return scale;
}

} // namespace zephome::light
