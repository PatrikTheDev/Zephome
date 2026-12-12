/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * The device's light: the zephome,rgbcct-light devicetree node, its colour
 * model, and the output thread that renders the engine onto the LED strip.
 * All functions are thread-safe.
 */

#pragma once

#include <zephome/light/color.h>
#include <zephome/light/engine.h>

#include <cstdint>

namespace zephome::light {

/* Colour model built from the devicetree calibration. */
const ColorModel &Model();

/* Colour temperature range offered to controllers, from devicetree. */
uint16_t MinMireds();
uint16_t MaxMireds();

/* Matter level (1..254) to perceptual brightness (see Target). */
float LevelToBrightness(uint8_t level);

/* True when this boot continued the previous boot's output (a warm reset
 * with ZEPHOME_LIGHT_RETAIN), false when it started dark. */
bool Resumed();

void Submit(const Target &target);
void StartEffect(Effect effect);
void StopEffect(bool finish);

} // namespace zephome::light
