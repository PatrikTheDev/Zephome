"""Generate the project symbol library (lib/pwm5.kicad_sym), the XIAO socket and the screw terminal footprints."""
import os
from sexpr import Q, dump

HERE = os.path.dirname(os.path.abspath(__file__))
LIB = os.path.join(HERE, "..", "lib")

FONT = ["effects", ["font", ["size", 1.27, 1.27]]]


def prop(name, value, x=0.0, y=0.0, hide=False, justify=None):
    eff = ["effects", ["font", ["size", 1.27, 1.27]]]
    if justify:
        eff.append(["justify", justify])
    p = ["property", Q(name), Q(value), ["at", x, y, 0], ["show_name", "no"], ["do_not_autoplace", "no"]]
    if hide:
        p.append(["hide", "yes"])
    p.append(eff)
    return p


def pin(kind, x, y, angle, number, name="", length=2.54, hide=False):
    p = ["pin", kind, "line", ["at", x, y, angle], ["length", length]]
    if hide:
        p.append(["hide", "yes"])
    p += [["name", Q(name), FONT], ["number", Q(str(number)), FONT]]
    return p


def rect(x1, y1, x2, y2):
    return ["rectangle", ["start", x1, y1], ["end", x2, y2],
            ["stroke", ["width", 0.254], ["type", "default"]], ["fill", ["type", "background"]]]


def polyline(pts, width=0.254, fill="none"):
    return ["polyline", ["pts"] + [["xy", x, y] for x, y in pts],
            ["stroke", ["width", width], ["type", "default"]], ["fill", ["type", fill]]]


def symbol(name, ref, value, footprint, datasheet, desc, graphics, pins, pin_names_offset=1.016, ref_at=(0, 0), val_at=(0, 0)):
    return ["symbol", Q(name),
            ["pin_names", ["offset", pin_names_offset]],
            ["exclude_from_sim", "no"], ["in_bom", "yes"], ["on_board", "yes"], ["in_pos_files", "yes"],
            ["duplicate_pin_numbers_are_jumpers", "no"],
            prop("Reference", ref, *ref_at),
            prop("Value", value, *val_at),
            prop("Footprint", footprint, hide=True),
            prop("Datasheet", datasheet, hide=True),
            prop("Description", desc, hide=True),
            ["symbol", Q(f"{name}_0_1")] + graphics,
            ["symbol", Q(f"{name}_1_1")] + pins,
            ["embedded_fonts", "no"]]


def lmr38010():
    g = [rect(-7.62, 7.62, 7.62, -7.62)]
    p = [pin("power_in", -10.16, 5.08, 0, 3, "VIN"),
         pin("input", -10.16, 0, 0, 2, "EN"),
         pin("passive", -10.16, -5.08, 0, 4, "RT/SYNC"),
         pin("passive", 10.16, 5.08, 180, 7, "BOOT"),
         pin("output", 10.16, 2.54, 180, 8, "SW"),
         pin("input", 10.16, -2.54, 180, 5, "FB"),
         pin("open_collector", 10.16, -5.08, 180, 6, "PG"),
         pin("power_in", 0, -10.16, 90, 1, "GND"),
         pin("passive", 2.54, -10.16, 90, 9, "EP")]
    return symbol("LMR38010", "U", "LMR38010", "Package_SO:SOIC-8-1EP_3.9x4.9mm_P1.27mm_EP2.41x3.3mm_ThermalVias",
                  "https://www.ti.com/lit/ds/symlink/lmr38010.pdf",
                  "4.2-80V 1A synchronous buck converter, HSOIC-8", g, p, ref_at=(-7.62, 8.89), val_at=(0, -12.7))


def chip(name, pins, url, desc, ref="U"):
    # Pin lists are in package order, counterclockwise from the upper left.
    half = len(pins) // 2
    h = (half + 1) * 1.27
    terms = []
    for i, (label, kind) in enumerate(pins):
        left = i < half
        row = i if left else len(pins) - 1 - i
        terms.append(pin(kind, -10.16 if left else 10.16, h - 2.54 * (1 + row),
                         0 if left else 180, i + 1, label))
    return symbol(name, ref, name, "", url, desc, [rect(-7.62, h, 7.62, -h)], terms,
                  ref_at=(-5.08, h + 1.27), val_at=(0, -h - 1.27))


def power_symbols():
    ti = "https://www.ti.com/lit/ds/symlink/"
    return [
        chip("INA381", [("IN+", "input"), ("VS", "power_in"), ("~{ALERT}", "open_collector"),
                        ("RESET", "input"), ("GND", "power_in"), ("NC", "no_connect"),
                        ("CMPREF", "input"), ("CMPIN", "input"), ("OUT", "output"), ("IN-", "input")],
             ti + "ina381.pdf", "20 V/V differential shunt monitor with latched overcurrent alert"),
        chip("TPS61023", [("FB", "input"), ("EN", "input"), ("VIN", "power_in"),
                          ("GND", "power_in"), ("SW", "passive"), ("VOUT", "power_out")],
             ti + "tps61023.pdf", "Synchronous boost regulator"),
        chip("LM74700", [("VCAP", "passive"), ("GND", "power_in"), ("EN", "input"),
                         ("CATHODE", "input"), ("GATE", "output"), ("ANODE", "power_in")],
             ti + "lm74700-q1.pdf", "Reverse battery protection controller"),
        chip("Shunt", [(s, "passive") for s in ("I+", "I-", "V+", "V-")],
             "", "Two terminal shunt with separate PCB voltage taps", "R"),
        # KiCad VSONP uses logical terminal numbers for the three source and five drain lands.
        symbol("NexFET", "Q", "CSD18540Q5B", "", ti + "csd18540q5b.pdf", "60 V N-channel MOSFET",
               [rect(-5.08, 3.81, 5.08, -3.81)],
               [pin("passive", 0, -6.35, 90, 1, "S"), pin("input", -7.62, 0, 0, 2, "G"),
                pin("passive", 0, 6.35, 270, 3, "D")], ref_at=(6.35, 2.54), val_at=(12.7, -2.54))
    ]


def xiao():
    left = ["D0", "D1", "D2", "D3", "D4/SDA", "D5/SCL", "D6/TX"]
    right = ["D7/RX", "D8", "D9", "D10", "3V3", "GND", "5V"]
    g = [rect(-10.16, 10.16, 10.16, -12.7)]
    p = []
    for i, nm in enumerate(left):
        p.append(pin("bidirectional", -12.7, 7.62 - i * 2.54, 0, i + 1, nm))
    # right side: pin 14 (5V) at top, down to pin 8 (D7) at bottom
    for i, nm in enumerate(right):
        num = 8 + i
        kind = {"3V3": "power_out", "GND": "power_in", "5V": "power_in"}.get(nm, "bidirectional")
        p.append(pin(kind, 12.7, 7.62 - (6 - i) * 2.54, 180, num, nm))
    for i, nm in enumerate(["SWDIO", "SWCLK", "RST"]):
        p.append(pin("passive", -2.54 + i * 2.54, -15.24, 90, 15 + i, nm))
    return symbol("XIAO_Socket", "J", "XIAO", "pwm5:XIAO_Socket_Pogo", "https://wiki.seeedstudio.com/",
                  "Socket for a Seeed XIAO (2x 1x7 headers) with optional pogo pins to the nRF52840/nRF54L15 SWD pads",
                  g, p, ref_at=(0, 11.43), val_at=(0, -19.05))


def write_symbols():
    lib = ["kicad_symbol_lib", ["version", 20251024], ["generator", Q("pwm5_gen_lib")], ["generator_version", Q("10.0")],
           lmr38010(), *power_symbols(), xiao()]
    with open(os.path.join(LIB, "pwm5.kicad_sym"), "w") as f:
        f.write(dump(lib) + "\n")


# ------------------------------------------------------------------ footprint
# Frame: XIAO centre at (0,0), USB-C end towards -Y. Pins 1-7 on x=-7.62 (pin 1 at y=-7.62),
# pins 8-14 on x=+7.62 (pin 8 at y=+7.62 up to pin 14 at y=-7.62).
# Pogo positions: XIAO nRF52840 SWDIO/SWCLK/RST pads and nRF54L15 SWDIO/SWCLK/EN pads coincide within 0.1 mm
# (from Seeed's OPL KiCad footprints), averaged here.
POGO = [(15, -1.28, -8.61), (16, 1.26, -8.61), (17, -1.28, -6.07)]


def fp_line(x1, y1, x2, y2, layer, w=0.12):
    return ["fp_line", ["start", x1, y1], ["end", x2, y2], ["stroke", ["width", w], ["type", "solid"]], ["layer", Q(layer)]]


def fp_rect(x1, y1, x2, y2, layer, w=0.12):
    return ["fp_rect", ["start", x1, y1], ["end", x2, y2], ["stroke", ["width", w], ["type", "solid"]],
            ["fill", "no"], ["layer", Q(layer)]]


def fp_text(kind, text, x, y, layer, hide=False, size=1.0):
    t = ["fp_text", kind, Q(text), ["at", x, y], ["layer", Q(layer)]]
    if hide:
        t.append(["hide", "yes"])
    t.append(["effects", ["font", ["size", size, size], ["thickness", 0.15]]])
    return t


def fp_prop(name, value, x, y, layer, hide=False):
    p = ["property", Q(name), Q(value), ["at", x, y, 0], ["layer", Q(layer)]]
    if hide:
        p.append(["hide", "yes"])
    p.append(["effects", ["font", ["size", 1, 1], ["thickness", 0.15]]])
    return p


def tht_pad(num, x, y, size, drill, shape="circle"):
    return ["pad", Q(str(num)), "thru_hole", shape, ["at", x, y], ["size", size, size], ["drill", drill],
            ["layers", Q("*.Cu"), Q("*.Mask")], ["remove_unused_layers", "no"]]


def write_shunt():
    # Retain KiCad 2512 paste and mask. Small copper-only lands inside the
    # right-hand end (after 90 degree rotation) define separate Kelvin nets.
    from sexpr import parse, find_all
    path = "/Applications/KiCad/KiCad.app/Contents/SharedSupport/footprints/Resistor_SMD.pretty"
    with open(os.path.join(path, "R_2512_6332Metric.kicad_mod")) as f:
        fp = parse(f.read())[0]
    fp[1] = Q("Kelvin_2512")
    fp.insert(fp.index(find_all(fp, "pad")[0]), ["net_tie_pad_groups", Q("1,3"), Q("2,4")])
    for n, x in [(3, -2.9625), (4, 2.9625)]:
        fp.append(["pad", Q(str(n)), "smd", "rect", ["at", x, 1.55], ["size", 0.3, 0.25],
                   ["layers", Q("F.Cu")]])
    with open(os.path.join(LIB, "pwm5.pretty", "Kelvin_2512.kicad_mod"), "w") as f:
        f.write(dump(fp) + "\n")


def write_xiao_fp():
    items = ["footprint", Q("XIAO_Socket_Pogo"), ["version", 20241229], ["generator", Q("pwm5_gen_lib")],
             ["layer", Q("F.Cu")],
             ["descr", Q("Seeed XIAO on two 1x7 2.54mm female headers (15.24mm row spacing), with optional "
                         "pogo pins (1.1mm holes) to the XIAO nRF52840 / nRF54L15 SWDIO, SWCLK, RST pads")],
             ["tags", Q("XIAO socket pogo SWD")],
             fp_prop("Reference", "REF**", 0, -13.2, "F.SilkS"),
             fp_prop("Value", "XIAO_Socket_Pogo", 0, 13.2, "F.Fab"),
             fp_prop("Footprint", "", 0, 0, "F.Fab", hide=True),
             fp_prop("Datasheet", "", 0, 0, "F.Fab", hide=True),
             fp_prop("Description", "", 0, 0, "F.Fab", hide=True),
             ["attr", "through_hole"]]
    # XIAO outline 17.8 x 21, USB-C at -Y
    items += [fp_rect(-8.9, -10.5, 8.9, 10.5, "F.Fab", 0.1),
              fp_rect(-4.5, -11.8, 4.5, -7.5, "F.Fab", 0.1),
              fp_text("user", "USB-C", 0, -9.5, "F.Fab", size=0.8),
              fp_rect(-9.05, -10.65, 9.05, 10.65, "F.SilkS"),
              fp_line(-3.0, -10.65, 0, -11.5, "F.SilkS"), fp_line(0, -11.5, 3.0, -10.65, "F.SilkS"),
              fp_rect(-9.3, -12.3, 9.3, 10.9, "F.CrtYd", 0.05),
              fp_text("user", "${REFERENCE}", 0, 0, "F.Fab")]
    for i in range(7):
        items.append(tht_pad(i + 1, -7.62, -7.62 + i * 2.54, 1.7, 1.0, "rect" if i == 0 else "circle"))
    for i in range(7):
        items.append(tht_pad(8 + i, 7.62, 7.62 - i * 2.54, 1.7, 1.0))
    for num, x, y in POGO:
        items.append(tht_pad(num, x, y, 1.8, 1.1))
    items.append(fp_text("user", "SWD pogo", 0, -4.6, "F.SilkS", size=0.8))
    items.append(["model", Q("${KICAD10_3DMODEL_DIR}/Connector_PinSocket_2.54mm.3dshapes/PinSocket_1x07_P2.54mm_Vertical.step"),
                  ["offset", ["xyz", -7.62, 7.62, 0]], ["scale", ["xyz", 1, 1, 1]], ["rotate", ["xyz", 0, 0, 0]]])
    items.append(["model", Q("${KICAD10_3DMODEL_DIR}/Connector_PinSocket_2.54mm.3dshapes/PinSocket_1x07_P2.54mm_Vertical.step"),
                  ["offset", ["xyz", 7.62, 7.62, 0]], ["scale", ["xyz", 1, 1, 1]], ["rotate", ["xyz", 0, 0, 0]]])
    with open(os.path.join(LIB, "pwm5.pretty", "XIAO_Socket_Pogo.kicad_mod"), "w") as f:
        f.write(dump(items) + "\n")


# ------------------------------------------------------------------ DEGSON DG128-5.0 screw terminals
# DEGSON customer drawing 200104821 rev 00, DG128-5.0-XXP-1Y-1000A&Z(H) (covers the A(H) and Z(H) versions):
# 5.0 mm pitch, 0.8 x 0.8 mm pins, 1.4 mm holes, body 5.0 mm behind and 5.2 mm in front of the pins (wire entry),
# 2.5 mm past the end pins, plus 0.57 mm interlocking tabs on the pin 1 side; 14 mm high.
# KF128-5.0 (Cixi Kefa drawing rev A) also asks for 1.4 mm holes and is 5.2 mm behind / 5.25 mm in front.
# Frame: pin 1 at the origin, further pins towards +X, wire entry towards +Y (the board edge).
def write_dg128_fp(blocks):
    """One footprint for blocks of 2 or 3 pins interlocked side by side, e.g. (3, 2, 2)."""
    n = sum(blocks)
    split = "_" + "-".join(map(str, blocks)) if len(blocks) > 1 else ""
    name = f"TerminalBlock_DEGSON_DG128-5.0_1x{n:02d}{split}"
    x1, x2, back, front, tab = -2.5, 5.0 * n - 2.5, -5.0, 5.2, 0.57
    mid = (x1 + x2) / 2
    s = 0.11  # silkscreen offset from the body
    f_silk = 4.5  # the front line stays behind the wire-entry face, so that it is on the board
    items = ["footprint", Q(name), ["version", 20241229], ["generator", Q("pwm5_gen_lib")], ["layer", Q("F.Cu")],
             ["descr", Q(f"DEGSON DG128-5.0 screw terminal, {n} pins ({' + '.join(map(str, blocks))}), pitch 5mm, "
                         "body depth 10.2mm, height 14mm, drill 1.4mm; also takes KF128-5.0")],
             ["tags", Q("screw terminal DEGSON DG128-5.0 KF128-5.0")],
             fp_prop("Reference", "REF**", mid, back - 1.2, "F.SilkS"),
             fp_prop("Value", name, mid, front + 1.4, "F.Fab"),
             fp_prop("Footprint", "", 0, 0, "F.Fab", hide=True),
             fp_prop("Datasheet", "", 0, 0, "F.Fab", hide=True),
             fp_prop("Description", "", 0, 0, "F.Fab", hide=True),
             ["attr", "through_hole"],
             fp_rect(x1, back, x2, front, "F.Fab", 0.1),
             fp_line(x1, 4.3, x2, 4.3, "F.Fab", 0.1),
             fp_rect(x1 - s, back - s, x2 + s, f_silk, "F.SilkS"),
             fp_rect(x1 - tab - 0.25, back - 0.4, x2 + 0.25, front + 0.3, "F.CrtYd", 0.05),
             fp_text("user", "${REFERENCE}", mid, 2.9, "F.Fab")]
    for y in (-3.3, 3.8):
        items.append(fp_rect(x1 - tab, y - 0.4, x1, y + 0.4, "F.Fab", 0.1))
    # pin 1 marker on the side of the body, clear of the interlocking tabs
    items.append(["fp_poly", ["pts", ["xy", -2.75, 0], ["xy", -3.35, 0.44], ["xy", -3.35, -0.44]],
                  ["stroke", ["width", 0.12], ["type", "solid"]], ["fill", "yes"], ["layer", Q("F.SilkS")]])
    first = 0
    for b in blocks:
        if first:  # joint between two blocks
            items.append(fp_line(first * 5.0 - 2.5, back - s, first * 5.0 - 2.5, f_silk, "F.SilkS"))
        items.append(["model", Q("${KIPRJMOD}/lib/pwm5.3dshapes/" + f"DG128-5.0-{b:02d}P.step"),
                      ["offset", ["xyz", first * 5.0, 0, 0]], ["scale", ["xyz", 1, 1, 1]], ["rotate", ["xyz", 0, 0, 0]]])
        first += b
    for i in range(n):
        items.append(tht_pad(i + 1, i * 5.0, 0, 2.8, 1.4, "rect" if i == 0 else "circle"))
    with open(os.path.join(LIB, "pwm5.pretty", name + ".kicad_mod"), "w") as f:
        f.write(dump(items) + "\n")
    return name


if __name__ == "__main__":
    write_symbols()
    write_shunt()
    write_xiao_fp()
    names = ["XIAO_Socket_Pogo"] + [write_dg128_fp(b) for b in ((2,), (2, 2), (3, 2, 2))]
    print("wrote lib/pwm5.kicad_sym and lib/pwm5.pretty/:", ", ".join(names))
