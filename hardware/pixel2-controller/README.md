# Pixel2 controller rev 0.3

A slim 2-output controller for addressable LED strips, carrying a Seeed XIAO that runs Zephome. It measures the strips' current, so the firmware can count the pixels and limit power from real readings.

![Top view](docs/pixel2-top.png)

**Status: designed, not built.** ERC and DRC report no errors, but no board has been made or tested. The firmware does not support the board yet.

| | |
| --- | --- |
| Input | Regulated 5 V or 6–24 V, matching the strips. Set JP1 before applying power. |
| Outputs | 2 strips, `V+ D G` each, 6 A in total, one fuse each |
| Sensing | INA238 at 0x40, 10 mΩ shunt, ±16.384 A range with 0.5 mA steps, plus bus voltage |
| Data | 5 V levels from one 74AHCT1G125 per strip, 33 Ω in series |
| Sensor port | Marked `SENSOR`, pins `5V IN G`, 2.54 mm, for a sensor or a button. `IN` accepts 0–5 V. The 5 V passes 100 Ω, so use it for small loads such as a PIR |
| Board | 69.5 × 35.5 mm, 2 layers, 1 oz copper, parts on one side, 2 × M2 holes |

## Set the jumpers before powering up

Disconnect all supplies and USB before moving either shunt. With the component side up and PWR IN on the left, the square pad is pin 1. Use 2.54 mm headers and shunts rated for at least 1 A.

| Header | Setting | Use |
| --- | --- | --- |
| JP1, three pins | 2–3, right pair, BUCK | 6–24 V input, including 12 V and 24 V |
| JP1 | 1–2, left pair, 5V ONLY | Regulated 5 V input only. Bypasses the buck for logic power |
| JP2, two pins | Closed, RUN | Standalone operation with USB disconnected |
| JP2 | Open, USB | USB powers the XIAO. J1 can still power the strips and buffers |

**Never apply more than 5 V nominal with JP1 on 1–2.** That setting connects the protected input to the logic rail through F4, a 1 A fast fuse. If a higher voltage is applied anyway, D6 (SMF5.0A) clamps the logic rail and F4 opens within microseconds. The rail can still reach about 9 V for that moment, so this limits the damage and does not guarantee that every part survives. Afterwards the logic rail is dead in the 1–2 position until F4 (0603, next to JP1) is replaced; the 2–3 position still works. The buck still runs unloaded and keeps its output capacitors and feedback connected. With JP1 open, logic power is disconnected but the strip terminals can still be live.

**Remove JP2 before plugging in USB.** D4 blocks USB power flowing back into Pixel2. The [XIAO nRF52840 schematic](https://files.seeedstudio.com/wiki/XIAO-BLE/Res/260828_XIAO_nRF52840.pdf) connects its 5 V pin directly to USB VBUS, so D4 alone allows current toward the host. JP2 disconnects that feed. Grounds remain common. With USB alone, leave strip data pins low.

## Wiring

- **Far-end injection:** run its V+ from the strip's own `V+` terminal, together with the pigtail's V+. Taken straight from the supply, that current is not measured. Its ground can go straight to the supply.
- **Power supply:** `PWR IN`, next to the XIAO. The strips are at the opposite end.
- **Strips with a backup data wire (BI):** follow the strip manufacturer’s diagram for BI. Connect DI to `D`. Strips that need a clock wire (APA102, SK9822) are not supported.
- **Data pigtail only:** the board also runs from a strip's `V+` and `G`, with `PWR IN` empty. That strip's fuse must be fitted. **This energizes J1** through Q1/Q2 and F3. Leave J1 isolated. This feed bypasses the input fuse and reverse-polarity protection, and strip current cannot be measured. Use a separately fused source and set JP1 for its voltage.
- **Large 5 V strips:** 6 A is only 30 W at 5 V. For larger installations, split V+ into separately fused sections with a common ground. External sections bypass sensing and power limiting. Do not parallel independent supplies through the strip.

## Protection and current sensing

- F3 is a soldered 10 A slow-blow (time-lag) fuse ahead of the parallel AO4485s, a [JDT JFC2410-2100TS](https://jlcpcb.com/partdetail/Shenzhen_JDTFuse-JFC24102100TS/C136391). A Littelfuse 0452010.MRL fits the same pads. It carries the strip and controller current, and is there for a sustained overload, such as firmware driving far more current than the board is built for. Its melting I²t is about 130 A²s against about 25 A²s for a 5 A mini blade fuse, so a shorted strip opens the replaceable output fuse and leaves F3 intact. The 10 A rating allows margin above 6 A plus controller load. Check the [fuse derating guide](https://www.littelfuse.com/assetdocs/fuseology-selection-guide?assetguid=e0a12d55-c89a-4e06-94e0-9fe3281f889f) for enclosure temperature and the available DC fault current against the fuse interrupt rating.
- F3 protects against sufficiently large faults, and slowly: at 20 A it may take up to 60 s to open. A sustained 9–10 A overload can leave all three fuses intact. Keep the strips at 6 A total or less. Use a supply with suitable current limiting and protect the input wiring at the source. Never bridge a blown fuse.
- C1 is a [Panasonic EEUFR1H471](https://industrial.panasonic.com/ww/products/pt/aluminum-cap-lead/models/EEUFR1H471), 470 µF 50 V, rated 2.26 A RMS at 100 kHz. Fit positive to the square pad. Allow space for a 12.5 mm diameter, 20 mm nominal height can plus tolerances. D1 is an SMCJ24A. Provide local strip capacitance per the strip manufacturer, especially at the end of long cables.
- C2, C3 and C13 each use 10 µF 100 V X7R. The [TDK curve](https://product.tdk.com/system/files/dam/doc/product/capacitor/ceramic/mlcc/charasheet/c3225x7r2a106k250ac_211104.pdf) suggests about 15–16 µF total at 25 V bias. Any substitute must retain at least 4.7 µF across the bank at operating voltage and temperature per the [LMR38010 datasheet](https://www.ti.com/lit/ds/symlink/lmr38010.pdf). C11 and C12 bypass the individual data buffers.
- Use the [85 V INA238](https://www.ti.com/lit/ds/symlink/ina238.pdf) register map. Rev 0.1 used the INA226. With ADCRANGE=0, 5 µV per raw shunt count gives 0.5 mA per count. For a 0.5 mA current LSB write SHUNT_CAL=4096. ADCRANGE=1 provides 0.125 mA per raw count for low-current measurements only and clips above 4.096 A. Restore the wide range before increasing load.

## Build options

- **XIAO:** the same holes take low pin headers (about 2.5 mm under the XIAO) or female headers (socketed, about 8.5 mm).
- **Output fuses F1 and F2:** fit a Keystone 3568 holder with a mini blade fuse, or solder a 2410 SMD fuse (Littelfuse 0451005.MRL) onto the pads between the holder's holes. Size the fuse for the thinnest wire on that output, 5 A at most.
- **Sensor port (`SENSOR`):** fit a pin header, a socket or a JST-XH connector (2.5 mm pitch, should fit the same holes), or solder wires in. For a button, use `IN` and `G`. A sensor's output may be 3.3 V or 5 V: above 3.3 V, D7 passes the excess into the 3.3 V rail through R12, about 0.6 mA at 5 V. Do not connect anything higher than 5 V.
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
| D1 | Sensor port `IN` | Needs the internal pull-up. 2.2 kΩ in series, 10 nF, ESD diode, Schottky clamp to 3.3 V |
| D2 | INA238 alert | Active low, 10 kΩ pull-up |
| D4 / D5 | SDA / SCL | 4.7 kΩ pull-ups |
| D8, D9 | Not connected | Clock pins for the nRF SPI controllers, which toggle them |
| D0, D6, D7 | Not connected | |

**nRF52840:** each strip needs one SPI controller and a clock pin. **ESP32:** use the RMT peripheral instead, which needs no clock pin. The data pins avoid D0, D8 and D9, which are boot-strapping pins on the ESP32-C3.

While the XIAO resets, R14 and R15 hold the buffers' inputs low, so they keep driving the strips' data lines low and the strips hold their last frame.

SWD: three plated holes under the XIAO line up with the nRF52840's and nRF54L15's SWDIO, SWCLK and RST pads. Use pogo pins or solder through.

## Checks

KiCad ERC, DRC and schematic parity pass on the supplied board. The generator checks power zone continuity and rejects routing vias drilled into SMD pads. U1 has intentional thermal holes in its exposed pad.

The DC copper model estimates 242 mW for 3 A per blade fuse, 260–264 mW for the two 5 A / 1 A splits, and 671 mW for the 5 A + 5 A overload case. It models the selected fuse contacts and assumes equal FET sharing. It excludes component, connector and cable losses. At 6 A RS1 adds 0.36 W, and the pair of MOSFETs adds about 0.36 W at 20 mΩ each. At 10 A those estimates each rise to 1 W, before temperature effects and controller draw.

Before deployment, test the assembled board with a current-limited supply. Verify JP1 voltages without the XIAO fitted, check with a scope that C4 keeps the ringing at U1's VIN pin small, confirm JP2 open leaves the XIAO 5 V pin isolated, and test 5 V operation under full load and radio bursts. Check buffer VCC stays within 4.5–5.5 V. Scope VIN and the logic rail at 24 V with representative cables and load steps. Check C1 ripple and enclosure temperatures at the intended load, including the fuses, Q1/Q2, RS1 and terminals. The 10 A simulation does not establish a continuous thermal rating.

## Ordering

Upload `fab/pixel2-gerbers.zip`: 2 layers, 1.6 mm, 1 oz copper. For assembly (top side only) add `fab/pixel2-bom-jlcpcb.csv` and `fab/pixel2-cpl-jlcpcb.csv`.

- **Check every part's rotation in JLCPCB's preview**, above all U1–U4, Q1, Q2 and the diodes. D6 and D7 must have their cathode bands on pad 1: D6 towards the board's left edge, D7 towards the left edge too. Most rotations have not been confirmed there.
- **Check stock** for the 1 A fuse F4 (prosemi 0603FA-1HF, C2838884), which had about 1,300 in stock in December 2026, and for INA238AIDGSR (C2868250). The same DGS part in alternate reel packaging is INA238AIDGST (C4370984). Verify availability and orientation in the assembler preview.

You solder C1, both jumper headers, the terminals, the sensor port header, the output fuses or holders and the XIAO headers. F3 and U1 are in the assembly files even if their bodies are missing from the 3D view. `fab/pixel2-bom-full.csv` lists every part.

## Editing the design

The schematic and board are generated. Edit `gen/design.py` (parts and nets) and `gen/gen_pcb.py` (placement, copper, hand-routed tracks), not the KiCad files, then:

```sh
gen/build.sh            # library, schematic, board, autorouting, ERC, DRC, copper checks
python3 gen/fab.py      # manufacturing files into fab/
```

Set `NUMPY_DIR` to a directory with NumPy for KiCad Python to include the default copper simulation. To check a specific split, run KiCad Python with `gen/check_current.py pixel2.kicad_pcb 5 1 blade` or replace `blade` with `2410`. Freerouting can produce different layouts on later runs. Check all reports before exporting.
