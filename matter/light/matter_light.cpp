/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include "matter_light.h"

#include "app/matter_init.h"

#include <zephome/light/light.h>

#include <app-common/zap-generated/attributes/Accessors.h>
#include <app-common/zap-generated/ids/Attributes.h>
#include <app-common/zap-generated/ids/Clusters.h>
#include <app/ConcreteAttributePath.h>
#include <app/clusters/identify-server/identify-server.h>
#include <app/persistence/AttributePersistenceProviderInstance.h>
#include <app/persistence/DefaultAttributePersistenceProvider.h>
#include <app/persistence/DeferredAttributePersistenceProvider.h>
#include <platform/CHIPDeviceLayer.h>

#include <zephyr/logging/log.h>

#include <algorithm>
#include <cmath>

LOG_MODULE_REGISTER(matter_light, CONFIG_CHIP_APP_LOG_LEVEL);

using namespace chip;
using namespace chip::app;
using namespace chip::app::Clusters;
using ColorModeEnum = ColorControl::ColorModeEnum;

namespace light = zephome::light;

namespace zephome::matter {

namespace {

constexpr EndpointId kEp = kLightEndpoint;
constexpr int64_t kDecisecondUs = 100000;

/* Transitions update these attributes up to every few ms; write them to
 * flash only once they have been still for 5 s. */
DeferredAttribute deferred[] = {
	DeferredAttribute(ConcreteAttributePath(kEp, LevelControl::Id, LevelControl::Attributes::CurrentLevel::Id)),
	DeferredAttribute(ConcreteAttributePath(kEp, ColorControl::Id, ColorControl::Attributes::CurrentHue::Id)),
	DeferredAttribute(ConcreteAttributePath(kEp, ColorControl::Id, ColorControl::Attributes::CurrentSaturation::Id)),
	DeferredAttribute(ConcreteAttributePath(kEp, ColorControl::Id, ColorControl::Attributes::EnhancedCurrentHue::Id)),
	DeferredAttribute(ConcreteAttributePath(kEp, ColorControl::Id, ColorControl::Attributes::CurrentX::Id)),
	DeferredAttribute(ConcreteAttributePath(kEp, ColorControl::Id, ColorControl::Attributes::CurrentY::Id)),
	DeferredAttribute(
		ConcreteAttributePath(kEp, ColorControl::Id, ColorControl::Attributes::ColorTemperatureMireds::Id)),
};
DefaultAttributePersistenceProvider persistence;
DeferredAttributePersistenceProvider deferred_persistence(persistence, Span<DeferredAttribute>(deferred),
							  System::Clock::Milliseconds32(5000));

/* Matter thread only. */
bool commit_pending;
bool mode_known;
ColorModeEnum shown_mode;
/* Chromaticity of the last state sent to the light. */
light::Xy shown_xy;
/* On as the level server runs it: OnOff goes on, then CurrentLevel drops to
 * the minimum and a timer moves it to the on level. That timer can fire
 * well after the first commit, so the light would start fading towards the
 * minimum and only later learn where it is going. The level it will reach
 * is known when OnOff changes (OnLevel, or CurrentLevel, which still holds
 * the level from before the Off), so remember it and aim there at once. */
bool shown_on;
bool on_level_pending;
/* CurrentLevel when OnOff went on, and where On will take it. */
uint8_t level_at_on;
uint8_t on_level;

float HueDegrees(uint8_t hue)
{
	return hue * 360.0f / 254.0f;
}

float EnhancedHueDegrees(uint16_t hue)
{
	return hue * 360.0f / 65536.0f;
}

/* Reads the active colour mode's attributes: chromaticity and channel mix. */
light::Xy ReadColor(ColorModeEnum mode, light::Mix &mix)
{
	const light::ColorModel &model = light::Model();

	switch (mode) {
	case ColorModeEnum::kCurrentHueAndCurrentSaturation: {
		uint8_t hue = 0;
		uint8_t sat = 0;
		uint16_t enhanced_hue = 0;

		ColorControl::Attributes::CurrentHue::Get(kEp, &hue);
		ColorControl::Attributes::CurrentSaturation::Get(kEp, &sat);
		ColorControl::Attributes::EnhancedCurrentHue::Get(kEp, &enhanced_hue);

		/* Enhanced commands keep CurrentHue as the top byte of
		 * EnhancedCurrentHue; plain hue commands only move CurrentHue.
		 * Use the 16-bit value while the two agree. */
		float degrees = HueDegrees(hue);
		const float enhanced = EnhancedHueDegrees(enhanced_hue);
		float diff = std::fabs(enhanced - degrees);

		diff = std::min(diff, 360.0f - diff);
		if (diff <= 2.9f) {
			degrees = enhanced;
		}

		const light::Xy xy = model.HueSatToXy(degrees, sat / 254.0f);

		mix = model.FromXy(xy);
		return xy;
	}
	case ColorModeEnum::kCurrentXAndCurrentY: {
		uint16_t x = 0;
		uint16_t y = 0;

		ColorControl::Attributes::CurrentX::Get(kEp, &x);
		ColorControl::Attributes::CurrentY::Get(kEp, &y);

		const light::Xy xy{ x / 65536.0f, y / 65536.0f };

		mix = model.FromXy(xy);
		return xy;
	}
	case ColorModeEnum::kColorTemperatureMireds:
	default: {
		uint16_t mireds = 250;

		ColorControl::Attributes::ColorTemperatureMireds::Get(kEp, &mireds);
		mix = model.FromMireds(mireds);
		return model.MiredsToXy(mireds);
	}
	}
}

/* Before the Color Control server starts a transition in a new colour mode,
 * it reads that mode's attributes as the starting point. Those still hold
 * whatever the mode showed last, possibly long ago. Rewrite them to match
 * the colour on show, so white -> colour starts from the white. */
void SyncModeAttributes(ColorModeEnum mode, light::Xy xy)
{
	const light::ColorModel &model = light::Model();

	switch (mode) {
	case ColorModeEnum::kCurrentHueAndCurrentSaturation: {
		float degrees;
		float sat;

		model.XyToHueSat(xy, degrees, sat);
		ColorControl::Attributes::CurrentHue::Set(
			kEp, static_cast<uint8_t>(std::min(254.0f, std::round(degrees / 360.0f * 254.0f))));
		ColorControl::Attributes::EnhancedCurrentHue::Set(
			kEp, static_cast<uint16_t>(static_cast<uint32_t>(std::lround(degrees / 360.0f * 65536.0f)) & 0xffff));
		ColorControl::Attributes::CurrentSaturation::Set(
			kEp, static_cast<uint8_t>(std::min(254.0f, std::round(sat * 254.0f))));
		break;
	}
	case ColorModeEnum::kCurrentXAndCurrentY:
		ColorControl::Attributes::CurrentX::Set(
			kEp, static_cast<uint16_t>(std::min(65279.0f, std::max(0.0f, std::round(xy.x * 65536.0f)))));
		ColorControl::Attributes::CurrentY::Set(
			kEp, static_cast<uint16_t>(std::min(65279.0f, std::max(0.0f, std::round(xy.y * 65536.0f)))));
		break;
	case ColorModeEnum::kColorTemperatureMireds: {
		uint16_t min_mireds = light::MinMireds();
		uint16_t max_mireds = light::MaxMireds();

		ColorControl::Attributes::ColorTempPhysicalMinMireds::Get(kEp, &min_mireds);
		ColorControl::Attributes::ColorTempPhysicalMaxMireds::Get(kEp, &max_mireds);

		const float mireds = light::color::XyToMireds(xy);

		ColorControl::Attributes::ColorTemperatureMireds::Set(
			kEp, static_cast<uint16_t>(std::min<float>(max_mireds, std::max<float>(min_mireds, std::round(mireds)))));
		break;
	}
	default:
		break;
	}
}

void Commit()
{
	commit_pending = false;

	bool on = false;
	DataModel::Nullable<uint8_t> level;
	uint16_t level_remaining = 0;
	ColorModeEnum mode = ColorModeEnum::kColorTemperatureMireds;
	uint16_t color_remaining = 0;

	OnOff::Attributes::OnOff::Get(kEp, &on);
	LevelControl::Attributes::CurrentLevel::Get(kEp, level);
	LevelControl::Attributes::RemainingTime::Get(kEp, &level_remaining);
	ColorControl::Attributes::ColorMode::Get(kEp, &mode);
	ColorControl::Attributes::RemainingTime::Get(kEp, &color_remaining);

	light::Target target;

	shown_xy = ReadColor(mode, target.mix);
	shown_mode = mode;
	mode_known = true;

	uint8_t shown_level = level.IsNull() ? 254 : level.Value();

	if (on_level_pending) {
		on_level_pending = false;

		uint8_t min_level = 1;
		uint16_t on_off_transition = 0;

		LevelControl::Attributes::MinLevel::Get(kEp, &min_level);
		LevelControl::Attributes::OnOffTransitionTime::Get(kEp, &on_off_transition);

		/* Only when the level dropped to the minimum after OnOff went on
		 * (the On command; MoveToLevelWithOnOff leaves it alone), and
		 * only for an instant On: with an On/Off transition time the
		 * server streams the levels and the light follows them. */
		if (on && on_off_transition == 0 && shown_level == min_level && level_at_on != min_level) {
			shown_level = on_level;
		}
	}

	shown_on = on;
	target.brightness = on ? light::LevelToBrightness(shown_level) : 0.0f;
	target.color_mode = to_underlying(mode);
	target.brightness_transition_us = level_remaining * kDecisecondUs;
	target.color_transition_us = color_remaining * kDecisecondUs;
	light::Submit(target);
}

/* Attribute callbacks come one attribute at a time, mid-update (x before y,
 * level before on/off). Commit after the current event, once the servers
 * are done, so the light sees one consistent state. */
void ScheduleCommit()
{
	if (commit_pending) {
		return;
	}
	commit_pending = true;
	DeviceLayer::SystemLayer().ScheduleLambda([] { Commit(); });
}

void OnIdentifyStart(::Identify *)
{
	light::StartEffect(light::Effect::kIdentify);
}

void OnIdentifyStop(::Identify *)
{
	light::StopEffect(false);
}

void OnTriggerEffect(::Identify *identify)
{
	using Effect = chip::app::Clusters::Identify::EffectIdentifierEnum;

	switch (identify->mCurrentEffectIdentifier) {
	case Effect::kBlink:
		light::StartEffect(light::Effect::kBlink);
		break;
	case Effect::kBreathe:
		light::StartEffect(light::Effect::kBreathe);
		break;
	case Effect::kOkay:
		light::StartEffect(light::Effect::kOkay);
		break;
	case Effect::kChannelChange:
		light::StartEffect(light::Effect::kChannelChange);
		break;
	case Effect::kFinishEffect:
		light::StopEffect(true);
		break;
	case Effect::kStopEffect:
	default:
		light::StopEffect(false);
		break;
	}
}

::Identify identify(kEp, OnIdentifyStart, OnIdentifyStop, chip::app::Clusters::Identify::IdentifyTypeEnum::kLightOutput,
		    OnTriggerEffect);

} // namespace

CHIP_ERROR LightPostServerInit()
{
	ReturnErrorOnFailure(persistence.Init(Nrf::Matter::GetPersistentStorageDelegate()));
	app::SetAttributePersistenceProvider(&deferred_persistence);
	return CHIP_NO_ERROR;
}

void LightStart()
{
	DeviceLayer::PlatformMgr().ScheduleWork([](intptr_t) { Commit(); });
}

} // namespace zephome::matter

using zephome::matter::kLightEndpoint;

void MatterPostAttributeChangeCallback(const ConcreteAttributePath &path, uint8_t type, uint16_t size, uint8_t *value)
{
	using namespace zephome::matter;

	if (path.mEndpointId != kLightEndpoint) {
		return;
	}

	switch (path.mClusterId) {
	case OnOff::Id:
		if (path.mAttributeId == OnOff::Attributes::OnOff::Id) {
			const bool on = *value != 0;

			/* Called before the level server's On handling has
			 * touched CurrentLevel. */
			if (on && !shown_on) {
				DataModel::Nullable<uint8_t> level;
				DataModel::Nullable<uint8_t> configured;

				LevelControl::Attributes::CurrentLevel::Get(kEp, level);
				LevelControl::Attributes::OnLevel::Get(kEp, configured);
				on_level_pending = !level.IsNull();
				level_at_on = level.IsNull() ? 0 : level.Value();
				on_level = configured.IsNull() ? level_at_on : configured.Value();
			}
			shown_on = on;
			ScheduleCommit();
		}
		break;
	case LevelControl::Id:
		if (path.mAttributeId == LevelControl::Attributes::CurrentLevel::Id) {
			ScheduleCommit();
		}
		break;
	case ColorControl::Id:
		switch (path.mAttributeId) {
		case ColorControl::Attributes::ColorMode::Id: {
			const auto mode = static_cast<ColorModeEnum>(*value);

			if (mode_known && mode != shown_mode) {
				SyncModeAttributes(mode, shown_xy);
			}
			shown_mode = mode;
			mode_known = true;
			ScheduleCommit();
			break;
		}
		case ColorControl::Attributes::EnhancedColorMode::Id: {
			/* Plain <-> enhanced hue keeps ColorMode at HS, so the case
			 * above doesn't see it, but the server starts from the other
			 * hue attribute, which plain hue commands don't update. */
			using Enhanced = ColorControl::EnhancedColorModeEnum;
			const auto mode = static_cast<Enhanced>(*value);
			const bool hue_sat = mode == Enhanced::kCurrentHueAndCurrentSaturation ||
					     mode == Enhanced::kEnhancedCurrentHueAndCurrentSaturation;

			if (mode_known && hue_sat && shown_mode == ColorModeEnum::kCurrentHueAndCurrentSaturation) {
				SyncModeAttributes(ColorModeEnum::kCurrentHueAndCurrentSaturation, shown_xy);
			}
			break;
		}
		case ColorControl::Attributes::CurrentHue::Id:
		case ColorControl::Attributes::CurrentSaturation::Id:
		case ColorControl::Attributes::EnhancedCurrentHue::Id:
		case ColorControl::Attributes::CurrentX::Id:
		case ColorControl::Attributes::CurrentY::Id:
		case ColorControl::Attributes::ColorTemperatureMireds::Id:
			ScheduleCommit();
			break;
		default:
			break;
		}
		break;
	default:
		break;
	}
}

/* Runs before the Color Control server's own init, which clamps the
 * start-up colour temperature to the physical range. */
void emberAfColorControlClusterInitCallback(EndpointId endpoint)
{
	if (endpoint != kLightEndpoint) {
		return;
	}

	const uint16_t min_mireds = zephome::light::MinMireds();
	const uint16_t max_mireds = zephome::light::MaxMireds();

	ColorControl::Attributes::ColorTempPhysicalMinMireds::Set(endpoint, min_mireds);
	ColorControl::Attributes::ColorTempPhysicalMaxMireds::Set(endpoint, max_mireds);
	ColorControl::Attributes::CoupleColorTempToLevelMinMireds::Set(endpoint, min_mireds);
}
