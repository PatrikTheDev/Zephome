# Zephome

Modular Matter firmware on Zephyr (nRF Connect SDK), for Matter over Thread/Wi-Fi devices built from small XIAO boards. Device functions such as lights, relays and sensors are configured per device through devicetree and Kconfig, in the spirit of ESPHome.

The app in `app/` is a Matter node for the Seeed XIAO nRF52840, based on Nordic's Matter template sample from NCS v3.4.3. Built without a device it is a bare node (root endpoint only). Each directory in `devices/` turns it into a product:

| Device | What |
| --- | --- |
| `xiao-ws2805-light` | WS2805 addressable RGB + CCT strip, driven directly by the XIAO |
| `xiao-pwm5-rgbcct`, `-rgbw`, `-rgb`, `-cct`, `-dual-cct` | Analog LED strips on the [PWM5 controller](hardware/pwm5-controller/README.md): see [PWM5 devices](#pwm5-devices) |

## Setup (macOS)

```sh
brew install --cask nrfutil
just setup        # installs sdk-manager, then NCS v3.4.3 and its toolchain into /opt/nordic/ncs
```

`just setup` also fetches Zephyr's STM32 HAL (only its STM32F0 part, about 150 MB) into the SDK's `modules/hal/stm32`, at the revision the SDK's Zephyr pins. The PWM5 coprocessor firmware needs it, and nRF Connect SDK doesn't ship it.

Set `ZEPHOME_NCS_DIR` to use an SDK checkout elsewhere.

## Usage

```sh
just keygen                    # once: MCUboot signing key in keys/ (not in git, back it up)
just build xiao-ws2805-light   # MCUboot + signed firmware in build/xiao-ws2805-light, and matter.ota
just flash xiao-ws2805-light   # flash over SWD (add "erase" the first time, see below)
just size xiao-ws2805-light    # ROM/RAM report
just monitor                   # USB serial console, exit with Ctrl-A Ctrl-X
just zap-gui xiao-ws2805-light # edit the device's Matter data model
just test                      # host unit tests (light colour model and transitions, PWM5 protocol and logic)
just shell                     # shell with the pinned toolchain on PATH
```

Leave out the device name for the bare node in `build/zephome`. `just build <device> always` forces a pristine rebuild.

The `.zap` files find the Matter SDK through `$ZEPHYR_BASE`, which the justfile exports. Set it yourself when running ZAP tools outside `just`.

## Layout

| Path | What |
| --- | --- |
| `app/` | The Matter application: init, the bare node's data model |
| `devices/<name>/` | A device: `device.conf` (Kconfig), `device.overlay` (devicetree), `device.zap` (Matter data model), optional `boot.overlay` (devicetree for MCUboot and the app, such as pins held low from reset), optional `coprocessor` (names the firmware in `coprocessor/` the device carries) |
| `drivers/`, `dts/bindings/` | Zephyr drivers and bindings (the repo root is a Zephyr module) |
| `drivers/pwm5/` | PWM5 controller driver: link to the coprocessor, load limiter, coprocessor programmer |
| `coprocessor/pwm5/`, `boards/zephome/pwm5_copro/` | Firmware for the PWM5 controller's STM32F030 (a second, small Zephyr application) and its board definition |
| `lib/pwm5_proto/` | The wire protocol between the two, one C source compiled into both |
| `lib/boot_hold/` | Drives `zephome,boot-hold-low` pins low from the first instructions after a reset (MCUboot and the app) |
| `lib/light/` | Light engine: colour model, transitions, one output thread per light, outputs (LED strip, PWM5). No Matter dependency |
| `matter/light/` | Binds each light to its Matter endpoint (Extended Color Light or Color Temperature Light) |
| `tests/` | Host tests, built with the system C and C++ compilers |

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

## PWM5 devices

A XIAO nRF52840 in the socket of a [PWM5 controller](hardware/pwm5-controller/README.md), driving analog LED strips on its five outputs (the R, G, B, W1, W2 terminals).

**Nothing in this section has run on hardware yet.** Both firmwares build and the logic that can run on a computer is covered by `just test`, but timer setup, ADC readings, the coprocessor programming sequence and every current figure are unproven until a board is on the bench. Start with the [bring-up checklist](#bring-up-checklist).

| Device | Strip | Matter | Terminals |
| --- | --- | --- | --- |
| `xiao-pwm5-rgbcct` | RGB + CCT | Extended Color Light | V+ R G B W1 (cold) W2 (warm) |
| `xiao-pwm5-rgbw` | RGBW | Extended Color Light | V+ R G B W1 (white) |
| `xiao-pwm5-rgb` | RGB | Extended Color Light | V+ R G B |
| `xiao-pwm5-cct` | CCT | Color Temperature Light | W1 (cold) W2 (warm) V+ |
| `xiao-pwm5-dual-cct` | Two CCT strips | Two Color Temperature Lights (endpoints 1 and 2) | A: V+ R (cold) G (warm); B: W1 (cold) W2 (warm) V+ |

Each has its own Matter product ID (`0x8001` to `0x8005`), so an OTA image only goes to devices of its type. Any other arrangement is a new directory in `devices/`: the light nodes say which terminal each channel is on (`outputs`).

`just build xiao-pwm5-cct` builds the coprocessor firmware (`build/coprocessor-pwm5`), then MCUboot and the application with that firmware inside it. `just flash` and the commissioning steps are those of the [XIAO nRF52840](#xiao-nrf52840-notes).

### Board revision

The firmware supports PWM5 rev 0.1 (the boards made so far) and rev 0.3. The controller node's `board-revision` property says which one a device is built for. It defaults to `"0.1"`, set in `devices/pwm5.dtsi`. For a rev 0.3 board, add one line to the device's `device.overlay`:

```dts
&pwm5 {
	board-revision = "0.3";
};
```

The coprocessor firmware is the same image for both. The driver sends the revision with the configuration, and until it arrives the coprocessor only touches what rev 0.1 has. **The property must match the board**: the two scale current and input voltage differently, and a rev 0.3 board built as `"0.1"` never clears its hardware trip.

| | Rev 0.1 | Rev 0.3 |
| --- | --- | --- |
| Current readings | 0.23 V/A, single-ended: telemetry only, see [Current measurement](#current-measurement) | 0.2 V/A, differential: expected to be accurate, not measured yet |
| Coprocessor overcurrent trips | Off by default; leave them off | On by default: 10 A average per output, 12 A total, for 50 ms |
| Hardware overcurrent trip | None | About 11.3 A instantaneous per output; switches all outputs off in microseconds and latches |
| Input voltage divider | ÷ 11 | ÷ 19 |
| Thermistors | One | Three (beside the B, R and W2 MOSFETs); the hottest one throttles |
| USB | Don't connect USB and the LED supply at the same time with the XIAO nRF52840 | Remove the RUN jumper (JP1) before plugging USB into the XIAO |

On rev 0.3 the coprocessor resets the hardware trip's latch once after power-on, because it can latch falsely while the supply rises. After a real trip it reports the fault (`pwm5 status` shows "hardware overcurrent trip"), holds every output at zero, and resets the latch only when the fault is cleared: by switching the light off and on, or with `pwm5 clear`. It never retries on its own. On rev 0.1 the two extra pins are left untouched.

Nothing on rev 0.3 has been built or measured, and that includes this firmware's handling of it.

### How it fits together

```
Matter endpoint -> light engine -> PWM5 driver -> UART -> STM32F030 -> 5 PWM outputs
   (per light)     (per light)     (limiter)     115200    (coprocessor)
```

- **The XIAO** runs the same colour model, transitions and effects as the WS2805 light, once per light. Every frame (100 a second while something moves) it sends five 16-bit linear duties.
- **The coprocessor** generates the PWM at 25 kHz. It reaches each frame's duties in a straight line over one frame period, so the frames join into one continuous motion.
- **Resolution.** The timer resolves 1920 steps per period. The coprocessor carries each period's rounding error into the next (a sigma-delta), so the average over a few periods follows the full 16-bit duty. Fades move in steps far too fine to see, and the alternation between two neighbouring steps is one part in 1920 at kilohertz rates.
- **Minimum pulse.** A MOSFET doesn't switch cleanly for a pulse of a few tens of nanoseconds. Below `min-pulse-ns` (250 ns by default, to be measured) the coprocessor sends pulses of exactly that width on a share of the periods, which keeps the average right down to off.
- **Lowest level.** With that resolution the lowest Matter level can be much dimmer than on the WS2805: the PWM5 devices set `min-brightness-permille = <1>` (0.1 % of full output).

### Reboots and updates

- **The light holds through XIAO reboots.** The coprocessor keeps its outputs on its own, so an update, a crash or pulling the XIAO out of its socket changes nothing on the strip. After a warm reset the XIAO's light engine continues from retained RAM, as on the WS2805 light, and its first frame repeats what the coprocessor is already showing.
- **Plugging the XIAO back in is a power-up for it.** The light then restarts as after a power cut (`StartUpOnOff`), from whatever the coprocessor was holding.
- **The coprocessor's firmware travels inside the XIAO's.** It is embedded in the application image, so it is covered by the MCUboot signature and arrives with a Matter OTA update. There is no separate file to manage.
- **When it is programmed.** Every time the link comes up, the driver asks the coprocessor for the CRC of its flash and compares it with the image it carries. If they differ, or nothing answers, it programs the coprocessor: BOOT0 high, a reset, the STM32's ROM bootloader on the same UART, then a reset into the new firmware and the CRC check again. This is how a blank board gets its firmware too.
- **The lights go dark while it is programmed**, for an estimated 3 to 4 seconds, and then return to what they showed. This only happens on the first boot after an update that changed the coprocessor firmware. An update that only changes the XIAO's side leaves the coprocessor alone and the light doesn't blink.
- **It can't be bricked from the XIAO.** The ROM bootloader is in the chip's mask ROM and BOOT0 is on a XIAO pin, so a failed or interrupted programming run is simply repeated (three attempts per boot, then every 10 s the link is retried without programming). If MCUboot reverts an update, the old application programs its own coprocessor firmware back.
- **The coprocessor's own crashes.** It has a watchdog (about 1 s). After a watchdog reset it restores its outputs and configuration from RAM that the reset doesn't clear, so a crash is a blink of a few milliseconds. After power-on or a reset from the XIAO it starts dark.

### Tell it what is connected

The driver's limiter works from a model, like the WS2805 light's: it does not use the board's current measurement (see [Current measurement](#current-measurement)). So the controller node in the device's overlay needs the real figures:

```dts
&pwm5 {
	output-current-ma = <0 0 0 4000 4000>;   /* R G B W1 W2 at 100 % duty */
	max-total-current-ma = <10000>;
	max-output-current-ma = <8000>;
	max-ripple-current-ma = <3500>;
};
```

- **`output-current-ma`** is the current of the LEDs on each terminal at full duty. **The values in the device overlays are placeholders.** Measure each output with a meter in the supply line (`pwm5 raw 0 0 0 65535 0` and so on), or use the strip's rated watts per channel divided by the supply voltage.
- **`max-total-current-ma`** limits the total average current: the supply, the fuse and the board (10 A).
- **`max-output-current-ma`** limits one output's RMS current, its load current × √duty, which is what heats the MOSFET, the shunt and the copper. The board is designed for 10 A; the default is 8 A until one has been measured at full load.
- **`max-ripple-current-ma`** limits the ripple current in the input capacitors: the sum of the fitted capacitors' ripple ratings. The default of 3500 is two Panasonic EEUFR1V471B (1.79 A each), as fitted on rev 0.1; lower it to 1790 if only one is fitted. The two polymers specified for rev 0.3 are rated for 8200, which you have to set yourself. See [Bulk capacitors](hardware/pwm5-controller/README.md#bulk-capacitors-c1-c32).

When a request would exceed a limit, all outputs are scaled down together, so every light on the board keeps its colour. `light status` shows the scale and the estimated current.

**The ripple limit can hold a light back in the middle of its range.** One output's ripple is its load × √(duty × (1 − duty)): none at 0 % and 100 %, most at 50 %. A single 8 A output against 3.5 A of capacitors is held at 26 % duty until the request passes 74 %, where it fits again. If that bites, split the load over more outputs, fit more or better capacitors, or lower the load.

### Switching layout

The capacitor ripple is why the outputs don't all switch on together. The coprocessor has three timers on one clock: R and W1 share one, G and B the second, W2 has the third. Each timer's period can start at its own point of the 40 µs frame (`phase-gb-permille`, `phase-w2-permille`), and each output is either lead-aligned (on from its timer's period start) or trail-aligned (on until its period end, `trail-outputs`).

Two outputs on one timer, one lead and one trail, never overlap while their duties add up to 100 % or less. That is exactly a CCT pair, which the colour model keeps at 100 % together: two 5 A whites then ripple like one 5 A output (2.5 A at worst) instead of one 10 A output (5 A).

| Device | Layout around the period |
| --- | --- |
| `-cct` | W2 (warm) from 0, W1 (cold) up to the end |
| `-dual-cct` | A cold from 0, A warm up to ½, B warm from ½, B cold up to the end |
| `-rgbcct` | Red and warm white from 0, cold white up to the end, green up to ½, blue from ½ |
| `-rgbw` | Red from 0, white up to the end, green up to ½, blue from ½ |
| `-rgb` | Red from 0, green up to ⅔, blue from ⅔ |

The limiter knows the layout, so its ripple estimate takes the staggering into account.

### Protection in the coprocessor

Independent of the XIAO:

- **Temperature.** From `throttle-temperature-c` (80 °C at the NTC beside the MOSFETs) the outputs scale down, reaching zero at `off-temperature-c` (100 °C), which latches a fault.
- **Overcurrent trip**, per output and total, on the measured currents (`trip-output-current-ma`, `trip-total-current-ma`). **Off by default on rev 0.1**, where the measurement can't be trusted, so there a shorted output is only stopped by the fuse. On by default on rev 0.3, which also has a hardware trip: see [Board revision](#board-revision).
- **Latched faults** hold every output off and blink the status LED fast. Switching the light off and on again clears them (`pwm5 clear` does too).

### Current measurement

`pwm5 status` shows each output's measured current, the input voltage and the board temperature. **On rev 0.1, don't rely on the currents.** A design review modelled the board's ground copper and predicts that the shunt amplifiers' ground reference moves with the load: 5 A on one output could read as 8 A, and idle outputs could read amperes. That is a simulation, and measuring it is the first bring-up step. The firmware removes the amplifiers' zero offset (learnt while all outputs are off), which does not fix a reference that moves under load. Rev 0.3 measures each shunt differentially to fix this.

### Bring-up checklist

With a current-limited bench supply. On rev 0.1, **don't connect USB and the LED supply at the same time with the XIAO nRF52840**: the board's 5 V reaches the computer's USB port through D3. On rev 0.3, remove the RUN jumper (JP1) before plugging USB in. The steps are written for rev 0.1; step 4 is what rev 0.3 is meant to pass.

1. **Link and programming.** Flash the XIAO, watch the console: the driver should program the coprocessor on the first boot (`Coprocessor programmed in … ms`) and then report it up. `pwm5 status` shows the link, input voltage and temperature. The status LED on the board blinks once a second.
2. **Outputs.** With a scope or a small load: `pwm5 raw 6554 0 0 0 0` should give 10 % duty at 25 kHz on R, and so on per output. `pwm5 auto` returns control to the lights.
3. **Minimum pulse.** Find the shortest pulse that still switches the MOSFET cleanly and set `min-pulse-ns`.
4. **Ground-drop error.** Drive one output at a known current and compare `pwm5 status` on that output and on the idle ones with a meter. This decides whether the trips can be enabled.
5. **Loads.** Measure each output's current at 100 % and set `output-current-ma`.
6. **Heat.** Step the current up while watching `pwm5 status` and the capacitors' temperature, then raise `max-output-current-ma` if the board allows.
7. **Hold through resets.** With the light on: the XIAO's reset button, an OTA update, and pulling the XIAO out. The strip should not change.

Shell commands: `pwm5 status`, `pwm5 raw <R> <G> <B> <W1> <W2>` (0–65535, no limiter), `pwm5 auto`, `pwm5 flash` (program the coprocessor again), `pwm5 clear`, and `light select <n>` to point the `light` commands at the second light.

### Protocol

Request and response frames over 115200 8N1, COBS-framed with a CRC-16, the XIAO as master: hello (with the flash CRC), set output, configuration, status, clear faults. `lib/pwm5_proto/include/zephome/pwm5_proto.h` is the reference, and the same source is compiled into both sides, so they can't disagree about a field.

### Data models

The colour temperature data models (`-cct`, `-dual-cct`) are derived from the colour light's with `scripts/zap-variant.py`, which drops hue, saturation and xy. They open in `just zap-gui <device>` like any other.

## XIAO nRF52840 notes

**Flash layout.** MCUboot replaces the stock UF2 bootloader, and the unused SoftDevice area is reclaimed (`app/boards/xiao_ble_partitions.dtsi`):

| Where | What | Size |
| --- | --- | --- |
| internal 0x00000 | MCUboot | 28 KiB |
| internal 0x07000 | application (image-0) | 960 KiB |
| internal 0xf7000 | reserved for Matter factory data | 4 KiB |
| internal 0xf8000 | settings (Matter fabrics, light state) | 32 KiB |
| QSPI 0x000000 | update download slot (image-1) | 960 KiB |
| RAM 0x2003fc00 | retained light state (two lights), not cleared by warm resets | 1 KiB |

The light uses about 782 KiB (82 %) of the application slot.

**Flashing over SWD.** A Raspberry Pi Pico works as the probe: flash it with Raspberry Pi's `debugprobe_on_pico.uf2`, then wire Pico GP2 to SWCLK, GP3 to SWDIO and GND to GND. The SWD pads are on the back of the XIAO (solder wires or a header). Power the XIAO from its own USB. `just flash` uses pyOCD from the SDK toolchain.

The first time, `just flash xiao-ws2805-light erase` erases the whole chip, which removes the UF2 bootloader. After that, plain `just flash xiao-ws2805-light` keeps the Matter pairing. pyOCD also writes `UICR.APPROTECT` so newer nRF52840 revisions keep the debug port open; if a chip still reports APPROTECT, pyOCD unlocks it with a mass erase, which removes the pairing.

To go back to UF2, flash Seeed's/Adafruit's XIAO nRF52840 bootloader hex over SWD.

**OTA updates.** The device is a Matter OTA Requestor. An update is downloaded over Thread into the QSPI slot while the light keeps running; MCUboot checks the signature on reboot, swaps it in and reverts if the new image does not confirm itself. The light holds its output through all of it.

1. Raise the version in `app/VERSION`. Devices only take a higher version.
2. `just build xiao-ws2805-light` writes `build/xiao-ws2805-light/matter.ota`.
3. Home Assistant: in the Matter Server app's configuration, turn on `enable_test_net_dcl`, then upload `matter.ota` in the Matter Server's web UI. The device's firmware update entity offers it; install it from there.

Apple Home only installs updates published to the CSA's DCL for certified products, so it does not update this device. Updating it from Home Assistant is fine while it is in both.

On PWM5 devices the same `matter.ota` carries the coprocessor's firmware: see [Reboots and updates](#reboots-and-updates).

Images must be signed with `keys/mcuboot-ecdsa-p256.pem`. Without that key, a device only takes new firmware over SWD.

OTA updates only the application, never MCUboot. A device whose MCUboot predates the retained RAM area and the boot pin hold needs one `just flash` over SWD to get them; until then, the data line floats while the old MCUboot runs and it may overwrite the retained area, so a reboot can still blank the light.

**Commissioning.** The device has no factory data yet, so it uses the SDK's test credentials (vendor ID `0xFFF1`, product ID `0x8000`, passcode `20202021`, discriminator `3840`) and test attestation certificate. The QR and manual codes are printed on the USB console at boot, and Bluetooth LE commissioning stays open for 60 minutes after each boot until the device is commissioned. Home Assistant's Matter Server needs `enable_test_net_dcl` to accept the test certificate; Apple Home shows an "Uncertified Accessory" warning. `matter device factoryreset` on the USB console erases the pairing.

## Licenses

Application code is Apache-2.0. Files derived from Nordic's samples (the ZAP/IDL models, `app/Kconfig`, `chip_project_config.h`) are under LicenseRef-Nordic-5-Clause, see `LICENSE.nordic`.
