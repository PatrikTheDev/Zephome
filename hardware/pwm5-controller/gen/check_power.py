"""Check power islands and prevent via drills in exposed SMD pads. Run with KiCad's Python."""
import sys
import pcbnew

b = pcbnew.LoadBoard(sys.argv[1])
pcbnew.ZONE_FILLER(b).Fill(b.Zones())
bad = 0
for z in b.Zones():
    if z.GetIsRuleArea() or z.GetNetname() in ("/GND",):
        continue
    for layer in (pcbnew.F_Cu, pcbnew.B_Cu):
        if not z.IsOnLayer(layer):
            continue
        polys = z.GetFilledPolysList(layer)
        n = polys.OutlineCount()
        area = polys.Area() / 1e12
        flag = "" if n == 1 else "  <-- split"
        bad += n != 1
        print(f"{z.GetZoneName():10} {z.GetNetname():9} {pcbnew.LayerName(layer)}: {n} piece(s), {area:6.1f} mm2{flag}")
# The exposed pad of U1 has intentional thermal holes defined as footprint
# pads. Routing vias, including same-net GND stitches, must stay outside pads.
pads = [p for fp in b.GetFootprints() for p in fp.Pads() if p.GetAttribute() == pcbnew.PAD_ATTRIB_SMD]
for via in b.GetTracks():
    if via.GetClass() != "PCB_VIA":
        continue
    for pad in pads:
        if pad.HitTest(via.GetPosition(), via.GetDrillValue() // 2 + pcbnew.FromMM(0.1)):
            print(f"Via drill within 0.1 mm of {pad.GetParentFootprint().GetReference()}.{pad.GetNumber()}")
            bad += 1
sys.exit(1 if bad else 0)
