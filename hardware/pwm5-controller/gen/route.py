"""route.py export|import BOARD DSN_OR_SES [OUT_BOARD]

export: write a Specctra DSN for Freerouting.
import: apply a Freerouting SES, refill zones, save to OUT_BOARD (default: BOARD).
Run with KiCad's bundled Python.
"""
import re
import sys

import pcbnew

mode, board_path, io_path = sys.argv[1:4]
out = sys.argv[4] if len(sys.argv) > 4 else board_path
b = pcbnew.LoadBoard(board_path)
# Nets that are connected only through copper zones; the autorouter must not add tracks for them.
ZONE_ONLY = ["/OUT_R", "/OUT_G", "/OUT_B", "/OUT_W1", "/OUT_W2", "/VIN_RAW", *[f"/SRC_{c}" for c in ("R","G","B","W1","W2")]]

if mode == "export":
    if not pcbnew.ExportSpecctraDSN(b, io_path):
        raise SystemExit("DSN export failed")
    head, net = open(io_path).read().split("(network", 1)
    # Hide the top GND pour from the router: it gets fragmented by signal tracks, so every top-side GND pad
    # should get its own via to the bottom plane instead of relying on the pour.
    head, k = re.subn(r"\(plane /GND \(polygon F\.Cu[^)]*\)\)", "", head)
    if k != 6:  # GND_top and one return pour per shunt
        raise SystemExit(f"expected six top GND planes in the DSN, found {k}")
    # Freerouting can attach a via even to a tiny SMD pad. Reserve its mask
    # opening on both signal layers. The region blocks vias only, not routes.
    obstacles = []
    for fp in b.GetFootprints():
        for pad in fp.Pads():
            if pad.GetAttribute() != pcbnew.PAD_ATTRIB_SMD:
                continue
            bb = pad.GetBoundingBox()
            for layer in ("F.Cu", "B.Cu"):
                obstacles.append(f'    (via_keepout "" (rect {layer} {bb.GetLeft()/1000:g} {-bb.GetBottom()/1000:g} '
                                 f'{bb.GetRight()/1000:g} {-bb.GetTop()/1000:g}))')
    head = head.replace("    (boundary", "\n".join(obstacles) + "\n    (boundary", 1)
    for n in ZONE_ONLY:
        net, k = re.subn(r"\(net " + re.escape(n) + r"\s*\(pins[^)]*\)\s*\)", "", net)
        if k != 1:
            raise SystemExit(f"expected one network entry for {n}, found {k}")
        net = re.sub(r"(?<=\s)" + re.escape(n) + r"(?=[\s)])", "", net)  # drop it from the class lists too
    dsn = head + "(network" + net
    open(io_path, "w").write(dsn)
    print("exported", io_path, "(zone-only nets left out of routing:", ", ".join(ZONE_ONLY) + ")")
elif mode == "import":
    if not pcbnew.ImportSpecctraSES(b, io_path):
        raise SystemExit("SES import failed")
    # Import the two routing layers first. The inner planes have no signal
    # tracks, including during future autorouter runs.
    from gen_pcb import zone, rect, W, H
    b.SetCopperLayerCount(4)
    for layer in (pcbnew.In1_Cu, pcbnew.In2_Cu):
        zone(b, b.FindNet("/GND"), layer, rect(0.3, 0.3, W-0.3, H-0.3),
             clearance=0.2, min_width=0.2, thermal=False, name=pcbnew.LayerName(layer)+"_GND")
    pcbnew.ZONE_FILLER(b).Fill(b.Zones())
    pcbnew.SaveBoard(out, b)
    print("imported", io_path, "->", out, "tracks:", len(b.GetTracks()))
else:
    raise SystemExit(__doc__)
