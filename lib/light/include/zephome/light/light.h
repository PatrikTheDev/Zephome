/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * The device's lights. Each light is a devicetree node (zephome,rgbcct-light
 * on an LED strip, or zephome,pwm5-light on a PWM5 controller) with its own
 * colour model, transition engine and output thread. Lights are numbered in
 * devicetree order, LED strip lights first. All functions are thread-safe.
 */

#pragma once

#include <zephome/light/color.h>
#include <zephome/light/engine.h>

#include <zephyr/devicetree.h>
#include <zephyr/kernel.h>

#include <cstddef>
#include <cstdint>

namespace zephome::light {

constexpr size_t kNumLights =
	DT_NUM_INST_STATUS_OKAY(zephome_rgbcct_light) + DT_NUM_INST_STATUS_OKAY(zephome_pwm5_light);

class Output;

/* A light's devicetree configuration. */
struct LightConfig {
	const char *name = "";
	Calibration cal;
	/* Colour temperature range offered to controllers. */
	uint16_t min_mireds = 153;
	uint16_t max_mireds = 500;
	/* Linear light output at the lowest Matter level. */
	float min_output = 0.004f;
	/* The Matter endpoint this light belongs to. */
	uint16_t endpoint = 1;
};

class Light {
public:
	Light(const LightConfig &config, Output &output) : config_(config), output_(output) {}

	const char *name() const { return config_.name; }
	uint16_t endpoint() const { return config_.endpoint; }
	Layout layout() const { return config_.cal.layout; }

	/* Colour model built from the devicetree calibration. */
	const ColorModel &Model() const { return model_; }
	uint16_t MinMireds() const { return config_.min_mireds; }
	uint16_t MaxMireds() const { return config_.max_mireds; }

	/* Matter level (1..254) to perceptual brightness (see Target). */
	float LevelToBrightness(uint8_t level) const;

	/* True when this boot continued the previous boot's output (a warm
	 * reset with ZEPHOME_LIGHT_RETAIN), false when it started dark. */
	bool Resumed() const { return resumed_; }

	void Submit(const Target &target);
	void StartEffect(Effect effect);
	void StopEffect(bool finish);

	/* Bring-up, for the shell. Raw drives the channels directly (0..255)
	 * until ClearRaw(). */
	void SetRaw(const uint8_t channels[kNumChannels]);
	void ClearRaw();
	/* Not every output has these: -ENOTSUP. */
	int SetMarkers();
	int SetDither(int mode);

	struct Status {
		bool raw;
		/* Perceptual brightness on show. */
		float brightness;
		/* Channel outputs as sent, after the current limiter. */
		Mix output;
		float current_ma;
		float limit_scale;
	};
	Status GetStatus();

	/* Called by the library at start-up. */
	void Init(size_t index);
	void Run();

private:
	void Wake();
#ifdef CONFIG_ZEPHOME_LIGHT_RETAIN
	/* The engine state behind the frame on show (see Frame). */
	struct Retained {
		uint8_t version;
		/* Resets in a row, each after less than the stable uptime. */
		uint8_t quick_resets;
		uint8_t color_mode;
		uint8_t reserved;
		float brightness;
		float mix[kNumChannels];
	};

	void ResumeRetained();
	void Retain(const Frame &frame, int64_t now_us);
	void WriteRecord();

	const struct device *retained_dev_ = nullptr;
	/* Init(), then the output thread only. */
	Retained record_{};
	bool record_error_logged_ = false;
#endif

	const LightConfig &config_;
	Output &output_;
	ColorModel model_;
	float min_brightness_ = 0.0f;

	struct k_mutex lock_;
	struct k_sem wake_;

	/* Guarded by lock_. */
	Engine engine_;
	bool raw_active_ = false;
	uint8_t raw_values_[kNumChannels] = {};
	bool markers_active_ = false;
	Frame last_frame_;
	/* Set by every input; a still frame is not rendered again until then. */
	bool changed_ = true;
	Status status_{};

	/* Set once by Init(). */
	bool resumed_ = false;
	/* After a warm reset the output already shows the settled frame. */
	bool start_settled_ = false;
	int last_error_ = 0;
};

Light &Get(size_t index);
/* The light on a Matter endpoint, or nullptr. */
Light *ForEndpoint(uint16_t endpoint);

} // namespace zephome::light
