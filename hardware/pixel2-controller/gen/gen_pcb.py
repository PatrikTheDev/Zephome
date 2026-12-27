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

W, H = 69.5, 35.5
ORIGIN = (100.0, 60.0)  # where the board sits on the KiCad canvas

def mm(v):
    return pcbnew.FromMM(v)


def pt(x, y):
    return pcbnew.VECTOR2I(mm(ORIGIN[0] + x), mm(ORIGIN[1] + y))


# ------------------------------------------------------------------ fixed placement (x, y, rotation deg)
FIXED = {
    # left end: XIAO (USB-C out of the edge, antenna over the copper-free area) and the power input
    "J5": (11.0, 9.3, 90),
    "J1": (5.4, 23.8, 270), "F3": (12.95, 25.8, 270),
    "Q1": (18.8, 24.5, 180), "Q2": (18.8, 30.75, 180),
    "D2": (22.5, 20.25, 180), "R1": (18.6, 20.25, 180),
    "D1": (28.81, 15.75, 90), "C1": (29.75, 25.9, 270),
    "H1": (24.4, 6.55, 0), "H2": (66.6, 3.0, 0),
    # Four-wire shunt and INA238
    "RS1": (39.4, 26.9, 90),
    "R7": (36.8, 21.4, 180), "R6": (36.8, 19.15, 90), "C8": (36.25, 16.9, 180),
    "U3": (35.5, 12.9, 270), "C9": (32.94, 13.7, 90),
    "R9": (33.6, 7.45, 90), "R8": (35.2, 7.45, 90), "R10": (36.8, 7.45, 90),
    # Regulator and local input bank
    "U1": (51.6, 10.0, 90), "L1": (43.3, 9.4, 0),
    "C2": (45.7, 17.45, 270), "C3": (49.1, 17.55, 270), "C13": (52.5, 17.65, 270),
    "C4": (50.7, 14.5, 180), "C5": (50.5, 5.45, 180),
    "C7": (43.38, 5.65, 0), "C6": (43.2, 13.2, 0),
    "R3": (55.9, 6.6, 180), "R4": (55.9, 8.2, 0), "R2": (55.9, 11.3, 0),
    "C14": (38.95, 8.55, 270),
    "JP1": (34.08, 3.0, 90), "JP2": (27.80, 2.95, 90),
    "F4": (31.2, 6.85, 90), "D6": (40.6, 16.0, 0), "D7": (3.8, 19.52, 0),
    "D4": (28.45, 9.53, 180), "R5": (58, 15.1, 180), "D3": (57, 17.0, 180),
    "R11": (44.45, 1.65, 0), "J4": (49.0, 1.8, 90),
    "D5": (57.75, 1.35, 0), "R12": (57.75, 3.15, 0), "C10": (57.75, 4.75, 180),
    # Each AHCT has a short independent bypass at pin 5
    "U2": (61.8, 3.95, 0), "U4": (61.8, 9.6, 0),
    "C11": (62.0, 1.3, 180), "C12": (62.0, 6.95, 180),
    "R14": (58.8, 7.05, 270), "R15": (58.8, 10.2, 270),
    "R16": (66, 6.55, 0), "R17": (66, 9.5, 0),
    "F1": (45.1, 22.2, 0), "F2": (45.1, 29.7, 0),
    "J2": (65.5, 21.4, 90), "J3": (65.5, 33.1, 90),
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


LABELS = [
    ("+", 6.7, 19.6, 0, 0.9), ("-", 9.8, 32.7, 0, 0.9),
    ("PWR IN", 9.4, 19.45, 0, 0.85), ("6A TOTAL", 4.7, 32.7, 0, 0.8),
    ("F3 10A", 14.4, 20.5, 0, 0.8), ("PIXEL2  0.3", 16.8, 34.45, 0, 0.85),
    ("RUN", 29.1, 0.85, 0, 0.8), ("USB: OPEN", 28.6, 5.05, 0, 0.8),
    ("5V ONLY", 34.0, 0.85, 0, 0.8), ("BUCK", 40.1, 0.85, 0, 0.8),
    ("1-2", 34.95, 5.3, 0, 0.8), ("2-3", 38.55, 5.3, 0, 0.8),
    ("SENSOR", 44.68, 3.85, 0, 0.8),
    ("5V", 49.0, 4.1, 0, 0.8), ("IN", 51.54, 4.1, 0, 0.8), ("G", 54.08, 4.1, 0, 0.8),
    ("V+", 60.15, 21.4, 90, 0.85), ("D", 60.15, 17.9, 90, 0.85), ("G", 60.15, 14.4, 90, 0.85),
    ("V+", 60.15, 33.1, 90, 0.85), ("D", 60.15, 29.6, 90, 0.85), ("G", 60.15, 26.1, 90, 0.85),
    ("1", 60.15, 19.5, 0, 0.85), ("2", 60.15, 31.15, 0, 0.85),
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
    # Keep the forward current path clear of signal tracks and the return intact underneath.
    regions = {
        "VIN_RAW": [(2.2,20.8), (14.5,20.8), (14.5,25), (10.3,25), (10.3,26.7), (2.2,26.7)],
        "FUSED": [(11.1,26.55), (14.95,26.55), (14.95,21.6), (17.75,21.6),
                  (17.75,33.2), (11.1,33.2)],
        "VIN": [(20.3,23.3), (22.7,23.3), (22.7,19.5), (26.4,19.5), (26.4,17.6),
                (31.7,17.6), (31.7,20.4), (35.4,20.4), (35.4,28.7), (41.2,28.7),
                (41.2,34.3), (31.7,34.3), (31.7,27.7), (27,27.7), (27,33.6), (20.3,33.6),
                (20.3,29.6), (22.7,29.6), (22.7,28), (20.3,28)],
        "VLED": [(37.7,23.1), (38.7,22.3), (41.8,22.3), (41.8,20.6), (48.7,20.6),
                 (48.7,34.7), (42.1,34.7), (42.1,26.9), (39.9,26.9), (39.9,24.9), (37.7,24.9)],
        "VOUT1": [(51.5,20.7), (56.7,20.7), (56.7,19.7), (67.5,19.7), (67.5,23.2),
                  (57.1,23.2), (57.1,27.1), (51.5,27.1)],
        "VOUT2": [(51.5,28.2), (57.1,28.2), (57.1,31.2), (67.5,31.2), (67.5,34.7), (51.5,34.7)],
    }
    for name, pts in regions.items():
        zone(board, net[name], F, pts, priority=5, name=name, **solid)
        if name not in ("VIN", "VLED"):
            track_keepout(board, F, pts)
    for pts in (rect(23,21.5,35.35,27.5), rect(25,18.1,30.95,23), rect(31.7,28.8,36.3,34.2), rect(40.2,20.6,48.7,34.9),
                rect(20.3,29.4,31.7,34.9), rect(31.7,31.2,40.2,34.9)):
        track_keepout(board, F, pts)
    track_keepout(board, B, rect(1.5,23.2,59,34.9))
    zone(board, net["VIN"], F, [(43.05,15.1), (50.7,15.1), (50.7,11.7), (52.85,11.7),
                               (52.85,15.1), (54.1,15.1), (54.1,17.2), (43.05,17.2)],
         priority=6, name="VIN_buck", **solid)
    # Nothing may separate the input capacitors from the regulator, on either layer.
    track_keepout(board, F, [(43.05,15.1), (50.7,15.1), (50.7,11.7), (52.85,11.7),
                             (52.85,15.1), (54.1,15.1), (54.1,16.8), (43.05,16.8)])
    track_keepout(board, B, rect(44.2,15.4,55.2,20.7))
    zone(board, net["BUCK_5V"], F, rect(40.65,4.4,42.8,14.5), priority=5, name="5V", **solid)
    for layer, name in ((B, "GND_bottom"), (F, "GND_top")):
        zone(board, net["GND"], layer, rect(0.3,0.3,W-0.3,H-0.3), clearance=0.2,
             min_width=0.25, name=name)

    track_keepout(board, F, rect(40.75,6.6,42.8,14.5))
    track_keepout(board, B, rect(42.9,5.0,54.3,15.4))
    p = lambda r, k: pad_pos(fps[r], str(k))
    track(board, net["PGATE"], [p("Q1",4), (19.6,22.595), (19.6,28.845), p("Q2",4)], 0.3)
    track(board, net["BUCK_SW"], [p("U1",8), (47.82,9.4), p("L1",1)], 0.8)
    track(board, net["BUCK_SW"], [p("U1",8), p("C5",2)], 0.5)
    track(board, net["BUCK_BOOT"], [p("U1",7), p("C5",1)], 0.45)
    track(board, net["BUCK_5V"], [p("JP1",3), (40.5,3.0), (41.905,4.405), p("C7",1)], 0.65)
    # Sense at the output capacitor, around the outside of the switch and bootstrap.
    track(board, net["BUCK_5V"], [p("C7",1), (41.905,4.3), (42.325,3.7), (52.3,3.7),
                                  (54.1,5.5), (55.625,5.5), p("R3",1)], 0.25)
    # Supply the buck from upstream of the current sense taps.
    # The feed drops through the pour, south of the signal corridor on the bottom layer.
    via(board, net["VIN"], 34.6, 22.6)
    # F4 sits in the 5 V bypass feed, close to JP1.
    f4 = sorted((p("F4",1), p("F4",2)), key=lambda q: q[1])   # north pad first
    names = {p("F4",1): "VIN", p("F4",2): "VIN_BYP"}
    assert names[f4[0]] == "VIN_BYP", "F4 is the wrong way round: its JP1 side must face north"
    track(board, net["VIN_BYP"], [p("JP1",1), (31.2,5.88), f4[0]], 0.55)
    track(board, net["VIN"], [f4[1], (31.2,9.6), (31.48,9.88), (31.48,20.58), (31.9,21)], 0.55)
    via(board, net["VIN"], 43.7, 16.4)
    track(board, net["VIN"], [(34.6,22.6), (37.5,22.6), (43.7,16.4)], 0.8, layer=B)
    # C4 bridges VIN (pins 2, 3) and GND (pin 1) directly, as the datasheet asks.
    track(board, net["GND"], [p("C4",2), (49.69,13.45), p("U1",1)], 0.5)
    via(board, net["GND"], 48.6, 13.7)
    track(board, net["GND"], [p("C4",2), (48.6,13.7)], 0.5)
    for x in (45.7,49.1):
        via(board, net["GND"], x, 20.05, d=0.65, drill=0.25)
        track(board, net["GND"], [(x,18.925),(x,20.05)], 0.6)
    via(board, net["GND"], 54.7, 19.1)
    track(board, net["GND"], [p("C13",2), (54.7,19.1)], 0.6)
    for x in (27.0,30.35):
        via(board, net["GND"], x,14.2)
        track(board, net["GND"], [p("D1",2), (x,14.2)], 0.8)
    sense(board, net, fps)
    monitor_signals(board, net, fps)


def monitor_signals(board, net, fps):
    """The XIAO's signals leave as one bus on the bottom layer, between the antenna and the power return.

    South of the socket the lines stack in pin order so that none cross. The monitor's three turn north
    under the TVS; the button and DATA1 carry on past the regulator to the top right corner.
    """
    F, B = pcbnew.F_Cu, pcbnew.B_Cu
    j = lambda n: pad_pos(fps["J5"], str(n))
    # 5 V: between the rows on top, through the last gap in the bottom row, then north to the RUN jumper.
    n = net["XIAO_5V"]
    track(board, n, [j(14), (3.38,3.0), (4.38,4.0), (16.4,4.0), (17.3,4.9), (17.3,13.5)], 0.3)
    via(board, n, 17.3, 13.5, d=0.7, drill=0.3)
    track(board, n, [(17.3,13.5), (17.3,18.15), (25.55,18.15), (26.0,17.7), (26.0,5.0),
                     (27.8,3.2), pad_pos(fps["JP2"],"1")], 0.3, layer=B)
    for name, pin, y, x, r, up in (("SCL", 6, 18.6, 33.6, "R9", "5"),
                                  ("SDA", 5, 19.0, 35.0, "R8", "4"),
                                  ("ALERT", 3, 19.4, 36.8, "R10", "3")):
        n = net[name]
        px, py = j(pin)
        ux, uy = pad_pos(fps["U3"], up)
        track(board, n, [(px,py), (px,y-0.45), (px+0.45,y), (x-0.6,y), (x,y-0.6), (x,9.4)], 0.2, layer=B)
        via(board, n, x, 9.4, d=0.7, drill=0.3)
        fanout = {"SCL": [(34.0,9.4), (34.5,9.9)], "SDA": [], "ALERT": [(35.98,9.4), (35.5,9.88)]}[name]
        track(board, n, [pad_pos(fps[r],"1"), (x,9.4)] + fanout + [(ux,uy)], 0.2)
    # DATA2 loops round pin 3 to take its place in the stack, then crosses on top between the pads of the
    # buck input capacitors. The router takes it on from the end.
    track(board, net["DATA2"], [j(4), (11.0,15.6), (10.6,15.2), (7.6,15.2), (7.19,15.61), (7.19,19.35),
                                (7.64,19.8), (37.2,19.8), (38.96,18.04)], 0.2, layer=B)
    via(board, net["DATA2"], 38.96, 18.04, d=0.7, drill=0.3)
    track(board, net["DATA2"], [(38.96,18.04), (54.7,18.04)], 0.2)   # under the input capacitors
    n = net["BTN"]
    track(board, n, [j(2), (5.92,19.75), (6.37,20.2), (37.9,20.2), (41.6,16.5), (41.6,4.6), (42.2,4.0),
                     (56.0,4.0), (57.75,2.25)], 0.2, layer=B)
    via(board, n, 57.75, 2.25, d=0.7, drill=0.3)
    track(board, n, [(57.75,2.25), (57.75,2.33), pad_pos(fps["R12"],"2")], 0.2)
    n = net["DATA1"]
    track(board, n, [j(11), (11.0,3.4), (7.0,7.4), (7.0,12.9), (4.65,15.25), (4.65,20.15), (5.1,20.6),
                     (38.3,20.6), (42.0,16.9), (42.0,5.0), (42.6,4.4), (55.6,4.4), (57.77,6.57)], 0.2, layer=B)
    via(board, n, 57.77, 6.57, d=0.7, drill=0.3)
    track(board, n, [(57.77,6.57), (58.45,6.57), pad_pos(fps["R14"],"1")], 0.2)
    # 3.3 V runs outermost and comes up through the edge of the VIN pour beside the monitor.
    n = net["XIAO_3V3"]
    c9 = pad_pos(fps["C9"],"1")
    track(board, n, [j(12), (8.46,3.6), (6.45,5.61), (6.45,11.4), (1.9,15.95), (1.9,20.6), (2.55,21.25),
                     (c9[0],21.25)], 0.25, layer=B)
    via(board, n, c9[0], 21.25, d=0.7, drill=0.3)
    track(board, n, [(c9[0],21.25), c9], 0.25)
    # Sensor input clamp, beside the XIAO pin it protects.
    track(board, net["BTN"], [j(2), (5.92,18.65), pad_pos(fps["D7"],"2")], 0.2)
    via(board, n, 1.9, 19.52, d=0.7, drill=0.3)
    track(board, n, [pad_pos(fps["D7"],"1"), (1.9,19.52)], 0.25)
    track(board, n, [pad_pos(fps["U3"],"6"), (33.975,14.475), c9,
                     (32.1,14.475), (32.1,7.125), (32.6,6.625)] +
          [pad_pos(fps[r],"2") for r in ("R9", "R8", "R10")], 0.2)


def sense(board, net, fps):
    """Kelvin taps from the inner edges of the shunt pads, filter, INA238 sense and bus voltage pins, all on top."""
    s1, s2 = pad_pos(fps["RS1"], "1"), pad_pos(fps["RS1"], "2")
    r6i, r6o = pad_pos(fps["R6"], "1"), pad_pos(fps["R6"], "2")
    r7i, r7o = pad_pos(fps["R7"], "1"), pad_pos(fps["R7"], "2")
    cp, cn = pad_pos(fps["C8"], "1"), pad_pos(fps["C8"], "2")
    p8, p9, p10 = (pad_pos(fps["U3"], n) for n in ("8", "9", "10"))
    # the VIN tap passes under R7's body, which bridges the VLED tap over it
    track(board, net["VIN"], [s1, (s1[0], 28.4), (36.8, 28.4), r6i], 0.2)
    track(board, net["VLED"], [s2, (s2[0], 25.4), (37.3, 25.4), (37.3, 22.0), r7i], 0.2)
    track(board, net["INA_P"], [r6o, cp, (cp[0] - 0.1, 16.4), (p10[0], 16.0), p10], 0.2)
    track(board, net["INA_N"], [r7o, (35.9, 20.7), (35.9, 17.7), cn, (cn[0] + 0.1, 16.5), (p9[0], 16.1), p9], 0.2)
    # bus voltage: out through the gap between the INA238's pin rows
    track(board, net["VLED"], [p8, (p8[0], 13.2), (38.0, 13.2), (38.0, 20.9), r7i], 0.2)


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
