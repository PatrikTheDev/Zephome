/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Velocity-continuous ramp between two values: a cubic Hermite segment that
 * starts at the current value and speed and ends at the target with a given
 * speed. Tangents are limited (Fritsch-Carlson) so a segment never overshoots
 * its end points, which keeps brightness from dipping below zero or bouncing.
 */

#pragma once

#include <array>
#include <cmath>
#include <cstdint>

namespace zephome::light {

template <int N> class Ramp {
public:
	using Vec = std::array<float, N>;

	/* Jump to a value and stay there. */
	void Snap(const Vec &value)
	{
		p0_ = p1_ = value;
		m0_ = m1_ = Vec{};
		start_us_ = 0;
		duration_us_ = 0;
	}

	/* Move from `from` (moving at `from_vel` per second) to `to` (arriving at
	 * `to_vel` per second) over `duration_us`. */
	void Start(int64_t now_us, const Vec &from, const Vec &from_vel, const Vec &to, const Vec &to_vel,
		   int64_t duration_us)
	{
		const float t = static_cast<float>(duration_us) * 1e-6f;

		start_us_ = now_us;
		duration_us_ = duration_us;
		p0_ = from;
		p1_ = to;
		for (int i = 0; i < N; i++) {
			const float d = to[i] - from[i];

			if (std::fabs(d) < 1e-6f || t <= 0.0f) {
				m0_[i] = m1_[i] = 0.0f;
				continue;
			}
			/* Tangents in units of the step d; negative means moving away. */
			float a = std::fmax(0.0f, from_vel[i] * t / d);
			float b = std::fmax(0.0f, to_vel[i] * t / d);
			const float r2 = a * a + b * b;

			if (r2 > 9.0f) {
				const float k = 3.0f / std::sqrt(r2);

				a *= k;
				b *= k;
			}
			m0_[i] = a * d;
			m1_[i] = b * d;
		}
	}

	/* Value (and velocity per second, if wanted) at a point in time. */
	void Eval(int64_t now_us, Vec &pos, Vec *vel = nullptr) const
	{
		if (now_us >= start_us_ + duration_us_ || duration_us_ <= 0) {
			pos = p1_;
			if (vel) {
				*vel = Vec{};
			}
			return;
		}

		const float s = static_cast<float>(now_us - start_us_) / static_cast<float>(duration_us_);
		const float s2 = s * s;
		const float s3 = s2 * s;
		const float h00 = 2 * s3 - 3 * s2 + 1;
		const float h10 = s3 - 2 * s2 + s;
		const float h01 = -2 * s3 + 3 * s2;
		const float h11 = s3 - s2;

		for (int i = 0; i < N; i++) {
			pos[i] = h00 * p0_[i] + h10 * m0_[i] + h01 * p1_[i] + h11 * m1_[i];
		}
		if (vel) {
			const float inv_t = 1e6f / static_cast<float>(duration_us_);
			const float d00 = 6 * s2 - 6 * s;
			const float d10 = 3 * s2 - 4 * s + 1;
			const float d01 = -6 * s2 + 6 * s;
			const float d11 = 3 * s2 - 2 * s;

			for (int i = 0; i < N; i++) {
				(*vel)[i] = (d00 * p0_[i] + d10 * m0_[i] + d01 * p1_[i] + d11 * m1_[i]) * inv_t;
			}
		}
	}

	bool Active(int64_t now_us) const { return now_us < start_us_ + duration_us_; }
	int64_t End() const { return start_us_ + duration_us_; }
	const Vec &Target() const { return p1_; }

private:
	Vec p0_{};
	Vec p1_{};
	Vec m0_{};
	Vec m1_{};
	int64_t start_us_ = 0;
	int64_t duration_us_ = 0;
};

} // namespace zephome::light
