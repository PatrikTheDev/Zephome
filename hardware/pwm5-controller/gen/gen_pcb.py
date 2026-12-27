"""Generate pwm5.kicad_pcb: outline, placement, nets, power copper and zones.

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

EXTRA_LIBS = {"pwm5": os.path.join(PROJ, "lib", "pwm5.kicad_sym")}

KICAD_FP = "/Applications/KiCad/KiCad.app/Contents/SharedSupport/footprints"
LOCAL_FP = os.path.join(PROJ, "lib", "pwm5.pretty")
NS = uuid.UUID("6f1c7c52-3c55-4a4e-9a51-2f5d7e0b9a10")  # same namespace as gen_sch.py

W, H = 80.0, 64.0
ORIGIN = (100.0, 60.0)  # where the board sits on the KiCad canvas

CELLS = {ch: 5.8 + 9.7 * i for i, ch in enumerate(design.CHANNELS)}
J7_X0, J7_Y = 14.0, 59.0          # output terminal pin 1
FET_Y = 45.0
TERM_X = {ch: J7_X0 + 5.0 * (i + 1) for i, ch in enumerate(design.CHANNELS)}


def mm(v):
    return pcbnew.FromMM(v)


def pt(x, y):
    return pcbnew.VECTOR2I(mm(ORIGIN[0] + x), mm(ORIGIN[1] + y))


# ------------------------------------------------------------------ fixed placement (x, y, rotation deg)
FIXED = {
    "J2": (12.0, 16.5, 90),     # XIAO, USB-C to the left edge
    "J7": (J7_X0, J7_Y, 0),
    "J1": (74.5, 50.0, 90),     # power in on the right edge: pin1 VIN_RAW y=50, pin2 GND y=45
    "F1": (65.5, 50.2, 180),   # blade fuse: pin1 (VIN_RAW) right, pin2 (FUSED) left; 1 mm from the body of J1
    "C1": (51.0, 58.4, 0),      # bulk caps along the bottom edge, both + left; bodies 10.5 mm at most
    "C32": (63.0, 58.4, 0),
    "Q6": (55.8, 40.1, 90), "U12": (64.8, 35.75, 180), "C51": (69.75, 36.25, 90),
    "D1": (64.0, 41.2, 0),      # TVS: cathode (VIN) left, anode (GND) right
    "J6": (74.5, 25.5, 90),     # sensor terminal on the right edge, pins y=25.5..10.5
    "U3": (36.0, 14.0, 180),    # STM32F030, ADC pins towards the amplifiers
    "U4": (14.4, 29.8, 0), "U5": (31.5, 29.8, 0), "U6": (42.5, 29.8, 0),
    "C6": (54.8, 33.1, 90), "R1": (51, 30, 90),
    "C8": (57.0, 32.0, 90), "U1": (62.0, 31.0, 0),
    "JP1": (29.0, 3.0, 90),
    "U13": (52.0, 20.0, 0), "L2": (56.7, 20.0, 180),
    "C52": (51, 22.8, 0), "C53": (55.9, 16, 0), "C54": (55.9, 13.4, 0),
    "R61": (51.7, 16.5, 270), "R62": (49.9, 17.5, 90),
    "J3": (3.5, 31.0, 90),      # XIAO SWD header (DNP)
    "J5": (10.0, 3.0, 90),      # expansion header (DNP), along the top edge
    "J4": (46.0, 3.0, 90),      # coprocessor SWD header (DNP)
    "H1": (3.5, 3.5, 0), "H2": (76.5, 3.5, 0), "H3": (3.5, 60.5, 0), "H4": (76.5, 60.5, 0),
    "TH1": (28.8, 45, 90), "TH2": (2, 45, 90), "TH3": (48.6, 45, 90),
    "C24": (19.4, 30, 90), "C25": (21.4, 30, 90),
    "C26": (36.2, 30, 90), "C27": (34.0, 26, 0),
    "C28": (47.3, 30, 90), "C29": (49.3, 30, 90),
    "C9": (60.75, 35, 0), "R3": (60.1, 37, 180), "C10": (67, 30.25, 90),
    "L1": (63.25, 25.25, 0), "R4": (67.7, 33.35, 90), "R5": (69.3, 32.5, 90),
    "C11": (58.75, 26, 90), "C12": (62, 21, 0),
    "D3": (25, 9, 90), "D4": (25, 21, 90), "U2": (25.25, 14, 90),
    "C13": (25, 17.5, 0), "C14": (27.5, 9, 90), "C15": (28.25, 12.5, 90),
    "C16": (42.75, 16.75, 90), "C17": (32, 7.5, 0), "C18": (40, 20.5, 0),
    "C19": (42.75, 12.75, 90), "C20": (44.75, 13.75, 90),
    "R11": (76.5, 30.1, 0), "R12": (67.8, 25.5, 90),
    "R13": (68.25, 21.0, 90), "R14": (68.3, 17.5, 90), "R15": (68.3, 14.0, 90),
    "R16": (67.5, 11.0, 0), "D7": (67.35, 8.75, 0), "D6": (66.25, 16.75, 90),
    "C22": (66.5, 20.5, 90), "C23": (65.75, 13.5, 0),
}
for i in range(4):
    FIXED[f"C{i+2}"] = (74, 32.9 + i * 2.45, 0)
for i, ch in enumerate(design.CHANNELS):
    cx = CELLS[ch]
    FIXED[f"Q{i+1}"] = (cx, FET_Y, -90)
    FIXED[f"R{31+i}"] = (cx + 1, 37.65, 90)
    FIXED[f"U{7+i}"] = (cx + 4.95, 37.65, 90)
    FIXED[f"C{41+i}"] = (cx + 4.85, 41.65, 0)
    FIXED[f"D{11+i}"] = (cx - 0.2, 50.45, 0)
    FIXED[f"R{21+i}"] = (cx - 1.905, 39.5, 270)
    FIXED[f"R{26+i}"] = (cx - 1.905, 35.8, 90)

# Place ADC filters at the receiving end. All power cells are fixed above.
ANCHOR = {
    "R2": ("U3", "15"), "C7": ("U3", "15"),
    "R6": ("U13", "6"), "D2": ("U13", "6"),
    "R7": ("U3", "44"), "R8": ("U3", "31"), "R9": ("U3", "41"), "D5": ("U3", "41"),
    "R51": ("U9", "7"), "R52": ("U9", "7"), "C30": ("U9", "7"), "R53": ("U3", "19"), "R54": ("U3", "20"),
}
for i in range(5):
    ANCHOR[f"R{56+i}"] = ANCHOR[f"C{46+i}"] = ("U3", str(10+i))
for i, (r, c) in enumerate(((10, 21), (65, 55), (66, 56))):
    ANCHOR[f"R{r}"] = ANCHOR[f"C{c}"] = ("U3", str(16+i))
KEEP_OUT = [(29, 6, 43, 21), (0, 33, W, H), (0, 6.5, 23.5, 26.5)]
KEEP_OUT_EXCEPT = set()


def load_fp(spec):
    lib, name = spec.split(":", 1)
    path = LOCAL_FP if lib == "pwm5" else os.path.join(KICAD_FP, lib + ".pretty")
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
        fp.SetSheetfile("pwm5.kicad_sch")
        lib_sym = get_symbol(p["lib_id"], EXTRA_LIBS)
        for prop in find_all(lib_sym, "property"):
            if prop[1] == "Description":
                fp.SetLibDescription(str(prop[2]))
                fp.SetField("Description", str(prop[2]))
            if prop[1] == "Datasheet" and str(prop[2]):
                fp.SetField("Datasheet", str(prop[2]))
        pin_names = {pp["number"]: pp["name"] for pp in sym_pins(lib_sym)}
        small = not p.get("tht")
        if small or ref in ("J1", "J6", "JP1"):  # JLCPCB places these; keep their designators on the fab layer, off the silkscreen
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
                nm = f"unconnected-({ref}-{pin_names.get(num) or 'Pin_' + num}-Pad{num})"
                ni = board.FindNet(nm)
                if not ni:
                    ni = pcbnew.NETINFO_ITEM(board, nm)
                    board.Add(ni)
                pad.SetNet(ni)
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
    power_copper(board, netinfo, fps)
    for label, x, y in (("RUN",30.3,5.25), ("PWM5 0.3", 63,2.6), ("REMOVE RUN FOR USB",63,5.4)):
        t = pcbnew.PCB_TEXT(board)
        t.SetText(label)
        t.SetLayer(pcbnew.F_SilkS)
        t.SetPosition(pt(x,y))
        t.SetTextSize(pcbnew.VECTOR2I(mm(0.85), mm(0.85)))
        t.SetTextThickness(mm(0.15))
        board.Add(t)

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


def power_copper(board, net, fps):
    F, B = pcbnew.F_Cu, pcbnew.B_Cu
    # Escape alternate fine-pitch ADC pins inside the LQFP. Keep vias off the pads.
    for pin in (10, 12, 15, 17, 19, 27, 29, 31):
        a = pad_pos(fps["U3"], str(pin))
        x,y = a
        if pin <= 12:
            x -= 1.6
        elif pin <= 24:
            y += 1.6
        else:
            x += 1.6
        signal = fps["U3"].FindPadByNumber(str(pin)).GetNet()
        via(board, signal, x, y, 0.55, 0.25)
        track(board, signal, [a,(x,y)],0.2)
    for i, ch in enumerate(design.CHANNELS):
        cx, tx = CELLS[ch], TERM_X[ch]
        # Independent voltage lands, on the same side of each 2512. Short,
        # locked, no vias. The only ties to power copper are within the shunt.
        for prefix, rp, up in (("KPOS", "3", "1"), ("KNEG", "4", "10")):
            a = pad_pos(fps[f"R{31+i}"], rp)
            b = pad_pos(fps[f"U{7+i}"], up)
            track(board, net[f"{prefix}_{ch}"], [a, (b[0], a[1]), b], 0.2)
        # Tie OUT and CMPIN together directly on the package lands.
        amp = fps[f"U{7+i}"]
        track(board, net[f"IAMP_{ch}"], [pad_pos(amp,"8"),pad_pos(amp,"9")], 0.25)
        zone(board, net[f"SRC_{ch}"], F, rect(cx-1.08, 39.9, cx+2.35, 42.64),
             priority=5, clearance=0.2, thermal=False, name=f"SRC_{ch}")
        # No track may pass between the shunt and the MOSFET source. The keep-out stops
        # short of the Kelvin trace on the right.
        track_keepout(board, F, rect(cx-1.08, 39.9, cx+2.1, 42.64))
        # A local solid ground pour carries load current directly into both planes.
        zone(board, net["GND"], F, rect(cx-0.8, 33.05, cx+2.35, 35.4),
             priority=6, clearance=0.2, thermal=False, name=f"RETURN_{ch}")
        gy = pad_pos(fps[f"R{31+i}"], "2")[1]
        for dx in (-0.3, 0.75, 1.8):
            via(board, net["GND"], cx+dx, 33.52)
            track(board, net["GND"], [(cx+dx, 33.52), (cx+dx, gy)], 0.6)
        out = out_shape(ch, cx, tx)
        zone(board, net[f"OUT_{ch}"], F, out, priority=4, clearance=0.2, thermal=False, name=f"OUT_{ch}")
        track_keepout(board, F, out)
        for dx in (-0.55, 0.55):
            x = cx-2.2+dx
            via(board, net["VIN"], x, 51.95)
            track(board, net["VIN"], [(x, 50.45), (x, 51.95)], 0.65)
    zone(board, net["VIN_RAW"], F, rect(63.3, 45.1, 79.2, 53.2),
         priority=3, thermal=False, name="VIN_RAW")
    zone(board, net["FUSED"], F, [(52.8,42.4),(57.0,42.4),(57.0,43.7),(61,44.9),
         (61,52.4),(52.8,52.4)], priority=3, thermal=False, name="FUSED")
    # Q6 drain and the D1 cathode share one pour. No track may cross it.
    vin_top = [(51.1,33.8),(58.6,33.8),(58.6,38.2),(62.0,38.2),(62.0,43.05),
               (58.9,43.05),(58.9,42.2),(51.1,42.2)]
    zone(board, net["VIN"], F, vin_top, priority=3, thermal=False, name="VIN_top")
    # The top 0.7 mm stays open so that R1, C6, C8 and C9 can connect to it.
    track_keepout(board, F, [(51.1,34.5),(58.6,34.5),(58.6,38.35),(62.0,38.35),(62.0,43.05),
                             (58.9,43.05),(58.9,42.2),(51.1,42.2)])
    d1a = pad_pos(fps["D1"], "2")
    for y in (39.65, 40.75, 41.85):
        via(board, net["VIN"], 58.55, y)
        via(board, net["GND"], 69.55, y)
        track(board, net["GND"], [(d1a[0], y), (69.55, y)], 0.6)
    # Solid copper from the D1 anode to its vias: a surge must not rely on thermal spokes.
    fps["D1"].FindPadByNumber("2").SetLocalZoneConnection(pcbnew.ZONE_CONNECTION_FULL)
    # Q6 drain to the bottom bus through a bank of plated holes alongside the package.
    for x in (51.65, 52.65):
        for y in (37.5, 38.55, 39.6, 40.65, 41.7):
            via(board, net["VIN"], x, y)
    # Gate and anode sense of the ideal diode controller, side by side through the gap
    # between the D1 pads: the gate on the inside, the anode sense outside it into FUSED.
    u12 = fps["U12"]
    g5, a6 = pad_pos(u12, "5"), pad_pos(u12, "6")
    track(board, net["IDEAL_GATE"], [g5, (62.55, g5[1]), (62.55,43.2), (62.25,43.5), (58.4,43.5),
                                     pad_pos(fps["Q6"], "2")], 0.2)
    track(board, net["FUSED"], [a6, (63.2,37.6), (63.2,44.2), (62.6,44.8), (60.6,45.6)], 0.3)
    # The bottom bus has a tongue that runs under U12 to the input ceramic bank.
    link = [(62.2,36.9),(70.7,36.9),(70.7,32.2),(72.3,32.2),(72.3,41.3),(70.7,41.3),(70.7,38.9),(62.2,38.9)]
    zone(board, net["VIN"], B, [(2,49.5),(50.8,49.5),(50.8,36.7),(62.2,36.7),*link,
         (62.2,63.3),(40.5,63.3),(40.5,57),(17.5,57),(17.5,63.3),(8.5,63.3),
         (8.5,55),(2,55)], priority=3, thermal=False, name="VIN_bus")
    zone(board, net["VIN"], F, rect(41,54,65,63.3), priority=3, thermal=False, name="VIN_caps")
    track_keepout(board, F, rect(41,54,65,63.3))
    track_keepout(board, B, rect(2,49.5,62.2,63.3))
    track_keepout(board, B, rect(50.8,36.7,62.2,49.5))
    track_keepout(board, B, link)
    track_keepout(board, F, [(52.8,42.4),(57.0,42.4),(57.0,43.7),(60.2,44.66),(60.2,52.4),(52.8,52.4)])
    track_keepout(board, F, rect(63.3,46.6,79.2,53.2))
    # TH3 sits between the W2 drain pour and the input copper. Take its signal straight to
    # the bottom, and close the gaps between the power pours that it would otherwise follow.
    th = pad_pos(fps["TH3"], "2")
    via(board, net["NTC_W2"], 50.2, th[1], 0.55, 0.25)
    track(board, net["NTC_W2"], [th, (50.2, th[1])], 0.2)
    track_keepout(board, F, rect(49.0,47.0,52.8,54.0))
    track_keepout(board, F, rect(52.8,52.4,61.0,54.0))
    track_keepout(board, F, rect(61.0,46.5,63.3,54.0))
    # No signal tracks in the power-entry corner: J1, F1 and C32 are soldered by hand on the
    # bottom, and a track beside their pads could be bridged to the supply.
    track_keepout(board, F, rect(65,53.2,79.4,63.4))
    track_keepout(board, B, rect(62.2,43.2,79.4,63.4))
    for layer, name in ((F, "top"), (B, "bottom")):
        zone(board, net["GND"], layer, rect(0.3, 0.3, W-0.3, H-0.3), clearance=0.2,
             min_width=0.2, name="GND_"+name)
    zone(board, net["VIN"], F, rect(71.1,31.8,73.8,41.5), priority=3, thermal=False, name="VIN_mlcc")
    track_keepout(board, F, rect(71.1,31.8,73.8,41.5))
    for i, y in enumerate((32.9,35.35,37.8,40.25)):
        via(board, net["VIN"], 71.5, y)
        via(board, net["GND"], 76.8, y)
        track(board, net["GND"], [pad_pos(fps[f"C{i+2}"], "2"), (76.8, y)], 0.6)
    # Lock switching nodes so rerouting logic cannot lengthen either hot loop.
    for ref, pin, other, num, signal, width in (
        ("U1", "8", "L1", "1", "BUCK_SW", 0.55),
        ("U13", "5", "L2", "1", "BOOST_SW", 0.25)):
        a, b = pad_pos(fps[ref], pin), pad_pos(fps[other], num)
        track(board, net[signal], [a, (b[0], a[1]), b] if a[1] != b[1] else [a,b], width)
    track(board, net["+5V"], [(52.7125,19.5),(52.7125,17.7),(54.425,16)],0.32)
    track(board, net["BOOST_FB"], [(51.2875,19.5),(51.2875,17.7375),(51.7,17.325)],0.2)
    p3, p2, p4 = (pad_pos(fps["U1"], str(i)) for i in (3,2,4))
    track(board, net["VIN"], [(57,34.1),(57,33.475),(57.7,33.475),(57.7,p3[1]),p3],0.6)
    track(board, net["VIN"], [p2,p3],0.4)
    # C9 to the VIN pins, and RT between the C9 pads to R3, so neither depends on the pour.
    track(board, net["VIN"], [pad_pos(fps["C9"], "1"), (59.5,34.3), (58.6,34.3), (58.2,33.9), (58.2,p3[1])], 0.25)
    track(board, net["BUCK_RT"], [p4, (60.3,p4[1]), (60.75,33.35), (60.75,36.4), pad_pos(fps["R3"], "1")], 0.2)
    # R3's ground pad is boxed in by the V+ pour, C9 and the RT track: give it its own via.
    r3g = pad_pos(fps["R3"], "2")
    via(board, net["GND"], r3g[0], 35.95, 0.6, 0.3)
    track(board, net["GND"], [(r3g[0], 35.95), r3g], 0.3)


def out_shape(ch, cx, tx):
    """Drain pour of one channel, from the MOSFET to its terminal pin.

    The MOSFETs are 9.7 mm apart and the terminal pins 5 mm, so the outer channels run
    diagonally. A band of constant width would be only 1.6 mm across for R. Instead the
    channels share boundaries: R and G fill the wedge below the next channel's diode
    cathode (pad and vias end at y = 52.35), W2 the wedge towards C1. R also runs down
    beside the V+ pin. The narrowest sections are in the README.
    """
    head = [(cx-2.65, 42.9), (cx+2.65, 42.9), (cx+2.65, 47.0), (cx+4.4, 48.0)]
    tail = [(cx-0.45, 49), (cx-2.65, 48.5)]
    box = [(tx+2.15, 61.3), (tx-2.15, 61.3)]
    if ch == "R":    # left of everything: down to just above the V+ pin, then along to the terminal
        mid = [(cx+4.4, 51.8), (cx+5.6, 52.7), (cx+8.7, 52.7), (tx+2.15, 56.9),
               (tx+2.15, 61.3), (tx-3.1, 61.3), (tx-3.1, 57.0), (cx-0.45, 57.0)]
    elif ch == "G":
        mid = [(cx+4.4, 51.8), (cx+5.6, 52.7), (cx+8.7, 52.7), (tx+2.15, 56.9), *box,
               (tx-2.15, 56.9), (cx-0.3, 52.7), (cx-0.45, 52.4)]
    elif ch == "W2":  # right of everything: bulge towards C1, then pass above the V+ pin
        mid = [(cx+4.4, 54.5), (tx+3.3, 57.4), (tx+2.15, 57.4), *box,
               (tx-2.15, 56.9), (cx-4.7, 53.2), (cx-4.7, 52.7), (cx-0.45, 52.7)]
    else:
        mid = [(cx+4.4, 51.8), (tx+2.15, 56.9), *box, (tx-2.15, 56.9), (cx-0.45, 51.8)]
    return head + mid + tail


def track(board, net, pts, w, layer=pcbnew.F_Cu):
    for (x1, y1), (x2, y2) in zip(pts, pts[1:]):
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
    out = os.path.join(PROJ, "pwm5.kicad_pcb")
    board.SetFileName(out)
    pcbnew.SaveBoard(out, board)
    print("wrote", out, "with", len(fps), "footprints")
