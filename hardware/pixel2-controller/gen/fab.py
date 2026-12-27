"""Export manufacturing files into ../fab/.

  pixel2-gerbers.zip        Gerbers + Excellon drill (JLCPCB and PCBWay accept the same zip)
  pixel2-bom-jlcpcb.csv     JLCPCB assembly BOM: parts the fab places (SMD, not DNP), grouped by LCSC number
  pixel2-cpl-jlcpcb.csv     JLCPCB pick-and-place for the same parts
  pixel2-bom-full.csv       every part: what the fab places, what you solder by hand, what is left unpopulated
  pixel2-schematic.pdf      schematic

Run with plain python3 (it calls kicad-cli).
"""
import csv
import os
import shutil
import subprocess
import tempfile
import zipfile
from collections import OrderedDict

import design

HERE = os.path.dirname(os.path.abspath(__file__))
PROJ = os.path.abspath(os.path.join(HERE, ".."))
FAB = os.path.join(PROJ, "fab")
PCB = os.path.join(PROJ, "pixel2.kicad_pcb")
SCH = os.path.join(PROJ, "pixel2.kicad_sch")
LAYERS = "F.Cu,B.Cu,F.Paste,B.Paste,F.Silkscreen,B.Silkscreen,F.Mask,B.Mask,Edge.Cuts"

EXTENDED = {"C51499", "C5219310", "C84608", "C5375464", "C2868250", "C7484", "C136391", "C2838884", "C19077497", "C8522", "C49296968", "C3720742"}

# JLCPCB's 0 degrees for these parts differs from KiCad's. Degrees added to KiCad's rotation (CCW positive).
# Only the LMR38010 value was read off JLCPCB's placement preview (for PWM5). The others are guesses from similar packages and must be checked in the preview: pin 1 of the part has to sit on pad 1.
JLC_ROTATION = {
    "C5219310": -90,   # LMR38010, SOIC-8 PowerPAD
    "C51499": -90,     # AO4485, SOIC-8
    "C7484": 180,      # SN74AHCT1G125DBVR, SOT-23-5 (as PWM5's SOT-23-3)
    "C2868250": -90,     # INA238AIDGSR, VSSOP-10
}


def run(*args):
    r = subprocess.run(args, capture_output=True, text=True)
    if r.returncode != 0:
        raise SystemExit(f"{' '.join(args)} failed:\n{r.stdout}\n{r.stderr}")
    return r.stdout


def assembly(p):
    if p["dnp"]:
        return "not populated"
    if not p.get("in_bom", True):
        return "none (mechanical)"
    if p.get("tht"):
        return "hand solder"
    return "fab (SMD)"


def main():
    os.makedirs(FAB, exist_ok=True)
    parts = {p["ref"]: p for p in design.PARTS}

    # Gerbers + drill
    with tempfile.TemporaryDirectory() as tmp:
        run("kicad-cli", "pcb", "export", "gerbers", "--layers", LAYERS, "--subtract-soldermask",
            "--check-zones", "-o", tmp + "/", PCB)
        run("kicad-cli", "pcb", "export", "drill", "--format", "excellon", "--excellon-units", "mm",
            "--generate-map", "--map-format", "gerberx2", "-o", tmp + "/", PCB)
        files = sorted(os.listdir(tmp))
        with zipfile.ZipFile(os.path.join(FAB, "pixel2-gerbers.zip"), "w", zipfile.ZIP_DEFLATED) as z:
            for f in files:
                z.write(os.path.join(tmp, f), f)
        print("gerbers:", ", ".join(files))

        # placement (all front footprints), filtered to the parts the fab assembles
        pos = os.path.join(tmp, "pos.csv")
        run("kicad-cli", "pcb", "export", "pos", "--format", "csv", "--units", "mm", "--side", "front",
            "--exclude-dnp", "-o", pos, PCB)
        rows = list(csv.DictReader(open(pos)))

    fab_refs = {r for r, p in parts.items() if assembly(p) == "fab (SMD)"}
    with open(os.path.join(FAB, "pixel2-cpl-jlcpcb.csv"), "w", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(["Designator", "Mid X", "Mid Y", "Layer", "Rotation"])
        placed = set()
        for r in rows:
            if r["Ref"] in fab_refs:
                rot = (float(r["Rot"]) + JLC_ROTATION.get(parts[r["Ref"]]["lcsc"], 0)) % 360
                w.writerow([r["Ref"], f'{float(r["PosX"]):.3f}mm', f'{float(r["PosY"]):.3f}mm', "Top",
                            f'{rot:.1f}'])
                placed.add(r["Ref"])
    missing = fab_refs - placed
    if missing:
        raise SystemExit(f"no placement for {sorted(missing)}")

    groups = OrderedDict()
    for ref in sorted(fab_refs, key=lambda r: (r.rstrip("0123456789"), int(r.lstrip("ABCDEFGHIJKLMNOPQRSTUVWXYZ")))):
        p = parts[ref]
        key = (p["value"], p["footprint"], p["lcsc"])
        groups.setdefault(key, []).append(ref)
    with open(os.path.join(FAB, "pixel2-bom-jlcpcb.csv"), "w", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(["Comment", "Designator", "Footprint", "LCSC Part #"])
        for (value, fp, lcsc), refs in groups.items():
            w.writerow([value, ",".join(refs), fp.split(":")[1], lcsc])

    with open(os.path.join(FAB, "pixel2-bom-full.csv"), "w", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(["Designator", "Qty", "Value", "MPN / description", "LCSC", "JLCPCB library", "Footprint", "Assembly"])
        full = OrderedDict()
        for p in design.PARTS:
            key = (p["value"], p["footprint"], p.get("lcsc"), p.get("mpn"), assembly(p))
            full.setdefault(key, []).append(p["ref"])
        for (value, fp, lcsc, mpn, asm), refs in full.items():
            lib = "" if not lcsc or asm != "fab (SMD)" else ("extended" if lcsc in EXTENDED else "basic/preferred")
            w.writerow([",".join(refs), len(refs), value, mpn or "", lcsc or "", lib, fp.split(":")[1], asm])

    run("kicad-cli", "sch", "export", "pdf", "-o", os.path.join(FAB, "pixel2-schematic.pdf"), SCH)
    n_ext = len({parts[r]["lcsc"] for r in fab_refs} & EXTENDED)
    print(f"fab placements: {len(placed)} parts, {len(groups)} BOM lines, {n_ext} extended part types")
    print("wrote", FAB)


if __name__ == "__main__":
    main()
