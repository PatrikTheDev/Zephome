# Pixel2 controller

A slim 2-output controller for addressable LED strips, carrying a Seeed XIAO that runs Zephome. It measures the strips' current, so the firmware can count the pixels and limit power from real readings.

![Top view](docs/pixel2-top.png)

**Status: designed, not built.** ERC and DRC report no errors, but no board has been made or tested. The firmware does not support the board yet.

| | |
| --- | --- |
| Input | 5–24 V, the strips' own voltage. Reverse-polarity protected (Q1) |
| Outputs | 2 strips, `V+ D G` each, 6 A in total, one fuse each |
| Sensing | INA226 at I2C address 0x40, 10 mΩ shunt: ±8.19 A, 0.25 mA steps, and the supply voltage |
| Data | 5 V levels from one 74AHCT1G125 per strip, 33 Ω in series |
| Input header | `5V IN G`, 2.54 mm, for a button or a sensor. The 5 V passes 100 Ω, so use it for small loads such as a PIR |
| Board | 63.2 × 32 mm, 2 layers, 1 oz copper, parts on one side, 2 × M2 holes |

## Wiring

- **Far-end injection:** run its V+ from the strip's own `V+` terminal, together with the pigtail's V+. Taken straight from the supply, that current is not measured. Its ground can go straight to the supply.
- **Power supply:** `PWR IN`, next to the XIAO. The strips are at the opposite end.
- **Strips with a backup data wire (BI):** put it in `D` together with DI. Strips that need a clock wire (APA102, SK9822) are not supported.
- **Data pigtail only:** the board also runs from a strip's `V+` and `G`, with `PWR IN` empty. That strip's fuse must be fitted. There is no current sensing then, and Q1 does not protect against reverse polarity on this path.
- **Large 5 V strips:** 6 A is only 30 W at 5 V. Feed the rest from the supply through its own fuses, and unplug that feed while the pixels are being counted.

## Build options

- **XIAO:** the same holes take low pin headers (about 2.5 mm under the XIAO) or female headers (socketed, about 8.5 mm).
- **Fuses:** fit a Keystone 3568 holder with a mini blade fuse, or solder a 2410 SMD fuse (Littelfuse 0451005.MRL) onto the pads between the holder's holes. Size the fuse for the thinnest wire on that output, 5 A at most.
- **Button header:** fit a pin header, a socket or a JST-XH connector (2.5 mm pitch, should fit the same holes), or solder wires in. For a button, use `IN` and `G`. A sensor's output must not exceed 3.3 V.
- **One strip:** leave out F2 and J3.

Put a nylon screw, not metal, in the hole next to the XIAO: it is beside the antenna.

## Screw terminals

| Ref | Terminal | Alternative | Hole | Wire |
| --- | --- | --- | --- | --- |
| J1 (power) | DEGSON DG128-5.0-02P-14-00Z(H), TME `DG128-5.0-02P14` | KF128-5.0-2P (LCSC C474950) | 1.4 mm | up to 2.5 mm² |
| J2, J3 (strips) | DEGSON DG381-3.5-03P-14-00A(H), TME `DG381-3.5-03P-14` | DB125-3.5-3P-GN-S (LCSC C466971) | 1.3 mm | up to 1.0 mm² |

The footprints follow DEGSON's customer drawings 200104821 (DG128) and 200029229 (DG381). The alternatives' drawings show the same pitch, matching pins and nearly the same bodies. All wires enter from the board edge.

DEGSON rates the DG381 for 0.5–1.0 mm² wire (TME's listing says 1.5 mm²). If a `V+` terminal takes both the pigtail and an injection wire, both have to fit in it, for example 2 × 0.5 mm².

## XIAO pin map

| XIAO | Function | Notes |
| --- | --- | --- |
| D10 | Strip 1 data | 10 kΩ pull-down |
| D3 | Strip 2 data | 10 kΩ pull-down |
| D1 | Button / sensor | Needs the internal pull-up. 1 kΩ in series, 10 nF, ESD diode |
| D2 | INA226 alert | Active low, 10 kΩ pull-up |
| D4 / D5 | SDA / SCL | 4.7 kΩ pull-ups |
| D8, D9 | Not connected | Clock pins for the nRF SPI controllers, which toggle them |
| D0, D6, D7 | Not connected | |

**nRF52840:** each strip needs one SPI controller and a clock pin. **ESP32:** use the RMT peripheral instead, which needs no clock pin. The data pins avoid D0, D8 and D9, which are boot-strapping pins on the ESP32-C3.

While the XIAO resets, R14 and R15 hold the buffers' inputs low, so they keep driving the strips' data lines low and the strips hold their last frame.

SWD: three plated holes under the XIAO line up with the nRF52840's and nRF54L15's SWDIO, SWCLK and RST pads. Use pogo pins or solder through.

## Checks

`gen/build.sh` runs ERC, DRC, a check that the high-current copper is in one piece, and (with numpy) a simulation of 6 A through the copper. The simulation finds about 250 mW lost in the board copper. At 6 A the shunt adds 0.36 W and Q1 roughly 0.5–0.7 W. Temperatures have not been measured.

## Ordering

Upload `fab/pixel2-gerbers.zip`: 2 layers, 1.6 mm, 1 oz copper. For assembly (top side only) add `fab/pixel2-bom-jlcpcb.csv` and `fab/pixel2-cpl-jlcpcb.csv`.

- **Check every part's rotation in JLCPCB's preview**, above all U1–U4, Q1, C1 and the diodes. Most rotations have not been confirmed there.
- **Check stock** for the INA226 (C49851). JLCPCB's assembly stock was low when this was designed.

You solder the terminals, the fuses and the XIAO. `fab/pixel2-bom-full.csv` lists every part.

## Editing the design

The schematic and board are generated. Edit `gen/design.py` (parts and nets) and `gen/gen_pcb.py` (placement, copper, hand-routed tracks), not the KiCad files, then:

```sh
gen/build.sh            # library, schematic, board, autorouting, ERC, DRC, copper checks
python3 gen/fab.py      # manufacturing files into fab/
```
