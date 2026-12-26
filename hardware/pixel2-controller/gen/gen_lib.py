"""Generate the project symbol library (lib/pixel2.kicad_sym) and the XIAO socket footprint."""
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


def pmos():
    # P-MOSFET in SO-8: S=1,2,3 G=4 D=5..8. Extra pins stacked and hidden.
    g = [polyline([(0.254, 1.905), (0.254, -1.905)]),
         polyline([(0.762, 2.286), (0.762, 1.27)]),
         polyline([(0.762, 0.508), (0.762, -0.508)]),
         polyline([(0.762, -1.27), (0.762, -2.286)]),
         polyline([(0.762, 1.778), (2.54, 1.778), (2.54, 2.54)]),
         polyline([(0.762, -1.778), (2.54, -1.778), (2.54, -2.54)]),
         polyline([(0.762, 0), (2.54, 0), (2.54, -1.778)]),
         polyline([(2.286, 0), (1.27, 0.381), (1.27, -0.381), (2.286, 0)], fill="outline"),
         ["circle", ["center", 1.651, 0], ["radius", 2.794], ["stroke", ["width", 0.254], ["type", "default"]],
          ["fill", ["type", "none"]]]]
    p = [pin("input", -5.08, 0, 0, 4, "G", length=5.334),
         pin("passive", 2.54, 5.08, 270, 5, "D"),
         pin("passive", 2.54, -5.08, 90, 1, "S")]
    for n in (6, 7, 8):
        p.append(pin("passive", 2.54, 5.08, 270, n, "D", hide=True))
    for n in (2, 3):
        p.append(pin("passive", 2.54, -5.08, 90, n, "S", hide=True))
    s = symbol("PMOS_SO8", "Q", "PMOS", "Package_SO:SOIC-8_3.9x4.9mm_P1.27mm",
               "https://www.aosmd.com/res/datasheets/AO4485.pdf",
               "P-channel MOSFET, SO-8 (S=1-3, G=4, D=5-8)", g, p, pin_names_offset=0,
               ref_at=(5.08, 1.27), val_at=(5.08, -1.27))
    s.insert(2, ["pin_names", ["hide", "yes"]])
    s.pop(3)
    return s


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
    return symbol("XIAO_Socket", "J", "XIAO", "pixel2:XIAO_Socket_Pogo", "https://wiki.seeedstudio.com/",
                  "Socket for a Seeed XIAO (2x 1x7 headers) with optional pogo pins to the nRF52840/nRF54L15 SWD pads",
                  g, p, ref_at=(0, 11.43), val_at=(0, -19.05))


def write_symbols():
    lib = ["kicad_symbol_lib", ["version", 20251024], ["generator", Q("pixel2_gen_lib")], ["generator_version", Q("10.0")],
           lmr38010(), pmos(), xiao()]
    with open(os.path.join(LIB, "pixel2.kicad_sym"), "w") as f:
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


def write_xiao_fp():
    items = ["footprint", Q("XIAO_Socket_Pogo"), ["version", 20241229], ["generator", Q("pixel2_gen_lib")],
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
              fp_line(-9.05, -7.5, -9.05, 10.65, "F.SilkS"), fp_line(-9.05, 10.65, 9.05, 10.65, "F.SilkS"),
              fp_line(9.05, 10.65, 9.05, -7.5, "F.SilkS"),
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
    with open(os.path.join(LIB, "pixel2.pretty", "XIAO_Socket_Pogo.kicad_mod"), "w") as f:
        f.write(dump(items) + "\n")


def write_fuse_fp():
    """Keystone 3568 mini blade holder (same holes as KiCad's footprint) with 2410 SMD fuse pads between its pins."""
    items = ["footprint", Q("Fuse_MiniBlade_or_2410"), ["version", 20241229], ["generator", Q("pixel2_gen_lib")],
             ["layer", Q("F.Cu")],
             ["descr", Q("Fit one: Keystone 3568 mini blade fuse holder, or a 2410 (6125 metric) SMD fuse soldered flat")],
             ["tags", Q("fuse mini blade 2410")],
             fp_prop("Reference", "REF**", 4.96, -2.7, "F.SilkS"),
             fp_prop("Value", "Fuse_MiniBlade_or_2410", 4.96, 6.1, "F.Fab"),
             fp_prop("Footprint", "", 0, 0, "F.Fab", hide=True),
             fp_prop("Datasheet", "", 0, 0, "F.Fab", hide=True),
             fp_prop("Description", "", 0, 0, "F.Fab", hide=True),
             ["attr", "through_hole"],
             fp_rect(-3.04, -1.67, 12.96, 5.07, "F.Fab", 0.1),
             fp_rect(-3.15, -1.78, 13.07, 5.18, "F.SilkS"),
             fp_rect(-3.29, -1.92, 13.21, 5.32, "F.CrtYd", 0.05),
             fp_text("user", "${REFERENCE}", 4.96, 1.7, "F.Fab")]
    for num, x in ((1, 0), (2, 9.92)):
        for y in (0, 3.4):
            items.append(tht_pad(num, x, y, 2.78, 1.78))
    for num, x in ((1, 4.96 - 2.6), (2, 4.96 + 2.6)):
        items.append(["pad", Q(str(num)), "smd", "rect", ["at", x, 1.7], ["size", 1.9, 3.15],
                      ["layers", Q("F.Cu"), Q("F.Mask")]])
    items.append(["model", Q("${KICAD10_3DMODEL_DIR}/Fuse.3dshapes/Fuseholder_Blade_Mini_Keystone_3568.step"),
                  ["offset", ["xyz", 0, 0, 0]], ["scale", ["xyz", 1, 1, 1]], ["rotate", ["xyz", 0, 0, 0]]])
    with open(os.path.join(LIB, "pixel2.pretty", "Fuse_MiniBlade_or_2410.kicad_mod"), "w") as f:
        f.write(dump(items) + "\n")


# Screw terminals, from DEGSON's customer drawings (checked against DEGSON's STEP models):
#   DG128-5.0-XXP-1Y-1000A&Z(H), drawing 200104821: pin 0.8 x 0.8, hole 1.4, pin to wire side 5.2, to back 5.0
#   DG381-3.5-XXP-1Y-00A&Z(H),   drawing 200029229: pin 0.6 x 0.9, hole 1.3, pin to wire side 3.5, to back 3.9
# The courtyards also cover the LCSC alternatives, whose drawings ask for the same pins and pitch:
#   KF128-5.0-2P: pin 0.8 x 0.9, hole 1.4, 5.25 / 5.2       DB125-3.5-3P-GN-S: pin 0.5 x 0.85, hole 1.2, 3.5 / 3.9
# Frame: pin 1 at the origin, further pins towards +X, wires enter from +Y. "tab" is the dovetail on the pin 1 side.
TERMINALS = [
    dict(name="ScrewTerminal_DEGSON_DG128-5.0-02P", n=2, pitch=5.0, drill=1.4, pad=2.8, front=5.2, back=5.0,
         cy_front=5.5, cy_back=5.45, tab=0.6, height=14.1, step=7.3, top=(-2.6, 3.1), screw=1.9),
    dict(name="ScrewTerminal_DEGSON_DG381-3.5-03P", n=3, pitch=3.5, drill=1.3, pad=2.4, front=3.5, back=3.9,
         cy_front=3.75, cy_back=4.15, tab=0.42, height=8.6, step=5.1, top=(-2.1, 2.0), screw=1.4),
]


def write_terminal(t):
    p, x2 = t["pitch"], t["pitch"] * (t["n"] - 0.5)
    x1, xt, b, f = -p / 2, -p / 2 - t["tab"], -t["back"], t["front"]
    items = ["footprint", Q(t["name"]), ["version", 20241229], ["generator", Q("pixel2_gen_lib")], ["layer", Q("F.Cu")],
             ["descr", Q(f"DEGSON screw terminal, {t['n']} pins, {p} mm pitch, wires enter from +Y")],
             ["tags", Q("screw terminal DEGSON")],
             fp_prop("Reference", "REF**", (x1 + x2) / 2, b - 1.2, "F.SilkS"),
             fp_prop("Value", t["name"], (x1 + x2) / 2, f + 1.2, "F.Fab"),
             fp_prop("Footprint", "", 0, 0, "F.Fab", hide=True),
             fp_prop("Datasheet", "", 0, 0, "F.Fab", hide=True),
             fp_prop("Description", "", 0, 0, "F.Fab", hide=True),
             ["attr", "through_hole"],
             fp_rect(x1, b, x2, f, "F.Fab", 0.1), fp_line(xt, b + 1, xt, f - 1, "F.Fab", 0.1),
             fp_text("user", "${REFERENCE}", (x1 + x2) / 2, 0, "F.Fab"),
             # the wire side is left open: it sits at the board edge
             fp_line(x1 - 0.12, b - 0.12, x2 + 0.12, b - 0.12, "F.SilkS"),
             fp_line(x1 - 0.12, b - 0.12, x1 - 0.12, f - 0.8, "F.SilkS"),
             fp_line(x2 + 0.12, b - 0.12, x2 + 0.12, f - 0.8, "F.SilkS"),
             fp_rect(round(xt - 0.25, 3), -t["cy_back"], x2 + 0.25, t["cy_front"], "F.CrtYd", 0.05)]
    for i in range(t["n"]):
        items.append(tht_pad(i + 1, i * p, 0, t["pad"], t["drill"], "rect" if i == 0 else "circle"))
    items.append(["model", Q("${KIPRJMOD}/lib/pixel2.3dshapes/" + t["name"] + ".wrl"),
                  ["offset", ["xyz", 0, 0, 0]], ["scale", ["xyz", 1, 1, 1]], ["rotate", ["xyz", 0, 0, 0]]])
    with open(os.path.join(LIB, "pixel2.pretty", t["name"] + ".kicad_mod"), "w") as fh:
        fh.write(dump(items) + "\n")
    write_terminal_model(t, x1, x2, xt)


def write_terminal_model(t, x1, x2, xt):
    """A simple body to the drawing's outline (VRML; KiCad's unit there is 0.1 inch, Y up)."""
    u = 1 / 2.54
    shapes = []

    def prism(poly, xa, xb, color):      # poly: (y in the footprint frame, z), extruded along X
        n = len(poly)
        pts = [(x * u, -y * u, z * u) for x in (xa, xb) for y, z in poly]
        faces = [list(range(n)), list(range(2 * n - 1, n - 1, -1))] + \
                [[i, i + n, (i + 1) % n + n, (i + 1) % n] for i in range(n)]
        shapes.append("Shape { appearance Appearance { material Material { diffuseColor %s } } geometry IndexedFaceSet "
                      "{ solid FALSE coord Coordinate { point [ %s ] } coordIndex [ %s ] } }" % (
                          color, ", ".join("%.4f %.4f %.4f" % q for q in pts),
                          " ".join(" ".join(map(str, fc)) + " -1" for fc in faces)))

    green, dark, metal = "0.15 0.55 0.25", "0.05 0.05 0.05", "0.75 0.75 0.78"
    b, f, h, st = -t["back"], t["front"], t["height"], t["step"]
    prism([(b, 0), (f, 0), (f, st), (t["top"][1], st + 0.4), (t["top"][1] - 0.6, h), (t["top"][0], h), (b, st)], x1, x2, green)
    prism([(b + 1.2, 0), (b + 1.9, 0), (b + 1.9, st), (b + 1.2, st)], xt, x1, green)
    ym = sum(t["top"]) / 2
    for i in range(t["n"]):
        x, r, w = i * t["pitch"], t["screw"], t["pitch"] * 0.34
        prism([(f - 0.1, 0.25 * st), (f + 0.03, 0.25 * st), (f + 0.03, 0.9 * st), (f - 0.1, 0.9 * st)], x - w, x + w, dark)
        prism([(ym - r, h), (ym + r, h), (ym + r, h + 0.03), (ym - r, h + 0.03)], x - r, x + r, metal)
        prism([(ym - r, h + 0.03), (ym + r, h + 0.03), (ym + r, h + 0.05), (ym - r, h + 0.05)], x - 0.25, x + 0.25, dark)
        prism([(-0.35, -3.5), (0.35, -3.5), (0.35, 0), (-0.35, 0)], x - 0.4, x + 0.4, metal)
    with open(os.path.join(LIB, "pixel2.3dshapes", t["name"] + ".wrl"), "w") as fh:
        fh.write("#VRML V2.0 utf8\n" + "\n".join(shapes) + "\n")


if __name__ == "__main__":
    write_symbols()
    write_xiao_fp()
    write_fuse_fp()
    for t in TERMINALS:
        write_terminal(t)
    print("wrote lib/pixel2.kicad_sym and the footprints in lib/pixel2.pretty")
