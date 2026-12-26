#!/bin/bash
# Regenerate library, schematic and PCB, autoroute with Freerouting, refill zones, run ERC + DRC.
# Usage: gen/build.sh [passes]   (run from anywhere)
set -euo pipefail
cd "$(dirname "$0")"
KPY=/Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3
PASSES="${1:-60}"
WORK="${PWM5_WORK:-$(mktemp -d)}"
quiet() { sed -E '/[Ff]ontconfig|stdpbase|memory leak|^Done\.?$|^Plotted/d'; }

python3 gen_lib.py
python3 gen_sch.py
$KPY gen_pcb.py 2>&1 | quiet
$KPY route.py export ../pwm5.kicad_pcb "$WORK/pwm5.dsn" 2>&1 | quiet
~/.local/bin/freerouting-cli -de "$WORK/pwm5.dsn" -do "$WORK/pwm5.ses" --router.autorouter.max_passes="$PASSES" --router.neck_width_um=200 2>&1 \
  | grep -E 'Auto-routing stage completed|Optimization stage completed|ERROR' 
$KPY route.py import ../pwm5.kicad_pcb "$WORK/pwm5.ses" 2>&1 | quiet
$KPY post_route.py ../pwm5.kicad_pcb 2>&1 | quiet
echo "solder strips (mask openings over high-current copper):"
$KPY solder_strips.py ../pwm5.kicad_pcb 2>&1 | quiet
echo "high-current copper:"
$KPY check_power.py ../pwm5.kicad_pcb 2>&1 | quiet
kicad-cli sch erc --severity-all -o "$WORK/erc.rpt" ../pwm5.kicad_sch 2>&1 | quiet
kicad-cli pcb drc --severity-all --schematic-parity -o "$WORK/drc.rpt" ../pwm5.kicad_pcb 2>&1 | quiet
echo "DRC findings by type (errors and warnings):"
grep -E '^\[' "$WORK/drc.rpt" | sed -E 's/\]:.*/]/' | sort | uniq -c | sort -rn
echo "reports in $WORK"
