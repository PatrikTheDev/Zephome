/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * What a light renders onto: an LED strip, or the channels of a PWM
 * controller. The light's thread calls it; one output serves one light.
 */

#pragma once

#include <zephome/light/light.h>

#include <zephyr/devicetree.h>
#include <zephyr/sys/util.h>

#include <cerrno>
#include <cstdint>

namespace zephome::light {

struct OutputResult {
	/* Channel outputs as sent, after the current limiter. */
	Mix output{};
	/* Estimated supply current and the limiter's scale (1: not limiting). */
	float current_ma = 0.0f;
	float limit_scale = 1.0f;
	/* The output needs more frames although the light is still (a dither
	 * pattern or a settling glide is running). */
	bool needs_frames = false;
};

class Output {
public:
	virtual bool Ready() = 0;

	/* Limits and writes one frame. raw, if not null, replaces the frame's
	 * channel outputs with direct values (0..255 each). start_settled: the
	 * output already shows this frame's settled form (first frame after a
	 * warm reset). */
	virtual int Write(const Frame &frame, const uint8_t *raw, int64_t now_us, bool start_settled,
			  OutputResult &result) = 0;

	/* Bring-up helpers; -ENOTSUP where they make no sense. */
	virtual bool HasMarkers() const { return false; }
	virtual void Markers() {}
	virtual int SetDither(int) { return -ENOTSUP; }
};

/* The outputs, defined by their backends; light.cpp pairs each with its
 * light. */
#define ZEPHOME_LIGHT_OUTPUT_NAME(node) UTIL_CAT(Output_, DT_DEP_ORD(node))
#define ZEPHOME_LIGHT_OUTPUT_DECLARE(node) Output &ZEPHOME_LIGHT_OUTPUT_NAME(node)();

DT_FOREACH_STATUS_OKAY(zephome_rgbcct_light, ZEPHOME_LIGHT_OUTPUT_DECLARE)
DT_FOREACH_STATUS_OKAY(zephome_pwm5_light, ZEPHOME_LIGHT_OUTPUT_DECLARE)

} // namespace zephome::light
