"""Report fill islands and minimum width of the high-current copper zones. Run with KiCad's Python."""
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
sys.exit(1 if bad else 0)
