/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Output thread: renders the engine at a fixed frame rate while anything is
 * moving, limits the supply current, dithers each channel to the strip's 8
 * bits, and sleeps when the light is still.
 *
 * With ZEPHOME_LIGHT_RETAIN, the state behind every frame is kept in
 * retained RAM. The strip latches its last frame and holds it while the
 * firmware reboots, so after a warm reset the engine resumes from that state
 * and the first frame repeats what is already on show: an update or a crash
 * doesn't flicker the light. A run of quick resets (a crash loop) starts
 * dark instead, as after a power cycle.
 */

#include <zephome/light/light.h>
#include <zephome/light/power.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/led_strip.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#ifdef CONFIG_ZEPHOME_LIGHT_RETAIN
#include <zephyr/retention/retention.h>
#endif

#include <algorithm>
#include <cstring>

LOG_MODULE_REGISTER(zephome_light, CONFIG_ZEPHOME_LIGHT_LOG_LEVEL);

#define LIGHT_NODE DT_COMPAT_GET_ANY_STATUS_OKAY(zephome_rgbcct_light)
#define STRIP_NODE DT_PHANDLE(LIGHT_NODE, led_strip)

#define XY_PROP(prop) Xy{ DT_PROP_BY_IDX(LIGHT_NODE, prop, 0) / 10000.0f, DT_PROP_BY_IDX(LIGHT_NODE, prop, 1) / 10000.0f }
#define XY_PROP_OR_ZERO(prop) COND_CODE_1(DT_NODE_HAS_PROP(LIGHT_NODE, prop), (XY_PROP(prop)), (Xy{}))

namespace zephome::light {

namespace {

enum class Dither : uint8_t { kNone, kSpatial, kTemporal };

constexpr size_t kPixels = DT_PROP(STRIP_NODE, chain_length);
constexpr uint8_t kOffsets[kNumChannels] = DT_PROP(LIGHT_NODE, channel_offsets);
constexpr int64_t kFramePeriodUs = 1000000 / CONFIG_ZEPHOME_LIGHT_FRAME_RATE;
/* Refresh a still frame now and then, so a glitch on the data line heals. */
constexpr k_timeout_t kIdleRefresh = K_SECONDS(1);

static_assert(DT_PROP_LEN(LIGHT_NODE, channel_offsets) == kNumChannels, "channel-offsets needs 5 entries");
static_assert(DT_PROP(LIGHT_NODE, min_mireds) < DT_PROP(LIGHT_NODE, max_mireds), "min-mireds >= max-mireds");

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

const struct device *const strip = DEVICE_DT_GET(STRIP_NODE);

ColorModel model;
float min_brightness;

struct k_mutex lock;
struct k_sem wake;

/* Guarded by lock. */
Engine engine;
bool raw_active;
uint8_t raw_values[kNumChannels];
/* Bring-up pattern for counting pixels; overrides raw and Matter. */
bool markers_active;
Dither dither_mode = IS_ENABLED(CONFIG_ZEPHOME_LIGHT_DITHER_NONE)	  ? Dither::kNone
		     : IS_ENABLED(CONFIG_ZEPHOME_LIGHT_DITHER_TEMPORAL) ? Dither::kTemporal
									 : Dither::kSpatial;
Frame last_frame;
/* Set by every input; a still frame is not rendered again until then. */
bool changed = true;
/* What went to the strip after the current limiter. */
Mix last_output;
float last_current_ma;
float last_limit_scale = 1.0f;

/* Set once by Init(). */
bool resumed;

#ifdef CONFIG_ZEPHOME_LIGHT_RETAIN
#define RETAINED_NODE DT_CHOSEN(zephome_light_state)

const struct device *const retained_dev = DEVICE_DT_GET(RETAINED_NODE);

/* Bump when the layout changes: an old layout reads as empty. */
constexpr uint8_t kRetainedVersion = 1;
constexpr int64_t kStableUs = CONFIG_ZEPHOME_LIGHT_RETAIN_STABLE_S * 1000000LL;

/* The engine state behind the frame on the strip (see Frame). */
struct Retained {
	uint8_t version;
	/* Resets in a row, each after less than kStableUs of uptime. */
	uint8_t quick_resets;
	uint8_t color_mode;
	uint8_t reserved;
	float brightness;
	float mix[kNumChannels];
};

static_assert(sizeof(Retained) <= DT_REG_SIZE(RETAINED_NODE) - DT_PROP_LEN_OR(RETAINED_NODE, prefix, 0) -
					   DT_PROP(RETAINED_NODE, checksum),
	      "zephome,light-state retention area too small");

/* Init(), then the output thread only. */
Retained record;
bool record_error_logged;
#endif

/* Output thread only. */
PowerConfig power;
uint8_t wire[kPixels * kNumChannels];
/* Spatial dither thresholds: a channel's fractional part lights that share
 * of the pixels, spread evenly along the strip. Static, so a still light
 * never flickers and needs no refresh. */
uint8_t dither[kPixels * kNumChannels];
/* Temporal dithering: fraction carried to the next frame, per channel. */
uint16_t carry[kNumChannels];
/* After motion stops, the output glides to whole steps and then holds them,
 * so a still light neither flickers nor pops at the end of a fade. */
constexpr int64_t kSettleUs = 200000;
struct {
	bool valid = false;
	int64_t start_us = 0;
	uint16_t from[kNumChannels];
	uint16_t to[kNumChannels];
} settle;
/* After a warm reset the strip already shows the settled frame: the first
 * still frame starts settled, not with a glide from the unrounded values. */
bool start_settled;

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

/* One frame of temporal dithering; returns true if a fraction is showing. */
bool TemporalStep(const uint16_t q[kNumChannels], uint8_t v[kNumChannels])
{
	bool fraction = false;

	for (int c = 0; c < kNumChannels; c++) {
		const uint16_t frac = q[c] & 0xff;

		carry[c] = frac ? static_cast<uint16_t>(carry[c] + frac) : 0;
		v[c] = static_cast<uint8_t>((q[c] >> 8) + (carry[c] >= 256 ? 1 : 0));
		carry[c] &= 0xff;
		fraction |= frac != 0;
	}
	return fraction;
}

int64_t NowUs()
{
	return k_ticks_to_us_floor64(k_uptime_ticks());
}

#ifdef CONFIG_ZEPHOME_LIGHT_RETAIN
void WriteRecord()
{
	const int err = retention_write(retained_dev, 0, reinterpret_cast<const uint8_t *>(&record), sizeof(record));

	if (err && !record_error_logged) {
		LOG_ERR("Retained light state write failed: %d", err);
		record_error_logged = true;
	}
}

/* Called from Init(), before the output thread starts. */
void ResumeRetained()
{
	if (!device_is_ready(retained_dev)) {
		LOG_ERR("Retention area %s not ready, starting dark", retained_dev->name);
		return;
	}

	Retained prev{};
	const bool valid = retention_is_valid(retained_dev) == 1 &&
			   retention_read(retained_dev, 0, reinterpret_cast<uint8_t *>(&prev), sizeof(prev)) == 0 &&
			   prev.version == kRetainedVersion;

	record = {};
	record.version = kRetainedVersion;

	if (!valid) {
		/* Power-on: the strip starts dark too. */
		WriteRecord();
		return;
	}

	record.quick_resets = static_cast<uint8_t>(std::min(prev.quick_resets + 1, 255));

	if (record.quick_resets >= CONFIG_ZEPHOME_LIGHT_RETAIN_MAX_QUICK_RESETS) {
		LOG_ERR("%u quick resets in a row: starting dark", record.quick_resets);
		WriteRecord();
		return;
	}

	Mix mix;

	std::copy(std::begin(prev.mix), std::end(prev.mix), mix.begin());
	engine.Resume(prev.brightness, mix, prev.color_mode);
	record.color_mode = prev.color_mode;
	record.brightness = prev.brightness;
	std::copy(std::begin(prev.mix), std::end(prev.mix), std::begin(record.mix));
	resumed = true;
	start_settled = true;
	WriteRecord();
	LOG_INF("Warm reset: continuing the output (quick reset %u in a row)", record.quick_resets);
}

/* Output thread: keep the state behind the frame just sent. */
void Retain(const Frame &frame, int64_t now_us)
{
	Retained next = record;

	next.color_mode = frame.color_mode;
	next.brightness = frame.brightness;
	std::copy(frame.mix.begin(), frame.mix.end(), std::begin(next.mix));
	if (next.quick_resets && now_us >= kStableUs) {
		next.quick_resets = 0;
	}
	if (memcmp(&next, &record, sizeof(next)) == 0) {
		return;
	}
	record = next;
	WriteRecord();
}
#endif

int Init()
{
	k_mutex_init(&lock);
	k_sem_init(&wake, 0, 1);

	Calibration cal;

	cal.red = XY_PROP(red_xy);
	cal.green = XY_PROP(green_xy);
	cal.blue = XY_PROP(blue_xy);
	cal.cold_white_kelvin = DT_PROP(LIGHT_NODE, cold_white_kelvin);
	cal.warm_white_kelvin = DT_PROP(LIGHT_NODE, warm_white_kelvin);
	cal.cold_white = XY_PROP_OR_ZERO(cold_white_xy);
	cal.warm_white = XY_PROP_OR_ZERO(warm_white_xy);
	constexpr int flux[] = DT_PROP(LIGHT_NODE, luminous_flux);

	static_assert(ARRAY_SIZE(flux) == kNumChannels, "luminous-flux needs 5 entries");
	for (int i = 0; i < kNumChannels; i++) {
		cal.flux[i] = static_cast<float>(flux[i]);
	}
	cal.ct_whites_only = DT_PROP(LIGHT_NODE, ct_whites_only);
	cal.hs_srgb = DT_PROP(LIGHT_NODE, hs_srgb);
	model.Init(cal);

	min_brightness = brightness::LinearToPerceptual(DT_PROP(LIGHT_NODE, min_brightness_permille) / 1000.0f);

	EngineConfig config;

	config.default_fade_us = CONFIG_ZEPHOME_LIGHT_DEFAULT_FADE_MS * 1000LL;
	config.min_ramp_us = kFramePeriodUs;
	engine.Configure(config);

	/* Golden-ratio sequence: any run of pixels has thresholds spread over
	 * 0..255, so lit pixels are evenly spaced. Channels are offset so their
	 * extra steps don't all land on the same pixels. */
	for (size_t p = 0; p < kPixels; p++) {
		for (int c = 0; c < kNumChannels; c++) {
			const double phase = (p + 1) * 0.6180339887498949 + c * 0.2;

			dither[p * kNumChannels + c] = static_cast<uint8_t>((phase - static_cast<long>(phase)) * 256.0);
		}
	}

#ifdef CONFIG_ZEPHOME_LIGHT_RETAIN
	ResumeRetained();
#endif

	power.pixels = kPixels;
#if DT_NODE_HAS_PROP(LIGHT_NODE, max_current_ma)
	constexpr int channel_ua[] = DT_PROP(LIGHT_NODE, channel_current_ua);

	static_assert(ARRAY_SIZE(channel_ua) == kNumChannels, "channel-current-ua needs 5 entries");
	for (int i = 0; i < kNumChannels; i++) {
		power.channel_ma[i] = channel_ua[i] / 1000.0f;
	}
	power.idle_ma = DT_PROP(LIGHT_NODE, idle_current_ua) / 1000.0f;
	power.max_ma = DT_PROP(LIGHT_NODE, max_current_ma);
	LOG_INF("Current limit %d mA, full white estimated at %d mA", static_cast<int>(power.max_ma),
		static_cast<int>(EstimateCurrent(Mix{ 1, 1, 1, 1, 1 }, power)));
#endif
	return 0;
}

/* Counting pattern: pixel n (1-based from the data input) is dim warm
 * white, and every 10th one has a colour that says which: red 10, green 20,
 * blue 30, magenta 40, cyan 50, yellow 60, then again. */
void OutputMarkers()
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
			wire[p * kNumChannels + kOffsets[ch]] = c[ch];
		}
	}

	const int err = led_strip_update_channels(strip, wire, sizeof(wire));

	if (err) {
		LOG_ERR("Strip update failed: %d", err);
	}
}

/* Limits, dithers and writes one frame. Returns true when the output needs
 * frames to keep running although the light is still (temporal dithering). */
bool Output(const Frame &frame, const uint8_t *raw, Dither mode, int64_t now_us)
{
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
	const float scale = LimitCurrent(out, power);
	const float current = EstimateCurrent(out, power);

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
		settle.valid = false;
		memcpy(show, lifted, sizeof(show));
	} else {
		/* Still: glide to whole steps, then hold them. */
		if (!settle.valid || memcmp(settle.from, lifted, sizeof(lifted)) != 0) {
			memcpy(settle.from, lifted, sizeof(lifted));
			RoundSteps(lifted, settle.to);
			settle.start_us = start_settled ? now_us - kSettleUs : now_us;
			settle.valid = true;
		}

		const float t = static_cast<float>(now_us - settle.start_us) / kSettleUs;

		if (t >= 1.0f) {
			memcpy(show, settle.to, sizeof(show));
			whole = true;
		} else {
			const float k = t * t * (3.0f - 2.0f * t);

			for (int c = 0; c < kNumChannels; c++) {
				const float from = settle.from[c];

				show[c] = static_cast<uint16_t>(from + (settle.to[c] - from) * k + 0.5f);
			}
			needs_frames = true;
		}
	}

	if (!whole && mode == Dither::kSpatial) {
		for (size_t p = 0; p < kPixels; p++) {
			uint8_t *px = &wire[p * kNumChannels];
			const uint8_t *threshold = &dither[p * kNumChannels];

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
				wire[p * kNumChannels + kOffsets[c]] = v[c];
			}
		}
	}

	start_settled = false;

	const int err = led_strip_update_channels(strip, wire, sizeof(wire));

	if (err) {
		LOG_ERR("Strip update failed: %d", err);
	}
#ifdef CONFIG_ZEPHOME_LIGHT_RETAIN
	else {
		Retain(frame, now_us);
	}
#endif

	k_mutex_lock(&lock, K_FOREVER);
	last_output = out;
	last_current_ma = current;
	last_limit_scale = scale;
	k_mutex_unlock(&lock);
	return needs_frames;
}

void OutputThread(void *, void *, void *)
{
	if (!device_is_ready(strip)) {
		LOG_ERR("LED strip %s not ready", strip->name);
		return;
	}

	int64_t next = NowUs();

	while (true) {
		const int64_t now = NowUs();
		uint8_t raw[kNumChannels];
		Frame frame;
		bool use_raw;
		bool use_markers;
		Dither mode;
		bool running;

		k_mutex_lock(&lock, K_FOREVER);
		use_raw = raw_active;
		use_markers = markers_active;
		mode = dither_mode;
		memcpy(raw, raw_values, sizeof(raw));
		if (changed || last_frame.animating) {
			last_frame = engine.Render(now);
			changed = false;
		}
		frame = last_frame;
		k_mutex_unlock(&lock);

		if (use_markers) {
			OutputMarkers();
			running = false;
		} else {
			running = Output(frame, use_raw ? raw : nullptr, mode, now) || frame.animating;
		}

		if (running) {
			next = std::max(next + kFramePeriodUs, now);
			k_sleep(K_TIMEOUT_ABS_US(next));
		} else {
			k_sem_take(&wake, kIdleRefresh);
			next = NowUs();
		}
	}
}

} // namespace

bool Resumed()
{
	return resumed;
}

const ColorModel &Model()
{
	return model;
}

uint16_t MinMireds()
{
	return DT_PROP(LIGHT_NODE, min_mireds);
}

uint16_t MaxMireds()
{
	return DT_PROP(LIGHT_NODE, max_mireds);
}

float LevelToBrightness(uint8_t level)
{
	const float l = static_cast<float>(std::min<uint8_t>(254, std::max<uint8_t>(1, level)));

	return min_brightness + (1.0f - min_brightness) * (l - 1.0f) / 253.0f;
}

void Submit(const Target &target)
{
	k_mutex_lock(&lock, K_FOREVER);
	engine.Submit(target, NowUs());
	changed = true;
	k_mutex_unlock(&lock);
	k_sem_give(&wake);
}

void StartEffect(Effect effect)
{
	k_mutex_lock(&lock, K_FOREVER);
	engine.StartEffect(effect, NowUs());
	changed = true;
	k_mutex_unlock(&lock);
	k_sem_give(&wake);
}

void StopEffect(bool finish)
{
	k_mutex_lock(&lock, K_FOREVER);
	engine.StopEffect(finish, NowUs());
	changed = true;
	k_mutex_unlock(&lock);
	k_sem_give(&wake);
}

} // namespace zephome::light

/* Runs before the static threads start, so the output thread finds the
 * engine configured. */
SYS_INIT_NAMED(zephome_light_init, zephome::light::Init, APPLICATION, 0);

K_THREAD_DEFINE(zephome_light_thread, CONFIG_ZEPHOME_LIGHT_THREAD_STACK_SIZE, zephome::light::OutputThread, nullptr,
		nullptr, nullptr, CONFIG_ZEPHOME_LIGHT_THREAD_PRIORITY, 0, 0);

/* C entry points for the shell. */
extern "C" {

void zephome_light_set_raw(const uint8_t channels[zephome::light::kNumChannels])
{
	using namespace zephome::light;

	k_mutex_lock(&lock, K_FOREVER);
	raw_active = true;
	memcpy(raw_values, channels, sizeof(raw_values));
	changed = true;
	k_mutex_unlock(&lock);
	k_sem_give(&wake);
}

void zephome_light_set_markers(void)
{
	using namespace zephome::light;

	k_mutex_lock(&lock, K_FOREVER);
	markers_active = true;
	k_mutex_unlock(&lock);
	k_sem_give(&wake);
}

/* 0 none, 1 spatial, 2 temporal. */
int zephome_light_set_dither(int mode)
{
	using namespace zephome::light;

	if (mode < 0 || mode > 2) {
		return -EINVAL;
	}
	k_mutex_lock(&lock, K_FOREVER);
	dither_mode = static_cast<Dither>(mode);
	changed = true;
	k_mutex_unlock(&lock);
	k_sem_give(&wake);
	return 0;
}

void zephome_light_clear_raw(void)
{
	using namespace zephome::light;

	k_mutex_lock(&lock, K_FOREVER);
	raw_active = false;
	markers_active = false;
	changed = true;
	k_mutex_unlock(&lock);
	k_sem_give(&wake);
}

/* Last frame as sent: outputs (after the limiter) and perceptual brightness
 * in 1/10000, estimated current in mA, limiter scale in 1/10000. */
bool zephome_light_status(uint16_t output[zephome::light::kNumChannels], uint16_t *brightness, uint32_t *current_ma,
			  uint16_t *limit_scale)
{
	using namespace zephome::light;

	k_mutex_lock(&lock, K_FOREVER);
	for (int c = 0; c < kNumChannels; c++) {
		output[c] = static_cast<uint16_t>(last_output[c] * 10000.0f + 0.5f);
	}
	*brightness = static_cast<uint16_t>(last_frame.brightness * 10000.0f + 0.5f);
	*current_ma = static_cast<uint32_t>(last_current_ma + 0.5f);
	*limit_scale = static_cast<uint16_t>(last_limit_scale * 10000.0f + 0.5f);
	const bool raw = raw_active;
	k_mutex_unlock(&lock);
	return raw;
}

} // extern "C"
