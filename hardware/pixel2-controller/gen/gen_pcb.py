"""Generate pixel2.kicad_pcb: outline, placement, nets, power copper and zones.

Run with KiCad's bundled Python (it provides pcbnew):
  /Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3 gen_pcb.py

Coordinates are in mm, origin at the board's top-left corner, Y down.
"""
import math
import os
import sys
import uuid

import pcbnew

HERE = os.path.dirname(os.path.abspath(__file__))
PROJ = os.path.abspath(os.path.join(HERE, ".."))
sys.path.insert(0, HERE)
import design  # noqa: E402
from sexpr import find_all  # noqa: E402
from symlib import get_symbol, pins as sym_pins  # noqa: E402

EXTRA_LIBS = {"pixel2": os.path.join(PROJ, "lib", "pixel2.kicad_sym")}

KICAD_FP = "/Applications/KiCad/KiCad.app/Contents/SharedSupport/footprints"
LOCAL_FP = os.path.join(PROJ, "lib", "pixel2.pretty")
NS = uuid.UUID("a3b0c7de-5b1e-4b51-9d0e-7c1f2e4d8a22")  # same namespace as gen_sch.py

W, H = 63.2, 32.0
ORIGIN = (100.0, 60.0)  # where the board sits on the KiCad canvas

def mm(v):
    return pcbnew.FromMM(v)


def pt(x, y):
    return pcbnew.VECTOR2I(mm(ORIGIN[0] + x), mm(ORIGIN[1] + y))


# ------------------------------------------------------------------ fixed placement (x, y, rotation deg)
FIXED = {
    # left end: XIAO (USB-C out of the edge, antenna over the copper-free area) and the power input
    "J5": (11.0, 9.3, 90),
    "J1": (5.4, 23.3, 270),     # pin 1 V+ above, pin 2 GND below; wire side 0.2 mm inside the edge
    "Q1": (14.6, 23.4, 180),    # reverse-polarity FET: drain (input) left, source right
    "D2": (18.1, 19.7, 180), "R1": (14.3, 19.7, 180),   # gate clamp and pull-down right at the gate
    "D1": (20.6, 27.6, 270),    # TVS: cathode (VIN) up
    "C1": (27.5, 27.2, 270), "C2": (33.9, 30.2, 0),
    "H1": (24.4, 15.2, 0), "H2": (60.75, 3.0, 0),
    # current sense: shunt between the input band and the fuses, INA226 above it
    "RS1": (33.9, 23.4, 90),    # VIN below, VLED above
    "R7": (31.3, 17.9, 180), "R6": (31.3, 15.65, 90), "C8": (30.75, 13.4, 180),
    "U3": (30.0, 9.4, 270), "C9": (27.3, 10.2, 90),
    "R9": (27.2, 5.4, 180), "R8": (27.2, 3.9, 180), "R10": (27.2, 2.4, 180),
    # buck, above the fuses
    "U1": (46.5, 11.2, 90), "L1": (38.2, 10.6, 0),
    "C3": (42.5, 13.3, 90), "C4": (47.9, 15.8, 0), "C5": (45.4, 6.65, 180),
    "C7": (38.1, 6.85, 0), "C6": (38.1, 14.4, 0),
    "R3": (50.8, 7.8, 180), "R4": (50.8, 9.4, 0), "R2": (50.8, 12.5, 0),
    "D4": (34.3, 6.0, 90), "R5": (34.1, 12.6, 180), "D3": (34.1, 14.2, 180),
    # button header
    "R11": (37.0, 1.5, 0), "J4": (41.5, 1.8, 90),
    "D5": (50.4, 1.4, 0), "R12": (50.4, 3.1, 0), "C10": (50.4, 4.6, 180),
    # data buffers and series resistors, next to the strip terminals
    "U2": (56.2, 2.1, 180), "U4": (56.2, 5.75, 180), "C11": (53.4, 1.95, 270),
    "R14": (53.4, 5.0, 90), "R15": (53.4, 8.05, 90), "R16": (60.3, 6.3, 0), "R17": (60.3, 7.8, 0),
    # fuses and strip terminals, pin 1 (V+) at the bottom of each
    "F1": (39.6, 18.7, 0), "F2": (39.6, 26.2, 0),
    "J2": (59.2, 17.9, 90), "J3": (59.2, 29.6, 90),     # wire side 0.5 mm inside the edge
}
ANCHOR = {}   # every part is placed by hand; auto_place() is only a fallback for new parts

ANTENNA = (17.7, 0.0, 25.4, 17.9)   # no copper on either layer around the XIAO's antenna end
# areas small parts must not be auto-placed into (x1, y1, x2, y2)
KEEP_OUT = [(0.0, 0.0, 25.4, 18.7)]
KEEP_OUT_EXCEPT = set()


def load_fp(spec):
    lib, name = spec.split(":", 1)
    path = LOCAL_FP if lib == "pixel2" else os.path.join(KICAD_FP, lib + ".pretty")
    fp = pcbnew.FootprintLoad(path, name)
    if fp is None:
        raise SystemExit(f"footprint not found: {spec}")
    fp.SetFPID(pcbnew.LIB_ID(lib, name))
    return fp


def courtyard_box(fp, margin=0.0):
    cy = fp.GetCourtyard(pcbnew.F_CrtYd)
    bb = cy.BBox() if cy.OutlineCount() else fp.GetBoundingBox(False, False)
    return (pcbnew.ToMM(bb.GetLeft()) - ORIGIN[0] - margin, pcbnew.ToMM(bb.GetTop()) - ORIGIN[1] - margin,
            pcbnew.ToMM(bb.GetRight()) - ORIGIN[0] + margin, pcbnew.ToMM(bb.GetBottom()) - ORIGIN[1] + margin)


def overlap(a, b):
    return a[0] < b[2] and b[0] < a[2] and a[1] < b[3] and b[1] < a[3]


def pad_pos(fp, num):
    for p in fp.Pads():
        if p.GetNumber() == num:
            v = p.GetPosition()
            return pcbnew.ToMM(v.x) - ORIGIN[0], pcbnew.ToMM(v.y) - ORIGIN[1]
    raise KeyError(f"{fp.GetReference()} pad {num}")


def place(fp, x, y, rot):
    fp.SetOrientationDegrees(rot)
    fp.SetPosition(pt(x, y))


def build():
    board = pcbnew.BOARD()
    ds = board.GetDesignSettings()
    board.SetCopperLayerCount(2)

    # nets
    netinfo = {}
    for name in sorted(design.nets()):
        ni = pcbnew.NETINFO_ITEM(board, "/" + name)  # root-sheet label nets are "/NAME" in KiCad
        board.Add(ni)
        netinfo[name] = ni

    fps = {}
    boxes = []
    parts = {p["ref"]: p for p in design.PARTS}
    order = list(FIXED) + [r for r in parts if r not in FIXED and r in ANCHOR] + \
        [r for r in parts if r not in FIXED and r not in ANCHOR]
    for ref in order:
        p = parts[ref]
        fp = load_fp(p["footprint"])
        fp.SetReference(ref)
        fp.SetValue(p["value"])
        sym_uuid = str(uuid.uuid5(NS, f"sym:{ref}:1"))
        fp.SetPath(pcbnew.KIID_PATH(f"/{sym_uuid}"))
        fp.SetSheetname("/")
        fp.SetSheetfile("pixel2.kicad_sch")
        lib_sym = get_symbol(p["lib_id"], EXTRA_LIBS)
        for prop in find_all(lib_sym, "property"):
            if prop[1] == "Description":
                fp.SetLibDescription(str(prop[2]))
                fp.SetField("Description", str(prop[2]))
            if prop[1] == "Datasheet" and str(prop[2]):
                fp.SetField("Datasheet", str(prop[2]))
        pin_names = {pp["number"]: pp["name"] for pp in sym_pins(lib_sym)}
        small = p["footprint"].split(":")[1].split("_")[0] in ("R", "C", "L", "LED", "D") and not p.get("tht")
        # no room for designators on the silkscreen; they are on the fab layer (see the assembly drawing)
        if True:
            fp.Reference().SetLayer(pcbnew.F_Fab)
        if p.get("lcsc"):
            fp.SetField("LCSC", p["lcsc"])
        if p.get("mpn"):
            fp.SetField("MPN", p["mpn"])
        if p["dnp"]:
            fp.SetDNP(True)
        if not p.get("in_bom", True):
            fp.SetExcludedFromBOM(True)
            fp.SetExcludedFromPosFiles(True)
        for f in fp.GetFields():  # extra fields (LCSC, MPN, Datasheet, Description) are data, not silkscreen text
            if f.GetName() not in ("Reference", "Value"):
                f.SetVisible(False)
        board.Add(fp)
        for pad in fp.Pads():
            num = pad.GetNumber()
            net = p["nets"].get(num)
            if net:
                pad.SetNet(netinfo[net])
            elif num in p["nc"]:
                # same name KiCad gives a no-connect pin, so schematic parity stays clean
                pin_name = (pin_names.get(num) or "Pin_" + num).replace("/", "{slash}")
                nm = f"unconnected-({ref}-{pin_name}-Pad{num})"
                ni = board.FindNet(nm)
                if not ni:
                    ni = pcbnew.NETINFO_ITEM(board, nm)
                    board.Add(ni)
                pad.SetNet(ni)
        if ref == "U3":  # 0.5 mm pitch: 0.15 mm between its own pads
            fp.SetLocalClearance(mm(0.15))
        fps[ref] = fp

        if ref in FIXED:
            place(fp, *FIXED[ref])
        elif ref in ANCHOR:
            aref, apad = ANCHOR[ref]
            ax, ay = pad_pos(fps[aref], apad)
            if not auto_place(fp, ax, ay, boxes, ref):
                raise SystemExit(f"could not place {ref} near {aref}.{apad}")
        else:
            raise SystemExit(f"no placement rule for {ref}")
        boxes.append((ref, courtyard_box(fp)))

    check_overlaps(boxes)
    outline(board)
    edge_keepout(board)
    antenna_keepout(board)
    silkscreen(board)
    power_copper(board, netinfo, fps)
    return board, fps


def auto_place(fp, ax, ay, boxes, ref):
    """Spiral search for a free spot near (ax, ay)."""
    step = 0.5
    for r in range(0, 60):
        ring = [(0.0, 0.0)] if r == 0 else [
            (r * step * math.cos(t), r * step * math.sin(t)) for t in [k * math.pi / (4 * r) for k in range(8 * r)]]
        for dx, dy in ring:
            for rot in (0, 90):
                x, y = round((ax + dx) * 4) / 4, round((ay + dy) * 4) / 4
                place(fp, x, y, rot)
                b = courtyard_box(fp)
                if b[0] < 0.5 or b[1] < 0.5 or b[2] > W - 0.5 or b[3] > H - 0.5:
                    continue
                if any(overlap(b, o) for _, o in boxes):
                    continue
                if ref not in KEEP_OUT_EXCEPT and any(overlap(b, k) for k in KEEP_OUT):
                    continue
                return True
    return False


def check_overlaps(boxes):
    bad = []
    for i, (ra, a) in enumerate(boxes):
        for rb, b in boxes[i + 1:]:
            if overlap(a, b):
                bad.append((ra, rb))
    if bad:
        print("WARNING courtyard overlaps:", bad)


def outline(board):
    r = 2.0
    corners = [(r, 0), (W - r, 0), (W, r), (W, H - r), (W - r, H), (r, H), (0, H - r), (0, r)]
    segs = [((r, 0), (W - r, 0)), ((W, r), (W, H - r)), ((W - r, H), (r, H)), ((0, H - r), (0, r))]
    for a, b in segs:
        s = pcbnew.PCB_SHAPE(board, pcbnew.SHAPE_T_SEGMENT)
        s.SetStart(pt(*a))
        s.SetEnd(pt(*b))
        s.SetLayer(pcbnew.Edge_Cuts)
        s.SetWidth(mm(0.1))
        board.Add(s)
    for cx, cy, sa in [(r, r, 180), (W - r, r, 270), (W - r, H - r, 0), (r, H - r, 90)]:
        s = pcbnew.PCB_SHAPE(board, pcbnew.SHAPE_T_ARC)
        s.SetCenter(pt(cx, cy))
        s.SetStart(pt(cx + r * math.cos(math.radians(sa)), cy + r * math.sin(math.radians(sa))))
        s.SetArcAngleAndEnd(pcbnew.EDA_ANGLE(90, pcbnew.DEGREES_T), True)
        s.SetLayer(pcbnew.Edge_Cuts)
        s.SetWidth(mm(0.1))
        board.Add(s)


def track_keepout(board, layer, pts):
    """No tracks of any net on this layer inside pts (vias, pads and zone fill still allowed)."""
    z = pcbnew.ZONE(board)
    z.SetIsRuleArea(True)
    z.SetDoNotAllowTracks(True)
    z.SetDoNotAllowVias(False)
    z.SetDoNotAllowZoneFills(False)
    z.SetDoNotAllowPads(False)
    z.SetDoNotAllowFootprints(False)
    z.SetLayer(layer)
    ol = z.Outline()
    ol.NewOutline()
    for x, y in pts:
        ol.Append(mm(ORIGIN[0] + x), mm(ORIGIN[1] + y))
    board.Add(z)


def edge_keepout(board, w=0.6):
    """No tracks or vias within w of the board edge (zone fills and pads are still allowed)."""
    for x1, y1, x2, y2 in [(0, 0, W, w), (0, H - w, W, H), (0, 0, w, H), (W - w, 0, W, H)]:
        z = pcbnew.ZONE(board)
        z.SetIsRuleArea(True)
        z.SetDoNotAllowTracks(True)
        z.SetDoNotAllowVias(True)
        z.SetDoNotAllowZoneFills(False)
        z.SetDoNotAllowPads(False)
        z.SetDoNotAllowFootprints(False)
        ls = pcbnew.LSET()
        ls.AddLayer(pcbnew.F_Cu)
        ls.AddLayer(pcbnew.B_Cu)
        z.SetLayerSet(ls)
        ol = z.Outline()
        ol.NewOutline()
        for x, y in rect(x1, y1, x2, y2):
            ol.Append(mm(ORIGIN[0] + x), mm(ORIGIN[1] + y))
        board.Add(z)


def zone(board, net, layer, pts, priority=0, clearance=0.3, min_width=0.25, thermal=True, name=None):
    z = pcbnew.ZONE(board)
    z.SetLayer(layer)
    z.SetNet(net)
    z.SetAssignedPriority(priority)
    z.SetLocalClearance(mm(clearance))
    z.SetMinThickness(mm(min_width))
    z.SetPadConnection(pcbnew.ZONE_CONNECTION_THERMAL if thermal else pcbnew.ZONE_CONNECTION_FULL)
    z.SetThermalReliefGap(mm(0.3))
    z.SetIslandRemovalMode(pcbnew.ISLAND_REMOVAL_MODE_ALWAYS)
    z.SetThermalReliefSpokeWidth(mm(0.5))
    if name:
        z.SetZoneName(name)
    ol = z.Outline()
    ol.NewOutline()
    for x, y in pts:
        ol.Append(mm(ORIGIN[0] + x), mm(ORIGIN[1] + y))
    board.Add(z)
    return z


def rect(x1, y1, x2, y2):
    return [(x1, y1), (x2, y1), (x2, y2), (x1, y2)]


def antenna_keepout(board):
    z = pcbnew.ZONE(board)
    z.SetIsRuleArea(True)
    z.SetDoNotAllowTracks(True)
    z.SetDoNotAllowVias(True)
    z.SetDoNotAllowZoneFills(True)
    z.SetDoNotAllowPads(False)      # the XIAO's own D6/D7 pins and the mounting hole stand in it
    z.SetDoNotAllowFootprints(False)
    ls = pcbnew.LSET()
    ls.AddLayer(pcbnew.F_Cu)
    ls.AddLayer(pcbnew.B_Cu)
    z.SetLayerSet(ls)
    z.SetZoneName("ANTENNA")
    ol = z.Outline()
    ol.NewOutline()
    for x, y in rect(*ANTENNA):
        ol.Append(mm(ORIGIN[0] + x), mm(ORIGIN[1] + y))
    board.Add(z)


LABELS = [  # text, x, y, angle, size
    ("+", 8.6, 19.3, 0, 0.9), ("-", 11.4, 28.3, 0, 1.0), ("PWR IN", 14.9, 28.3, 0, 0.9), ("5-24V 6A", 14.75, 30.1, 0, 0.9),
    ("V+", 53.95, 17.9, 90, 0.9), ("D", 53.95, 14.4, 90, 0.9), ("G", 53.95, 10.9, 90, 0.9),
    ("V+", 53.95, 29.6, 90, 0.9), ("D", 53.95, 26.1, 90, 0.9), ("G", 53.95, 22.6, 90, 0.9),
    ("5V", 41.5, 4.3, 0, 0.8), ("IN", 44.04, 4.3, 0, 0.8), ("G", 46.58, 4.3, 0, 0.8),
]


def silkscreen(board):
    for s, x, y, ang, size in LABELS:
        t = pcbnew.PCB_TEXT(board)
        t.SetText(s)
        t.SetPosition(pt(x, y))
        t.SetTextAngle(pcbnew.EDA_ANGLE(ang, pcbnew.DEGREES_T))
        t.SetTextSize(pcbnew.VECTOR2I(mm(size), mm(size)))
        t.SetTextThickness(mm(0.15))
        t.SetLayer(pcbnew.F_SilkS)
        board.Add(t)


def power_copper(board, net, fps):
    F, B = pcbnew.F_Cu, pcbnew.B_Cu
    solid = dict(clearance=0.3, thermal=False)
    # input terminal -> FET drain
    zone(board, net["VIN_RAW"], F, rect(2.2, 20.6, 13.1, 25.9), priority=5, name="VIN_RAW", **solid)
    # FET source -> TVS, bulk capacitor -> shunt. Pin 4 (gate) is at the top of the source side.
    zone(board, net["VIN"], F,
         [(16.1, 22.2), (18.5, 22.2), (18.5, 18.9), (19.8, 18.9), (19.8, 20.2), (31.0, 20.2), (31.0, 25.2), (35.7, 25.2),
          (35.7, 28.6), (33.4, 28.6), (33.4, 31.0), (31.4, 31.0), (31.4, 28.6), (28.8, 28.6), (28.8, 26.6), (18.7, 26.6),
          (18.7, 25.9), (16.1, 25.9)], priority=5, name="VIN", **solid)
    # shunt -> both fuses
    zone(board, net["VLED"], F,
         [(32.2, 19.6), (33.2, 18.8), (36.3, 18.8), (36.3, 17.1), (43.2, 17.1), (43.2, 31.2), (36.6, 31.2), (36.6, 23.4),
          (34.4, 23.4), (34.4, 21.4), (32.2, 21.4)],
         priority=5, name="VLED", **solid)
    # fuse -> strip terminals
    zone(board, net["VOUT1"], F,
         [(46.0, 17.2), (51.2, 17.2), (51.2, 16.2), (60.6, 16.2), (60.6, 19.6), (51.2, 19.6), (51.2, 23.6), (46.0, 23.6)],
         priority=5, name="VOUT1", **solid)
    zone(board, net["VOUT2"], F,
         [(46.0, 24.7), (51.2, 24.7), (51.2, 27.9), (60.6, 27.9), (60.6, 31.2), (46.0, 31.2)],
         priority=5, name="VOUT2", **solid)
    # buck: input capacitors and VIN/EN pins; inductor -> output capacitors
    zone(board, net["VIN"], F,
         [(41.3, 13.9), (43.7, 13.9), (43.7, 15.9), (45.5, 15.9), (45.5, 12.9), (47.75, 12.9), (47.75, 16.7), (41.3, 16.7)],
         priority=6, name="VIN_buck", **solid)
    zone(board, net["+5V"], F, rect(35.3, 5.5, 37.7, 15.7), priority=5, name="5V", **solid)

    # keep autorouted tracks off the strip-current copper so it stays one solid piece
    for pts in (rect(2.2, 20.6, 13.1, 25.9),                                               # VIN_RAW
                rect(16.1, 22.2, 18.5, 25.9), rect(18.5, 18.9, 19.8, 20.2), rect(18.5, 20.2, 31.0, 26.6),  # VIN
                rect(28.8, 26.6, 35.7, 28.6), rect(34.2, 25.2, 35.7, 28.6),
                rect(31.2, 28.3, 33.4, 31.0),                                              # C2
                rect(34.2, 21.4, 35.6, 25.2),                                              # under the shunt
                rect(36.3, 17.1, 43.2, 31.2), rect(34.5, 19.6, 36.6, 21.4),                # VLED
                rect(46.0, 17.2, 51.2, 23.6), rect(51.2, 16.2, 60.6, 19.6),                # VOUT1
                rect(46.0, 24.7, 51.2, 31.2), rect(51.2, 27.9, 60.6, 31.2),                # VOUT2
                rect(41.3, 13.9, 43.7, 16.7), rect(45.5, 14.6, 47.75, 16.7),               # buck input
                rect(35.3, 8.3, 37.7, 15.7)):                                              # +5V, open at the top
        track_keepout(board, F, pts)
    # bottom layer under the power path: ground return for the strip current; signals pass above it
    for pts in (rect(1.5, 22.8, 38.0, 31.4), rect(38.0, 17.1, 52.0, 31.4)):
        track_keepout(board, B, pts)
    # GND everywhere else on both layers; the bottom is the return path for the strip current
    zone(board, net["GND"], B, rect(0.3, 0.3, W - 0.3, H - 0.3), clearance=0.2, min_width=0.2, name="GND_bottom")
    zone(board, net["GND"], F, rect(0.3, 0.3, W - 0.3, H - 0.3), clearance=0.2, min_width=0.2, name="GND_top")

    # TVS and bulk capacitor minus: vias to the bottom plane
    for ref, dxs in (("D1", (-1.6, 1.6)), ("C1", (-1.6,))):     # C1's right side belongs to VIN
        ax, _ = pad_pos(fps[ref], "2")
        for dx in dxs:
            via(board, net["GND"], ax + dx, 29.4)
            track(board, net["GND"], [(ax, 29.4), (ax + dx, 29.4)], 0.6)
    sense(board, net, fps)
    left_signals(board, net, fps)


def sense(board, net, fps):
    """Kelvin taps from the inner edges of the shunt pads, filter, INA226 sense and bus voltage pins, all on top."""
    s1, s2 = pad_pos(fps["RS1"], "1"), pad_pos(fps["RS1"], "2")
    r6i, r6o = pad_pos(fps["R6"], "1"), pad_pos(fps["R6"], "2")
    r7i, r7o = pad_pos(fps["R7"], "1"), pad_pos(fps["R7"], "2")
    cp, cn = pad_pos(fps["C8"], "1"), pad_pos(fps["C8"], "2")
    p8, p9, p10 = (pad_pos(fps["U3"], n) for n in ("8", "9", "10"))
    # the VIN tap passes under R7's body, which bridges the VLED tap over it
    track(board, net["VIN"], [s1, (s1[0], 24.9), (31.3, 24.9), r6i], 0.2)
    track(board, net["VLED"], [s2, (s2[0], 21.9), (31.8, 21.9), (31.8, 18.5), r7i], 0.2)
    track(board, net["INA_P"], [r6o, cp, (cp[0] - 0.1, 12.9), (p10[0], 12.5), p10], 0.2)
    track(board, net["INA_N"], [r7o, (30.4, 17.2), (30.4, 14.2), cn, (cn[0] + 0.1, 13.0), (p9[0], 12.6), p9], 0.2)
    # bus voltage: out through the gap between the INA226's pin rows
    track(board, net["VLED"], [p8, (p8[0], 9.7), (32.5, 9.7), (32.5, 17.4), r7i], 0.2)


def left_signals(board, net, fps):
    """Everything that leaves the XIAO runs right on the bottom, between the antenna area and the ground return path."""
    B = pcbnew.B_Cu
    xp = lambda n: pad_pos(fps["J5"], n)
    small = dict(d=0.7, drill=0.3)
    # to the INA226 and its pull-ups: nested, so nothing crosses
    for name, pin, row, col, r, up, end in (("SCL", "6", 18.1, 28.8, "R9", "5", 5.4), ("SDA", "5", 18.5, 29.5, "R8", "4", 3.9),
                                            ("ALERT", "3", 18.9, 30.15, "R10", "3", 2.4)):
        n, (px, py), (rx, ry), (ux, uy) = net[name], xp(pin), pad_pos(fps[r], "1"), pad_pos(fps["U3"], up)
        track(board, n, [(px, py), (px, row - 0.4), (px + 0.4, row), (col - 0.4, row), (col, row - 0.4), (col, end)], 0.2, layer=B)
        via(board, n, col, end, **small)
        track(board, n, [(rx, ry), (col, end), (col, uy - 1.4 - abs(ux - col)), (ux, uy - 1.4), (ux, uy)], 0.2)
    n = net["XIAO_3V3"]
    px, py = xp("12")
    track(board, n, [(px, py), (px, 3.3), (4.65, 7.11), (4.65, 9.0), (3.7, 9.0), (3.7, 14.0), (4.65, 14.95), (4.65, 18.9),
                     (5.05, 19.3), (30.4, 19.3), (30.8, 18.9), (30.8, 1.4), (30.4, 1.0), (26.4, 1.0)], 0.2, layer=B)
    via(board, n, 26.4, 1.0, **small)
    track(board, n, [(26.4, 1.0)] + [pad_pos(fps[r], "2") for r in ("R10", "R8", "R9")] +
          [(26.4, 10.5), pad_pos(fps["C9"], "1"), (28.0, 11.5), pad_pos(fps["U3"], "6")], 0.2)
    # button, data and 5 V: across to the parts on the right, past the INA226 and over the buck
    n = net["BTN"]
    track(board, n, [xp("2"), (5.92, 20.0)], 0.2)
    via(board, n, 5.92, 20.0, **small)
    track(board, n, [(5.92, 20.0), (6.22, 19.7), (30.9, 19.7), (31.3, 19.3), (31.3, 7.7), (31.7, 7.3), (47.1, 7.3), (48.6, 5.8)],
          0.2, layer=B)
    via(board, n, 48.6, 5.8, **small)
    track(board, n, [(48.6, 5.8), (51.0, 5.8), pad_pos(fps["C10"], "1"), pad_pos(fps["R12"], "2")], 0.2)
    n = net["DATA1"]
    track(board, n, [xp("11"), (17.3, 8.0), (17.3, 18.9), (18.05, 19.65), (18.05, 20.35)], 0.2)
    via(board, n, 18.05, 20.35, **small)
    track(board, n, [(18.05, 20.35), (31.3, 20.35), (31.7, 19.95), (31.7, 8.1), (32.1, 7.7), (51.0, 7.7), (52.4, 6.3),
                     (52.4, 5.825)], 0.2, layer=B)
    via(board, n, 52.4, 5.825, **small)
    track(board, n, [(52.4, 5.825), pad_pos(fps["R14"], "1")], 0.2)
    n = net["DATA2"]
    track(board, n, [xp("4"), (11.0, 20.5)], 0.2)
    via(board, n, 11.0, 20.5, **small)
    track(board, n, [(11.0, 20.5), (16.45, 20.5), (16.95, 21.0), (31.45, 21.0), (32.1, 20.35), (32.1, 8.5), (32.5, 8.1),
                     (51.8, 8.1), (52.6, 8.9)], 0.2, layer=B)
    via(board, n, 52.6, 8.9, **small)
    track(board, n, [(52.6, 8.9), pad_pos(fps["R15"], "1")], 0.2)
    n = net["XIAO_5V"]
    dx, dy = pad_pos(fps["D4"], "1")
    track(board, n, [xp("14"), (0.8, 4.26), (0.8, 20.65), (1.6, 21.45), (32.35, 21.45), (33.2, 20.6), (33.2, dy + 1.4)], 0.3, layer=B)
    via(board, n, 33.2, dy + 1.4, **small)
    track(board, n, [(33.2, dy + 1.4), (dx, dy)], 0.3)
    # buck supply from the input band
    n = net["VIN"]
    for x in (29.6, 30.5):
        via(board, n, x, 22.4)
    track(board, n, [(29.6, 22.4), (34.2, 22.4), (36.9, 19.7), (36.9, 16.6), (37.4, 16.1), (43.0, 16.1)], 0.6, layer=B)
    for x in (42.0, 43.0):
        via(board, n, x, 16.1)


def track(board, net, pts, w, layer=pcbnew.F_Cu):
    for (x1, y1), (x2, y2) in zip(pts, pts[1:]):
        if (x1, y1) == (x2, y2):
            continue
        t = pcbnew.PCB_TRACK(board)
        t.SetStart(pt(x1, y1))
        t.SetEnd(pt(x2, y2))
        t.SetWidth(mm(w))
        t.SetLayer(layer)
        t.SetNet(net)
        t.SetLocked(True)
        board.Add(t)


def via(board, net, x, y, d=0.8, drill=0.4):
    v = pcbnew.PCB_VIA(board)
    v.SetPosition(pt(x, y))
    v.SetWidth(mm(d))
    v.SetDrill(mm(drill))
    v.SetNet(net)
    v.SetLocked(True)  # Freerouting keeps locked vias as they are
    board.Add(v)
    return v


if __name__ == "__main__":
    board, fps = build()
    out = os.path.join(PROJ, "pixel2.kicad_pcb")
    board.SetFileName(out)
    pcbnew.SaveBoard(out, board)
    print("wrote", out, "with", len(fps), "footprints")
