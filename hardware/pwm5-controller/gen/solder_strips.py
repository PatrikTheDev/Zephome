"""Open the solder mask over the high-current copper so it can be thickened with solder.

The board uses 1 oz copper. Bare strips over the channel outputs and the supply path get
a HASL coat at the fab and can be flooded with solder by hand, which roughly doubles their
copper cross-section. Each opening is cut from the zone's filled copper:
  - shrunk by EDGE from the fill outline, so it never reaches another net's copper,
  - kept SMD_GAP away from every SMD pad, so reflow paste stays on the pads,
  - on the top, kept off every part's courtyard: copper under a terminal, the fuse holder or
    a capacitor can't be reached with an iron, and a bead there would lift the part,
  - cleaned of slivers and small pieces.
Nothing is mounted on the bottom, so the bottom V+ bus is opened in full, up to the
terminal pins' solder joints.

Usage: python solder_strips.py board.kicad_pcb   (zones must be filled)
"""
import os
import sys

import pcbnew

EDGE = 0.5        # mm inset from the edge of the copper fill
SMD_GAP = 0.5     # mm from any SMD pad
BODY_GAP = 0.3    # mm from a top-side part's courtyard
MIN_WIDTH = 1.2   # mm; narrower parts of an opening are dropped
MIN_AREA = 4.0    # mm^2; smaller pieces are dropped
ERR = pcbnew.FromMM(0.005)
ROUND = pcbnew.CORNER_STRATEGY_ROUND_ALL_CORNERS

# zones that get a strip. The top V+ copper (VIN_top, VIN_RAW) is left covered: it is 6-7 mm
# wide, and almost all of it sits under J1, F1, C1, D1 and J7.
TARGETS = [*(f"OUT_{ch}" for ch in ("R", "G", "B", "W1", "W2")),  # MOSFET -> output terminal pin
           "VIN_bus"]                                              # bottom bus joining both V+ pins
ORIGIN = (100.0, 60.0)
CELLS = {"R": 10.0, "G": 19.0, "B": 28.0, "W1": 37.0, "W2": 46.0}  # as in gen_pcb.py
# reference labels that would sit on bare copper or under a neighbouring part: (x, y, angle) in board mm
LABELS = {**{f"Q{i + 1}": (cx - 3.0, 44.6, 90) for i, cx in enumerate(CELLS.values())},
          "J7": (7.6, 59.0, 90),
          "C1": (48.2, 54.3, 0), "C32": (59.5, 53.3, 0), "F1": (62.2, 53.0, 0), "C33": (71.4, 31.1, 0)}


def mm(v):
    return pcbnew.FromMM(v)


def opening_for(b, zone, layer):
    poly = zone.GetFilledPolysList(layer).CloneDropTriangulation()
    poly.Unfracture()
    poly.Deflate(mm(EDGE), ROUND, ERR)
    keep_off = pcbnew.SHAPE_POLY_SET()
    for fp in b.GetFootprints():
        for pad in fp.Pads():
            if pad.GetAttribute() == pcbnew.PAD_ATTRIB_SMD and pad.IsOnLayer(layer):
                pad.TransformShapeToPolygon(keep_off, layer, mm(SMD_GAP), ERR, pcbnew.ERROR_OUTSIDE)
        if layer == pcbnew.F_Cu and fp.GetLayer() == pcbnew.F_Cu and not fp.IsDNP():
            body = fp.GetCourtyard(pcbnew.F_CrtYd).CloneDropTriangulation()
            body.Inflate(mm(BODY_GAP), ROUND, ERR)
            keep_off.BooleanAdd(body)
    poly.BooleanSubtract(keep_off)
    # morphological opening: removes necks narrower than MIN_WIDTH
    poly.Deflate(mm(MIN_WIDTH / 2), ROUND, ERR)
    poly.Inflate(mm(MIN_WIDTH / 2), ROUND, ERR)
    out = pcbnew.SHAPE_POLY_SET()
    for i in range(poly.OutlineCount()):
        piece = pcbnew.SHAPE_POLY_SET(poly.Polygon(i))
        if piece.Area() / 1e12 >= MIN_AREA:
            out.AddPolygon(poly.Polygon(i))
    out.Fracture()
    return out


def main(path):
    b = pcbnew.LoadBoard(path)
    mask = {pcbnew.F_Cu: pcbnew.F_Mask, pcbnew.B_Cu: pcbnew.B_Mask}
    # compute every opening before touching the board: after BOARD.Remove() SWIG stops resolving
    # the types of zone and polygon objects
    zones = {z.GetZoneName(): z for z in b.Zones()}
    openings = []
    total = 0.0
    for fp in b.GetFootprints():
        fp.BuildCourtyardCaches()
    for name in TARGETS:
        z = zones[name]
        layer = z.GetFirstLayer()
        poly = opening_for(b, z, layer)
        pieces = [pcbnew.SHAPE_POLY_SET(poly.Polygon(i)) for i in range(poly.OutlineCount())]
        area = sum(p.Area() for p in pieces) / 1e12
        print(f"{name:8s} {'top' if layer == pcbnew.F_Cu else 'bottom':6s} {len(pieces)} opening(s), {area:6.1f} mm2")
        if area < MIN_AREA:
            sys.exit(f"no solder strip left on {name}")
        openings += [(mask[layer], p) for p in pieces]
        total += area
    print(f"total exposed copper {total:.1f} mm2")
    for ref, (x, y, angle) in LABELS.items():
        t = b.FindFootprintByReference(ref).Reference()
        t.SetPosition(pcbnew.VECTOR2I(mm(x + ORIGIN[0]), mm(y + ORIGIN[1])))
        t.SetTextAngle(pcbnew.EDA_ANGLE(angle, pcbnew.DEGREES_T))
        t.SetTextSize(pcbnew.VECTOR2I(mm(0.8), mm(0.8)))
        t.SetTextThickness(mm(0.15))
    # replace the openings from an earlier run
    for d in [d for d in b.GetDrawings() if d.GetLayer() in mask.values()]:
        b.Remove(d)
    for layer, piece in openings:
        s = pcbnew.PCB_SHAPE(b, pcbnew.SHAPE_T_POLY)
        s.SetPolyShape(piece)
        s.SetFilled(True)
        s.SetWidth(0)
        s.SetLayer(layer)
        b.Add(s)
    pcbnew.SaveBoard(path, b)


if __name__ == "__main__":
    main(sys.argv[1])
    sys.stdout.flush()
    os._exit(0)  # pcbnew's SWIG objects can segfault during interpreter teardown, after the save
