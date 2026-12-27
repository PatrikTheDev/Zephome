#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Derive a device's ZAP data model from the Extended Color Light one.

The colour light model (devices/xiao-ws2805-light/device.zap) was made in the
ZAP GUI. The colour temperature variants differ from it in a handful of
places, so they are derived instead of clicked together again:

    zap-variant.py cct <source.zap> <out.zap>        one Color Temperature Light on endpoint 1
    zap-variant.py dual-cct <source.zap> <out.zap>   two, on endpoints 1 and 2

Run `just generate <device>` afterwards to regenerate the .matter file and
the code. The result opens in `just zap-gui <device>` like any other.
"""

import copy
import json
import sys

COLOR_TEMPERATURE_LIGHT = 0x010C
# Color Control without hue/saturation, xy and colour loop.
CT_FEATURE_MAP = "0x10"
CT_COLOR_MODE = "0x02"
DROP_ATTRIBUTES = {
    "CurrentHue", "CurrentSaturation", "CurrentX", "CurrentY", "EnhancedCurrentHue",
    "ColorLoopActive", "ColorLoopDirection", "ColorLoopTime",
    "ColorLoopStartEnhancedHue", "ColorLoopStoredEnhancedHue",
}
KEEP_COMMANDS = {"MoveToColorTemperature", "MoveColorTemperature", "StepColorTemperature", "StopMoveStep"}
SET_ATTRIBUTES = {
    "FeatureMap": CT_FEATURE_MAP,
    "ColorCapabilities": CT_FEATURE_MAP,
    "ColorMode": CT_COLOR_MODE,
    "EnhancedColorMode": CT_COLOR_MODE,
}


def to_color_temperature(endpoint_type):
    name = "MA-colortemperaturelight"
    device = {"code": COLOR_TEMPERATURE_LIGHT, "profileId": 259, "label": name, "name": name, "deviceTypeOrder": 0}

    endpoint_type["name"] = name
    endpoint_type["deviceTypeRef"] = dict(device)
    endpoint_type["deviceTypes"] = [dict(device)]
    endpoint_type["deviceIdentifiers"] = [COLOR_TEMPERATURE_LIGHT]
    endpoint_type["deviceTypeName"] = name
    endpoint_type["deviceTypeCode"] = COLOR_TEMPERATURE_LIGHT
    # deviceVersions (the device type revision, 4) is the same for both types.

    color = [c for c in endpoint_type["clusters"] if c["name"] == "Color Control" and c["side"] == "server"]
    if len(color) != 1:
        sys.exit("expected one Color Control server cluster")
    for attribute in color[0]["attributes"]:
        if attribute["name"] in DROP_ATTRIBUTES:
            attribute["included"] = 0
        if attribute["name"] in SET_ATTRIBUTES:
            attribute["defaultValue"] = SET_ATTRIBUTES[attribute["name"]]
    for command in color[0].get("commands", []):
        if command["name"] not in KEEP_COMMANDS:
            command["isEnabled"] = 0


def main():
    if len(sys.argv) != 4 or sys.argv[1] not in ("cct", "dual-cct"):
        sys.exit(__doc__)
    variant, source, out = sys.argv[1:]

    with open(source) as f:
        zap = json.load(f)

    lights = [i for i, t in enumerate(zap["endpointTypes"]) if t["name"] == "MA-extendedcolorlight"]
    if len(lights) != 1:
        sys.exit("expected one MA-extendedcolorlight endpoint type in " + source)
    to_color_temperature(zap["endpointTypes"][lights[0]])
    for endpoint in zap["endpoints"]:
        if endpoint["endpointTypeIndex"] == lights[0]:
            endpoint["endpointTypeName"] = zap["endpointTypes"][lights[0]]["name"]

    if variant == "dual-cct":
        endpoint = [e for e in zap["endpoints"] if e["endpointTypeIndex"] == lights[0]]
        if len(endpoint) != 1:
            sys.exit("expected one endpoint of the light's type")
        second = copy.deepcopy(endpoint[0])
        second["endpointId"] = endpoint[0]["endpointId"] + 1
        zap["endpoints"].append(second)

    with open(out, "w") as f:
        json.dump(zap, f, indent=2)
        f.write("\n")


if __name__ == "__main__":
    main()
