/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * A light's output thread: renders the engine at a fixed frame rate while
 * anything is moving, hands each frame to the light's output, and sleeps
 * when the light is still.
 *
 * With ZEPHOME_LIGHT_RETAIN, the state behind every frame is kept in
 * retained RAM. The output holds its last frame while the firmware reboots
 * (a WS2805 strip latches it, the PWM5 coprocessor keeps running), so after
 * a warm reset the engine resumes from that state and the first frame
 * repeats what is already on show: an update or a crash doesn't flicker the
 * light. A run of quick resets (a crash loop) starts dark instead, as after
 * a power cycle.
 */

#include "output.h"

#include <zephome/light/light.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#ifdef CONFIG_ZEPHOME_LIGHT_RETAIN
#include <zephyr/retention/retention.h>
#endif

#include <algorithm>
#include <cstring>

LOG_MODULE_REGISTER(zephome_light, CONFIG_ZEPHOME_LIGHT_LOG_LEVEL);

namespace zephome::light {

namespace {

constexpr int64_t kFramePeriodUs = 1000000 / CONFIG_ZEPHOME_LIGHT_FRAME_RATE;
/* Refresh a still frame now and then, so a glitch on the way to the LEDs
 * (the strip's data line, a coprocessor restart) heals. */
constexpr k_timeout_t kIdleRefresh = K_SECONDS(1);

#define XY_PROP(node, prop) Xy{ DT_PROP_BY_IDX(node, prop, 0) / 10000.0f, DT_PROP_BY_IDX(node, prop, 1) / 10000.0f }
#define XY_PROP_OR_ZERO(node, prop) COND_CODE_1(DT_NODE_HAS_PROP(node, prop), (XY_PROP(node, prop)), (Xy{}))

#define LIGHT_CHECK(node)                                                                                              \
	static_assert(DT_PROP(node, min_mireds) < DT_PROP(node, max_mireds), "min-mireds >= max-mireds");              \
	static_assert(DT_PROP_LEN(node, luminous_flux) == kNumChannels, "luminous-flux needs 5 entries");

/* Matches the order of the "layout" enum in the bindings. */
constexpr Layout kLayouts[] = { Layout::kRgbCct, Layout::kRgbw, Layout::kRgb, Layout::kCct };

#define LIGHT_CONFIG(node)                                                                                             \
	([]() {                                                                                                        \
		constexpr int flux[] = DT_PROP(node, luminous_flux);                                                   \
		LightConfig c;                                                                                         \
                                                                                                                       \
		c.name = DT_NODE_FULL_NAME(node);                                                                      \
		c.cal.layout = kLayouts[DT_ENUM_IDX(node, layout)];                                                    \
		c.cal.red = XY_PROP(node, red_xy);                                                                     \
		c.cal.green = XY_PROP(node, green_xy);                                                                 \
		c.cal.blue = XY_PROP(node, blue_xy);                                                                   \
		c.cal.cold_white_kelvin = DT_PROP(node, cold_white_kelvin);                                            \
		c.cal.warm_white_kelvin = DT_PROP(node, warm_white_kelvin);                                            \
		c.cal.cold_white = XY_PROP_OR_ZERO(node, cold_white_xy);                                               \
		c.cal.warm_white = XY_PROP_OR_ZERO(node, warm_white_xy);                                               \
		for (int i = 0; i < kNumChannels; i++) {                                                               \
			c.cal.flux[i] = static_cast<float>(flux[i]);                                                   \
		}                                                                                                      \
		c.cal.ct_whites_only = DT_PROP(node, ct_whites_only);                                                  \
		c.cal.hs_srgb = DT_PROP(node, hs_srgb);                                                                \
		c.min_mireds = DT_PROP(node, min_mireds);                                                              \
		c.max_mireds = DT_PROP(node, max_mireds);                                                              \
		c.min_output = DT_PROP(node, min_brightness_permille) / 1000.0f;                                       \
		c.endpoint = DT_PROP(node, matter_endpoint);                                                           \
		return c;                                                                                              \
	}()),

#define LIGHT_ENTRY(node) Light(configs[UTIL_CAT(kIndex_, DT_DEP_ORD(node))], ZEPHOME_LIGHT_OUTPUT_NAME(node)()),
#define LIGHT_INDEX(node) UTIL_CAT(kIndex_, DT_DEP_ORD(node)),

DT_FOREACH_STATUS_OKAY(zephome_rgbcct_light, LIGHT_CHECK)
DT_FOREACH_STATUS_OKAY(zephome_pwm5_light, LIGHT_CHECK)

/* LED strip lights first, then PWM5 lights, each in devicetree order. */
enum : size_t {
	DT_FOREACH_STATUS_OKAY(zephome_rgbcct_light, LIGHT_INDEX)
	DT_FOREACH_STATUS_OKAY(zephome_pwm5_light, LIGHT_INDEX)
};

const LightConfig configs[] = {
	DT_FOREACH_STATUS_OKAY(zephome_rgbcct_light, LIGHT_CONFIG)
	DT_FOREACH_STATUS_OKAY(zephome_pwm5_light, LIGHT_CONFIG)
};

Light lights[] = {
	DT_FOREACH_STATUS_OKAY(zephome_rgbcct_light, LIGHT_ENTRY)
	DT_FOREACH_STATUS_OKAY(zephome_pwm5_light, LIGHT_ENTRY)
};

static_assert(ARRAY_SIZE(lights) == kNumLights);

#ifdef CONFIG_ZEPHOME_LIGHT_RETAIN
/* One retention area per light: zephome,light-state for the first,
 * zephome,light-state-1 for the second. A light without one starts dark
 * after every reset. */
#define RETAINED_SIZE_CHECK(chosen)                                                                                    \
	static_assert(sizeof(float) * (kNumChannels + 1) + 4 <=                                                        \
			      DT_REG_SIZE(DT_CHOSEN(chosen)) - DT_PROP_LEN_OR(DT_CHOSEN(chosen), prefix, 0) -          \
				      DT_PROP(DT_CHOSEN(chosen), checksum),                                            \
		      "light retention area too small")

RETAINED_SIZE_CHECK(zephome_light_state);
#if DT_HAS_CHOSEN(zephome_light_state_1)
RETAINED_SIZE_CHECK(zephome_light_state_1);
#endif

const struct device *const retained_devs[] = {
	DEVICE_DT_GET(DT_CHOSEN(zephome_light_state)),
#if DT_HAS_CHOSEN(zephome_light_state_1)
	DEVICE_DT_GET(DT_CHOSEN(zephome_light_state_1)),
#endif
};

/* Bump when the layout changes: an old layout reads as empty. */
constexpr uint8_t kRetainedVersion = 1;
constexpr int64_t kStableUs = CONFIG_ZEPHOME_LIGHT_RETAIN_STABLE_S * 1000000LL;
#endif

int64_t NowUs()
{
	return k_ticks_to_us_floor64(k_uptime_ticks());
}

int InitLights()
{
	for (size_t i = 0; i < kNumLights; i++) {
		lights[i].Init(i);
	}
	return 0;
}

void LightThread(void *index, void *, void *)
{
	lights[POINTER_TO_UINT(index)].Run();
}

} // namespace

Light &Get(size_t index)
{
	return lights[std::min(index, kNumLights - 1)];
}

Light *ForEndpoint(uint16_t endpoint)
{
	for (Light &light : lights) {
		if (light.endpoint() == endpoint) {
			return &light;
		}
	}
	return nullptr;
}

#ifdef CONFIG_ZEPHOME_LIGHT_RETAIN
void Light::WriteRecord()
{
	const int err = retention_write(retained_dev_, 0, reinterpret_cast<const uint8_t *>(&record_), sizeof(record_));

	if (err && !record_error_logged_) {
		LOG_ERR("%s: retained light state write failed: %d", name(), err);
		record_error_logged_ = true;
	}
}

/* Called from Init(), before the output thread starts. */
void Light::ResumeRetained()
{
	if (retained_dev_ == nullptr) {
		return;
	}
	if (!device_is_ready(retained_dev_)) {
		LOG_ERR("Retention area %s not ready, starting dark", retained_dev_->name);
		retained_dev_ = nullptr;
		return;
	}

	Retained prev{};
	const bool valid = retention_is_valid(retained_dev_) == 1 &&
			   retention_read(retained_dev_, 0, reinterpret_cast<uint8_t *>(&prev), sizeof(prev)) == 0 &&
			   prev.version == kRetainedVersion;

	record_ = {};
	record_.version = kRetainedVersion;

	if (!valid) {
		/* Power-on: the output starts dark too. */
		WriteRecord();
		return;
	}

	record_.quick_resets = static_cast<uint8_t>(std::min(prev.quick_resets + 1, 255));

	if (record_.quick_resets >= CONFIG_ZEPHOME_LIGHT_RETAIN_MAX_QUICK_RESETS) {
		LOG_ERR("%s: %u quick resets in a row: starting dark", name(), record_.quick_resets);
		WriteRecord();
		return;
	}

	Mix mix;

	std::copy(std::begin(prev.mix), std::end(prev.mix), mix.begin());
	engine_.Resume(prev.brightness, mix, prev.color_mode);
	record_.color_mode = prev.color_mode;
	record_.brightness = prev.brightness;
	std::copy(std::begin(prev.mix), std::end(prev.mix), std::begin(record_.mix));
	resumed_ = true;
	start_settled_ = true;
	WriteRecord();
	LOG_INF("%s: warm reset, continuing the output (quick reset %u in a row)", name(), record_.quick_resets);
}

/* Output thread: keep the state behind the frame just sent. */
void Light::Retain(const Frame &frame, int64_t now_us)
{
	if (retained_dev_ == nullptr) {
		return;
	}

	Retained next = record_;

	next.color_mode = frame.color_mode;
	next.brightness = frame.brightness;
	std::copy(frame.mix.begin(), frame.mix.end(), std::begin(next.mix));
	if (next.quick_resets && now_us >= kStableUs) {
		next.quick_resets = 0;
	}
	if (memcmp(&next, &record_, sizeof(next)) == 0) {
		return;
	}
	record_ = next;
	WriteRecord();
}
#endif

void Light::Init(size_t index)
{
	k_mutex_init(&lock_);
	k_sem_init(&wake_, 0, 1);

	model_.Init(config_.cal);
	min_brightness_ = brightness::LinearToPerceptual(config_.min_output);

	EngineConfig config;

	config.default_fade_us = CONFIG_ZEPHOME_LIGHT_DEFAULT_FADE_MS * 1000LL;
	config.min_ramp_us = kFramePeriodUs;
	engine_.Configure(config);

#ifdef CONFIG_ZEPHOME_LIGHT_RETAIN
	retained_dev_ = index < ARRAY_SIZE(retained_devs) ? retained_devs[index] : nullptr;
	ResumeRetained();
#else
	ARG_UNUSED(index);
#endif
}

void Light::Run()
{
	if (!output_.Ready()) {
		LOG_ERR("%s: output not ready", name());
		return;
	}

	int64_t next = NowUs();

	while (true) {
		const int64_t now = NowUs();
		uint8_t raw[kNumChannels];
		Frame frame;
		bool use_raw;
		bool use_markers;
		bool running;

		k_mutex_lock(&lock_, K_FOREVER);
		use_raw = raw_active_;
		use_markers = markers_active_;
		memcpy(raw, raw_values_, sizeof(raw));
		if (changed_ || last_frame_.animating) {
			last_frame_ = engine_.Render(now);
			changed_ = false;
		}
		frame = last_frame_;
		k_mutex_unlock(&lock_);

		if (use_markers) {
			output_.Markers();
			running = false;
		} else {
			OutputResult result;
			const int err = output_.Write(frame, use_raw ? raw : nullptr, now, start_settled_, result);

			start_settled_ = false;
			if (err != last_error_) {
				if (err) {
					LOG_ERR("%s: output failed: %d", name(), err);
				} else {
					LOG_INF("%s: output working again", name());
				}
				last_error_ = err;
			}
#ifdef CONFIG_ZEPHOME_LIGHT_RETAIN
			if (!err) {
				Retain(frame, now);
			}
#endif

			k_mutex_lock(&lock_, K_FOREVER);
			status_.output = result.output;
			status_.current_ma = result.current_ma;
			status_.limit_scale = result.limit_scale;
			k_mutex_unlock(&lock_);
			running = result.needs_frames || frame.animating;
		}

		if (running) {
			next = std::max(next + kFramePeriodUs, now);
			k_sleep(K_TIMEOUT_ABS_US(next));
		} else {
			k_sem_take(&wake_, kIdleRefresh);
			next = NowUs();
		}
	}
}

float Light::LevelToBrightness(uint8_t level) const
{
	const float l = static_cast<float>(std::min<uint8_t>(254, std::max<uint8_t>(1, level)));

	return min_brightness_ + (1.0f - min_brightness_) * (l - 1.0f) / 253.0f;
}

void Light::Wake()
{
	changed_ = true;
	k_mutex_unlock(&lock_);
	k_sem_give(&wake_);
}

void Light::Submit(const Target &target)
{
	k_mutex_lock(&lock_, K_FOREVER);
	engine_.Submit(target, NowUs());
	Wake();
}

void Light::StartEffect(Effect effect)
{
	k_mutex_lock(&lock_, K_FOREVER);
	engine_.StartEffect(effect, NowUs());
	Wake();
}

void Light::StopEffect(bool finish)
{
	k_mutex_lock(&lock_, K_FOREVER);
	engine_.StopEffect(finish, NowUs());
	Wake();
}

void Light::SetRaw(const uint8_t channels[kNumChannels])
{
	k_mutex_lock(&lock_, K_FOREVER);
	raw_active_ = true;
	memcpy(raw_values_, channels, sizeof(raw_values_));
	Wake();
}

void Light::ClearRaw()
{
	k_mutex_lock(&lock_, K_FOREVER);
	raw_active_ = false;
	markers_active_ = false;
	Wake();
}

int Light::SetMarkers()
{
	if (!output_.HasMarkers()) {
		return -ENOTSUP;
	}
	k_mutex_lock(&lock_, K_FOREVER);
	markers_active_ = true;
	Wake();
	return 0;
}

int Light::SetDither(int mode)
{
	const int err = output_.SetDither(mode);

	if (!err) {
		k_mutex_lock(&lock_, K_FOREVER);
		Wake();
	}
	return err;
}

Light::Status Light::GetStatus()
{
	k_mutex_lock(&lock_, K_FOREVER);
	Status status = status_;

	status.raw = raw_active_;
	status.brightness = last_frame_.brightness;
	k_mutex_unlock(&lock_);
	return status;
}

} // namespace zephome::light

/* Runs before the static threads start, so the output threads find their
 * engines configured. */
SYS_INIT_NAMED(zephome_light_init, zephome::light::InitLights, APPLICATION, 0);

#define LIGHT_THREAD(i, _)                                                                                             \
	K_THREAD_DEFINE(zephome_light_thread_##i, CONFIG_ZEPHOME_LIGHT_THREAD_STACK_SIZE,                              \
			zephome::light::LightThread, UINT_TO_POINTER(i), nullptr, nullptr,                             \
			CONFIG_ZEPHOME_LIGHT_THREAD_PRIORITY, 0, 0)

LIGHT_THREAD(0, _);
#if (DT_NUM_INST_STATUS_OKAY(zephome_rgbcct_light) + DT_NUM_INST_STATUS_OKAY(zephome_pwm5_light)) > 1
LIGHT_THREAD(1, _);
#endif
#if (DT_NUM_INST_STATUS_OKAY(zephome_rgbcct_light) + DT_NUM_INST_STATUS_OKAY(zephome_pwm5_light)) > 2
#error "At most two lights per device: add a thread and retention areas for more"
#endif

/* C entry points for the shell. */
extern "C" {

int zephome_light_count(void)
{
	return static_cast<int>(zephome::light::kNumLights);
}

const char *zephome_light_name(int light)
{
	return zephome::light::Get(light).name();
}

void zephome_light_set_raw(int light, const uint8_t channels[zephome::light::kNumChannels])
{
	zephome::light::Get(light).SetRaw(channels);
}

int zephome_light_set_markers(int light)
{
	return zephome::light::Get(light).SetMarkers();
}

/* 0 none, 1 spatial, 2 temporal. */
int zephome_light_set_dither(int light, int mode)
{
	return zephome::light::Get(light).SetDither(mode);
}

void zephome_light_clear_raw(int light)
{
	zephome::light::Get(light).ClearRaw();
}

/* Last frame as sent: outputs (after the limiter) and perceptual brightness
 * in 1/10000, estimated current in mA, limiter scale in 1/10000. */
bool zephome_light_status(int light, uint16_t output[zephome::light::kNumChannels], uint16_t *brightness,
			  uint32_t *current_ma, uint16_t *limit_scale)
{
	using namespace zephome::light;

	const Light::Status status = Get(light).GetStatus();

	for (int c = 0; c < kNumChannels; c++) {
		output[c] = static_cast<uint16_t>(status.output[c] * 10000.0f + 0.5f);
	}
	*brightness = static_cast<uint16_t>(status.brightness * 10000.0f + 0.5f);
	*current_ma = static_cast<uint32_t>(status.current_ma + 0.5f);
	*limit_scale = static_cast<uint16_t>(status.limit_scale * 10000.0f + 0.5f);
	return status.raw;
}

} // extern "C"
