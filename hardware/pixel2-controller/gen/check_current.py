"""Estimate DC copper losses on two 1 oz layers with a resistive grid.
Run using KiCad Python with numpy on a board with filled zones:
check_current.py BOARD [AMPS1 AMPS2 blade|2410]. Default is 3 A per blade fuse.
"""
import sys

import numpy as np
import pcbnew

STEP = 0.25          # grid, mm
SHEET = 0.000517     # ohm per square, 1 oz (35 um) copper at 40 C
VIA = 0.0010         # ohm per via (0.3-0.4 mm drill, 20 um plating, 1.6 mm board)
ORIGIN = (100.0, 60.0)
LAYERS = (pcbnew.F_Cu, pcbnew.B_Cu)

def cases(a, b):
    """Strip currents only. Assume equal sharing between FETs and between leads."""
    total = a + b
    return {
        "/VIN_RAW": ({("J1", "1"): total}, [("F3", "1")]),
        "/FUSED": ({("F3", "2"): total}, [(q, n) for q in ("Q1", "Q2") for n in "5678"]),
        "/VIN": ({(q, n): total / 6 for q in ("Q1", "Q2") for n in "123"}, [("RS1", "1")]),
        "/VLED": ({("F1", "1"): a, ("F2", "1"): b}, [("RS1", "2")]),
        "/VOUT1": ({("F1", "2"): a}, [("J2", "1")]),
        "/VOUT2": ({("F2", "2"): b}, [("J3", "1")]),
        "/GND": ({("J2", "3"): a, ("J3", "3"): b}, [("J1", "2")]),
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


def main(path, amps1=3.0, amps2=3.0, fuse="blade"):
    b = pcbnew.LoadBoard(path)
    # Preserve all copper but inject current only at the fitted fuse contacts.
    if fuse not in ("blade", "2410") or min(amps1, amps2) <= 0:
        raise SystemExit("use two positive currents and blade or 2410")
    for fp in b.GetFootprints():
        if fp.GetReference() in ("F1", "F2"):
            for pad in fp.Pads():
                if pad.HasHole() != (fuse == "blade"):
                    pad.SetNumber("unused")
    print(f"{fuse} fuses, {amps1:g} A + {amps2:g} A")
    bb = b.GetBoardEdgesBoundingBox()
    X, Y = np.meshgrid(np.arange(STEP / 2, bb.GetWidth() / 1e6, STEP), np.arange(STEP / 2, bb.GetHeight() / 1e6, STEP))
    total = 0
    for net, (src, snk) in cases(amps1, amps2).items():
        v, dens, loss = solve(b, net, src, snk, X, Y)
        amps = sum(src.values())
        total += loss
        d99 = np.sort(dens[dens > 0])[-20]              # ignore a handful of grid corners
        l, i, j = np.unravel_index(np.argmax(np.where(dens <= d99, dens, 0)), dens.shape)
        print(f"{net:9} {amps:.0f} A: drop {v.max() * 1000:5.1f} mV, loss {loss * 1000:4.0f} mW, densest {d99:4.2f} A/mm "
              f"at ({X[i, j]:.1f}, {Y[i, j]:.1f}) {'top' if l == 0 else 'bottom'}")
    print(f"copper loss in total {total * 1000:.0f} mW")


if __name__ == "__main__":
    if len(sys.argv) == 2:
        main(sys.argv[1])
    elif len(sys.argv) == 5:
        main(sys.argv[1], float(sys.argv[2]), float(sys.argv[3]), sys.argv[4])
    else:
        raise SystemExit("usage: check_current.py BOARD [AMPS1 AMPS2 blade|2410]")
