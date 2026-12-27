"""Generate pixel2.kicad_sch from design.PARTS.

Every pin gets a short wire stub and a local net label, grouped by functional block.
UUIDs are derived from reference designators so regenerating keeps the PCB links stable.
"""
import datetime
import math
import os
import uuid

import design
from sexpr import Q, dump, find, find_all
from symlib import get_symbol, pins

HERE = os.path.dirname(os.path.abspath(__file__))
PROJ = os.path.join(HERE, "..")
EXTRA_LIBS = {"pixel2": os.path.join(PROJ, "lib", "pixel2.kicad_sym")}
NS = uuid.UUID("a3b0c7de-5b1e-4b51-9d0e-7c1f2e4d8a22")
PROJECT = "pixel2"
ROOT_UUID = str(uuid.uuid5(NS, "root"))
GRID = 1.27
LABEL_STUB = 2.54


def uid(*parts):
    return Q(str(uuid.uuid5(NS, ":".join(str(p) for p in parts))))


def snap(v, g=GRID):
    return round(round(v / g) * g, 4)


FONT = ["effects", ["font", ["size", 1.27, 1.27]]]

_sym_cache = {}


def sym(lib_id):
    if lib_id not in _sym_cache:
        s = get_symbol(lib_id, EXTRA_LIBS)
        _sym_cache[lib_id] = (s, pins(s))
    return _sym_cache[lib_id]


def unit_pins(lib_id, unit):
    _, ps = sym(lib_id)
    return [p for p in ps if p["unit"] in (unit, 0)]


def units_of(lib_id):
    _, ps = sym(lib_id)
    return sorted({p["unit"] for p in ps if p["unit"] > 0}) or [1]


def label_len(text):
    return 1.0 * len(text) + 1.5


def item_box(part, unit):
    """Bounding box (dx_min, dy_min, dx_max, dy_max) in sheet coords relative to symbol origin, incl. labels."""
    ps = unit_pins(part["lib_id"], unit)
    xs, ys = [0.0], [0.0]
    for p in ps:
        px, py = p["x"], -p["y"]
        a = math.radians(p["angle"] + 180)
        dx, dy = round(math.cos(a)), -round(math.sin(a))
        net = part["nets"].get(p["number"], "")
        ext = LABEL_STUB + (label_len(net) if net else 1.0)
        xs += [px, px + dx * ext]
        ys += [py, py + dy * ext]
        # body side of the pin
        xs.append(px - dx * p["length"] - dx * 4)
        ys.append(py - dy * p["length"] - dy * 4)
    # Reserve two lines above all pins and labels. Library field positions
    # assume point-to-point wiring and can overlap the generated net labels.
    half = max(abs(min(xs)), max(xs), 0.75 * max(len(part["value"]), len(part["ref"])))
    return -half - 3, min(ys) - 10, half + 3, max(ys) + 4


def property_node(name, value, at, lib_prop=None, hide=False):
    eff = find(lib_prop, "effects") if lib_prop else None
    node = ["property", Q(name), Q(value), ["at", at[0], at[1], at[2]], ["show_name", "no"], ["do_not_autoplace", "no"]]
    if hide:
        node.append(["hide", "yes"])
    node.append(eff if eff else FONT)
    return node


def symbol_instance(part, unit, X, Y):
    lib_s, _ = sym(part["lib_id"])
    lib_props = {p[1]: p for p in find_all(lib_s, "property")}
    ref = part["ref"]
    node = ["symbol", ["lib_id", Q(part["lib_id"])], ["at", X, Y, 0], ["unit", unit], ["body_style", 1],
            ["exclude_from_sim", "no"], ["in_bom", "yes" if part.get("in_bom", True) else "no"], ["on_board", "yes"],
            ["in_pos_files", "yes"], ["dnp", "yes" if part["dnp"] else "no"], ["uuid", uid("sym", ref, unit)]]

    def at_of(name):
        lp = lib_props.get(name)
        if lp:
            a = find(lp, "at")
            return (snap(X + float(a[1]), 0.01), snap(Y - float(a[2]), 0.01), float(a[3]) if len(a) > 3 else 0)
        return (X, Y, 0)

    top = Y + item_box(part, unit)[1]
    node.append(property_node("Reference", ref, (X, snap(top + 2), 0)))
    node.append(property_node("Value", part["value"], (X, snap(top + 5), 0)))
    node.append(property_node("Footprint", part["footprint"], (X, Y, 0), lib_props.get("Footprint"), hide=True))
    ds = lib_props.get("Datasheet")
    node.append(property_node("Datasheet", str(ds[2]) if ds else "", (X, Y, 0), ds, hide=True))
    de = lib_props.get("Description")
    node.append(property_node("Description", str(de[2]) if de else "", (X, Y, 0), de, hide=True))
    if part.get("lcsc"):
        node.append(property_node("LCSC", part["lcsc"], (X, Y, 0), hide=True))
    if part.get("mpn"):
        node.append(property_node("MPN", part["mpn"], (X, Y, 0), hide=True))
    for p in unit_pins(part["lib_id"], unit):
        node.append(["pin", Q(p["number"]), ["uuid", uid("pin", ref, p["number"])]])
    node.append(["instances", ["project", Q(PROJECT), ["path", Q("/" + ROOT_UUID), ["reference", Q(ref)], ["unit", unit]]]])
    return node


def label(net, x, y, angle):
    just = "left bottom" if angle in (0, 90) else "right bottom"
    return ["label", Q(net), ["at", x, y, angle],
            ["effects", ["font", ["size", 1.27, 1.27]], ["justify"] + just.split()],
            ["uuid", uid("label", net, x, y)]]


def wire(x1, y1, x2, y2):
    return ["wire", ["pts", ["xy", x1, y1], ["xy", x2, y2]], ["stroke", ["width", 0], ["type", "default"]],
            ["uuid", uid("wire", x1, y1, x2, y2)]]


def connect_pins(part, unit, X, Y, out):
    seen = set()
    for p in unit_pins(part["lib_id"], unit):
        px, py = snap(X + p["x"]), snap(Y - p["y"])
        num = p["number"]
        if (px, py) in seen:
            continue
        seen.add((px, py))
        if num in part["nc"]:
            out.append(["no_connect", ["at", px, py], ["uuid", uid("nc", part["ref"], num)]])
            continue
        net = part["nets"].get(num)
        if net is None:
            raise SystemExit(f"{part['ref']} pin {num} ({p['name']}) has no net and is not marked NC")
        ang = int(p["angle"] + 180) % 360
        dx, dy = round(math.cos(math.radians(ang))), -round(math.sin(math.radians(ang)))
        ex, ey = snap(px + dx * LABEL_STUB), snap(py + dy * LABEL_STUB)
        out.append(wire(px, py, ex, ey))
        out.append(label(net, ex, ey, ang))


def text(s, x, y, size=2.54, bold=True, valign="bottom"):
    font = ["font", ["size", size, size]]
    if bold:
        font.append(["bold", "yes"])
    return ["text", Q(s), ["exclude_from_sim", "no"], ["at", x, y, 0],
            ["effects", font, ["justify", "left", valign]], ["uuid", uid("text", s[:40], x, y)]]


def rectangle(x1, y1, x2, y2):
    return ["rectangle", ["start", x1, y1], ["end", x2, y2], ["stroke", ["width", 0.2], ["type", "dash"]],
            ["fill", ["type", "none"]], ["uuid", uid("rect", x1, y1)]]


BLOCK_ORDER = ["Power input", "5V buck", "Current sense", "Xiao", "Input", "Data", "Outputs", "Mechanical"]
BLOCK_W = {"Data": 155, "Outputs": 170}


def layout():
    """Return list of (part, unit, X, Y), block rectangles and the sheet size."""
    placed, rects = [], []
    sheet_w = 841 - 20
    cur_x, cur_y, row_h = 15.0, 25.0, 0.0
    for block in BLOCK_ORDER:
        items = [(p, u) for p in design.PARTS if p["block"] == block for u in units_of(p["lib_id"])]
        if block == "Mechanical":
            pass
        max_w = BLOCK_W.get(block, 180)
        # lay items in rows inside the block
        bx, by, bh, bw = 0.0, 8.0, 0.0, 0.0
        local = []
        for p, u in items:
            x0, y0, x1, y1 = item_box(p, u)
            w, h = max(x1 - x0, 16.0), y1 - y0
            if bx + w > max_w and bx > 0:
                bx, by, bh = 0.0, by + bh, 0.0
            local.append((p, u, bx - x0, by - y0))
            bx += w
            bh = max(bh, h)
            bw = max(bw, bx)
        block_w, block_h = bw + 6, by + bh + 4
        if cur_x + block_w > sheet_w and cur_x > 15:
            cur_x, cur_y, row_h = 15.0, cur_y + row_h + 8, 0.0
        for p, u, lx, ly in local:
            placed.append((p, u, snap(cur_x + 3 + lx, 2.54), snap(cur_y + ly, 2.54)))
        rects.append((block, cur_x, cur_y, cur_x + block_w, cur_y + block_h))
        cur_x += block_w + 8
        row_h = max(row_h, block_h)
    total_h = cur_y + row_h + 15
    return placed, rects, total_h


def pwr_flags(x0, y0, out):
    s, ps = sym("power:PWR_FLAG")
    pin = ps[0]
    for i, net in enumerate(design.PWR_FLAGS):
        X, Y = snap(x0 + i * 22, 2.54), snap(y0, 2.54)
        ref = f"#FLG0{i + 1:02d}"
        node = ["symbol", ["lib_id", Q("power:PWR_FLAG")], ["at", X, Y, 0], ["unit", 1], ["body_style", 1],
                ["exclude_from_sim", "no"], ["in_bom", "yes"], ["on_board", "yes"], ["in_pos_files", "yes"],
                ["dnp", "no"], ["uuid", uid("flag", net)],
                property_node("Reference", ref, (X, Y + 3.81, 0), hide=True),
                property_node("Value", "PWR_FLAG", (X, Y - 3.81, 0)),
                property_node("Footprint", "", (X, Y, 0), hide=True),
                property_node("Datasheet", "", (X, Y, 0), hide=True),
                property_node("Description", "", (X, Y, 0), hide=True),
                ["pin", Q("1"), ["uuid", uid("flagpin", net)]],
                ["instances", ["project", Q(PROJECT), ["path", Q("/" + ROOT_UUID), ["reference", Q(ref)], ["unit", 1]]]]]
        out.append(node)
        px, py = snap(X + pin["x"]), snap(Y - pin["y"])
        out.append(wire(px, py, px, py + LABEL_STUB))
        out.append(label(net, px, py + LABEL_STUB, 270))


NOTES = """Pixel2: 2-output addressable LED strip controller for a Seeed XIAO (nRF52840 / nRF54L15 / ESP32 versions)
- 5-24 V input, same voltage out, 6 A total. F3 (slow-blow) protects the input, Q1/Q2 block reverse polarity at J1.
- JP1: fit 2-3 for buck (6-24 V), 1-2 only for regulated 5 V. Never change under power.
  With 1-2 fitted and more than 5 V applied, D6 clamps the logic rail and F4 opens. Replace F4 afterwards.
- SENSOR IN takes 0-5 V: R12 and D7 clamp it to the 3.3 V rail.
- JP2: close to run from J1. REMOVE before connecting USB.
- All strip current passes RS1, so the INA238 (0x40) can count pixels and measure real current. Wire far-end
  injection V+ from the strip's output terminal, not from the supply, or it is not measured.
- One fuse per output: Keystone 3568 mini blade holder, or a 2410 SMD fuse on the pads between its pins.
- U2/U4 raise data to 5 V. R14/R15 hold their inputs low while the XIAO resets, so they drive the strips' data
  lines low and the strips keep their last frame. Their outputs are always enabled.
- Follow the strip manufacturer wiring for backup data (BI).
- Data on D10 and D3. Leave D8 and D9 free: the nRF SPI controllers use them as clock pins.
- The board can also be powered backwards through a strip's V+/GND (data pigtail only). No current sensing then,
  J1 becomes live, and F3 and reverse protection are bypassed. Use one supply only."""


def build():
    placed, rects, total_h = layout()
    paper_h = max(594, math.ceil(total_h + 90))
    items = []
    lib_ids = []
    for p, u, X, Y in placed:
        if p["lib_id"] not in lib_ids:
            lib_ids.append(p["lib_id"])
    lib_ids.append("power:PWR_FLAG")
    lib_symbols = ["lib_symbols"] + [sym(l)[0] for l in lib_ids]

    for p, u, X, Y in placed:
        items.append(symbol_instance(p, u, X, Y))
        connect_pins(p, u, X, Y, items)
    for name, x1, y1, x2, y2 in rects:
        items.append(rectangle(snap(x1), snap(y1), snap(x2), snap(y2)))
        items.append(text(name, snap(x1 + 2), snap(y1 + 5)))
    flags_y = total_h + 10
    items.append(text("Power flags (ERC)", 17.78, flags_y - 6, size=1.8))
    pwr_flags(20, flags_y + 4, items)
    notes_y = flags_y + 22
    items.append(text(NOTES, 17.78, notes_y, size=1.8, bold=False, valign="top"))

    sch = ["kicad_sch", ["version", 20260306], ["generator", Q("eeschema")], ["generator_version", Q("10.0")],
           ["uuid", Q(ROOT_UUID)],
           ["paper", Q("User"), 841, paper_h],
           ["title_block", ["title", Q("Pixel2 addressable LED controller")],
            ["date", Q(datetime.date.today().isoformat())], ["rev", Q("0.3")],
            ["company", Q("Patrik Svoboda")],
            ["comment", 1, Q("Generated by gen/gen_sch.py from gen/design.py - edit design.py, then regenerate")]],
           lib_symbols] + items + [
        ["sheet_instances", ["path", Q("/"), ["page", Q("1")]]],
        ["embedded_fonts", "no"]]
    out = os.path.join(PROJ, f"{PROJECT}.kicad_sch")
    with open(out, "w") as f:
        f.write(dump(sch) + "\n")
    print(f"wrote {out}: {len(placed)} symbol units, paper 841x{paper_h}")


if __name__ == "__main__":
    build()
