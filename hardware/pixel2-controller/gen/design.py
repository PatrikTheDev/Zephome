"""Pixel2 controller: single source of truth for parts and connectivity.

The two AO4485s share the input current. F3 protects the common input against shorts.
The INA238 uses a 10 mOhm shunt and the wide range by default (0.5 mA per raw count).
The buck output and protected VIN are separate sources for the logic voltage selector.

XIAO pins: data on D10 and D3 only. Their pull-downs would stop an ESP32-C3 from booting on D8/D9/D0 (strapping
pins). D8 and D9 stay unconnected because the nRF SPI controllers need a clock pin and toggle it.

Both the schematic generator (gen_sch.py) and the PCB generator (gen_pcb.py) read PARTS from here.
Each part: ref, lib_id, value, footprint, nets {pin: net}, optional lcsc / mpn / dnp / nc / tht / block.
"""

FP_R0603 = "Resistor_SMD:R_0603_1608Metric"
FP_C0603 = "Capacitor_SMD:C_0603_1608Metric"
FP_C1206 = "Capacitor_SMD:C_1206_3216Metric"
FP_R1206 = "Resistor_SMD:R_1206_3216Metric"
FP_PWR = "pixel2:ScrewTerminal_DEGSON_DG128-5.0-02P"
FP_STRIP = "pixel2:ScrewTerminal_DEGSON_DG381-3.5-03P"

LCSC = {
    "10R": "C22859", "33R": "C23140", "2.2k": "C4190", "4.7k": "C23162", "10k": "C25804",
    "30k": "C22984", "120k": "C25808", "100R_1206": "C17901",
    "100n": "C14663", "10n": "C57112", "22u25": "C12891",
}

PARTS = []


def part(ref, lib_id, value, footprint, nets, block, **kw):
    nets = {str(k): v for k, v in nets.items()}
    nc = [str(n) for n in kw.pop("nc", [])]
    PARTS.append(dict(ref=ref, lib_id=lib_id, value=value, footprint=footprint, nets=nets, block=block,
                      nc=nc, dnp=kw.pop("dnp", False), **kw))


def R(ref, value, a, b, block, fp=FP_R0603, lcsc=None):
    part(ref, "Device:R", value, fp, {1: a, 2: b}, block, lcsc=lcsc or LCSC[value])


def C(ref, value, a, b, block, fp=FP_C0603, label=None):
    part(ref, "Device:C", value, fp, {1: a, 2: b}, block, lcsc=LCSC[label or value])


# ---------------------------------------------------------------- power input
B = "Power input"
part("J1", "Connector:Screw_Terminal_01x02", "PWR IN 5-24V", FP_PWR,
     {1: "VIN_RAW", 2: "GND"}, B, tht=True,
     mpn="DEGSON DG128-5.0-02P-14-00Z(H) (TME DG128-5.0-02P14); alternative KF128-5.0-2P (LCSC C474950)")
# Slow-blow: it has to outlast the 5 A output fuses on a strip short and open only on a sustained overload.
part("F3", "Device:Fuse", "10A slow", "Fuse:Fuse_Littelfuse-NANO2-451_453",
     {1: "VIN_RAW", 2: "FUSED"}, B, lcsc="C136391", mpn="JDT JFC2410-2100TS (time-lag); alternative Littelfuse 0452010.MRL")
for ref in ("Q1", "Q2"):
    part(ref, "pixel2:PMOS_SO8", "AO4485", "Package_SO:SOIC-8_3.9x4.9mm_P1.27mm",
         {1: "VIN", 2: "VIN", 3: "VIN", 4: "PGATE", 5: "FUSED", 6: "FUSED", 7: "FUSED", 8: "FUSED"},
         B, lcsc="C51499", mpn="AO4485")
R("R1", "10k", "PGATE", "GND", B)
part("D2", "Device:D_Zener", "12V", "Diode_SMD:D_SOD-323", {1: "VIN", 2: "PGATE"}, B, lcsc="C19077447", mpn="BZT52C12S")
part("D1", "Device:D_Zener", "SMCJ24A", "Diode_SMD:D_SMC", {1: "VIN", 2: "GND"}, B, lcsc="C3720742", mpn="SMCJ24A")
part("C1", "Device:C_Polarized", "470u 50V", "Capacitor_THT:CP_Radial_D12.5mm_P5.00mm",
     {1: "VIN", 2: "GND"}, B, tht=True, mpn="Panasonic EEUFR1H471")

# ---------------------------------------------------------------- 5 V buck
B = "5V buck"
part("U1", "pixel2:LMR38010", "LMR38010SDDAR", "Package_SO:SOIC-8-1EP_3.9x4.9mm_P1.27mm_EP2.41x3.3mm_ThermalVias",
     {1: "GND", 2: "VIN", 3: "VIN", 4: "BUCK_RT", 5: "BUCK_FB", 7: "BUCK_BOOT", 8: "BUCK_SW", 9: "GND"},
     B, lcsc="C5219310", mpn="LMR38010SDDAR", nc=[6])
for ref in ("C2", "C3", "C13"):
    part(ref, "Device:C", "10u 100V", "Capacitor_SMD:C_1210_3225Metric", {1: "VIN", 2: "GND"}, B,
         lcsc="C49296968", mpn="C3225X7R2A106KT000E")
C("C4", "100n", "VIN", "GND", B)
R("R2", "30k", "BUCK_RT", "GND", B)
C("C5", "100n", "BUCK_BOOT", "BUCK_SW", B)
part("L1", "Device:L", "10uH", "pixel2:IND-SMD_L5.0-W5.0", {1: "BUCK_SW", 2: "BUCK_5V"}, B,
     lcsc="C84608", mpn="SWPA5040S100MT")
R("R3", "120k", "BUCK_5V", "BUCK_FB", B)
R("R4", "30k", "BUCK_FB", "GND", B)
C("C6", "22u 25V", "BUCK_5V", "GND", B, fp=FP_C1206, label="22u25")
C("C7", "22u 25V", "BUCK_5V", "GND", B, fp=FP_C1206, label="22u25")
part("JP1", "Connector_Generic:Conn_01x03", "LOGIC", "Connector_PinHeader_2.54mm:PinHeader_1x03_P2.54mm_Vertical",
     {1: "VIN_BYP", 2: "+5V", 3: "BUCK_5V"}, B, tht=True, mpn="1x3 2.54 mm header + shunt (2-3 buck, 1-2 5V ONLY)")
# JP1 on 1-2 with more than 5 V applied: D6 clamps the logic rail and F4 opens.
part("F4", "Device:Fuse", "1A fast", "Fuse:Fuse_0603_1608Metric", {1: "VIN", 2: "VIN_BYP"}, B,
     lcsc="C2838884", mpn="prosemi 0603FA-1HF")
part("D6", "Device:D_Zener", "SMF5.0A", "Diode_SMD:D_SOD-123F", {1: "+5V", 2: "GND"}, B,
     lcsc="C19077497", mpn="SMF5.0A")
C("C14", "22u 25V", "+5V", "GND", B, fp=FP_C1206, label="22u25")
R("R5", "2.2k", "+5V", "LED_PWR_A", B)
part("D3", "Device:LED", "red", "LED_SMD:LED_0603_1608Metric", {1: "GND", 2: "LED_PWR_A"}, B, lcsc="C2286")

# ---------------------------------------------------------------- current sense
B = "Current sense"
part("RS1", "Device:R", "10m 3W", "Resistor_SMD:R_2512_6332Metric", {1: "VIN", 2: "VLED"}, B,
     lcsc="C5375464", mpn="HoYLR2512-3W-10mR-1%")
R("R6", "10R", "VIN", "INA_P", B)
R("R7", "10R", "VLED", "INA_N", B)
C("C8", "100n", "INA_P", "INA_N", B)
part("U3", "Sensor_Energy:INA238", "INA238AIDGSR", "Package_SO:MSOP-10_3x3mm_P0.5mm",
     {1: "GND", 2: "GND", 3: "ALERT", 4: "SDA", 5: "SCL", 6: "XIAO_3V3", 7: "GND", 8: "VLED", 9: "INA_N", 10: "INA_P"},
     B, lcsc="C2868250", mpn="INA238AIDGSR")
C("C9", "100n", "XIAO_3V3", "GND", B)
R("R8", "4.7k", "SDA", "XIAO_3V3", B)
R("R9", "4.7k", "SCL", "XIAO_3V3", B)
R("R10", "10k", "ALERT", "XIAO_3V3", B)

# ---------------------------------------------------------------- XIAO
B = "Xiao"
part("J5", "pixel2:XIAO_Socket", "XIAO", "pixel2:XIAO_Socket_Pogo",
     {2: "BTN", 3: "ALERT", 4: "DATA2", 5: "SDA", 6: "SCL", 11: "DATA1",
      12: "XIAO_3V3", 13: "GND", 14: "XIAO_5V"},
     B, mpn="XIAO on 2x 1x7 pin headers (low) or female headers (socketed)", tht=True, nc=[1, 7, 8, 9, 10, 15, 16, 17])
part("D4", "Device:D_Schottky", "B5819W", "Diode_SMD:D_SOD-123", {1: "LOCAL_5V", 2: "+5V"}, B,
     lcsc="C8598", mpn="B5819W SL")

part("JP2", "Connector_Generic:Conn_01x02", "RUN", "Connector_PinHeader_2.54mm:PinHeader_1x02_P2.54mm_Vertical",
     {1: "XIAO_5V", 2: "LOCAL_5V"}, B, tht=True, mpn="1x2 2.54 mm header + shunt (remove before USB)")

# ---------------------------------------------------------------- button / sensor input
B = "Input"
part("J4", "Connector_Generic:Conn_01x03", "SENSOR", "Connector_PinHeader_2.54mm:PinHeader_1x03_P2.54mm_Vertical",
     {1: "SENS_5V", 2: "BTN_T", 3: "GND"}, B, mpn="2.54 mm pin header or socket, JST-XH, or wires soldered in", tht=True)
R("R11", "100R", "+5V", "SENS_5V", B, fp=FP_R1206, lcsc=LCSC["100R_1206"])
R("R12", "2.2k", "BTN_T", "BTN", B)
# A 5 V sensor output is clamped to the 3.3 V rail; R12 keeps that current under the rail's own load.
part("D7", "Device:D_Schottky", "RB520S-30", "Diode_SMD:D_SOD-523", {1: "XIAO_3V3", 2: "BTN"}, B,
     lcsc="C8522", mpn="RB520S-30")
# no external pull-up: the firmware uses the XIAO's internal one, which saves a 3.3 V line across the board
C("C10", "10n", "BTN", "GND", B)
part("D5", "Device:D_TVS", "ESD 5V", "Diode_SMD:D_SOD-323", {1: "BTN_T", 2: "GND"}, B, lcsc="C20615805", mpn="H5VLD3B")

# ---------------------------------------------------------------- data buffer
B = "Data"
for n, u, rd, rs in ((1, "U2", "R14", "R16"), (2, "U4", "R15", "R17")):
    part(u, "74xGxx:74AHCT1G125", "SN74AHCT1G125DBVR", "Package_TO_SOT_SMD:SOT-23-5",
         {1: "GND", 2: f"DATA{n}", 3: "GND", 4: f"BUF{n}", 5: "+5V"}, B, lcsc="C7484", mpn="SN74AHCT1G125DBVR")
    R(rd, "10k", f"DATA{n}", "GND", B)
    R(rs, "33R", f"BUF{n}", f"D{n}", B)
    C(f"C{10+n}", "100n", "+5V", "GND", B)

# ---------------------------------------------------------------- outputs
B = "Outputs"
for n in (1, 2):
    part(f"F{n}", "Device:Fuse", "5A mini blade", "pixel2:Fuse_MiniBlade_or_2410", {1: "VLED", 2: f"VOUT{n}"}, B,
         mpn="Keystone 3568 + 5 A mini blade fuse, or Littelfuse 0451005.MRL (C48467) soldered flat", tht=True)
    part(f"J{n + 1}", "Connector:Screw_Terminal_01x03", f"STRIP {n}", FP_STRIP,
         {1: f"VOUT{n}", 2: f"D{n}", 3: "GND"}, B, tht=True,
         mpn="DEGSON DG381-3.5-03P-14-00A(H) (TME DG381-3.5-03P-14); alternative DB125-3.5-3P-GN-S (LCSC C466971)")

# ---------------------------------------------------------------- mechanical
B = "Mechanical"
for i in range(2):
    part(f"H{i + 1}", "Mechanical:MountingHole", "M2", "MountingHole:MountingHole_2.2mm_M2", {}, B, in_bom=False)

# Nets that need a PWR_FLAG for ERC (driven only through passives / connectors)
PWR_FLAGS = ["VIN", "GND", "+5V", "XIAO_5V"]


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
    print(len(PARTS), "parts,", len(N), "nets")
    print("single-pin nets:", {n: v for n, v in N.items() if len(v) < 2})
