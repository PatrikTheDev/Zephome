/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Host tests for the light colour model and transition engine.
 * Run with `just test`.
 */

#include <zephome/light/color.h>
#include <zephome/light/engine.h>
#include <zephome/light/power.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <vector>

using namespace zephome::light;

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond, ...)                                                                           \
	do {                                                                                       \
		g_checks++;                                                                        \
		if (!(cond)) {                                                                     \
			g_failures++;                                                              \
			std::printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond);                \
			std::printf(__VA_ARGS__);                                                  \
			std::printf("\n");                                                         \
		}                                                                                  \
	} while (0)

constexpr int64_t kFrameUs = 5000;

float MaxDiff(const Mix &a, const Mix &b)
{
	float d = 0;
	for (int i = 0; i < kNumChannels; i++) {
		d = std::max(d, std::fabs(a[i] - b[i]));
	}
	return d;
}

float Luminance(const Mix &out, const Calibration &cal)
{
	/* Approximate: flux-weighted sum (all channels add light). */
	float y = 0;
	for (int i = 0; i < kNumChannels; i++) {
		y += out[i] * cal.flux[i];
	}
	return y;
}

ColorModel MakeModel(Calibration cal = {})
{
	ColorModel m;
	m.Init(cal);
	return m;
}

void TestPlanckianAndMcCamy()
{
	const Xy d65ish = color::PlanckianXy(6500);
	CHECK(std::fabs(d65ish.x - 0.3135f) < 0.002f && std::fabs(d65ish.y - 0.3237f) < 0.002f, "6500K = %f,%f",
	      d65ish.x, d65ish.y);
	const Xy a = color::PlanckianXy(2856);
	CHECK(std::fabs(a.x - 0.4476f) < 0.002f && std::fabs(a.y - 0.4074f) < 0.002f, "2856K = %f,%f", a.x, a.y);

	for (float k : { 2000.0f, 2700.0f, 4000.0f, 5000.0f, 6500.0f }) {
		const float m = color::XyToMireds(color::PlanckianXy(k));
		CHECK(std::fabs(1e6f / m - k) / k < 0.02f, "McCamy round trip %f K -> %f K", k, 1e6f / m);
	}
}

void TestHueSat()
{
	const Xy white = color::HueSatToXy(0, 0);
	CHECK(std::fabs(white.x - 0.3127f) < 0.002f && std::fabs(white.y - 0.3290f) < 0.002f, "sat 0 = D65");
	const Xy red = color::HueSatToXy(0, 1);
	CHECK(std::fabs(red.x - 0.64f) < 0.002f && std::fabs(red.y - 0.33f) < 0.002f, "red = %f,%f", red.x, red.y);

	for (float h = 0; h < 360; h += 15) {
		for (float s : { 0.3f, 0.7f, 1.0f }) {
			float h2, s2;
			color::XyToHueSat(color::HueSatToXy(h, s), h2, s2);
			float dh = std::fabs(h2 - h);
			dh = std::min(dh, 360 - dh);
			CHECK(dh < 1.0f && std::fabs(s2 - s) < 0.01f, "HS round trip %f/%f -> %f/%f", h, s, h2, s2);
		}
	}
}

void TestWhites()
{
	Calibration cal;
	ColorModel m = MakeModel(cal);

	const Mix cw = m.FromMireds(1e6f / 6500);
	CHECK(cw[kColdWhite] > 0.99f && cw[kWarmWhite] < 0.01f, "6500K uses cold white: %f %f", cw[kColdWhite],
	      cw[kWarmWhite]);
	CHECK(cw[kRed] < 0.01f && cw[kGreen] < 0.01f && cw[kBlue] < 0.01f, "6500K has no RGB");

	const Mix ww = m.FromMireds(1e6f / 2700);
	CHECK(ww[kWarmWhite] > 0.99f && ww[kColdWhite] < 0.01f, "2700K uses warm white");
	CHECK(ww[kRed] < 0.01f && ww[kGreen] < 0.01f && ww[kBlue] < 0.01f, "2700K has no RGB");

	const Mix mid = m.FromMireds(1e6f / 4000);
	CHECK(mid[kColdWhite] > 0.2f && mid[kWarmWhite] > 0.2f, "4000K mixes whites: %f %f", mid[kColdWhite],
	      mid[kWarmWhite]);
	CHECK(std::fabs(mid[kColdWhite] + mid[kWarmWhite] - 1.0f) < 0.01f, "white pair sums to 1");
	CHECK(mid[kRed] + mid[kGreen] + mid[kBlue] < 0.15f, "4000K: small RGB correction only (%f %f %f)", mid[kRed],
	      mid[kGreen], mid[kBlue]);

	/* Warmer than the warm white: red and green take over. 2000 K is near
	 * the red-green edge, so little white fits under it. */
	const Mix warm = m.FromMireds(500);
	CHECK(warm[kWarmWhite] > 0.05f && warm[kRed] > 0.5f, "2000K = warm white + red (%f, %f)", warm[kWarmWhite],
	      warm[kRed]);

	cal.ct_whites_only = true;
	ColorModel pure = MakeModel(cal);
	const Mix p = pure.FromMireds(1e6f / 4000);
	CHECK(p[kRed] == 0 && p[kGreen] == 0 && p[kBlue] == 0, "whites-only CT");
}

void TestColors()
{
	ColorModel m = MakeModel();

	const Mix red = m.FromXy(m.HueSatToXy(0, 1));
	/* Full saturation sits on the edge of the LED gamut: no white, and at
	 * most two of R, G, B. */
	CHECK(red[kRed] > 0.99f && red[kColdWhite] + red[kWarmWhite] < 0.01f && std::min(red[kGreen], red[kBlue]) < 0.01f,
	      "full-saturation red (%f %f %f %f %f)", red[0], red[1], red[2], red[3], red[4]);

	const Mix blue = m.FromXy(m.HueSatToXy(240, 1));
	CHECK(blue[kBlue] > 0.99f && blue[kColdWhite] + blue[kWarmWhite] < 0.01f &&
		      std::min(blue[kRed], blue[kGreen]) < 0.01f,
	      "full-saturation blue (%f %f %f %f %f)", blue[0], blue[1], blue[2], blue[3], blue[4]);

	/* Absolute sRGB red is less saturated than the LED red: white joins in. */
	const Mix srgb_red = m.FromXy(color::HueSatToXy(0, 1));
	CHECK(srgb_red[kRed] > 0.99f && srgb_red[kColdWhite] + srgb_red[kWarmWhite] > 0.01f, "sRGB red via xy");

	for (float h = 0; h < 360; h += 10) {
		for (float sat : { 0.0f, 0.5f, 1.0f }) {
			float h2, s2;
			m.XyToHueSat(m.HueSatToXy(h, sat), h2, s2);
			float dh = std::fabs(h2 - h);
			dh = std::min(dh, 360 - dh);
			CHECK((sat == 0 || dh < 1.0f) && std::fabs(s2 - sat) < 0.01f, "device HS round trip %f/%f -> %f/%f",
			      h, sat, h2, s2);
		}
	}

	/* Pastel: white does most of the work. */
	const Mix pastel = m.FromXy(m.HueSatToXy(0, 0.25f));
	CHECK(pastel[kColdWhite] + pastel[kWarmWhite] > 0.5f && pastel[kRed] > 0.05f, "pastel red = white + red");

	/* Far outside the gamut still yields a valid mix. */
	const Mix out = m.FromXy({ 0.05f, 0.9f });
	for (float v : out) {
		CHECK(v >= 0.0f && v <= 1.0f, "out-of-gamut mix in range");
	}

	/* Mixes are continuous: no jumps along hue, saturation and CT sweeps. */
	Mix prev = m.FromXy(m.HueSatToXy(0, 1));
	float worst = 0;
	for (float h = 0.25f; h <= 360; h += 0.25f) {
		const Mix cur = m.FromXy(m.HueSatToXy(h, 1));
		worst = std::max(worst, MaxDiff(prev, cur));
		prev = cur;
	}
	CHECK(worst < 0.05f, "hue sweep continuous (worst step %f)", worst);

	prev = m.FromXy(m.HueSatToXy(30, 0));
	worst = 0;
	for (float s = 0.002f; s <= 1; s += 0.002f) {
		const Mix cur = m.FromXy(m.HueSatToXy(30, s));
		worst = std::max(worst, MaxDiff(prev, cur));
		prev = cur;
	}
	CHECK(worst < 0.05f, "saturation sweep continuous (worst step %f)", worst);

	prev = m.FromMireds(153);
	worst = 0;
	for (float mired = 153.5f; mired <= 500; mired += 0.5f) {
		const Mix cur = m.FromMireds(mired);
		worst = std::max(worst, MaxDiff(prev, cur));
		prev = cur;
	}
	CHECK(worst < 0.02f, "CT sweep continuous (worst step %f)", worst);
}

void TestBrightnessCurve()
{
	for (float b = 0; b <= 1.0f; b += 0.01f) {
		const float back = brightness::LinearToPerceptual(brightness::PerceptualToLinear(b));
		CHECK(std::fabs(back - b) < 1e-3f, "L* round trip %f", b);
	}
	CHECK(brightness::PerceptualToLinear(0) == 0.0f, "0 is off");
	CHECK(std::fabs(brightness::PerceptualToLinear(1) - 1.0f) < 1e-4f, "1 is full");
}

/* Drives an engine through a scripted sequence of submissions and records
 * every frame. */
struct Sim {
	Engine engine;
	ColorModel model = MakeModel();
	int64_t now = 0;
	std::vector<Frame> frames;

	Target White(float b, float mireds = 370)
	{
		Target t;
		t.brightness = b;
		t.mix = model.FromMireds(mireds);
		t.color_mode = 2;
		return t;
	}

	void RunUntil(int64_t end_us, const std::function<void(int64_t)> &on_frame = nullptr)
	{
		for (; now < end_us; now += kFrameUs) {
			if (on_frame) {
				on_frame(now);
			}
			frames.push_back(engine.Render(now));
		}
	}
};

float B(const Frame &f)
{
	return f.brightness;
}

void TestIsolatedFadeIsSmooth()
{
	Sim sim;
	sim.engine.Submit(sim.White(0.8f), 0);
	sim.RunUntil(1000000);

	/* Power-on fade: 400 ms, monotone, eased at both ends. */
	CHECK(B(sim.frames[0]) < 0.01f, "starts dark");
	CHECK(std::fabs(B(sim.frames[80]) - 0.8f) < 1e-3f, "reached at 400 ms: %f", B(sim.frames[80]));
	float max_step = 0;
	for (size_t i = 1; i < sim.frames.size(); i++) {
		const float d = B(sim.frames[i]) - B(sim.frames[i - 1]);
		CHECK(d >= -1e-6f, "monotone");
		max_step = std::max(max_step, d);
	}
	CHECK(B(sim.frames[1]) - B(sim.frames[0]) < max_step / 5, "eases in");
	CHECK(!sim.frames.back().animating, "idle after fade");
}

void TestStreamIsContinuous()
{
	/* Simulate the Matter colour server: a 2 s CT transition, published as
	 * 100 ms steps. The output must move steadily, not as a staircase. */
	Sim sim;
	sim.engine.Submit(sim.White(0.8f, 153), 0);
	sim.RunUntil(1000000);
	sim.frames.clear();

	const int64_t t0 = sim.now;
	int step = 0;
	sim.RunUntil(t0 + 3000000, [&](int64_t now) {
		if (step < 20 && now >= t0 + (step + 1) * 100000) {
			step++;
			sim.engine.Submit(sim.White(0.8f, 153 + (370 - 153) * step / 20.0f), now);
		}
	});

	/* The warm white channel keeps moving through the whole transition:
	 * no stalls at the 100 ms boundaries. */
	float lo = 1e9;
	for (size_t i = 100; i < 360; i++) {
		lo = std::min(lo, sim.frames[i].output[kWarmWhite] - sim.frames[i - 1].output[kWarmWhite]);
	}
	CHECK(lo > 0, "no stalls mid-stream (min speed %f)", lo);
	CHECK(std::fabs(sim.frames.back().output[kWarmWhite] - sim.engine.Render(sim.now).output[kWarmWhite]) < 1e-6f,
	      "settles");
}

void TestLevelStreamIsSteady()
{
	/* A linear 2 s brightness transition in 100 ms steps: the speed must be
	 * steady between and across the steps (no staircase). */
	Sim sim;
	sim.engine.Submit(sim.White(0.2f), 0);
	sim.RunUntil(1000000);
	sim.frames.clear();

	const int64_t t0 = sim.now;
	int step = 0;
	sim.RunUntil(t0 + 3000000, [&](int64_t now) {
		if (step < 20 && now >= t0 + (step + 1) * 100000) {
			step++;
			Target t = sim.White(0.2f + 0.6f * step / 20.0f);
			t.brightness_transition_us = 2000000 - step * 100000;
			sim.engine.Submit(t, now);
		}
	});

	const float ideal = 0.6f / 400; /* per 5 ms frame */
	float peak = 0;
	for (size_t i = 1; i < 100; i++) {
		peak = std::max(peak, B(sim.frames[i]) - B(sim.frames[i - 1]));
	}
	CHECK(peak < ideal * 1.5f, "gentle start (peak %f, ideal %f)", peak, ideal);
	float lo = 1e9, hi = 0;
	for (size_t i = 100; i < 380; i++) {
		const float d = B(sim.frames[i]) - B(sim.frames[i - 1]);
		lo = std::min(lo, d);
		hi = std::max(hi, d);
	}
	CHECK(lo > ideal * 0.8f && hi < ideal * 1.2f, "steady speed (ideal %f, min %f, max %f)", ideal, lo, hi);
	CHECK(std::fabs(B(sim.frames.back()) - 0.8f) < 1e-5f, "lands on target");
}

void TestOffSequenceIsOneFade()
{
	/* Off as the level server does it: ramp to the minimum level, then the
	 * switch goes off a few ms later. Must be one 400 ms fade to black, not
	 * a fade cut short by the second update. */
	Sim sim;
	sim.engine.Submit(sim.White(0.8f), 0);
	sim.RunUntil(1000000);
	sim.frames.clear();

	const int64_t t0 = sim.now;
	sim.engine.Submit(sim.White(0.0361f), t0);
	sim.RunUntil(t0 + 10000);
	sim.engine.Submit(sim.White(0.0f), sim.now);
	sim.RunUntil(t0 + 1000000);

	float max_step = 0;
	for (size_t i = 1; i < sim.frames.size(); i++) {
		max_step = std::max(max_step, B(sim.frames[i - 1]) - B(sim.frames[i]));
	}
	CHECK(max_step < 0.04f, "no sudden drop (max per-frame drop %f)", max_step);
	CHECK(B(sim.frames[40]) > 0.2f, "still visible at 200 ms: %f", B(sim.frames[40]));
	CHECK(B(sim.frames.back()) == 0.0f, "ends off");
}

void TestOnSequenceIsOneFade()
{
	/* On as the level server does it: minimum level at once, the on level
	 * a few ms later. Must be one fade-in, not a snap to full. */
	Sim sim;
	sim.engine.Submit(sim.White(0.0f), 0);
	sim.RunUntil(1000000);
	sim.frames.clear();

	const int64_t t0 = sim.now;
	sim.engine.Submit(sim.White(0.0361f), t0);
	sim.RunUntil(t0 + 5000);
	sim.engine.Submit(sim.White(1.0f), sim.now);
	sim.RunUntil(t0 + 1000000);

	float max_step = 0;
	for (size_t i = 1; i < sim.frames.size(); i++) {
		max_step = std::max(max_step, B(sim.frames[i]) - B(sim.frames[i - 1]));
	}
	CHECK(max_step < 0.04f, "no sudden rise (max per-frame rise %f)", max_step);
	CHECK(std::fabs(B(sim.frames[80]) - 1.0f) < 1e-3f, "full at 400 ms: %f", B(sim.frames[80]));
}

void TestLateOnLevelIsOneFade()
{
	/* The on level can come well after the minimum level when the Matter
	 * thread is busy (command response, reports to several controllers).
	 * Must still be one fade, not a hold at the minimum and then a flash. */
	for (const int64_t gap : { 60000, 120000, 200000, 350000 }) {
		Sim sim;
		sim.engine.Submit(sim.White(0.0f), 0);
		sim.RunUntil(1000000);
		sim.frames.clear();

		const int64_t t0 = sim.now;
		sim.engine.Submit(sim.White(0.0361f), t0);
		sim.RunUntil(t0 + gap);
		sim.engine.Submit(sim.White(1.0f), sim.now);
		sim.RunUntil(t0 + 1500000);

		float max_step = 0;
		for (size_t i = 1; i < sim.frames.size(); i++) {
			max_step = std::max(max_step, B(sim.frames[i]) - B(sim.frames[i - 1]));
		}
		CHECK(max_step < 0.025f, "gap %lld ms: no sudden rise (max per-frame rise %f)",
		      static_cast<long long>(gap / 1000), max_step);
		CHECK(B(sim.frames.back()) == 1.0f, "gap %lld ms: reaches full", static_cast<long long>(gap / 1000));
	}
}

void TestModeSwitchCrossfades()
{
	/* Red (HS mode) to a white (CT mode) over 1 s. The Matter server starts
	 * CT at the nearest white, so without a crossfade the light would jump. */
	Sim sim;
	Target red;
	red.brightness = 0.8f;
	red.mix = sim.model.FromXy(sim.model.HueSatToXy(0, 1));
	red.color_mode = 0;
	sim.engine.Submit(red, 0);
	sim.RunUntil(1000000);
	const Mix shown = sim.frames.back().output;
	sim.frames.clear();

	Target white = sim.White(0.8f, 250);
	white.color_transition_us = 1000000;
	sim.engine.Submit(white, sim.now);
	sim.RunUntil(sim.now + 1500000);

	CHECK(MaxDiff(shown, sim.frames[0].output) < 0.01f, "first frame still red");
	float worst = 0;
	for (size_t i = 1; i < sim.frames.size(); i++) {
		worst = std::max(worst, MaxDiff(sim.frames[i - 1].output, sim.frames[i].output));
	}
	CHECK(worst < 0.02f, "crossfade has no jumps (worst %f)", worst);
	CHECK(sim.frames.back().output[kRed] < 0.05f, "ends white");
}

void TestColorWhileOffSnaps()
{
	/* A colour change while off must not be seen fading in from the old
	 * colour when the light turns on. */
	Sim sim;
	sim.engine.Submit(sim.White(0.0f, 153), 0);
	sim.RunUntil(100000);
	Target red;
	red.brightness = 0.0f;
	red.mix = sim.model.FromXy(color::HueSatToXy(0, 1));
	red.color_mode = 0;
	sim.engine.Submit(red, sim.now);
	red.brightness = 0.8f;
	sim.engine.Submit(red, sim.now + 1000);
	sim.RunUntil(sim.now + 600000);
	const Frame &f = sim.frames[sim.frames.size() - 100];
	CHECK(f.output[kColdWhite] < 1e-4f, "fades in already red");
}

void TestIdentify()
{
	Sim sim;
	sim.engine.Submit(sim.White(0.5f), 0);
	sim.RunUntil(1000000);
	sim.engine.StartEffect(Effect::kBlink, sim.now);
	sim.RunUntil(sim.now + 1500000);
	float hi = 0, lo = 1;
	for (const Frame &f : sim.frames) {
		hi = std::max(hi, f.brightness);
	}
	/* Off half of the blink: 0.5 s - 0.85 s after it starts (frame 200). */
	for (size_t i = 310; i < 365; i++) {
		lo = std::min(lo, sim.frames[i].brightness);
	}
	CHECK(hi > 0.95f && lo < 0.05f, "blink goes full on and off (%f, %f)", hi, lo);
	CHECK(std::fabs(sim.frames.back().brightness - 0.5f) < 1e-4f, "returns to the light state");
}

void TestLuminanceAcrossCt()
{
	/* The white pair is one drive, so output stays level across the range
	 * between the white LEDs (within the RGB correction). */
	Calibration cal;
	ColorModel m = MakeModel(cal);
	const float l_cold = Luminance(m.FromMireds(1e6f / 6500), cal);
	for (float mired = 160; mired < 370; mired += 10) {
		const float l = Luminance(m.FromMireds(mired), cal);
		CHECK(std::fabs(l - l_cold) / l_cold < 0.15f, "flux at %f mireds: %f vs %f", mired, l, l_cold);
	}
}

Target Red(const ColorModel &model, float b)
{
	Target t;
	t.brightness = b;
	t.mix = model.FromXy(model.HueSatToXy(0, 1));
	t.color_mode = 0;
	return t;
}

float MaxFrameJump(const std::vector<Frame> &frames, size_t from = 1)
{
	float worst = 0;
	for (size_t i = std::max<size_t>(from, 1); i < frames.size(); i++) {
		worst = std::max(worst, MaxDiff(frames[i - 1].output, frames[i].output));
	}
	return worst;
}

void TestHomeAssistantTurnOnFromOff()
{
	/* light.turn_on(hs_color, brightness) while off: Home Assistant sends
	 * MoveToHueAndSaturation (ExecuteIfOff) and, after it is acknowledged,
	 * MoveToLevelWithOnOff. The light must fade in already red. */
	Sim sim;
	sim.engine.Submit(sim.White(0.0f), 0);
	sim.RunUntil(500000);
	sim.frames.clear();

	const int64_t t0 = sim.now;
	sim.engine.Submit(Red(sim.model, 0.0f), t0);
	sim.RunUntil(t0 + 80000);
	sim.engine.Submit(Red(sim.model, 0.8f), sim.now);
	sim.RunUntil(t0 + 1000000);

	float white = 0;
	for (const Frame &f : sim.frames) {
		white = std::max({ white, f.output[kColdWhite], f.output[kWarmWhite] });
	}
	CHECK(white < 1e-4f, "no white while fading in (max %f)", white);
	CHECK(std::fabs(B(sim.frames.back()) - 0.8f) < 1e-4f, "reaches the brightness");
	CHECK(MaxFrameJump(sim.frames) < 0.03f, "smooth fade-in (worst %f)", MaxFrameJump(sim.frames));
}

void TestLevelBeforeColorFromOff()
{
	/* Some controllers send the level first and the colour shortly after.
	 * The fade-in must still not visibly start in the old colour. */
	Sim sim;
	sim.engine.Submit(sim.White(0.0f), 0);
	sim.RunUntil(500000);
	sim.frames.clear();

	const int64_t t0 = sim.now;
	sim.engine.Submit(sim.White(0.8f), t0);
	sim.RunUntil(t0 + 60000);
	sim.engine.Submit(Red(sim.model, 0.8f), sim.now);
	sim.RunUntil(t0 + 1000000);

	float white = 0;
	for (const Frame &f : sim.frames) {
		white = std::max({ white, f.output[kColdWhite], f.output[kWarmWhite] });
	}
	CHECK(white < 0.005f, "old colour barely visible (max white output %f)", white);
	CHECK(sim.frames.back().output[kWarmWhite] < 1e-4f, "ends red");
}

void TestHomeAssistantChangeWhileOn()
{
	/* Both colour and brightness change while on: two fades, together. */
	Sim sim;
	sim.engine.Submit(sim.White(0.3f), 0);
	sim.RunUntil(1000000);
	sim.frames.clear();

	const int64_t t0 = sim.now;
	sim.engine.Submit(Red(sim.model, 0.3f), t0);
	sim.RunUntil(t0 + 60000);
	sim.engine.Submit(Red(sim.model, 0.9f), sim.now);
	sim.RunUntil(t0 + 1000000);

	CHECK(MaxFrameJump(sim.frames) < 0.03f, "no jumps (worst %f)", MaxFrameJump(sim.frames));
	CHECK(std::fabs(B(sim.frames[100]) - 0.9f) < 1e-4f, "brightness done by 500 ms");
	CHECK(sim.frames[100].output[kWarmWhite] < 1e-4f, "colour done by 500 ms");
	CHECK(!sim.frames.back().animating, "settles");
}

void TestCurrentLimiter()
{
	PowerConfig cfg;
	cfg.pixels = 300;
	cfg.channel_ma = { 6.25f, 6.25f, 6.25f, 6.25f, 6.25f };
	cfg.idle_ma = 1.0f;
	cfg.max_ma = 4300.0f;

	Mix all = { 1, 1, 1, 1, 1 };
	CHECK(std::fabs(EstimateCurrent(all, cfg) - 9675.0f) < 0.5f, "estimate %f", EstimateCurrent(all, cfg));
	const float scale = LimitCurrent(all, cfg);
	CHECK(std::fabs(EstimateCurrent(all, cfg) - 4300.0f) < 0.5f, "limited to budget: %f",
	      EstimateCurrent(all, cfg));
	CHECK(scale < 0.5f && all[0] == all[4], "scaled evenly");

	Mix white = { 0, 0, 0, 0.6f, 0.4f };
	const Mix before = white;
	LimitCurrent(white, cfg);
	CHECK(std::fabs(white[kColdWhite] / white[kWarmWhite] - 1.5f) < 1e-4f, "colour kept");
	CHECK(white[kColdWhite] == before[kColdWhite], "full white (one white drive, ~2.2 A) fits a 4.3 A budget");

	white = { 0, 0, 0, 0.6f, 0.4f };
	cfg.max_ma = 1500.0f;
	LimitCurrent(white, cfg);
	CHECK(std::fabs(white[kColdWhite] / white[kWarmWhite] - 1.5f) < 1e-4f, "colour kept when limiting");
	CHECK(std::fabs(EstimateCurrent(white, cfg) - 1500.0f) < 0.5f, "white limited to a small budget");
	cfg.max_ma = 4300.0f;

	Mix dim = { 0.1f, 0, 0, 0.1f, 0 };
	CHECK(LimitCurrent(dim, cfg) == 1.0f && dim[0] == 0.1f, "within budget untouched");

	cfg.max_ma = 0;
	Mix off_limit = { 1, 1, 1, 1, 1 };
	CHECK(LimitCurrent(off_limit, cfg) == 1.0f, "0 disables");

	cfg.max_ma = 200; /* below the idle current */
	Mix tiny = { 1, 0, 0, 0, 0 };
	LimitCurrent(tiny, cfg);
	CHECK(tiny[0] == 0.0f, "budget below idle turns the LEDs off");
}

} // namespace

void TestResumeContinuesOutput()
{
	/* Before a warm reset: a still, lit light. */
	Sim before;
	before.engine.Submit(before.White(0.6f, 300), 0);
	before.RunUntil(1000000);
	const Frame shown = before.frames.back();

	/* After it: resume from that frame. The first frames are the same
	 * output, and the same state submitted again changes nothing. */
	Sim after;
	after.engine.Resume(shown.brightness, shown.mix, shown.color_mode);
	after.RunUntil(20000);
	after.engine.Submit(after.White(0.6f, 300), after.now);
	after.RunUntil(500000);

	float worst = 0;
	bool animating = false;
	for (const Frame &f : after.frames) {
		for (int c = 0; c < kNumChannels; c++) {
			worst = std::max(worst, std::fabs(f.output[c] - shown.output[c]));
		}
		animating |= f.animating;
	}
	CHECK(worst < 1e-6f, "resumed output matches (worst %g)", worst);
	CHECK(!animating, "resumed light stays still");

	/* A different state afterwards fades from the resumed one, not from
	 * dark. */
	after.frames.clear();
	after.engine.Submit(after.White(0.3f, 300), after.now);
	after.RunUntil(after.now + 1000000);
	CHECK(B(after.frames[0]) > 0.59f, "fade starts at the resumed level: %f", B(after.frames[0]));
	CHECK(std::fabs(B(after.frames.back()) - 0.3f) < 1e-3f, "and reaches the new one");
	CHECK(MaxFrameJump(after.frames) < 0.03f, "smoothly (worst %f)", MaxFrameJump(after.frames));

	/* Resumed dark: turning on fades in, in the requested colour. */
	Sim dark;
	dark.engine.Resume(0.0f, Mix{}, 0);
	dark.engine.Submit(dark.White(0.8f, 200), 0);
	dark.RunUntil(1000000);
	CHECK(B(dark.frames[0]) < 0.01f, "resumed dark starts dark");
	CHECK(std::fabs(dark.frames.back().mix[kColdWhite] - dark.model.FromMireds(200)[kColdWhite]) < 1e-5f,
	      "in the requested colour");
}

/* Lights with only some of the five channels. */
void TestLayouts()
{
	Calibration cal;

	/* CCT only: every request lands on the two whites. */
	cal.layout = Layout::kCct;
	cal.warm_white_kelvin = 2700.0f;

	const ColorModel cct = MakeModel(cal);

	CHECK(!cct.HasRgb() && cct.HasWhite(), "CCT has whites only");
	for (float mireds : { 100.0f, 153.0f, 200.0f, 250.0f, 300.0f, 370.0f, 500.0f }) {
		const Mix m = cct.FromMireds(mireds);

		CHECK(m[kRed] == 0 && m[kGreen] == 0 && m[kBlue] == 0, "no RGB at %f mireds", mireds);
		CHECK(std::fabs(m[kColdWhite] + m[kWarmWhite] - 1.0f) < 1e-4f, "whites add up to 1 at %f mireds", mireds);
	}
	CHECK(cct.FromMireds(153)[kColdWhite] > 0.999f, "cold end is the cold LED");
	CHECK(cct.FromMireds(370.4f)[kWarmWhite] > 0.99f, "warm end is the warm LED");
	CHECK(cct.FromMireds(100)[kColdWhite] > 0.999f, "beyond the cold end clamps");
	CHECK(cct.FromMireds(250)[kColdWhite] > 0.2f && cct.FromMireds(250)[kWarmWhite] > 0.2f, "mixes in between");
	CHECK(cct.FromMireds(200)[kColdWhite] > cct.FromMireds(300)[kColdWhite], "colder has more cold white");

	const Mix red = cct.FromXy(Xy{ 0.69f, 0.30f });

	CHECK(red[kRed] == 0 && std::fabs(red[kColdWhite] + red[kWarmWhite] - 1.0f) < 1e-4f,
	      "a colour request still gives white");

	/* RGB only: whites are mixed, nothing lands on the white channels. */
	cal = Calibration{};
	cal.layout = Layout::kRgb;

	const ColorModel rgb = MakeModel(cal);

	CHECK(rgb.HasRgb() && !rgb.HasWhite(), "RGB has no whites");
	for (float mireds : { 153.0f, 250.0f, 370.0f, 500.0f }) {
		const Mix m = rgb.FromMireds(mireds);

		CHECK(m[kColdWhite] == 0 && m[kWarmWhite] == 0, "no white channels at %f mireds", mireds);
		CHECK(m[kRed] > 0.05f && m[kGreen] > 0.05f && m[kBlue] > 0.01f, "white is mixed from all three");
		CHECK(std::fabs(std::max({ m[kRed], m[kGreen], m[kBlue] }) - 1.0f) < 1e-4f, "normalised");
	}
	CHECK(rgb.FromMireds(153)[kBlue] > rgb.FromMireds(400)[kBlue] * 1.5f, "colder white has more blue");

	const Mix rgb_red = rgb.FromXy(Xy{ 0.69f, 0.30f });

	CHECK(rgb_red[kRed] > 0.999f && rgb_red[kGreen] < 0.01f && rgb_red[kBlue] < 0.01f, "red is red");

	cal.ct_whites_only = true;
	CHECK(MaxDiff(MakeModel(cal).FromMireds(250), rgb.FromMireds(250)) < 1e-5f, "ct-whites-only has no effect on RGB");

	/* RGBW: one white LED on the cold white channel, never the warm one. */
	cal = Calibration{};
	cal.layout = Layout::kRgbw;
	cal.cold_white_kelvin = 4000.0f;

	const ColorModel rgbw = MakeModel(cal);

	CHECK(rgbw.HasRgb() && rgbw.HasWhite(), "RGBW has both");

	const Mix at_white = rgbw.FromMireds(250.0f);

	CHECK(at_white[kColdWhite] > 0.999f && at_white[kWarmWhite] == 0, "at the LED's temperature: the white alone");
	CHECK(at_white[kRed] < 0.02f && at_white[kGreen] < 0.02f && at_white[kBlue] < 0.02f, "with no RGB to speak of");

	const Mix warmer = rgbw.FromMireds(370.0f);
	const Mix colder = rgbw.FromMireds(153.0f);

	CHECK(warmer[kWarmWhite] == 0 && colder[kWarmWhite] == 0, "warm white channel stays off");
	CHECK(warmer[kColdWhite] > 0.3f && warmer[kRed] > warmer[kBlue], "warmer: white plus red");
	CHECK(colder[kColdWhite] > 0.3f && colder[kBlue] > colder[kRed], "colder: white plus blue");

	const Mix rgbw_red = rgbw.FromXy(Xy{ 0.69f, 0.30f });

	CHECK(rgbw_red[kRed] > 0.999f && rgbw_red[kColdWhite] < 0.01f, "saturated red uses no white");

	/* The default layout is unchanged by all this. */
	const ColorModel full = MakeModel();

	CHECK(full.layout() == Layout::kRgbCct && full.HasRgb() && full.HasWhite(), "default layout");
}

int main()
{
	TestPlanckianAndMcCamy();
	TestHueSat();
	TestWhites();
	TestColors();
	TestBrightnessCurve();
	TestLuminanceAcrossCt();
	TestIsolatedFadeIsSmooth();
	TestStreamIsContinuous();
	TestLevelStreamIsSteady();
	TestOffSequenceIsOneFade();
	TestOnSequenceIsOneFade();
	TestLateOnLevelIsOneFade();
	TestResumeContinuesOutput();
	TestModeSwitchCrossfades();
	TestColorWhileOffSnaps();
	TestIdentify();
	TestHomeAssistantTurnOnFromOff();
	TestLevelBeforeColorFromOff();
	TestHomeAssistantChangeWhileOn();
	TestCurrentLimiter();
	TestLayouts();

	std::printf("%d checks, %d failures\n", g_checks, g_failures);
	return g_failures ? 1 : 0;
}
