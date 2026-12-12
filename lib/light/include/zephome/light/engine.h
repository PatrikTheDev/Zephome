/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Transition engine: turns a stream of light states into smooth output.
 *
 * Matter's Level Control and Color Control servers run transitions
 * themselves and publish the in-between values as attribute updates (colour
 * every 100 ms, level one step at a time). The engine treats each state it
 * is given as a waypoint:
 *
 * - A change that follows the previous one closely (a "stream") is reached
 *   over about one update interval, with the stream's speed carried across
 *   waypoints, so a 100 ms staircase becomes one continuous motion.
 * - An isolated change (an instant command, or a slider tap) fades over the
 *   default fade time with ease-in/ease-out, like a Hue bulb.
 * - A running fade is never cut short by a follow-up: Off is a level ramp
 *   to the minimum and then the switch off, and both land in one fade.
 *
 * Brightness is animated on a perceptual (CIE L*) scale and colour on the
 * channel drives, separately. Switching between colour modes (white <->
 * colour) crossfades from what is on screen, because the Matter server
 * starts the new mode's transition from that mode's last stored value.
 *
 * Time is passed in by the caller in microseconds and the engine is not
 * thread-safe, so it can be tested on the host.
 */

#pragma once

#include <zephome/light/color.h>
#include <zephome/light/ramp.h>

#include <cstdint>

namespace zephome::light {

struct EngineConfig {
	/* Fade for isolated changes (instant commands). 0 makes them instant. */
	int64_t default_fade_us = 400000;
	/* Changes closer together than this are treated as one stream. */
	int64_t stream_gap_us = 250000;
	/* Shortest ramp, about one output frame. */
	int64_t min_ramp_us = 5000;
};

struct Target {
	/* Perceptual brightness 0..1; 0 is off. */
	float brightness = 0.0f;
	/* Normalised colour mix (see ColorModel). */
	Mix mix{};
	/* Any id of the colour mode; a change starts a crossfade. */
	uint8_t color_mode = 0;
	/* Time left on a transition the server is running (Matter RemainingTime),
	 * 0 if none. The first waypoint of such a transition starts a stream
	 * instead of an isolated fade, and a colour mode change crossfades over
	 * the colour transition time (or the default fade if 0). */
	int64_t brightness_transition_us = 0;
	int64_t color_transition_us = 0;
};

enum class Effect : uint8_t {
	kNone,
	/* Identify: breathe until stopped. */
	kIdentify,
	kBlink,
	kBreathe,
	kOkay,
	kChannelChange,
};

struct Frame {
	/* Linear output per channel, 0..1. */
	Mix output{};
	/* Brightness before the perceptual curve (effects included), and the
	 * normalised colour mix and mode on show: with Engine::Resume() they
	 * reproduce this frame. */
	float brightness = 0.0f;
	Mix mix{};
	uint8_t color_mode = 0;
	/* False when the output will not change until the next Submit(). */
	bool animating = false;
};

class Engine {
public:
	void Configure(const EngineConfig &config) { config_ = config; }

	/* Continue from a frame rendered before a reset (its brightness, mix
	 * and colour mode) instead of starting dark: the next Submit() moves
	 * from there like from any still light. Call before the first Submit(). */
	void Resume(float brightness, const Mix &mix, uint8_t color_mode);

	void Submit(const Target &target, int64_t now_us);
	void StartEffect(Effect effect, int64_t now_us);
	/* finish = true lets the current cycle complete first. */
	void StopEffect(bool finish, int64_t now_us);

	Frame Render(int64_t now_us);

private:
	struct Group {
		int64_t last_change_us = INT64_MIN / 2;
		/* The ramp is an isolated fade (not a server-run stream). */
		bool fading = false;
	};

	template <int N>
	void Plan(Ramp<N> &ramp, Group &group, const typename Ramp<N>::Vec &target, int64_t transition_us,
		  int64_t now_us);

	Mix CurrentMix(int64_t now_us);
	float CurrentBrightness(int64_t now_us) const;
	float EffectLevel(int64_t t_us) const;

	EngineConfig config_;
	bool initialized_ = false;

	Ramp<1> brightness_;
	Group brightness_group_;
	Ramp<kNumChannels> color_;
	Group color_group_;
	uint8_t color_mode_ = 0;
	int64_t lit_from_dark_us_ = INT64_MIN / 2;

	struct {
		bool active = false;
		Mix from{};
		int64_t start_us = 0;
		int64_t duration_us = 0;
		bool eased = false;
	} crossfade_;

	struct {
		Effect effect = Effect::kNone;
		int64_t start_us = 0;
		int64_t end_us = 0;
		int64_t period_us = 0;
	} effect_;
};

} // namespace zephome::light
