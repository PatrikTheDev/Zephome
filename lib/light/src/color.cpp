/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephome/light/color.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace zephome::light {

namespace {

float Clamp01(float v)
{
	return std::min(1.0f, std::max(0.0f, v));
}

float SrgbToLinear(float c)
{
	return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

float LinearToSrgb(float c)
{
	return c <= 0.0031308f ? 12.92f * c : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

/* sRGB (D65) linear RGB <-> XYZ. */
constexpr float kSrgbToXyz[3][3] = {
	{ 0.4124f, 0.3576f, 0.1805f },
	{ 0.2126f, 0.7152f, 0.0722f },
	{ 0.0193f, 0.1192f, 0.9505f },
};
constexpr float kXyzToSrgb[3][3] = {
	{ 3.2406f, -1.5372f, -0.4986f },
	{ -0.9689f, 1.8758f, 0.0415f },
	{ 0.0557f, -0.2040f, 1.0570f },
};

Xy Sub(Xy a, Xy b)
{
	return { a.x - b.x, a.y - b.y };
}

float Dot(Xy a, Xy b)
{
	return a.x * b.x + a.y * b.y;
}

/* Closest point to p on segment ab, and its parameter along it. */
Xy ClosestOnSegment(Xy p, Xy a, Xy b, float *t_out = nullptr)
{
	Xy d = Sub(b, a);
	float len2 = Dot(d, d);
	float t = len2 > 0.0f ? Clamp01(Dot(Sub(p, a), d) / len2) : 0.0f;

	if (t_out) {
		*t_out = t;
	}
	return { a.x + t * d.x, a.y + t * d.y };
}

float Cross(Xy o, Xy a, Xy b)
{
	return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
}

float Cross2(Xy a, Xy b)
{
	return a.x * b.y - a.y * b.x;
}

constexpr Xy kD65{ 0.3127f, 0.3290f };
constexpr Xy kSrgbPrimaries[3] = { { 0.64f, 0.33f }, { 0.30f, 0.60f }, { 0.15f, 0.06f } };

/* Distance along the unit direction dir from o (inside the triangle) to the
 * triangle's edge, or 0 if there is none. */
float RayExit(Xy o, Xy dir, const Xy tri[3])
{
	float best = 0.0f;

	for (int i = 0; i < 3; i++) {
		const Xy a = tri[i];
		const Xy e = Sub(tri[(i + 1) % 3], a);
		const float denom = Cross2(dir, e);

		if (std::fabs(denom) < 1e-9f) {
			continue;
		}

		const Xy w = Sub(a, o);
		const float t = Cross2(w, e) / denom;
		const float u = Cross2(w, dir) / denom;

		if (t > 1e-6f && u >= -1e-6f && u <= 1.0f + 1e-6f && (best == 0.0f || t < best)) {
			best = t;
		}
	}
	return best;
}

} // namespace

namespace color {

Xy PlanckianXy(float kelvin)
{
	const float t = std::min(25000.0f, std::max(1667.0f, kelvin));
	const float t2 = t * t;
	const float t3 = t2 * t;
	float x;

	if (t <= 4000.0f) {
		x = -0.2661239e9f / t3 - 0.2343589e6f / t2 + 0.8776956e3f / t + 0.179910f;
	} else {
		x = -3.0258469e9f / t3 + 2.1070379e6f / t2 + 0.2226347e3f / t + 0.240390f;
	}

	const float x2 = x * x;
	const float x3 = x2 * x;
	float y;

	if (t <= 2222.0f) {
		y = -1.1063814f * x3 - 1.34811020f * x2 + 2.18555832f * x - 0.20219683f;
	} else if (t <= 4000.0f) {
		y = -0.9549476f * x3 - 1.37418593f * x2 + 2.09137015f * x - 0.16748867f;
	} else {
		y = 3.0817580f * x3 - 5.87338670f * x2 + 3.75112997f * x - 0.37001483f;
	}
	return { x, y };
}

float XyToMireds(Xy xy)
{
	const float denom = 0.1858f - xy.y;

	if (std::fabs(denom) < 1e-6f) {
		return 1000.0f;
	}

	const float n = (xy.x - 0.3320f) / denom;
	const float cct = ((449.0f * n + 3525.0f) * n + 6823.3f) * n + 5520.33f;

	return cct > 1000.0f ? 1e6f / cct : 1000.0f;
}

Xy HueSatToXy(float hue_deg, float sat)
{
	const float h = std::fmod(std::fmod(hue_deg, 360.0f) + 360.0f, 360.0f) / 60.0f;
	const float s = Clamp01(sat);
	const int sector = static_cast<int>(h) % 6;
	const float f = h - std::floor(h);
	const float p = 1.0f - s;
	const float q = 1.0f - s * f;
	const float t = 1.0f - s * (1.0f - f);
	float rgb[3];

	switch (sector) {
	case 0: rgb[0] = 1; rgb[1] = t; rgb[2] = p; break;
	case 1: rgb[0] = q; rgb[1] = 1; rgb[2] = p; break;
	case 2: rgb[0] = p; rgb[1] = 1; rgb[2] = t; break;
	case 3: rgb[0] = p; rgb[1] = q; rgb[2] = 1; break;
	case 4: rgb[0] = t; rgb[1] = p; rgb[2] = 1; break;
	default: rgb[0] = 1; rgb[1] = p; rgb[2] = q; break;
	}

	float xyz[3] = {};

	for (int i = 0; i < 3; i++) {
		for (int j = 0; j < 3; j++) {
			xyz[i] += kSrgbToXyz[i][j] * SrgbToLinear(rgb[j]);
		}
	}

	const float sum = xyz[0] + xyz[1] + xyz[2];

	return { xyz[0] / sum, xyz[1] / sum };
}

void XyToHueSat(Xy xy, float &hue_deg, float &sat)
{
	const float y = std::max(xy.y, 1e-4f);
	const float xyz[3] = { xy.x / y, 1.0f, (1.0f - xy.x - xy.y) / y };
	float rgb[3];

	for (int i = 0; i < 3; i++) {
		rgb[i] = 0.0f;
		for (int j = 0; j < 3; j++) {
			rgb[i] += kXyzToSrgb[i][j] * xyz[j];
		}
		/* Outside sRGB: keep the hue, saturate fully. */
		rgb[i] = std::max(0.0f, rgb[i]);
	}

	const float max_lin = std::max({ rgb[0], rgb[1], rgb[2] });

	if (max_lin <= 0.0f) {
		hue_deg = 0.0f;
		sat = 0.0f;
		return;
	}
	for (float &c : rgb) {
		c = LinearToSrgb(c / max_lin);
	}

	const float mx = std::max({ rgb[0], rgb[1], rgb[2] });
	const float mn = std::min({ rgb[0], rgb[1], rgb[2] });
	const float d = mx - mn;
	float h = 0.0f;

	if (d > 1e-6f) {
		if (mx == rgb[0]) {
			h = std::fmod((rgb[1] - rgb[2]) / d, 6.0f);
		} else if (mx == rgb[1]) {
			h = (rgb[2] - rgb[0]) / d + 2.0f;
		} else {
			h = (rgb[0] - rgb[1]) / d + 4.0f;
		}
	}
	h *= 60.0f;
	if (h < 0.0f) {
		h += 360.0f;
	}
	hue_deg = h;
	sat = mx > 0.0f ? d / mx : 0.0f;
}

} // namespace color

namespace brightness {

float PerceptualToLinear(float perceptual)
{
	const float l = 100.0f * Clamp01(perceptual);

	if (l > 8.0f) {
		const float f = (l + 16.0f) / 116.0f;

		return f * f * f;
	}
	return l / 903.2963f;
}

float LinearToPerceptual(float linear)
{
	const float y = Clamp01(linear);

	if (y > 0.008856f) {
		return (116.0f * std::cbrt(y) - 16.0f) / 100.0f;
	}
	return 903.2963f * y / 100.0f;
}

} // namespace brightness

ColorModel::Vec3 ColorModel::XyToXyz(Xy xy, float lum)
{
	const float y = std::max(xy.y, 1e-6f);

	return { { xy.x / y * lum, lum, (1.0f - xy.x - xy.y) / y * lum } };
}

ColorModel::Vec3 ColorModel::XyzToRgbDrive(const Vec3 &xyz) const
{
	Vec3 out{};

	for (int i = 0; i < 3; i++) {
		for (int j = 0; j < 3; j++) {
			out.v[i] += xyz_to_rgb_[i][j] * xyz.v[j];
		}
	}
	return out;
}

void ColorModel::Init(const Calibration &cal)
{
	cal_ = cal;
	if (cal.layout == Layout::kRgbw) {
		/* One white: both ends of the white pair are that LED. */
		cal_.warm_white_kelvin = cal.cold_white_kelvin;
		cal_.warm_white = cal.cold_white;
		cal_.flux[kWarmWhite] = cal.flux[kColdWhite];
	}
	primaries_[0] = cal.red;
	primaries_[1] = cal.green;
	primaries_[2] = cal.blue;

	/* Columns: XYZ of each primary at full drive. */
	float m[3][3];

	for (int j = 0; j < 3; j++) {
		const Vec3 p = XyToXyz(primaries_[j], cal.flux[j]);

		for (int i = 0; i < 3; i++) {
			m[i][j] = p.v[i];
		}
	}

	const float det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) -
			  m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
			  m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
	const float inv = 1.0f / det;

	xyz_to_rgb_[0][0] = (m[1][1] * m[2][2] - m[1][2] * m[2][1]) * inv;
	xyz_to_rgb_[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * inv;
	xyz_to_rgb_[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * inv;
	xyz_to_rgb_[1][0] = (m[1][2] * m[2][0] - m[1][0] * m[2][2]) * inv;
	xyz_to_rgb_[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * inv;
	xyz_to_rgb_[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) * inv;
	xyz_to_rgb_[2][0] = (m[1][0] * m[2][1] - m[1][1] * m[2][0]) * inv;
	xyz_to_rgb_[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) * inv;
	xyz_to_rgb_[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) * inv;

	const Xy cw_planck = color::PlanckianXy(cal_.cold_white_kelvin);
	const Xy ww_planck = color::PlanckianXy(cal_.warm_white_kelvin);

	cal_.cold_white = cal_.cold_white.x > 0.0f ? cal_.cold_white : cw_planck;
	cal_.warm_white = cal_.warm_white.x > 0.0f ? cal_.warm_white : ww_planck;
	cw_offset_ = Sub(cal_.cold_white, cw_planck);
	ww_offset_ = Sub(cal_.warm_white, ww_planck);
	cw_mireds_ = 1e6f / cal_.cold_white_kelvin;
	ww_mireds_ = 1e6f / cal_.warm_white_kelvin;
	cw_xyz_ = XyToXyz(cal_.cold_white, cal_.flux[kColdWhite]);
	ww_xyz_ = XyToXyz(cal_.warm_white, cal_.flux[kWarmWhite]);
}

Xy ColorModel::ClampToGamut(Xy p) const
{
	const Xy &a = primaries_[0];
	const Xy &b = primaries_[1];
	const Xy &c = primaries_[2];
	const float d1 = Cross(a, b, p);
	const float d2 = Cross(b, c, p);
	const float d3 = Cross(c, a, p);
	const bool has_neg = d1 < 0 || d2 < 0 || d3 < 0;
	const bool has_pos = d1 > 0 || d2 > 0 || d3 > 0;

	if (!(has_neg && has_pos)) {
		return p;
	}

	const Xy candidates[3] = {
		ClosestOnSegment(p, a, b),
		ClosestOnSegment(p, b, c),
		ClosestOnSegment(p, c, a),
	};
	Xy best = candidates[0];
	float best_d = Dot(Sub(p, best), Sub(p, best));

	for (int i = 1; i < 3; i++) {
		const float d = Dot(Sub(p, candidates[i]), Sub(p, candidates[i]));

		if (d < best_d) {
			best_d = d;
			best = candidates[i];
		}
	}
	return best;
}

Mix ColorModel::Decompose(Xy xy, bool allow_rgb) const
{
	/* White pair: the mix of the two white LEDs closest in chromaticity to
	 * the target, as drives a (cold) + b (warm) = 1. Mixing XYZ weights each
	 * LED's chromaticity by X+Y+Z, so solve for the drive split. */
	float a = 1.0f;
	float b = 0.0f;

	if (cal_.layout == Layout::kRgbCct || cal_.layout == Layout::kCct) {
		float t;

		ClosestOnSegment(xy, cal_.warm_white, cal_.cold_white, &t);

		const float s_cw = cw_xyz_.v[0] + cw_xyz_.v[1] + cw_xyz_.v[2];
		const float s_ww = ww_xyz_.v[0] + ww_xyz_.v[1] + ww_xyz_.v[2];

		a = t * s_ww / ((1.0f - t) * s_cw + t * s_ww);
		b = 1.0f - a;
	}

	if (cal_.layout == Layout::kCct || (!allow_rgb && cal_.layout != Layout::kRgb)) {
		return { 0.0f, 0.0f, 0.0f, a, b };
	}

	Vec3 white;

	for (int i = 0; i < 3; i++) {
		white.v[i] = a * cw_xyz_.v[i] + b * ww_xyz_.v[i];
	}

	const Xy in_gamut = ClampToGamut(xy);
	/* Luminance 1 is arbitrary; the result is normalised below. */
	Vec3 rgb_target = XyzToRgbDrive(XyToXyz(in_gamut, 1.0f));
	const Vec3 rgb_white = XyzToRgbDrive(white);

	for (float &v : rgb_target.v) {
		v = std::max(0.0f, v);
	}

	/* As much white as possible while the RGB remainder stays >= 0. */
	float w = std::numeric_limits<float>::infinity();

	for (int i = 0; i < 3; i++) {
		if (rgb_white.v[i] > 1e-9f) {
			w = std::min(w, rgb_target.v[i] / rgb_white.v[i]);
		}
	}
	if (!std::isfinite(w) || cal_.layout == Layout::kRgb) {
		w = 0.0f;
	}
	w = std::max(0.0f, w);

	Mix mix;

	for (int i = 0; i < 3; i++) {
		mix[i] = std::max(0.0f, rgb_target.v[i] - w * rgb_white.v[i]);
	}
	mix[kColdWhite] = w * a;
	mix[kWarmWhite] = w * b;

	/* The white pair counts as one drive (a + b = 1), so colour temperature
	 * changes between the whites keep a constant light output. */
	const float norm = std::max({ mix[kRed], mix[kGreen], mix[kBlue], w });

	if (norm <= 1e-9f) {
		return cal_.layout == Layout::kRgb ? Mix{ 1.0f, 1.0f, 1.0f, 0.0f, 0.0f } : Mix{ 0.0f, 0.0f, 0.0f, a, b };
	}
	for (float &v : mix) {
		v /= norm;
	}
	return mix;
}

Xy ColorModel::StretchFromSrgb(Xy p, bool inverse) const
{
	if (cal_.hs_srgb) {
		return p;
	}

	const Xy d = Sub(p, kD65);
	const float len = std::sqrt(Dot(d, d));

	if (len < 1e-6f) {
		return p;
	}

	const Xy dir{ d.x / len, d.y / len };
	const float to_srgb_edge = RayExit(kD65, dir, kSrgbPrimaries);
	const float to_device_edge = RayExit(kD65, dir, primaries_);

	if (to_srgb_edge <= 0.0f || to_device_edge <= 0.0f) {
		return p;
	}

	const float k = inverse ? to_srgb_edge / to_device_edge : to_device_edge / to_srgb_edge;

	return { kD65.x + d.x * k, kD65.y + d.y * k };
}

Xy ColorModel::HueSatToXy(float hue_deg, float sat) const
{
	return StretchFromSrgb(color::HueSatToXy(hue_deg, sat), false);
}

void ColorModel::XyToHueSat(Xy xy, float &hue_deg, float &sat) const
{
	color::XyToHueSat(StretchFromSrgb(xy, true), hue_deg, sat);
}

Mix ColorModel::FromXy(Xy xy) const
{
	return Decompose(xy, true);
}

Xy ColorModel::MiredsToXy(float mireds) const
{
	const Xy p = color::PlanckianXy(1e6f / std::max(mireds, 1.0f));
	const float span = ww_mireds_ - cw_mireds_;
	const float f = span > 0.0f ? Clamp01((mireds - cw_mireds_) / span) : 0.0f;

	return { p.x + cw_offset_.x * (1.0f - f) + ww_offset_.x * f,
		 p.y + cw_offset_.y * (1.0f - f) + ww_offset_.y * f };
}

Mix ColorModel::FromMireds(float mireds) const
{
	const bool between_whites = mireds >= cw_mireds_ && mireds <= ww_mireds_;

	return Decompose(MiredsToXy(mireds), !(cal_.ct_whites_only && between_whites));
}

} // namespace zephome::light
