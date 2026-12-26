"""PWM5 controller: single source of truth for parts and connectivity.

Part choices (JLCPCB library tier in brackets; extended parts cost $3 per order each):
- STM32F030C8T6 coprocessor [preferred]: ROM UART bootloader on PA9/PA10 so the XIAO can update it,
  TIM1 + TIM3 for 5 PWM channels, 12-bit ADC for current, voltage and temperature.
- HYG040N04LS1C1 MOSFET [extended]: 40 V, 8 mOhm max at 4.5 V gate drive, 3.3 mm PDFN; no basic part handles 10 A.
- UCC27524A gate drivers [extended]: 5 A drive for fast, clean edges at ~25 kHz from the 5 V rail; TTL inputs.
- LMR38010S buck [extended]: 4.2-80 V in, 1 A, spread spectrum, ceramic output caps, and it keeps regulating
  down to ~5 V in (frequency foldback). The basic XL1509 has a 1.5 V dropout, too much for 5 V strips.
- 10 mOhm 3 W 2512 shunts [extended] + LM324/LM358 [basic] at gain 23: about 0.23 V/A into the ADC.
- SS54 flyback diodes [basic] from each output to V+ clamp the inductive kick of long strip cables.
- SMCJ28A TVS [preferred] after the 15 A blade fuse: surge clamp, and a crowbar that blows the fuse on
  reverse polarity.
- Two 10 mm bulk capacitors (C1, C32) share the PWM ripple current, plus room for a third (C33, not populated).
  Worst case is roughly half the total LED current: about 5 A RMS at 10 A, 50% duty, channels in phase.
- DEGSON DG128-5.0 screw terminals; the footprint also takes KF128-5.0 (LCSC C474950 / C474951).
- B5819W [basic] feeds the XIAO 5V pin from the board, so USB can stay connected; BAT54C [preferred]
  powers the coprocessor/amplifiers from either source.

Both the schematic generator (gen_sch.py) and the PCB generator (gen_pcb.py)
read PARTS from here, so the two can never disagree about a net.

Each part:
  ref, lib_id, value, footprint, nets {pin_number: net}, and optional
  lcsc / mpn / dnp / nc (pins marked no-connect) / block (schematic group).
"""

REVISION = "0.2"  # board revision, shown in the schematic title block

CHANNELS = ["R", "G", "B", "W1", "W2"]

FP_R0603 = "Resistor_SMD:R_0603_1608Metric"
FP_C0603 = "Capacitor_SMD:C_0603_1608Metric"
FP_C1206 = "Capacitor_SMD:C_1206_3216Metric"
FP_R1206 = "Resistor_SMD:R_1206_3216Metric"

# Basic-library passives (no JLCPCB loading fee)
LCSC = {
    "10R": "C22859", "1k": "C21190", "2.2k": "C4190", "4.7k": "C23162", "10k": "C25804",
    "22k": "C31850", "30k": "C22984", "100k": "C25803", "120k": "C25808",
    "100R_1206": "C17901",
    "100n": "C14663", "1u": "C15849", "10n": "C57112", "4.7u": "C19666",
    "10u50": "C13585", "22u25": "C12891",
}

DG128_2P = "DEGSON DG128-5.0-02P-14-00Z(H)"  # TME DG128-5.0-02P14
DG128_3P = "DEGSON DG128-5.0-03P-14-00Z(H)"  # TME DG128-5.0-03P14

PARTS = []


def part(ref, lib_id, value, footprint, nets, block, lcsc=None, mpn=None, dnp=False, nc=(), **extra):
    PARTS.append(dict(ref=ref, lib_id=lib_id, value=value, footprint=footprint,
                      nets={str(k): v for k, v in nets.items()}, block=block,
                      lcsc=lcsc, mpn=mpn, dnp=dnp, nc=[str(p) for p in nc], **extra))


def R(ref, value, a, b, block, fp=FP_R0603, lcsc=None):
    part(ref, "Device:R", value, fp, {1: a, 2: b}, block, lcsc=lcsc or LCSC[value])


def C(ref, value, a, b, block, fp=FP_C0603, lcsc=None, label=None):
    key = label or value
    part(ref, "Device:C", value, fp, {1: a, 2: b}, block, lcsc=lcsc or LCSC[key])


# ---------------------------------------------------------------- power input
B = "Power input"
part("J1", "Connector:Screw_Terminal_01x02", "PWR IN 5-24V", "pwm5:TerminalBlock_DEGSON_DG128-5.0_1x02",
     {1: "VIN_RAW", 2: "GND"}, B, mpn=DG128_2P, tht=True)
part("F1", "Device:Fuse", "15A mini blade", "Fuse:Fuseholder_Blade_Mini_Keystone_3568",
     {1: "VIN_RAW", 2: "VIN"}, B, mpn="Keystone 3568 + ATM 15A", tht=True)
part("D1", "Device:D_Zener", "SMCJ28A", "Diode_SMD:D_SMC",
     {1: "VIN", 2: "GND"}, B, lcsc="C42371538", mpn="SMCJ28A")
# Bulk capacitors: any 10 mm radial part with 5 mm pitch, 35 V. Fit the same type in every position, so they share
# the ripple evenly. Options and ratings are in the README.
for ref, dnp in (("C1", False), ("C32", False), ("C33", True)):
    part(ref, "Device:C_Polarized", "470u 35V", "Capacitor_THT:CP_Radial_D10.0mm_P5.00mm",
         {1: "VIN", 2: "GND"}, B, mpn="Panasonic EEUFR1V471B", dnp=dnp, tht=True)
for i in range(4):
    C(f"C{2 + i}", "10u 50V", "VIN", "GND", B, fp=FP_C1206, label="10u50")
C("C6", "100n", "VIN", "GND", B)
R("R1", "100k", "VIN", "VIN_SENSE", B)
R("R2", "10k", "VIN_SENSE", "GND", B)
C("C7", "100n", "VIN_SENSE", "GND", B)

# ---------------------------------------------------------------- 5 V buck
B = "5V buck"
part("U1", "pwm5:LMR38010", "LMR38010SDDAR", "Package_SO:SOIC-8-1EP_3.9x4.9mm_P1.27mm_EP2.41x3.3mm_ThermalVias",
     {1: "GND", 2: "VIN", 3: "VIN", 4: "BUCK_RT", 5: "BUCK_FB", 7: "BUCK_BOOT", 8: "BUCK_SW", 9: "GND"},
     B, lcsc="C5219310", mpn="LMR38010SDDAR", nc=[6])
C("C8", "10u 50V", "VIN", "GND", B, fp=FP_C1206, label="10u50")
C("C9", "100n", "VIN", "GND", B)
R("R3", "30k", "BUCK_RT", "GND", B)
C("C10", "100n", "BUCK_BOOT", "BUCK_SW", B)
part("L1", "Device:L", "10uH", "pwm5:IND-SMD_L5.0-W5.0", {1: "BUCK_SW", 2: "+5V"}, B,
     lcsc="C84608", mpn="SWPA5040S100MT")
R("R4", "120k", "+5V", "BUCK_FB", B)
R("R5", "30k", "BUCK_FB", "GND", B)
C("C11", "22u 25V", "+5V", "GND", B, fp=FP_C1206, label="22u25")
C("C12", "22u 25V", "+5V", "GND", B, fp=FP_C1206, label="22u25")
R("R6", "2.2k", "+5V", "LED_PWR_A", B)
part("D2", "Device:LED", "red", "LED_SMD:LED_0603_1608Metric", {1: "GND", 2: "LED_PWR_A"}, B, lcsc="C2286")

# ---------------------------------------------------------------- logic supplies
B = "Logic supplies"
part("D3", "Device:D_Schottky", "B5819W", "Diode_SMD:D_SOD-123", {1: "XIAO_5V", 2: "+5V"}, B,
     lcsc="C8598", mpn="B5819W SL")
part("D4", "Diode:BAT54C", "BAT54C", "Package_TO_SOT_SMD:SOT-23", {1: "+5V", 2: "XIAO_5V", 3: "VLOGIC"}, B,
     lcsc="C22466350")
part("U2", "Regulator_Linear:XC6206PxxxMR", "XC6206P332MR", "Package_TO_SOT_SMD:SOT-23-3",
     {1: "GND", 2: "+3V3", 3: "VLOGIC"}, B, lcsc="C5446")
C("C13", "1u", "VLOGIC", "GND", B)
C("C14", "1u", "+3V3", "GND", B)
C("C15", "4.7u", "+3V3", "GND", B)

# ---------------------------------------------------------------- coprocessor
B = "Coprocessor"
mcu = {
    1: "+3V3", 24: "+3V3", 48: "+3V3", 9: "+3V3", 8: "GND", 23: "GND", 47: "GND",
    7: "COPRO_NRST", 44: "COPRO_BOOT0",
    10: "ISENSE_R", 11: "ISENSE_G", 12: "ISENSE_B", 13: "ISENSE_W1", 14: "ISENSE_W2",
    15: "VIN_SENSE", 16: "NTC_SENSE",
    29: "PWM_R", 27: "PWM_G", 28: "PWM_B", 32: "PWM_W1", 40: "PWM_W2",
    30: "COPRO_TX", 31: "XIAO_TX",
    34: "COPRO_SWDIO", 37: "COPRO_SWCLK",
    41: "LED_STAT",
}
mcu_nc = [p for p in range(1, 49) if p not in mcu]
part("U3", "MCU_ST_STM32F0:STM32F030C8Tx", "STM32F030C8T6", "Package_QFP:LQFP-48_7x7mm_P0.5mm",
     mcu, B, lcsc="C23922", nc=mcu_nc)
C("C16", "100n", "+3V3", "GND", B)
C("C17", "100n", "+3V3", "GND", B)
C("C18", "100n", "+3V3", "GND", B)
C("C19", "1u", "+3V3", "GND", B)
C("C20", "100n", "COPRO_NRST", "GND", B)
R("R7", "10k", "COPRO_BOOT0", "GND", B)
R("R8", "10k", "XIAO_TX", "+3V3", B)
R("R9", "1k", "LED_STAT", "LED_STAT_A", B)
part("D5", "Device:LED", "red", "LED_SMD:LED_0603_1608Metric", {1: "GND", 2: "LED_STAT_A"}, B, lcsc="C2286")
part("TH1", "Device:Thermistor_NTC", "10k B3950", "Resistor_SMD:R_0603_1608Metric", {1: "+3V3", 2: "NTC_SENSE"}, B,
     lcsc="C2892547", mpn="KNTC0603/10KF3950")
R("R10", "10k", "NTC_SENSE", "GND", B)
C("C21", "100n", "NTC_SENSE", "GND", B)
part("J4", "Connector_Generic:Conn_01x05", "COPRO SWD", "Connector_PinHeader_2.54mm:PinHeader_1x05_P2.54mm_Vertical",
     {1: "+3V3", 2: "COPRO_SWCLK", 3: "GND", 4: "COPRO_SWDIO", 5: "COPRO_NRST"}, B, dnp=True, tht=True)

# ---------------------------------------------------------------- Xiao
B = "Xiao"
part("J2", "pwm5:XIAO_Socket", "XIAO socket", "pwm5:XIAO_Socket_Pogo",
     {1: "IN1", 2: "IN2", 3: "COPRO_NRST", 4: "COPRO_BOOT0", 5: "EXP_SDA", 6: "EXP_SCL",
      7: "XIAO_TX", 8: "COPRO_TX", 9: "EXP_D8", 10: "EXP_D9", 11: "EXP_D10",
      12: "XIAO_3V3", 13: "GND", 14: "XIAO_5V",
      15: "XIAO_SWDIO", 16: "XIAO_SWCLK", 17: "XIAO_RST"},
     B, mpn="2x 1x7 female header 2.54 + 3 pogo pins (optional)", tht=True)
part("J3", "Connector_Generic:Conn_02x05_Odd_Even", "XIAO SWD", "Connector_PinHeader_1.27mm:PinHeader_2x05_P1.27mm_Vertical",
     {1: "XIAO_3V3", 2: "XIAO_SWDIO", 3: "GND", 4: "XIAO_SWCLK", 5: "GND", 9: "GND", 10: "XIAO_RST"},
     B, dnp=True, nc=[6, 7, 8], tht=True)
part("J5", "Connector_Generic:Conn_01x07", "EXPANSION", "Connector_PinHeader_2.54mm:PinHeader_1x07_P2.54mm_Vertical",
     {1: "XIAO_3V3", 2: "GND", 3: "EXP_SDA", 4: "EXP_SCL", 5: "EXP_D8", 6: "EXP_D9", 7: "EXP_D10"},
     B, dnp=True, tht=True)

# ---------------------------------------------------------------- sensor inputs
B = "Inputs"
part("J6", "Connector:Screw_Terminal_01x04", "SENSORS", "pwm5:TerminalBlock_DEGSON_DG128-5.0_1x04_2-2",
     {1: "SENS_5V", 2: "IN1_T", 3: "IN2_T", 4: "GND"}, B, mpn=f"2x {DG128_2P} (interlocked)", tht=True)
R("R11", "100R", "+5V", "SENS_5V", B, fp=FP_R1206, lcsc=LCSC["100R_1206"])
R("R12", "100R", "+5V", "SENS_5V", B, fp=FP_R1206, lcsc=LCSC["100R_1206"])
for n, (a, b, r, rp, cf, esd) in enumerate([("IN1_T", "IN1", "R13", "R14", "C22", "D6"),
                                           ("IN2_T", "IN2", "R15", "R16", "C23", "D7")]):
    R(r, "1k", a, b, B)
    R(rp, "10k", b, "XIAO_3V3", B)
    C(cf, "10n", b, "GND", B)
    part(esd, "Device:D_TVS", "ESD 5V", "Diode_SMD:D_SOD-323", {1: a, 2: "GND"}, B, lcsc="C20615805", mpn="H5VLD3B")

# ---------------------------------------------------------------- gate drivers
B = "Gate drivers"
drv = [("U4", "R", "G"), ("U5", "B", "W1"), ("U6", "W2", None)]
ci = 24
for ref, a, b in drv:
    nets = {2: f"PWM_{a}", 7: f"GDRV_{a}", 3: "GND", 6: "+5V"}
    nc = [1, 8]
    if b:
        nets.update({4: f"PWM_{b}", 5: f"GDRV_{b}"})
    else:
        nets.update({4: "GND"})
        nc.append(5)
    part(ref, "Driver_FET:UCC27524D", "UCC27524ADR", "Package_SO:SOIC-8_3.9x4.9mm_P1.27mm", nets, B,
         lcsc="C185857", mpn="UCC27524ADR", nc=nc)
    C(f"C{ci}", "1u", "+5V", "GND", B)
    C(f"C{ci + 1}", "100n", "+5V", "GND", B)
    ci += 2

# ---------------------------------------------------------------- power channels
B = "Channels"
for i, ch in enumerate(CHANNELS):
    n = i + 1
    part(f"Q{n}", "pwm5:NMOS_PDFN8", "HYG040N04LS1C1", "pwm5:DFN-8_L3.2-W3.1-P0.65-LS3.4-BL",
         {1: f"SRC_{ch}", 2: f"SRC_{ch}", 3: f"SRC_{ch}", 4: f"GATE_{ch}",
          5: f"OUT_{ch}", 6: f"OUT_{ch}", 7: f"OUT_{ch}", 8: f"OUT_{ch}", 9: f"OUT_{ch}"},
         B, lcsc="C5250956", mpn="HYG040N04LS1C1")
    R(f"R{20 + n}", "10R", f"GDRV_{ch}", f"GATE_{ch}", B)
    R(f"R{25 + n}", "10k", f"GATE_{ch}", "GND", B)
    part(f"R{30 + n}", "Device:R", "10m 3W", "Resistor_SMD:R_2512_6332Metric", {1: f"SRC_{ch}", 2: "GND"}, B,
         lcsc="C5375464", mpn="HoYLR2512-3W-10mR-1%")
    part(f"D{10 + n}", "Device:D_Schottky", "SS54", "Diode_SMD:D_SMA", {1: "VIN", 2: f"OUT_{ch}"}, B, lcsc="C22452")

# ---------------------------------------------------------------- current sense
B = "Current sense"
# LM324 units: A=R (1,2,3) B=G (7,6,5) C=B (8,9,10) D=W1 (14,13,12); LM358 unit A=W2, unit B spare follower
amps = [("U7", "R", 1, 2, 3), ("U7", "G", 7, 6, 5), ("U7", "B", 8, 9, 10), ("U7", "W1", 14, 13, 12),
        ("U8", "W2", 1, 2, 3)]
u7, u8 = {4: "VLOGIC", 11: "GND"}, {8: "VLOGIC", 4: "GND", 5: "GND", 6: "AMP_SPARE", 7: "AMP_SPARE"}
for ref, ch, o, m, p in amps:
    tgt = u7 if ref == "U7" else u8
    tgt.update({o: f"IAMP_{ch}", m: f"IFB_{ch}", p: f"ISF_{ch}"})
part("U7", "Amplifier_Operational:LM324", "LM324DT", "Package_SO:SOIC-14_3.9x8.7mm_P1.27mm", u7, B, lcsc="C71035")
part("U8", "Amplifier_Operational:LM358", "LM358DR2G", "Package_SO:SOIC-8_3.9x4.9mm_P1.27mm", u8, B, lcsc="C7950")
C("C30", "100n", "VLOGIC", "GND", B)
C("C31", "100n", "VLOGIC", "GND", B)
for i, ch in enumerate(CHANNELS):
    n = i + 1
    R(f"R{40 + n}", "1k", f"SRC_{ch}", f"ISF_{ch}", B)
    C(f"C{40 + n}", "1u", f"ISF_{ch}", "GND", B)
    R(f"R{45 + n}", "22k", f"IAMP_{ch}", f"IFB_{ch}", B)
    R(f"R{50 + n}", "1k", f"IFB_{ch}", "GND", B)
    R(f"R{55 + n}", "1k", f"IAMP_{ch}", f"ISENSE_{ch}", B)
    C(f"C{45 + n}", "100n", f"ISENSE_{ch}", "GND", B)

# ---------------------------------------------------------------- outputs
B = "Outputs"
part("J7", "Connector:Screw_Terminal_01x07", "LED OUT", "pwm5:TerminalBlock_DEGSON_DG128-5.0_1x07_3-2-2",
     {1: "VIN", 2: "OUT_R", 3: "OUT_G", 4: "OUT_B", 5: "OUT_W1", 6: "OUT_W2", 7: "VIN"}, B,
     mpn=f"{DG128_3P} + 2x {DG128_2P} (interlocked)", tht=True)

# ---------------------------------------------------------------- mechanical
B = "Mechanical"
for i in range(4):
    part(f"H{i + 1}", "Mechanical:MountingHole", "M3", "MountingHole:MountingHole_3.2mm_M3", {}, B, in_bom=False)

# Nets that need a PWR_FLAG for ERC (driven only through passives / connectors)
PWR_FLAGS = ["VIN", "GND", "+5V", "VLOGIC", "XIAO_5V", "VIN_RAW"]


def nets():
    out = {}
    for p in PARTS:
        for pin, net in p["nets"].items():
            out.setdefault(net, []).append((p["ref"], pin))
    return out


if __name__ == "__main__":
    refs = [p["ref"] for p in PARTS]
    dup = {r for r in refs if refs.count(r) > 1}
    assert not dup, f"duplicate refs {dup}"
    N = nets()
    single = {n: v for n, v in N.items() if len(v) < 2}
    print(len(PARTS), "parts,", len(N), "nets")
    print("single-pin nets:", single)
