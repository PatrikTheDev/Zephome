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

CELLS = {"R": 10.0, "G": 19.0, "B": 28.0, "W1": 37.0, "W2": 46.0}
J7_X0, J7_Y = 14.0, 59.0          # output terminal pin 1
FET_Y = 44.5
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
    "F1": (65.5, 50.2, 180),   # blade fuse: pin1 (VIN_RAW) right, pin2 (VIN) left; 1 mm from the body of J1
    "C1": (51.0, 58.4, 0),      # bulk caps along the bottom edge, both + left; bodies 10.5 mm at most
    "C32": (63.0, 58.4, 0),
    "C33": (72.0, 36.8, 0),     # third bulk cap (DNP), between J6 and J1
    "D1": (64.0, 41.2, 0),      # TVS: cathode (VIN) left, anode (GND) right
    "J6": (74.5, 25.5, 90),     # sensor terminal on the right edge, pins y=25.5..10.5
    "U3": (36.0, 14.0, 180),    # STM32F030, ADC pins towards the amplifiers
    "U7": (52.0, 13.0, 90),     # LM324
    "U8": (52.0, 22.5, 90),     # LM358
    "U4": (14.5, 33.0, 0),      # gate drivers
    "U5": (32.5, 33.0, 0),
    "U6": (41.5, 33.0, 0),
    "C5": (56.0, 36.5, 0), "C6": (54.8, 33.1, 90),  # C6 pad1 (VIN) touches the VIN copper  # input ceramics in the VIN copper, GND pads via to the bottom plane
    "C2": (56.0, 38.8, 0), "C3": (56.0, 41.1, 0), "C4": (56.0, 43.4, 0),
    "C8": (57.0, 32.0, 90),     # buck input cap, pad1 (VIN) towards the VIN copper
    "U1": (62.0, 31.0, 0),      # LMR38010
    "J3": (4.5, 31.0, 90),      # XIAO SWD header (DNP)
    "J5": (10.0, 3.0, 90),      # expansion header (DNP), along the top edge
    "J4": (46.0, 3.0, 90),      # coprocessor SWD header (DNP)
    "H1": (3.5, 3.5, 0), "H2": (76.5, 3.5, 0), "H3": (3.5, 60.5, 0), "H4": (76.5, 60.5, 0),
    "TH1": (34.2, 47.5, 90),
}
for i, ch in enumerate(design.CHANNELS):
    n, cx = i + 1, CELLS[ch]
    FIXED[f"Q{n}"] = (cx, FET_Y, 180)
    FIXED[f"R{30 + n}"] = (cx + 3.6, FET_Y - 3.5, 90)      # shunt: pad1 (SRC) below, pad2 (GND) above
    FIXED[f"D{10 + n}"] = (cx + 3.6, FET_Y + 5.5, 90)      # flyback: anode (OUT) above, cathode (VIN) below
    FIXED[f"R{20 + n}"] = (cx - 0.9, FET_Y - 6.5, 270)     # gate series resistor: pad2 (GATE) towards the FET
    FIXED[f"R{25 + n}"] = (cx - 1.9, FET_Y - 3.5, 180)     # gate pull-down: pad1 (GATE) right, pad2 (GND) left

# ------------------------------------------------------------------ anchored placement: ref -> (anchor ref, anchor pad)
ANCHOR = {
        "R1": ("U3", "15"), "R2": ("U3", "15"), "C7": ("U3", "15"),
    "C9": ("U1", "3"), "R3": ("U1", "4"), "C10": ("U1", "7"), "L1": ("U1", "8"),
    "R4": ("U1", "5"), "R5": ("U1", "5"), "C11": ("L1", "2"), "C12": ("L1", "2"), "R6": ("L1", "2"), "D2": ("L1", "2"),
    "D3": ("J2", "14"), "D4": ("J2", "14"), "U2": ("J2", "12"), "C13": ("J2", "12"), "C14": ("J2", "12"), "C15": ("J2", "12"),
    "C16": ("U3", "1"), "C17": ("U3", "24"), "C18": ("U3", "48"), "C19": ("U3", "9"), "C20": ("U3", "7"),
    "R7": ("U3", "44"), "R8": ("U3", "31"), "R9": ("U3", "41"), "D5": ("U3", "41"), "R10": ("U3", "16"), "C21": ("U3", "16"),
    "R11": ("J6", "1"), "R12": ("J6", "1"),
    "R13": ("J6", "2"), "R14": ("J6", "2"), "C22": ("J6", "2"), "D6": ("J6", "2"),
    "R15": ("J6", "3"), "R16": ("J6", "3"), "C23": ("J6", "3"), "D7": ("J6", "3"),
    "C24": ("U4", "6"), "C25": ("U4", "6"), "C26": ("U5", "6"), "C27": ("U5", "6"), "C28": ("U6", "6"), "C29": ("U6", "6"),
    "C30": ("U7", "4"), "C31": ("U8", "8"),
}
amp_pins = {"R": ("U7", "3", "2", "1"), "G": ("U7", "5", "6", "7"), "B": ("U7", "10", "9", "8"),
            "W1": ("U7", "12", "13", "14"), "W2": ("U8", "3", "2", "1")}
for i, ch in enumerate(design.CHANNELS):
    n = i + 1
    u, pp, pm, po = amp_pins[ch]
    ANCHOR[f"R{40 + n}"] = (u, pp)
    ANCHOR[f"C{40 + n}"] = (u, pp)
    ANCHOR[f"R{45 + n}"] = (u, pm)
    ANCHOR[f"R{50 + n}"] = (u, pm)
    ANCHOR[f"R{55 + n}"] = (u, po)
    ANCHOR[f"C{45 + n}"] = (u, po)

# Small parts stay where the auto-placer put them on rev 0.1, so that rev 0.2 changes only what it has to.
# MOVED lists the ones that made room for C33 and for the deeper J6. Delete an entry from KEPT to auto-place it again.
KEPT = {
    "R1": (36.5, 7.5, 0), "R2": (39.25, 6.75, 90), "C7": (36.25, 5.5, 0), "C9": (60.75, 35, 0),
    "R3": (64.5, 35.25, 0), "C10": (67, 30.25, 90), "L1": (63.25, 25.25, 0), "R4": (67.25, 33.75, 90),
    "R5": (69.5, 33, 90), "C11": (58.75, 25.25, 90), "C12": (59.75, 21, 0), "R6": (56.25, 26, 90),
    "D2": (63.5, 20.75, 90), "D3": (25, 9, 90), "D4": (13.25, 28, 0), "U2": (25.25, 14, 90),
    "C13": (24.25, 18.25, 90), "C14": (27.5, 9, 90), "C15": (28.25, 12.5, 90), "C16": (42.75, 16.75, 90),
    "C17": (32, 7.5, 0), "C18": (40, 20.5, 0), "C19": (42.75, 12.75, 90), "C20": (44.75, 13.75, 90),
    "R7": (36.25, 20.75, 0), "R8": (29.5, 16, 90), "R9": (33.5, 21.25, 90), "D5": (37.25, 22.75, 0),
    "R10": (41.25, 6, 90), "C21": (43.25, 9.75, 0), "R11": (76.5, 30.75, 0), "R12": (68, 25.5, 90),
    "R13": (68.5, 21, 90), "R14": (68.75, 17.5, 90), "C22": (66.5, 20.5, 90), "D6": (66.25, 16.75, 90),
    "R15": (68.75, 14, 90), "R16": (67.75, 11, 0), "C23": (65.75, 13.5, 0), "D7": (67.75, 8.75, 0),
    "C24": (19.5, 33.75, 90), "C25": (21.5, 33.75, 90), "C26": (33, 29, 0), "C27": (36.5, 29, 0),
    "C28": (46.5, 33.75, 90), "C29": (48.5, 33.75, 90), "C30": (56.75, 18, 0), "C31": (48, 20, 90),
    "R41": (46, 17.5, 90), "C41": (46, 10.25, 90), "R46": (46, 21, 90), "R51": (44, 20.5, 90), "R56": (49, 8, 0),
    "C46": (47, 24, 0), "R42": (58, 13.5, 90), "C42": (56, 20.75, 90), "R47": (60, 15.5, 90), "R52": (60.5, 18.25, 0),
    "R57": (58.75, 10.75, 0), "C47": (60.75, 12.75, 0), "R43": (53, 8, 0), "C43": (52.5, 6, 0),
    "R48": (55.75, 7.25, 90), "R53": (57.75, 7.25, 90), "R58": (59.75, 7.5, 90), "C48": (61.75, 9.25, 90),
    "R44": (48.5, 6, 0), "C44": (45, 7.5, 0), "R49": (42, 3, 0), "R54": (59.25, 3.5, 90), "R59": (39.25, 3.25, 90),
    "C49": (37.25, 2.75, 90), "R45": (53, 27.5, 0), "C45": (49.5, 27.5, 0), "R50": (52.25, 29.5, 0),
    "R55": (46.75, 27, 90), "R60": (48.5, 29.75, 0), "C50": (44.75, 27.75, 90),
}
MOVED = {
    "R12": (67.8, 25.5, 90), "R13": (68.25, 21.0, 90), "R14": (68.3, 17.5, 90), "R15": (68.3, 14.0, 90),
    "R16": (67.5, 11.0, 0), "D7": (67.35, 8.75, 0),  # J6 is deeper behind its pins
    "R5": (68.85, 32.4, 90), "R11": (76.5, 30.1, 0),  # C33
}
FIXED.update({**KEPT, **MOVED})

# areas small parts must not be auto-placed into (x1, y1, x2, y2): channel power cells, connectors
KEEP_OUT = [(5.5, 36.3, 52.0, 64.0), (52.0, 36.1, 80.0, 64.0), (0.0, 6.5, 23.5, 26.5)]
KEEP_OUT_EXCEPT = {"D3", "D4", "U2", "C13", "C14", "C15"}


def load_fp(spec):
    lib, name = spec.split(":", 1)
    path = LOCAL_FP if lib == "pwm5" else os.path.join(KICAD_FP, lib + ".pretty")
    fp = pcbnew.FootprintLoad(path, name)
    if fp is None:
        raise SystemExit(f"footprint not found: {spec}")
    fp.SetFPID(pcbnew.LIB_ID(lib, name))
    return fp


def courtyard_box(fp, margin=0.2):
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
        small = p["footprint"].split(":")[1].split("_")[0] in ("R", "C", "L", "LED", "D") and not p.get("tht")
        if small:  # JLCPCB places these; keep their designators on the fab layer, off the silkscreen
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
    # per channel: source (FET source pins -> shunt pad1) and drain (FET -> flyback anode -> terminal pin)
    for i, ch in enumerate(design.CHANNELS):
        cx = CELLS[ch]
        tx = TERM_X[ch]
        sy = FET_Y - 1.52  # source pin row
        zone(board, net[f"SRC_{ch}"], F,
             [(cx - 0.5, sy - 0.45), (cx + 5.45, sy - 0.45), (cx + 5.45, FET_Y + 0.15), (cx + 1.7, FET_Y + 0.15),
              (cx + 1.7, sy + 0.4), (cx - 0.5, sy + 0.4)], priority=5, clearance=0.25, thermal=False, name=f"SRC_{ch}")
        top = FET_Y - 0.9
        out = [(cx - 1.9, top), (cx + 1.9, top), (cx + 1.9, FET_Y + 0.6), (cx + 4.9, FET_Y + 0.6),
               (cx + 4.9, FET_Y + 6.0),
               (tx + 2.1, J7_Y - 3.0), (tx + 2.1, J7_Y + 2.2), (tx - 2.1, J7_Y + 2.2), (tx - 2.1, J7_Y - 3.0),
               (cx - 1.9, FET_Y + 6.0)]
        zone(board, net[f"OUT_{ch}"], F, out, priority=4, clearance=0.3, thermal=False, name=f"OUT_{ch}")
        track_keepout(board, F, out)  # the NTC's tracks must not cut the 10 A copper beside it
    # VIN, top: fuse output, bulk caps C1 and C32, terminal pin 7, ceramics, TVS, and a branch to C33;
    # flyback cathodes reach it through the bottom bus
    zone(board, net["VIN"], F,
         [(52.0, 33.9), (59.3, 33.9), (59.3, 34.5), (60.5, 34.5), (60.5, 36.3), (70.4, 36.3), (70.4, 34.7), (73.4, 34.7), (73.4, 39.2),
          (62.7, 39.2), (62.7, 52.3), (64.7, 53.6), (64.7, 63.3), (41.0, 63.3), (41.0, 56.5),
          (47.5, 56.5), (52.0, 52.0)], priority=3, clearance=0.3, thermal=False, name="VIN_top")
    # VIN_RAW: terminal pin1 -> fuse pin1
    zone(board, net["VIN_RAW"], F,
         [(63.3, 45.1), (70.0, 45.1), (71.5, 46.6), (79.2, 46.6), (79.2, 53.2), (65.6, 53.2), (63.3, 51.8)], priority=3, clearance=0.3, thermal=False,
         name="VIN_RAW")
    # VIN bus on the bottom layer along the output terminal, joins pins 1 and 7 and all flyback cathodes
    zone(board, net["VIN"], B,
         [(9.0, 50.5), (54.3, 50.5), (54.3, 63.3), (40.5, 63.3), (40.5, 57.0), (17.5, 57.0), (17.5, 63.3),
          (9.0, 63.3)], priority=3, clearance=0.3, thermal=False, name="VIN_bus")
    # keep autorouted tracks off the bottom VIN bus so it stays one solid piece of copper
    track_keepout(board, B, [(9.0, 50.5), (54.3, 50.5), (54.3, 63.3), (9.0, 63.3)])
    # keep them off the top VIN copper too, where a track would cut it: next to C8 and on the branch to C33
    track_keepout(board, F, [(57.6, 34.2), (59.3, 34.2), (59.3, 34.6), (60.5, 34.6), (60.5, 36.1), (73.4, 36.1), (73.4, 39.2), (59.5, 39.2),
                             (59.5, 36.0), (57.6, 36.0)])
    # GND everywhere else on both layers
    zone(board, net["GND"], B, rect(0.3, 0.3, W - 0.3, H - 0.3), priority=0, clearance=0.2, min_width=0.2,
         name="GND_bottom")
    zone(board, net["GND"], F, rect(0.3, 0.3, W - 0.3, H - 0.3), priority=0, clearance=0.2, min_width=0.2,
         name="GND_top")

    # stitching vias: flyback cathodes to the bottom VIN bus, shunt GND pads to the bottom plane
    for i, ch in enumerate(design.CHANNELS):
        n, cx = i + 1, CELLS[ch]
        kx, ky = pad_pos(fps[f"D{10 + n}"], "1")
        for dx in (-0.55, 0.55):
            via(board, net["VIN"], kx + dx, ky + 0.2)
        px, py = pad_pos(fps[f"R{25 + n}"], "2")
        via(board, net["GND"], px, py + 1.2)
        # Kelvin tap for the current-sense filter: from the source copper up between Rg and the shunt
        track(board, net[f"SRC_{ch}"], [(cx + 0.8, FET_Y - 1.95), (cx + 0.8, FET_Y - 4.7)], 0.25)
        gx, gy = pad_pos(fps[f"R{30 + n}"], "2")
        for dx in (-1.0, 0.0, 1.0):
            via(board, net["GND"], gx + dx, gy - 0.1)
    for c in ("C2", "C3", "C4", "C5"):
        px, py = pad_pos(fps[c], "2")
        via(board, net["GND"], px + 1.2, py)
    # TVS anode: GND vias (the bulk caps' minus pins reach the bottom plane through their own holes)
    ax, ay = pad_pos(fps["D1"], "2")
    for dy in (-1.0, 0.0, 1.0):
        via(board, net["GND"], ax + 0.4, ay + dy)
    # buck input: VIN copper -> C8 -> U1 VIN (pin 3) and EN (pin 2)
    cx_, cy_ = pad_pos(fps["C8"], "1")
    p3 = pad_pos(fps["U1"], "3")
    p2 = pad_pos(fps["U1"], "2")
    track(board, net["VIN"], [(cx_, 34.4), (cx_, cy_), (57.7, cy_), (57.7, p3[1]), p3], 0.6)
    track(board, net["VIN"], [p2, p3], 0.4)
    for x in (44.5, 46.8):  # join VIN top and bottom near terminal pin 7
        via(board, net["VIN"], x, 61.8)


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
