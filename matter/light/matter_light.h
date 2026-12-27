/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Matter lights (Extended Color Light, Color Temperature Light) on top of
 * the Zephome light engine: one endpoint per light, named by each light's
 * matter-endpoint devicetree property.
 *
 * The SDK's On/Off, Level Control and Color Control servers own the state
 * and run the transitions; this glue reads a consistent snapshot of their
 * attributes after every change and hands it to the light engine, which
 * smooths and renders it. Identify effects map onto engine effects.
 */

#pragma once

#include <lib/core/CHIPError.h>
#include <lib/core/DataModelTypes.h>

namespace zephome::matter {

/* Call from the Matter server's post-init hook: installs deferred
 * persistence, so transitions don't write flash on every step, and after a
 * warm reset the light continued through, puts back the attributes it was
 * showing (the servers' startup behaviour is for power-up). */
CHIP_ERROR LightPostServerInit();

/* Call once the server has started: shows the restored state on every light. */
void LightStart();

} // namespace zephome::matter
