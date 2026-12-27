#!/bin/bash
# Regenerate library, schematic and PCB, autoroute with Freerouting, refill zones, run ERC + DRC.
# Usage: gen/build.sh [passes]   (run from anywhere)
set -euo pipefail
cd "$(dirname "$0")"
KPY=/Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3
PASSES="${1:-8}"
FREEROUTING="${FREEROUTING:-$HOME/.local/bin/freerouting-cli}"
WORK="${PIXEL2_WORK:-$(mktemp -d)}"
quiet() { sed -E '/[Ff]ontconfig|stdpbase|memory leak|^Done\.?$|^Plotted/d'; }

python3 gen_lib.py
python3 gen_sch.py
kicad-cli sch erc --exit-code-violations --severity-all -o "$WORK/erc.rpt" ../pixel2.kicad_sch > "$WORK/erc.log" 2>&1 &   # alongside routing
erc=$!
$KPY gen_pcb.py 2>&1 | quiet
$KPY route.py export ../pixel2.kicad_pcb "$WORK/pixel2.dsn" 2>&1 | quiet
"$FREEROUTING" -de "$WORK/pixel2.dsn" -do "$WORK/pixel2.ses" --router.autorouter.max_passes="$PASSES" --router.neck_width_um=200 ${ROUTER_ARGS:-} 2>&1 \
  | grep -E 'Auto-routing stage completed|Optimization stage completed|ERROR'  || echo "(router printed no stage summary)"
$KPY route.py import ../pixel2.kicad_pcb "$WORK/pixel2.ses" 2>&1 | quiet
$KPY post_route.py ../pixel2.kicad_pcb 2>&1 | quiet
kicad-cli pcb drc --severity-all --schematic-parity -o "$WORK/drc.rpt" ../pixel2.kicad_pcb > "$WORK/drc.log" 2>&1 &
drc=$!
echo "high-current copper:"
power=0
$KPY check_power.py ../pixel2.kicad_pcb 2>&1 | quiet || power=$?
if [ -n "${NUMPY_DIR:-}" ]; then   # optional: uv pip install --python "$KPY" --target DIR numpy
  echo "strip current simulation:"
  PYTHONPATH="$NUMPY_DIR" $KPY check_current.py ../pixel2.kicad_pcb 2>&1 | quiet
fi
wait "$erc"; quiet < "$WORK/erc.log"
wait "$drc"; quiet < "$WORK/drc.log"
echo "DRC findings by type (errors and warnings):"
if grep -qE '^\[' "$WORK/drc.rpt"; then
  grep -E '^\[' "$WORK/drc.rpt" | sed -E 's/\]:.*/]/' | sort | uniq -c | sort -rn
else
  echo "   none"
fi
echo "reports in $WORK"
if [ "$power" -ne 0 ]; then echo "FAILED: split copper or via in SMD pad"; exit 1; fi
errors=$(grep -c '; error$' "$WORK/drc.rpt" || true)
if [ "$errors" -ne 0 ]; then echo "FAILED: $errors DRC errors or unrouted connections"; exit 1; fi
echo "OK: no DRC errors, everything routed"
