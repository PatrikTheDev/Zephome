/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Colour model for RGB + cold white + warm white lights, and for lights
 * with only some of those channels (see Layout).
 *
 * Every colour request ends up as a CIE 1931 xy chromaticity. ColorModel
 * turns that into drive levels for the five channels, using the measured (or
 * typical) chromaticity and luminous flux of each LED, and prefers the white
 * LEDs wherever they can make the colour: whites are more efficient and have
 * a much better colour rendering than RGB. Channels a layout doesn't have
 * always get 0.
 *
 * This file has no Zephyr dependencies so it can be tested on the host.
 */

#pragma once

#include <array>

namespace zephome::light {

enum Channel : int { kRed, kGreen, kBlue, kColdWhite, kWarmWhite, kNumChannels };

/* Channel drive levels, 0..1. A colour "mix" is scaled so its largest drive
 * (counting both whites together as one) is 1; brightness is applied later. */
using Mix = std::array<float, kNumChannels>;

struct Xy {
	float x;
	float y;
};

/* Which LEDs the light has. */
enum class Layout : unsigned char {
	/* Red, green, blue, cold white, warm white. */
	kRgbCct,
	/* Red, green, blue and one white, driven on the cold white channel:
	 * cold_white_kelvin and cold_white are that LED's. */
	kRgbw,
	/* Red, green and blue: whites are mixed from them. */
	kRgb,
	/* Cold white and warm white: every colour request lands on the nearest
	 * mix of the two. */
	kCct,
};

struct Calibration {
	Layout layout = Layout::kRgbCct;
	Xy red{ 0.69f, 0.30f };
	Xy green{ 0.17f, 0.70f };
	Xy blue{ 0.135f, 0.04f };
	float cold_white_kelvin = 6500.0f;
	float warm_white_kelvin = 2700.0f;
	/* Chromaticities of the white LEDs. Zero means "on the Planckian locus
	 * at the nominal temperature". */
	Xy cold_white{ 0.0f, 0.0f };
	Xy warm_white{ 0.0f, 0.0f };
	/* Relative luminous flux of each channel at full drive. */
	std::array<float, kNumChannels> flux{ 30.0f, 60.0f, 10.0f, 100.0f, 100.0f };
	/* In CT mode between the white LEDs, use only the whites. */
	bool ct_whites_only = false;
	/* Interpret hue/saturation as plain sRGB instead of stretching full
	 * saturation to the edge of the light's own gamut. */
	bool hs_srgb = false;
};

namespace color {

/* Black-body chromaticity (Kim et al. cubic spline, 1667 K - 25000 K). */
Xy PlanckianXy(float kelvin);
/* Correlated colour temperature of a chromaticity, in mireds (McCamy). */
float XyToMireds(Xy xy);
/* Matter hue (degrees) and saturation (0..1), interpreted as sRGB HSV with V = 1. */
Xy HueSatToXy(float hue_deg, float sat);
void XyToHueSat(Xy xy, float &hue_deg, float &sat);

} // namespace color

namespace brightness {

/* Perceptual brightness (CIE L* / 100) to and from linear light output. */
float PerceptualToLinear(float perceptual);
float LinearToPerceptual(float linear);

} // namespace brightness

class ColorModel {
public:
	void Init(const Calibration &cal);

	/* Matter hue (degrees) and saturation (0..1). Hues follow sRGB, but
	 * saturation is stretched radially from D65 so that 100 % reaches the
	 * edge of the light's own gamut: "red" is the deepest red the LEDs make,
	 * as on a native RGB bulb. xy requests are not stretched. */
	Xy HueSatToXy(float hue_deg, float sat) const;
	void XyToHueSat(Xy xy, float &hue_deg, float &sat) const;

	/* Channel mix that makes the chromaticity xy. Colours outside the RGB
	 * gamut are moved to the nearest colour inside it. */
	Mix FromXy(Xy xy) const;
	/* Channel mix for a white of the given colour temperature. */
	Mix FromMireds(float mireds) const;
	/* The chromaticity FromMireds() aims for: the black-body curve, shifted
	 * so the white LEDs' own temperatures map exactly onto those LEDs. */
	Xy MiredsToXy(float mireds) const;

	Layout layout() const { return cal_.layout; }
	bool HasRgb() const { return cal_.layout != Layout::kCct; }
	bool HasWhite() const { return cal_.layout != Layout::kRgb; }

	float ColdWhiteMireds() const { return cw_mireds_; }
	float WarmWhiteMireds() const { return ww_mireds_; }

private:
	struct Vec3 {
		float v[3];
	};

	static Vec3 XyToXyz(Xy xy, float lum);
	Xy StretchFromSrgb(Xy p, bool inverse) const;
	Vec3 XyzToRgbDrive(const Vec3 &xyz) const;
	Xy ClampToGamut(Xy xy) const;
	Mix Decompose(Xy xy, bool allow_rgb) const;

	Calibration cal_;
	Xy primaries_[3];
	float xyz_to_rgb_[3][3];
	Vec3 cw_xyz_;
	Vec3 ww_xyz_;
	float cw_mireds_ = 0.0f;
	float ww_mireds_ = 0.0f;
	Xy cw_offset_{};
	Xy ww_offset_{};
};

} // namespace zephome::light
