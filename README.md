# Zephome

Modular Matter firmware on Zephyr (nRF Connect SDK), for Matter over Thread/Wi-Fi devices built from small XIAO boards. Device functions such as lights, relays and sensors are configured per device through devicetree and Kconfig, in the spirit of ESPHome.

The app in `app/` is a Matter node for the Seeed XIAO nRF52840, based on Nordic's Matter template sample from NCS v3.4.3. Built without a device it is a bare node (root endpoint only). Each directory in `devices/` turns it into a product.

## Setup (macOS)

```sh
brew install --cask nrfutil
just setup        # installs sdk-manager, then NCS v3.4.3 and its toolchain into /opt/nordic/ncs
```

Set `ZEPHOME_NCS_DIR` to use an SDK checkout elsewhere.

## Usage

```sh
just keygen                    # once: MCUboot signing key in keys/ (not in git, back it up)
just build xiao-ws2805-light   # MCUboot + signed firmware in build/xiao-ws2805-light, and matter.ota
just flash xiao-ws2805-light   # flash over SWD (add "erase" the first time, see below)
just size xiao-ws2805-light    # ROM/RAM report
just monitor                   # USB serial console, exit with Ctrl-A Ctrl-X
just zap-gui xiao-ws2805-light # edit the device's Matter data model
just test                      # host unit tests (light colour model and transitions)
just shell                     # shell with the pinned toolchain on PATH
```

Leave out the device name for the bare node in `build/zephome`. `just build <device> always` forces a pristine rebuild.

The `.zap` files find the Matter SDK through `$ZEPHYR_BASE`, which the justfile exports. Set it yourself when running ZAP tools outside `just`.

## Layout

| Path | What |
| --- | --- |
| `app/` | The Matter application: init, the bare node's data model |
| `devices/<name>/` | A device: `device.conf` (Kconfig), `device.overlay` (devicetree), `device.zap` (Matter data model), optional `boot.overlay` (devicetree for MCUboot and the app, such as pins held low from reset) |
| `drivers/`, `dts/bindings/` | Zephyr drivers and bindings (the repo root is a Zephyr module) |
| `lib/boot_hold/` | Drives `zephome,boot-hold-low` pins low from the first instructions after a reset (MCUboot and the app) |
| `lib/light/` | Light engine: colour model, transitions, output thread. No Matter dependency |
| `matter/light/` | Binds a Matter Extended Color Light endpoint to the light engine |
| `tests/` | Host tests, built with the system C++ compiler |

## Device: xiao-ws2805-light

A Matter Extended Color Light over Thread, joining as a Thread router since it is mains powered: a XIAO nRF52840 driving a BTF-LIGHTING WS2805 strip. The strip is 24 V, 60 LEDs/m, about 4.2 m, RGB plus 3000 K and 6500 K whites, with 8 bits per channel and 0.3 W per LED. Each WS2805 drives a 10 cm segment of 6 LEDs; this one has 42, so it is 42 pixels.

**Wiring.** Strip data (DI, and BI if the strip has one) on D10 (P1.15), driven at 3.3 V with high drive; add a 3.3 V to 5 V level shifter such as a 74AHCT1G125 only if a strip doesn't read 3.3 V. Leave D8 unconnected: the nRF SPI controller needs a clock pin to run, so it toggles there while frames are sent. Common ground between the XIAO and the strip supply. Without a diode between the 5 V supply and the XIAO's 5V pin, don't plug in USB while the supply is on; use SWD (below) instead. `chain-length` in `devices/xiao-ws2805-light/device.overlay` is the number of WS2805 ICs (42). To count them, run `light markers` on the console: every 10th pixel from the data input lights in a colour (red 10, green 20, blue 30, magenta 40, cyan 50, yellow 60), the rest dim warm white.

**Current limiter.** `max-current-ma` in the overlay is about 85-90 % of the 24 V supply's rated current, minus anything else powered from it: 2600 mA for the 3 A supply. The build fails if it is 0. Like WLED's limiter, the firmware estimates the strip's current from the channel outputs: per-channel current × output, plus idle current, for every pixel. When the estimate would go over the budget, it scales all channels down together, so the colour is kept. Per-channel currents are measured: with a plug power meter, each channel at full (`light raw 255 0 0 0 0` and so on) minus the all-off baseline, divided by 24 V and the 42 pixels, gives about 19 mA per channel per segment (`channel-current-ua`); the baseline gives `idle-current-ua`. Wall power includes the supply's losses, so the figures overstate the 24 V current by about 10 %. All five channels at full would be about 95 W (3.9 A), more than the 3 A supply, so the limiter matters for bright mixed colours; full white (both whites) is about 1.9 A and is never limited. `light status` shows the estimate and whether the limiter is active.

**Bring-up.** WS2805 strips differ in channel order. On the USB console:

```
light raw 255 0 0 0 0      # should be red; then green, blue, cold white, warm white
light status               # what the engine is outputting
light markers              # every 10th pixel in a colour, to count the strip
light dither spatial       # or none / temporal, until reboot, to compare
light auto                 # back to Matter
```

If the colours are swapped, fix `channel-offsets` in the overlay (the byte position of R, G, B, CW, WW in each pixel).

**Calibration.** The colour model uses each LED's chromaticity and relative luminous flux (`red-xy`, `green-xy`, `blue-xy`, `cold-white-xy`, `warm-white-xy`, `luminous-flux` in `dts/bindings/light/zephome,rgbcct-light.yaml`). The defaults are typical for RGBCCT strips. Measured values (a colorimeter, or the strip's datasheet) make whites and colours more accurate.

**How the light behaves**

- Every colour mode (hue/saturation, xy, colour temperature) resolves to a chromaticity. The engine uses as much of the white LEDs as can make it, and RGB only for the rest. Whites are more efficient and render colours better. Between the two white LEDs' temperatures, light output stays constant; RGB adds only a small correction onto the black-body curve.
- Over Matter the colour temperature range is exactly the two white LEDs, 3000 K to 6500 K (`min-mireds`/`max-mireds`), so Home Assistant and Apple Home show the strip's real range.
- Hue/saturation follows sRGB hues, but 100 % saturation reaches the edge of the LEDs' gamut, so "red" is the deepest red the strip can make. `hs-srgb` turns this off.
- Brightness follows a perceptual (CIE L*) curve from `min-brightness-permille` (default 0.4 %) to full.
- Transitions: the Matter servers publish in-between states (colour every 100 ms, level one step at a time). The engine follows them with velocity-continuous curves, so they come out as one continuous motion. 42 pixels at 800 kbit/s take 2.1 ms, so frames run at the engine's 200 frames/s. Commands without a transition time fade over 400 ms with ease-in/ease-out (`CONFIG_ZEPHOME_LIGHT_DEFAULT_FADE_MS`). On and off are single fades, and white to colour (and back) crossfade from what is showing.
- Brightness and colour change together. Home Assistant's `light.turn_on` with a colour and a brightness sends the colour command first (with ExecuteIfOff) and then `MoveToLevelWithOnOff`. From off, the light fades in already in the new colour; while on, both fade together. A colour that arrives just after a turn-on (level first) is applied at once, while the light is still dim.
- Dithering makes up for the 8-bit channels while the light moves: a channel's fractional part puts that share of the pixels one step higher, spread evenly along the strip, so slow fades move in fine steps. A lit light's brightest channel never goes below one whole step, so the strip switches on and off all at once rather than segment by segment. When the light stops, the output glides to whole steps over 200 ms and holds them, so a still light has every segment matching and never flickers. `CONFIG_ZEPHOME_LIGHT_DITHER_SPATIAL` (the library default; this device uses `_NONE`, whole steps, which looks best with 6-LED segments), `_TEMPORAL` (same value everywhere, alternating over time; pulses at low levels) or `_NONE` (whole steps); `light dither <mode>` on the console switches until reboot.
- After a power cut the light comes on (`StartUpOnOff` = On) at its previous brightness and colour.
- Reboots don't flicker the light: an update, a crash or a watchdog reset leaves it exactly as it was, like Shelly devices. The WS2805s latch their last frame and hold it while powered, so the firmware only has to avoid disturbing them. MCUboot and the app drive the data line low from the first instructions after a reset (`devices/xiao-ws2805-light/boot.overlay`), so it doesn't float during MCUboot's slot swap. The app doesn't blank the strip at boot. The light's state and its Matter attributes are kept in retained RAM, and after a warm reset the light carries on from there: the first frame repeats what is on show, and the startup attributes (`StartUpOnOff`, `StartUpCurrentLevel`, `StartUpColorTemperatureMireds`) don't apply, since they are for power-up. After 3 quick resets in a row (each with less than 30 s of uptime, so a crash loop) the light starts dark as after a power cut, until the firmware stays up (`CONFIG_ZEPHOME_LIGHT_RETAIN_*`).
- Identify breathes; the trigger effects (blink, breathe, okay, channel change) are supported.

## XIAO nRF52840 notes

**Flash layout.** MCUboot replaces the stock UF2 bootloader, and the unused SoftDevice area is reclaimed (`app/boards/xiao_ble_partitions.dtsi`):

| Where | What | Size |
| --- | --- | --- |
| internal 0x00000 | MCUboot | 28 KiB |
| internal 0x07000 | application (image-0) | 960 KiB |
| internal 0xf7000 | reserved for Matter factory data | 4 KiB |
| internal 0xf8000 | settings (Matter fabrics, light state) | 32 KiB |
| QSPI 0x000000 | update download slot (image-1) | 960 KiB |
| RAM 0x2003fc00 | retained light state, not cleared by warm resets | 1 KiB |

The light uses about 782 KiB (82 %) of the application slot.

**Flashing over SWD.** A Raspberry Pi Pico works as the probe: flash it with Raspberry Pi's `debugprobe_on_pico.uf2`, then wire Pico GP2 to SWCLK, GP3 to SWDIO and GND to GND. The SWD pads are on the back of the XIAO (solder wires or a header). Power the XIAO from its own USB. `just flash` uses pyOCD from the SDK toolchain.

The first time, `just flash xiao-ws2805-light erase` erases the whole chip, which removes the UF2 bootloader. After that, plain `just flash xiao-ws2805-light` keeps the Matter pairing. pyOCD also writes `UICR.APPROTECT` so newer nRF52840 revisions keep the debug port open; if a chip still reports APPROTECT, pyOCD unlocks it with a mass erase, which removes the pairing.

To go back to UF2, flash Seeed's/Adafruit's XIAO nRF52840 bootloader hex over SWD.

**OTA updates.** The device is a Matter OTA Requestor. An update is downloaded over Thread into the QSPI slot while the light keeps running; MCUboot checks the signature on reboot, swaps it in and reverts if the new image does not confirm itself. The light holds its output through all of it.

1. Raise the version in `app/VERSION`. Devices only take a higher version.
2. `just build xiao-ws2805-light` writes `build/xiao-ws2805-light/matter.ota`.
3. Home Assistant: in the Matter Server app's configuration, turn on `enable_test_net_dcl`, then upload `matter.ota` in the Matter Server's web UI. The device's firmware update entity offers it; install it from there.

Apple Home only installs updates published to the CSA's DCL for certified products, so it does not update this device. Updating it from Home Assistant is fine while it is in both.

Images must be signed with `keys/mcuboot-ecdsa-p256.pem`. Without that key, a device only takes new firmware over SWD.

OTA updates only the application, never MCUboot. A device whose MCUboot predates the retained RAM area and the boot pin hold needs one `just flash` over SWD to get them; until then, the data line floats while the old MCUboot runs and it may overwrite the retained area, so a reboot can still blank the light.

**Commissioning.** The device has no factory data yet, so it uses the SDK's test credentials (vendor ID `0xFFF1`, product ID `0x8000`, passcode `20202021`, discriminator `3840`) and test attestation certificate. The QR and manual codes are printed on the USB console at boot, and Bluetooth LE commissioning stays open for 60 minutes after each boot until the device is commissioned. Home Assistant's Matter Server needs `enable_test_net_dcl` to accept the test certificate; Apple Home shows an "Uncertified Accessory" warning. `matter device factoryreset` on the USB console erases the pairing.

## Licenses

Application code is Apache-2.0. Files derived from Nordic's samples (the ZAP/IDL models, `app/Kconfig`, `chip_project_config.h`) are under LicenseRef-Nordic-5-Clause, see `LICENSE.nordic`.
