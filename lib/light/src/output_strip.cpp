/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Output onto an addressable LED strip whose pixels carry five 8-bit
 * channels (WS2805): limits the supply current, dithers each channel to the
 * strip's 8 bits, and writes every pixel the same value.
 */

#include "output.h"

#include <zephome/light/power.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/led_strip.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <algorithm>
#include <cstring>

LOG_MODULE_DECLARE(zephome_light, CONFIG_ZEPHOME_LIGHT_LOG_LEVEL);

#define LIGHT_NODE DT_COMPAT_GET_ANY_STATUS_OKAY(zephome_rgbcct_light)
#define STRIP_NODE DT_PHANDLE(LIGHT_NODE, led_strip)

BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(zephome_rgbcct_light) == 1, "One LED strip light per device");

namespace zephome::light {

namespace {

enum class Dither : uint8_t { kNone, kSpatial, kTemporal };

constexpr size_t kPixels = DT_PROP(STRIP_NODE, chain_length);
constexpr uint8_t kOffsets[kNumChannels] = DT_PROP(LIGHT_NODE, channel_offsets);

static_assert(DT_PROP_LEN(LIGHT_NODE, channel_offsets) == kNumChannels, "channel-offsets needs 5 entries");
static_assert(DT_ENUM_IDX(LIGHT_NODE, layout) == 0, "LED strip lights are RGB + CCT");

constexpr bool ValidOffsets()
{
	for (int i = 0; i < kNumChannels; i++) {
		if (kOffsets[i] >= kNumChannels) {
			return false;
		}
		for (int j = 0; j < i; j++) {
			if (kOffsets[i] == kOffsets[j]) {
				return false;
			}
		}
	}
	return true;
}
static_assert(ValidOffsets(), "channel-offsets must be a permutation of 0..4");

#if DT_NODE_HAS_PROP(LIGHT_NODE, max_current_ma)
static_assert(DT_PROP(LIGHT_NODE, max_current_ma) > 0,
	      "Set max-current-ma on the light node to your power supply's budget (see its binding)");
static_assert(DT_NODE_HAS_PROP(LIGHT_NODE, channel_current_ua) && DT_NODE_HAS_PROP(LIGHT_NODE, idle_current_ua),
	      "max-current-ma needs channel-current-ua and idle-current-ua");
#endif

/* After motion stops, the output glides to whole steps and then holds them,
 * so a still light neither flickers nor pops at the end of a fade. */
constexpr int64_t kSettleUs = 200000;

/*
 * Below the first whole step the strip can only dither, and on segmented
 * strips that shows as segments switching one by one. So while the light is
 * lit, its brightest channel never goes below one step: the whole strip
 * switches on and off at once, and the other channels scale with it to keep
 * the colour. At exactly one step this meets the normal range, so fades
 * stay continuous. q and out are 8.8 fixed point.
 */
void LiftBottom(const uint16_t q[kNumChannels], uint16_t out[kNumChannels])
{
	uint16_t brightest = 0;

	for (int c = 0; c < kNumChannels; c++) {
		brightest = std::max(brightest, q[c]);
	}
	for (int c = 0; c < kNumChannels; c++) {
		out[c] = brightest > 0 && brightest < 256
				 ? static_cast<uint16_t>((static_cast<uint32_t>(q[c]) * 256 + brightest / 2) / brightest)
				 : q[c];
	}
}

/* Nearest whole steps, still in 8.8. */
void RoundSteps(const uint16_t q[kNumChannels], uint16_t out[kNumChannels])
{
	for (int c = 0; c < kNumChannels; c++) {
		out[c] = static_cast<uint16_t>(std::min(255, (q[c] + 128) >> 8) << 8);
	}
}

class StripOutput : public Output {
public:
	bool Ready() override
	{
		if (!device_is_ready(strip_)) {
			LOG_ERR("LED strip %s not ready", strip_->name);
			return false;
		}
		Setup();
		return true;
	}

	int Write(const Frame &frame, const uint8_t *raw, int64_t now_us, bool start_settled,
		  OutputResult &result) override;

	bool HasMarkers() const override { return true; }
	void Markers() override;

	int SetDither(int mode) override
	{
		if (mode < 0 || mode > 2) {
			return -EINVAL;
		}
		dither_mode_ = static_cast<Dither>(mode);
		return 0;
	}

private:
	void Setup();
	bool TemporalStep(const uint16_t q[kNumChannels], uint8_t v[kNumChannels]);

	const struct device *const strip_ = DEVICE_DT_GET(STRIP_NODE);

	/* Written by the shell, read by the output thread. */
	Dither dither_mode_ = IS_ENABLED(CONFIG_ZEPHOME_LIGHT_DITHER_NONE)	 ? Dither::kNone
			      : IS_ENABLED(CONFIG_ZEPHOME_LIGHT_DITHER_TEMPORAL) ? Dither::kTemporal
										 : Dither::kSpatial;

	/* Output thread only. */
	PowerConfig power_;
	uint8_t wire_[kPixels * kNumChannels];
	/* Spatial dither thresholds: a channel's fractional part lights that
	 * share of the pixels, spread evenly along the strip. Static, so a
	 * still light never flickers and needs no refresh. */
	uint8_t dither_[kPixels * kNumChannels];
	/* Temporal dithering: fraction carried to the next frame, per channel. */
	uint16_t carry_[kNumChannels] = {};
	struct {
		bool valid = false;
		int64_t start_us = 0;
		uint16_t from[kNumChannels];
		uint16_t to[kNumChannels];
	} settle_;
};

void StripOutput::Setup()
{
	/* Golden-ratio sequence: any run of pixels has thresholds spread over
	 * 0..255, so lit pixels are evenly spaced. Channels are offset so their
	 * extra steps don't all land on the same pixels. */
	for (size_t p = 0; p < kPixels; p++) {
		for (int c = 0; c < kNumChannels; c++) {
			const double phase = (p + 1) * 0.6180339887498949 + c * 0.2;

			dither_[p * kNumChannels + c] = static_cast<uint8_t>((phase - static_cast<long>(phase)) * 256.0);
		}
	}

	power_.pixels = kPixels;
#if DT_NODE_HAS_PROP(LIGHT_NODE, max_current_ma)
	constexpr int channel_ua[] = DT_PROP(LIGHT_NODE, channel_current_ua);

	static_assert(ARRAY_SIZE(channel_ua) == kNumChannels, "channel-current-ua needs 5 entries");
	for (int i = 0; i < kNumChannels; i++) {
		power_.channel_ma[i] = channel_ua[i] / 1000.0f;
	}
	power_.idle_ma = DT_PROP(LIGHT_NODE, idle_current_ua) / 1000.0f;
	power_.max_ma = DT_PROP(LIGHT_NODE, max_current_ma);
	LOG_INF("Current limit %d mA, full white estimated at %d mA", static_cast<int>(power_.max_ma),
		static_cast<int>(EstimateCurrent(Mix{ 1, 1, 1, 1, 1 }, power_)));
#endif
}

/* One frame of temporal dithering; returns true if a fraction is showing. */
bool StripOutput::TemporalStep(const uint16_t q[kNumChannels], uint8_t v[kNumChannels])
{
	bool fraction = false;

	for (int c = 0; c < kNumChannels; c++) {
		const uint16_t frac = q[c] & 0xff;

		carry_[c] = frac ? static_cast<uint16_t>(carry_[c] + frac) : 0;
		v[c] = static_cast<uint8_t>((q[c] >> 8) + (carry_[c] >= 256 ? 1 : 0));
		carry_[c] &= 0xff;
		fraction |= frac != 0;
	}
	return fraction;
}

/* Counting pattern: pixel n (1-based from the data input) is dim warm
 * white, and every 10th one has a colour that says which: red 10, green 20,
 * blue 30, magenta 40, cyan 50, yellow 60, then again. */
void StripOutput::Markers()
{
	static constexpr uint8_t kBackground[kNumChannels] = { 0, 0, 0, 0, 40 };
	static constexpr uint8_t kTens[][kNumChannels] = {
		{ 96, 0, 0, 0, 0 }, { 0, 96, 0, 0, 0 },	 { 0, 0, 96, 0, 0 },
		{ 96, 0, 96, 0, 0 }, { 0, 96, 96, 0, 0 }, { 96, 96, 0, 0, 0 },
	};

	for (size_t p = 0; p < kPixels; p++) {
		const size_t n = p + 1;
		const uint8_t *c = n % 10 ? kBackground : kTens[(n / 10 - 1) % ARRAY_SIZE(kTens)];

		for (int ch = 0; ch < kNumChannels; ch++) {
			wire_[p * kNumChannels + kOffsets[ch]] = c[ch];
		}
	}

	const int err = led_strip_update_channels(strip_, wire_, sizeof(wire_));

	if (err) {
		LOG_ERR("Strip update failed: %d", err);
	}
}

int StripOutput::Write(const Frame &frame, const uint8_t *raw, int64_t now_us, bool start_settled,
		       OutputResult &result)
{
	const Dither mode = dither_mode_;
	Mix out = frame.output;

	if (raw) {
		for (int c = 0; c < kNumChannels; c++) {
			out[c] = raw[c] / 255.0f;
		}
	}
	for (float &v : out) {
		v = std::min(1.0f, std::max(0.0f, v));
	}

	/* Dithering keeps the average exactly at the value, so the estimate
	 * holds for the dithered frame too. */
	result.limit_scale = LimitCurrent(out, power_);
	result.current_ma = EstimateCurrent(out, power_);
	result.output = out;

	uint16_t q[kNumChannels];

	for (int c = 0; c < kNumChannels; c++) {
		/* 8.8 fixed point, at most 255.0. */
		q[c] = static_cast<uint16_t>(out[c] * 65280.0f + 0.5f);
	}

	bool needs_frames = false;
	uint16_t lifted[kNumChannels];
	uint16_t show[kNumChannels];
	/* show holds whole steps: every pixel gets the same value. */
	bool whole = false;

	LiftBottom(q, lifted);

	if (mode == Dither::kNone) {
		RoundSteps(lifted, show);
		whole = true;
	} else if (frame.animating) {
		settle_.valid = false;
		memcpy(show, lifted, sizeof(show));
	} else {
		/* Still: glide to whole steps, then hold them. */
		if (!settle_.valid || memcmp(settle_.from, lifted, sizeof(lifted)) != 0) {
			memcpy(settle_.from, lifted, sizeof(lifted));
			RoundSteps(lifted, settle_.to);
			settle_.start_us = start_settled ? now_us - kSettleUs : now_us;
			settle_.valid = true;
		}

		const float t = static_cast<float>(now_us - settle_.start_us) / kSettleUs;

		if (t >= 1.0f) {
			memcpy(show, settle_.to, sizeof(show));
			whole = true;
		} else {
			const float k = t * t * (3.0f - 2.0f * t);

			for (int c = 0; c < kNumChannels; c++) {
				const float from = settle_.from[c];

				show[c] = static_cast<uint16_t>(from + (settle_.to[c] - from) * k + 0.5f);
			}
			needs_frames = true;
		}
	}

	if (!whole && mode == Dither::kSpatial) {
		for (size_t p = 0; p < kPixels; p++) {
			uint8_t *px = &wire_[p * kNumChannels];
			const uint8_t *threshold = &dither_[p * kNumChannels];

			for (int c = 0; c < kNumChannels; c++) {
				px[kOffsets[c]] = static_cast<uint8_t>((show[c] >> 8) +
								       ((show[c] & 0xff) > threshold[c] ? 1 : 0));
			}
		}
	} else {
		uint8_t v[kNumChannels];

		if (whole) {
			for (int c = 0; c < kNumChannels; c++) {
				v[c] = static_cast<uint8_t>(show[c] >> 8);
			}
		} else {
			needs_frames |= TemporalStep(show, v);
		}
		for (size_t p = 0; p < kPixels; p++) {
			for (int c = 0; c < kNumChannels; c++) {
				wire_[p * kNumChannels + kOffsets[c]] = v[c];
			}
		}
	}

	result.needs_frames = needs_frames;
	return led_strip_update_channels(strip_, wire_, sizeof(wire_));
}

StripOutput strip_output;

} // namespace

Output &ZEPHOME_LIGHT_OUTPUT_NAME(LIGHT_NODE)()
{
	return strip_output;
}

} // namespace zephome::light
