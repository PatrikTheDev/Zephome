/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephome/light/engine.h>

#include <algorithm>
#include <cmath>

namespace zephome::light {

namespace {

constexpr float kPi = 3.14159265358979f;
/* Below this brightness the light counts as dark: colour changes snap so a
 * fade-in starts in the right colour. */
constexpr float kDark = 1e-4f;
constexpr int64_t kEffectEdgeUs = 150000;
constexpr int64_t kForever = INT64_MAX / 4;
/* A step bigger than this is a jump, not part of a server-run transition
 * (Level Control moves one level, about 0.004, per step). */
constexpr float kBigStep = 0.02f;
constexpr float kFarBehindSteps = 4.0f;
/* Ramp to the first waypoint of a server transition: about one Color
 * Control update interval (100 ms) plus margin. */
constexpr int64_t kFirstStepUs = 120000;
/* A colour that arrives this soon after the light started fading in from
 * dark, while it is still dim, belongs to the same "turn on" (some
 * controllers send the level before the colour): switch to it at once
 * rather than fade in one colour and then move to another. */
constexpr int64_t kTurnOnColorWindowUs = 150000;
constexpr float kTurnOnColorMaxBrightness = 0.2f;

float Clamp01(float v)
{
	return std::min(1.0f, std::max(0.0f, v));
}

float SmoothStep(float s)
{
	s = Clamp01(s);
	return s * s * (3.0f - 2.0f * s);
}

bool SameMix(const Mix &a, const Mix &b)
{
	for (int i = 0; i < kNumChannels; i++) {
		if (std::fabs(a[i] - b[i]) > 1e-5f) {
			return false;
		}
	}
	return true;
}

} // namespace

template <int N>
void Engine::Plan(Ramp<N> &ramp, Group &group, const typename Ramp<N>::Vec &target, int64_t transition_us,
		  int64_t now_us)
{
	typename Ramp<N>::Vec pos;
	typename Ramp<N>::Vec vel;
	typename Ramp<N>::Vec end_vel{};

	ramp.Eval(now_us, pos, &vel);

	const int64_t gap = now_us - group.last_change_us;
	int64_t duration;

	if (gap >= config_.stream_gap_us && transition_us > 0) {
		/* First waypoint of a transition the server runs: ease into the
		 * stream, arriving at the stream's speed. */
		duration = std::min(transition_us, kFirstStepUs);
		group.fading = false;

		const float duration_s = static_cast<float>(std::max(duration, config_.min_ramp_us)) * 1e-6f;

		for (int i = 0; i < N; i++) {
			end_vel[i] = (target[i] - pos[i]) / duration_s;
		}
	} else if (gap >= config_.stream_gap_us) {
		/* Isolated change: ease in and out over the default fade. */
		duration = config_.default_fade_us;
		group.fading = true;
	} else {
		/* Part of a stream: reach this waypoint a little after the next
		 * one is due, and carry the stream's speed through it. */
		duration = gap + gap / 5;

		const float gap_s = static_cast<float>(std::max(gap, config_.min_ramp_us)) * 1e-6f;
		float step = 0.0f;
		float distance = 0.0f;

		for (int i = 0; i < N; i++) {
			end_vel[i] = (target[i] - ramp.Target()[i]) / gap_s;
			step = std::max(step, std::fabs(target[i] - ramp.Target()[i]));
			distance = std::max(distance, std::fabs(target[i] - pos[i]));
		}

		const int64_t remaining = ramp.End() - now_us;
		const bool far_behind = distance > kFarBehindSteps * step;

		if (group.fading && remaining > 0 && step > kBigStep && transition_us <= 0) {
			/* A jump while an isolated fade runs, such as On: the minimum
			 * level, then the on level once the level server's timer
			 * fires. How late that comes depends on what else the Matter
			 * thread is doing (the command response, reports to every
			 * subscriber), so don't time it: retarget the fade. Land with
			 * it, but no faster than a default fade over the distance
			 * left, so a late second update can't turn it into a flash. */
			const int64_t floor =
				static_cast<int64_t>(static_cast<float>(config_.default_fade_us) * std::min(distance, 1.0f));

			duration = std::max(remaining, floor);
			end_vel = {};
		} else {
			group.fading = false;
			/* Don't cut a running fade short when the output is still
			 * far behind a stream that follows it; land with it. */
			if (remaining > duration && far_behind) {
				duration = remaining;
				end_vel = {};
			}
		}
	}
	duration = std::max(duration, config_.min_ramp_us);

	ramp.Start(now_us, pos, vel, target, end_vel, duration);
	group.last_change_us = now_us;
}

float Engine::CurrentBrightness(int64_t now_us) const
{
	Ramp<1>::Vec b;

	brightness_.Eval(now_us, b);
	return Clamp01(b[0]);
}

Mix Engine::CurrentMix(int64_t now_us)
{
	Mix mix;

	color_.Eval(now_us, mix);

	if (crossfade_.active) {
		const float s = static_cast<float>(now_us - crossfade_.start_us) /
				static_cast<float>(std::max<int64_t>(crossfade_.duration_us, 1));

		if (s >= 1.0f) {
			crossfade_.active = false;
		} else {
			const float k = crossfade_.eased ? SmoothStep(s) : Clamp01(s);

			for (int i = 0; i < kNumChannels; i++) {
				mix[i] = crossfade_.from[i] + (mix[i] - crossfade_.from[i]) * k;
			}
		}
	}
	for (float &v : mix) {
		v = Clamp01(v);
	}
	return mix;
}

void Engine::Resume(float brightness, const Mix &mix, uint8_t color_mode)
{
	Mix clamped = mix;

	for (float &v : clamped) {
		v = Clamp01(v);
	}
	brightness_.Snap({ Clamp01(brightness) });
	color_.Snap(clamped);
	color_mode_ = color_mode;
	crossfade_.active = false;
	effect_.effect = Effect::kNone;
	initialized_ = true;
}

void Engine::Submit(const Target &target, int64_t now_us)
{
	if (!initialized_) {
		/* Start dark in the target colour, then fade in. */
		brightness_.Snap({ 0.0f });
		color_.Snap(target.mix);
		color_mode_ = target.color_mode;
		initialized_ = true;
	}

	const float b_now = CurrentBrightness(now_us);
	const bool dark = b_now <= kDark || (now_us - lit_from_dark_us_ < kTurnOnColorWindowUs &&
					    b_now < kTurnOnColorMaxBrightness);

	if (target.color_mode != color_mode_) {
		if (dark) {
			crossfade_.active = false;
		} else {
			crossfade_.from = CurrentMix(now_us);
			crossfade_.active = true;
			crossfade_.start_us = now_us;
			crossfade_.eased = target.color_transition_us <= 0;
			crossfade_.duration_us =
				std::max(crossfade_.eased ? config_.default_fade_us : target.color_transition_us,
					 config_.min_ramp_us);
		}
		color_.Snap(target.mix);
		color_mode_ = target.color_mode;
		color_group_.last_change_us = now_us;
	} else if (!SameMix(target.mix, color_.Target())) {
		if (dark) {
			crossfade_.active = false;
			color_.Snap(target.mix);
			color_group_.last_change_us = now_us;
		} else {
			Plan(color_, color_group_, target.mix, target.color_transition_us, now_us);
		}
	}

	if (std::fabs(target.brightness - brightness_.Target()[0]) > 1e-6f) {
		if (b_now <= kDark && target.brightness > kDark) {
			lit_from_dark_us_ = now_us;
		}
		Plan(brightness_, brightness_group_, { Clamp01(target.brightness) }, target.brightness_transition_us,
		     now_us);
	}
}

void Engine::StartEffect(Effect effect, int64_t now_us)
{
	int64_t cycles = 1;

	effect_.effect = effect;
	effect_.start_us = now_us;

	switch (effect) {
	case Effect::kIdentify:
		effect_.period_us = 1000000;
		cycles = 0;
		break;
	case Effect::kBlink:
		effect_.period_us = 1000000;
		break;
	case Effect::kBreathe:
		effect_.period_us = 1000000;
		cycles = 15;
		break;
	case Effect::kOkay:
		effect_.period_us = 500000;
		cycles = 2;
		break;
	case Effect::kChannelChange:
		effect_.period_us = 8000000;
		break;
	case Effect::kNone:
		StopEffect(false, now_us);
		return;
	}
	effect_.end_us = cycles ? now_us + cycles * effect_.period_us : kForever;
}

void Engine::StopEffect(bool finish, int64_t now_us)
{
	if (effect_.effect == Effect::kNone || now_us >= effect_.end_us) {
		return;
	}
	if (finish) {
		const int64_t elapsed = now_us - effect_.start_us;
		const int64_t cycles = elapsed / effect_.period_us + 1;

		effect_.end_us = std::min(effect_.end_us, effect_.start_us + cycles * effect_.period_us);
	} else {
		effect_.end_us = std::min(effect_.end_us, now_us + kEffectEdgeUs);
	}
}

float Engine::EffectLevel(int64_t t_us) const
{
	const float phase = static_cast<float>(t_us % effect_.period_us) / static_cast<float>(effect_.period_us);

	switch (effect_.effect) {
	case Effect::kIdentify:
	case Effect::kBreathe:
		return 0.5f - 0.5f * std::cos(2.0f * kPi * phase);
	case Effect::kBlink:
	case Effect::kOkay:
		return phase < 0.5f ? 1.0f : 0.0f;
	case Effect::kChannelChange:
		return 1.0f;
	default:
		return 0.0f;
	}
}

Frame Engine::Render(int64_t now_us)
{
	Frame frame;

	if (!initialized_) {
		return frame;
	}

	float b = CurrentBrightness(now_us);
	const Mix mix = CurrentMix(now_us);
	bool effect_running = false;

	if (effect_.effect != Effect::kNone) {
		if (now_us >= effect_.end_us) {
			effect_.effect = Effect::kNone;
		} else {
			const int64_t t = now_us - effect_.start_us;
			const float w = std::min(Clamp01(static_cast<float>(t) / kEffectEdgeUs),
						 Clamp01(static_cast<float>(effect_.end_us - now_us) / kEffectEdgeUs));

			b += (EffectLevel(t) - b) * w;
			effect_running = true;
		}
	}

	const float linear = brightness::PerceptualToLinear(b);

	for (int i = 0; i < kNumChannels; i++) {
		frame.output[i] = mix[i] * linear;
	}
	frame.brightness = b;
	frame.mix = mix;
	frame.color_mode = color_mode_;
	frame.animating = effect_running || crossfade_.active || brightness_.Active(now_us) || color_.Active(now_us);
	return frame;
}

} // namespace zephome::light
