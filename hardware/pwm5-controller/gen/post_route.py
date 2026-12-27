"""Post-routing pass: stitch the top and bottom GND pours together with vias, then refill zones.

A stitching via is placed on a grid wherever a 0.6 mm via plus clearance fits entirely inside filled
GND copper on both layers, away from footprint courtyards and pads.
Run with KiCad's bundled Python: post_route.py BOARD
"""
import math
import os
import sys

import pcbnew

STEP = 2.0      # grid pitch, mm
VIA_D, VIA_DRILL = 0.7, 0.3
MIN_TRACK = 0.2
MIN_ANNULAR = 0.15
KEEP = 0.55     # radius that must be solid GND on both layers


def mm(v):
    return pcbnew.FromMM(v)


CLEARANCE = 0.2


def collides(t, items, clearance):
    layer = t.GetLayer()
    shape = t.GetEffectiveShape(layer)
    bb = t.GetBoundingBox()
    bb.Inflate(clearance + mm(1))
    for o in items:
        if o is t or o.GetNetCode() == t.GetNetCode() or not o.IsOnLayer(layer):
            continue
        if not bb.Intersects(o.GetBoundingBox()):
            continue
        if shape.Collide(o.GetEffectiveShape(layer), clearance - 1):
            return True
    return False


def main(path):
    b = pcbnew.LoadBoard(path)
    dropped = drop_unused_escapes(b)
    if dropped:
        # pcbnew's SWIG types stop resolving after BOARD.Remove(), so save and start over
        pcbnew.SaveBoard(path, b)
        print(f"post_route: removed {dropped} unused escape via(s)", flush=True)
        os.execv(sys.executable, [sys.executable, os.path.abspath(__file__), path])
    widened, narrow = 0, []
    items = list(b.GetTracks()) + [p for fp in b.GetFootprints() for p in fp.Pads()]
    for t in b.GetTracks():
        if t.GetClass() == "PCB_VIA":
            if (t.GetWidth(pcbnew.F_Cu) - t.GetDrillValue()) / 2 < mm(MIN_ANNULAR):
                t.SetWidth(t.GetDrillValue() + mm(2 * MIN_ANNULAR))
                widened += 1
        elif t.GetWidth() < mm(MIN_TRACK):
            # widest width from 0.20 down to 0.16 that keeps 0.2 mm to every other net on this layer
            for w in (0.2, 0.19, 0.18, 0.17, 0.16):
                t.SetWidth(mm(w))
                if not collides(t, items, mm(CLEARANCE)):
                    break
            else:
                narrow.append((t.GetNetname(), pcbnew.ToMM(t.GetStart().x), pcbnew.ToMM(t.GetStart().y)))
            widened += 1
    print(f"post_route: widened {widened} tracks/vias; left at 0.16 mm with < 0.2 mm clearance: {narrow}")
    filler = pcbnew.ZONE_FILLER(b)
    filler.Fill(b.Zones())
    gnd = b.FindNet("/GND")
    gnd_zones = [z for z in b.Zones() if not z.GetIsRuleArea() and z.GetNetname() == "/GND"]
    top = [z for z in gnd_zones if z.GetLayer() == pcbnew.F_Cu]
    bot = [z for z in gnd_zones if z.GetLayer() == pcbnew.B_Cu]

    def solid(zones, layer, x, y):
        pts = [(x, y)] + [(x + KEEP * math.cos(a), y + KEEP * math.sin(a))
                          for a in [k * math.pi / 4 for k in range(8)]]
        return all(any(z.HitTestFilledArea(layer, pcbnew.VECTOR2I(mm(px), mm(py)), 0) for z in zones)
                   for px, py in pts)

    blocked = []
    for fp in b.GetFootprints():
        cy = fp.GetCourtyard(pcbnew.F_CrtYd)
        if cy.OutlineCount():
            bb = cy.BBox()
            blocked.append((pcbnew.ToMM(bb.GetLeft()), pcbnew.ToMM(bb.GetTop()),
                            pcbnew.ToMM(bb.GetRight()), pcbnew.ToMM(bb.GetBottom())))
    existing = [(pcbnew.ToMM(t.GetPosition().x), pcbnew.ToMM(t.GetPosition().y))
                for t in b.GetTracks() if t.GetClass() == "PCB_VIA"]

    bb = b.GetBoardEdgesBoundingBox()
    x0, y0 = pcbnew.ToMM(bb.GetLeft()), pcbnew.ToMM(bb.GetTop())
    x1, y1 = pcbnew.ToMM(bb.GetRight()), pcbnew.ToMM(bb.GetBottom())
    added = 0
    y = y0 + 1.5
    while y < y1 - 1.5:
        x = x0 + 1.5
        while x < x1 - 1.5:
            inside_fp = any(a <= x <= c and bt <= y <= d for a, bt, c, d in blocked)
            near_via = any(math.hypot(x - vx, y - vy) < 1.2 for vx, vy in existing)
            if not inside_fp and not near_via and solid(top, pcbnew.F_Cu, x, y) and solid(bot, pcbnew.B_Cu, x, y):
                v = pcbnew.PCB_VIA(b)
                v.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
                v.SetWidth(mm(VIA_D))
                v.SetDrill(mm(VIA_DRILL))
                v.SetNet(gnd)
                b.Add(v)
                existing.append((x, y))
                added += 1
            x += STEP
        y += STEP
    filler.Fill(b.Zones())
    fixed = connect_isolated_gnd(b, gnd)
    if fixed:
        filler.Fill(b.Zones())
    pcbnew.SaveBoard(path, b)
    print(f"post_route: {added} GND stitching vias, {fixed} isolated GND pads tied down, zones refilled")


def drop_unused_escapes(b):
    """gen_pcb.py gives some fine-pitch pins a stub and a via. Remove the ones the router did not use."""
    zone_nets = {z.GetNetCode() for z in b.Zones() if not z.GetIsRuleArea()}
    tracks = [t for t in b.GetTracks() if t.GetClass() != "PCB_VIA"]
    removed = 0
    for v in [t for t in b.GetTracks() if t.GetClass() == "PCB_VIA"]:
        if not v.IsLocked() or v.GetNetCode() in zone_nets:
            continue
        pos, r = v.GetPosition(), v.GetWidth(pcbnew.F_Cu) // 2
        ends = [t for t in tracks if t.GetNetCode() == v.GetNetCode()
                and (v.HitTest(t.GetStart(), 0) or v.HitTest(t.GetEnd(), 0) or t.HitTest(pos, r))]
        if any(t.GetLayer() != pcbnew.F_Cu for t in ends):
            continue
        b.Remove(v)
        removed += 1
        if len(ends) == 1:  # only the stub from the pad: nothing else joins here
            b.Remove(ends[0])
            tracks.remove(ends[0])
    return removed


def connect_isolated_gnd(b, gnd):
    """Give every GND pad that is not connected to the main ground a short track + via to the bottom plane."""
    conn = b.GetConnectivity()
    conn.RecalculateRatsnest()
    pads = [p for fp in b.GetFootprints() for p in fp.Pads() if p.GetNetname() == "/GND"]
    main = max((conn.GetConnectedItems(p) for p in pads), key=len)
    main_ids = {(x.GetClass(), x.GetPosition().x, x.GetPosition().y) for x in main}
    fixed = 0
    for p in pads:
        if (p.GetClass(), p.GetPosition().x, p.GetPosition().y) in main_ids or not p.IsOnLayer(pcbnew.F_Cu):
            continue
        if p.GetAttribute() == pcbnew.PAD_ATTRIB_PTH:
            continue  # through-hole pads reach the bottom plane on their own
        items = list(b.GetTracks()) + [q for fp in b.GetFootprints() for q in fp.Pads()]
        c = p.GetPosition()
        done = False
        for dist in (1.0, 1.3, 1.6, 2.0, 2.5, 3.0):
            for k in range(16):
                a = k * math.pi / 8
                vx, vy = c.x + mm(dist * math.cos(a)), c.y + mm(dist * math.sin(a))
                t = pcbnew.PCB_TRACK(b)
                t.SetStart(c)
                t.SetEnd(pcbnew.VECTOR2I(int(vx), int(vy)))
                t.SetWidth(mm(0.3))
                t.SetLayer(pcbnew.F_Cu)
                t.SetNet(gnd)
                v = pcbnew.PCB_VIA(b)
                v.SetPosition(pcbnew.VECTOR2I(int(vx), int(vy)))
                v.SetWidth(mm(VIA_D))
                v.SetDrill(mm(VIA_DRILL))
                v.SetNet(gnd)
                if collides(t, items, mm(CLEARANCE)) or via_collides(v, items, mm(CLEARANCE)) or hole_too_close(v, b):
                    continue
                b.Add(t)
                b.Add(v)
                fixed += 1
                done = True
                break
            if done:
                break
        if not done:
            print(f"post_route: could not tie down GND pad {p.GetParentFootprint().GetReference()}.{p.GetNumber()}")
    return fixed


def hole_too_close(v, b, min_gap=0.3):
    """True if the via drill is closer than min_gap to any other drilled hole."""
    c = v.GetPosition()
    r = v.GetDrillValue() / 2
    holes = [(t.GetPosition(), t.GetDrillValue() / 2) for t in b.GetTracks() if t.GetClass() == "PCB_VIA"]
    holes += [(p.GetPosition(), max(p.GetDrillSize().x, p.GetDrillSize().y) / 2)
              for fp in b.GetFootprints() for p in fp.Pads() if p.HasHole()]
    for pos, hr in holes:
        if math.hypot(pos.x - c.x, pos.y - c.y) - r - hr < mm(min_gap):
            return True
    return False


def via_collides(v, items, clearance):
    for layer in (pcbnew.F_Cu, pcbnew.B_Cu):
        shape = v.GetEffectiveShape(layer)
        bb = v.GetBoundingBox()
        bb.Inflate(clearance + mm(1))
        for o in items:
            if o.GetNetCode() == v.GetNetCode() or not o.IsOnLayer(layer) or not bb.Intersects(o.GetBoundingBox()):
                continue
            if shape.Collide(o.GetEffectiveShape(layer), clearance - 1):
                return True
    return False


if __name__ == "__main__":
    main(sys.argv[1])
