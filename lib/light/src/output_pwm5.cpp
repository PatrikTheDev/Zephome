/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Output onto channels of a PWM5 controller. The controller's coprocessor
 * does what the LED strip output does in software: it ramps between frames
 * and dithers below its timer resolution, so this side only maps the
 * light's channels to controller outputs and sends 16-bit linear duties.
 * The current limiter is the controller driver's, because it covers every
 * light on the board.
 */

#include "output.h"

#include <zephome/pwm5.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/logging/log.h>

#include <algorithm>

LOG_MODULE_DECLARE(zephome_light, CONFIG_ZEPHOME_LIGHT_LOG_LEVEL);

namespace zephome::light {

namespace {

/* The coprocessor reaches each frame's duties linearly over one frame
 * period, so the frames join into one continuous motion. */
constexpr uint16_t kRampMs = 1000 / CONFIG_ZEPHOME_LIGHT_FRAME_RATE;

/* The light channels each layout has, in the order of the "outputs"
 * property. Indexed like the "layout" enum in the bindings. */
constexpr int kLayoutChannels[][kNumChannels] = {
	{ kRed, kGreen, kBlue, kColdWhite, kWarmWhite },
	{ kRed, kGreen, kBlue, kColdWhite, -1 },
	{ kRed, kGreen, kBlue, -1, -1 },
	{ kColdWhite, kWarmWhite, -1, -1, -1 },
};
constexpr int kLayoutCounts[] = { 5, 4, 3, 2 };

class Pwm5Output : public Output {
public:
	template <size_t N>
	Pwm5Output(const struct device *dev, int layout, const uint8_t (&outputs)[N]) : dev_(dev), count_(N)
	{
		for (size_t i = 0; i < N; i++) {
			channel_[i] = static_cast<uint8_t>(kLayoutChannels[layout][i]);
			output_[i] = outputs[i];
			mask_ |= static_cast<uint8_t>(1u << outputs[i]);
		}
	}

	bool Ready() override
	{
		if (!device_is_ready(dev_)) {
			LOG_ERR("PWM5 controller %s not ready", dev_->name);
			return false;
		}
		return true;
	}

	int Write(const Frame &frame, const uint8_t *raw, int64_t, bool, OutputResult &result) override
	{
		uint16_t duty[PWM5_CHANNELS] = {};
		Mix out{};

		for (size_t i = 0; i < count_; i++) {
			const int c = channel_[i];
			const float v = raw ? raw[c] / 255.0f : frame.output[c];

			out[c] = std::min(1.0f, std::max(0.0f, v));
			duty[output_[i]] = static_cast<uint16_t>(out[c] * 65535.0f + 0.5f);
		}

		struct zephome_pwm5_result res = {};
		const int err = zephome_pwm5_set(dev_, mask_, duty, kRampMs, &res);

		if (err) {
			return err;
		}
		for (float &v : out) {
			v *= res.limit_scale;
		}
		result.output = out;
		result.current_ma = res.current_ma;
		result.limit_scale = res.limit_scale;
		return 0;
	}

private:
	const struct device *dev_;
	size_t count_;
	uint8_t channel_[kNumChannels] = {};
	uint8_t output_[kNumChannels] = {};
	uint8_t mask_ = 0;
};

constexpr bool ValidOutputs(const uint8_t *outputs, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		if (outputs[i] >= PWM5_CHANNELS) {
			return false;
		}
		for (size_t j = 0; j < i; j++) {
			if (outputs[i] == outputs[j]) {
				return false;
			}
		}
	}
	return true;
}

#define PWM5_OUTPUT_DEFINE(node)                                                                                       \
	constexpr uint8_t UTIL_CAT(outputs_, DT_DEP_ORD(node))[] = DT_PROP(node, outputs);                             \
	static_assert(DT_PROP_LEN(node, outputs) == kLayoutCounts[DT_ENUM_IDX(node, layout)],                          \
		      "outputs needs one entry per channel of the layout");                                            \
	static_assert(ValidOutputs(UTIL_CAT(outputs_, DT_DEP_ORD(node)), DT_PROP_LEN(node, outputs)),                  \
		      "outputs entries must be different controller outputs, 0..4");                                   \
	Pwm5Output UTIL_CAT(pwm5_output_, DT_DEP_ORD(node))(DEVICE_DT_GET(DT_PHANDLE(node, pwm5)),                     \
							     DT_ENUM_IDX(node, layout),                                \
							     UTIL_CAT(outputs_, DT_DEP_ORD(node)));

DT_FOREACH_STATUS_OKAY(zephome_pwm5_light, PWM5_OUTPUT_DEFINE)

} // namespace

#define PWM5_OUTPUT_ACCESSOR(node)                                                                                     \
	Output &ZEPHOME_LIGHT_OUTPUT_NAME(node)()                                                                      \
	{                                                                                                              \
		return UTIL_CAT(pwm5_output_, DT_DEP_ORD(node));                                                       \
	}

DT_FOREACH_STATUS_OKAY(zephome_pwm5_light, PWM5_OUTPUT_ACCESSOR)

} // namespace zephome::light
