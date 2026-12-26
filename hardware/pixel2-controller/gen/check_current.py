"""Simulate the strip current in the copper: 3 A into each output, 6 A total, 1 oz copper on both layers.

Solves the DC voltage field on a grid (resistive sheets joined by vias and through-hole pads) for each power net and
prints the voltage drop, the loss and the highest current density, as the width a uniform track would need to carry
the same 6 A at that density. Run with KiCad's Python, on a board with filled zones: check_current.py BOARD
"""
import sys

import numpy as np
import pcbnew

STEP = 0.25          # grid, mm
SHEET = 0.000517     # ohm per square, 1 oz (35 um) copper at 40 C
VIA = 0.0010         # ohm per via (0.3-0.4 mm drill, 20 um plating, 1.6 mm board)
ORIGIN = (100.0, 60.0)
LAYERS = (pcbnew.F_Cu, pcbnew.B_Cu)
# net: (pads the current enters at with amps, pads it leaves at)
CASES = {
    "/VIN_RAW": ({("J1", "1"): 6.0}, [("Q1", "5"), ("Q1", "6"), ("Q1", "7"), ("Q1", "8")]),
    "/VIN": ({("Q1", "1"): 2.0, ("Q1", "2"): 2.0, ("Q1", "3"): 2.0}, [("RS1", "1")]),
    "/VLED": ({("F1", "1"): 3.0, ("F2", "1"): 3.0}, [("RS1", "2")]),
    "/VOUT1": ({("F1", "2"): 3.0}, [("J2", "1")]),
    "/VOUT2": ({("F2", "2"): 3.0}, [("J3", "1")]),
    "/GND": ({("J2", "3"): 3.0, ("J3", "3"): 3.0}, [("J1", "2")]),
}


def raster(poly, X, Y):
    """Even-odd test of the grid points against the outlines and holes of a filled polygon set."""
    inside = np.zeros(X.shape, bool)
    for i in range(poly.OutlineCount()):
        rings = [poly.Outline(i)] + [poly.Hole(i, h) for h in range(poly.HoleCount(i))]
        for r in rings:
            p = np.array([(r.CPoint(k).x, r.CPoint(k).y) for k in range(r.PointCount())]) / 1e6 - ORIGIN
            q = np.roll(p, -1, 0)
            for (x1, y1), (x2, y2) in zip(p, q):
                if y1 == y2:
                    continue
                rows = np.nonzero((min(y1, y2) <= Y[:, 0]) & (Y[:, 0] < max(y1, y2)))[0]
                xc = x1 + (Y[rows, 0] - y1) * (x2 - x1) / (y2 - y1)
                inside[rows] ^= X[rows] > xc[:, None]
    return inside


def solve(b, net, sources, sinks, X, Y):
    ny, nx = X.shape
    cu = np.zeros((2, ny, nx), bool)
    pads = {}
    for li, layer in enumerate(LAYERS):
        ps = pcbnew.SHAPE_POLY_SET()
        for z in b.Zones():
            if not z.GetIsRuleArea() and z.GetNetname() == net and z.IsOnLayer(layer):
                ps.BooleanAdd(z.GetFilledPolysList(layer))
        for t in b.GetTracks():
            if t.GetNetname() == net and t.IsOnLayer(layer):
                t.TransformShapeToPolygon(ps, layer, 0, 5000, pcbnew.ERROR_INSIDE)
        for fp in b.GetFootprints():
            for p in fp.Pads():
                if p.GetNetname() == net and p.IsOnLayer(layer):
                    one = pcbnew.SHAPE_POLY_SET()
                    p.TransformShapeToPolygon(one, layer, 0, 5000, pcbnew.ERROR_INSIDE)
                    m = raster(one, X, Y)
                    cu[li] |= m
                    pads.setdefault((fp.GetReference(), p.GetNumber()), np.zeros_like(cu))[li] |= m
        ps.Simplify()
        cu[li] |= raster(ps, X, Y)
    links = []           # (row, col, conductance) between layers
    for t in b.GetTracks():
        if t.GetClass() == "PCB_VIA" and t.GetNetname() == net:
            links.append((t.GetPosition(), 1 / VIA))
    for fp in b.GetFootprints():
        links += [(p.GetPosition(), 4 / VIA) for p in fp.Pads() if p.GetNetname() == net and p.HasHole()]
    g = 1 / SHEET
    gx = g * (cu[:, :, 1:] & cu[:, :, :-1])
    gy = g * (cu[:, 1:] & cu[:, :-1])
    gz = np.zeros((ny, nx))
    for pos, c in links:
        j = int(round((pos.x / 1e6 - ORIGIN[0]) / STEP - 0.5))
        i = int(round((pos.y / 1e6 - ORIGIN[1]) / STEP - 0.5))
        if cu[0, i, j] and cu[1, i, j]:
            gz[i, j] += c
    rhs = np.zeros(cu.shape)
    for k, amps in sources.items():
        rhs[pads[k]] += amps / pads[k].sum()
    fixed = np.any([pads[k] for k in sinks], axis=0)
    diag = np.zeros(cu.shape)
    diag[:, :, 1:] += gx; diag[:, :, :-1] += gx; diag[:, 1:] += gy; diag[:, :-1] += gy; diag += gz
    free = cu & ~fixed & (diag > 0)

    def A(v):
        r = diag * v
        r[:, :, 1:] -= gx * v[:, :, :-1]; r[:, :, :-1] -= gx * v[:, :, 1:]
        r[:, 1:] -= gy * v[:, :-1]; r[:, :-1] -= gy * v[:, 1:]
        r -= gz * v[::-1]
        return r * free

    M = np.where(free, 1 / np.where(diag > 0, diag, 1), 0)
    v = np.zeros(cu.shape); r = rhs * free; z = M * r; p = z.copy(); rz = (r * z).sum()
    r0 = np.abs(r).sum()
    for it in range(20000):   # conjugate gradient
        q = A(p); a = rz / (p * q).sum()
        v += a * p; r -= a * q
        if np.abs(r).sum() < 1e-6 * r0:
            break
        z = M * r; n = (r * z).sum(); p = z + n / rz * p; rz = n
    else:
        raise SystemExit(f"{net}: no convergence")
    ix = np.zeros(cu.shape); iy = np.zeros(cu.shape)
    ix[:, :, :-1] = gx * (v[:, :, :-1] - v[:, :, 1:]); iy[:, :-1] = gy * (v[:, :-1] - v[:, 1:])
    dens = np.hypot(ix, iy) / STEP                      # A per mm of width
    near_pad = np.any([m.any(0) for m in pads.values()], axis=0)
    dens[:, near_pad] = 0                               # pads spread the current over their own metal
    return v, dens, sum((v[pads[k]].mean()) * a for k, a in sources.items())


def main(path):
    b = pcbnew.LoadBoard(path)
    bb = b.GetBoardEdgesBoundingBox()
    X, Y = np.meshgrid(np.arange(STEP / 2, bb.GetWidth() / 1e6, STEP), np.arange(STEP / 2, bb.GetHeight() / 1e6, STEP))
    total = 0
    for net, (src, snk) in CASES.items():
        v, dens, loss = solve(b, net, src, snk, X, Y)
        amps = sum(src.values())
        total += loss
        d99 = np.sort(dens[dens > 0])[-20]              # ignore a handful of grid corners
        l, i, j = np.unravel_index(np.argmax(np.where(dens <= d99, dens, 0)), dens.shape)
        print(f"{net:9} {amps:.0f} A: drop {v.max() * 1000:5.1f} mV, loss {loss * 1000:4.0f} mW, densest {d99:4.2f} A/mm "
              f"at ({X[i, j]:.1f}, {Y[i, j]:.1f}) {'top' if l == 0 else 'bottom'}")
    print(f"copper loss in total {total * 1000:.0f} mW")


if __name__ == "__main__":
    main(sys.argv[1])
