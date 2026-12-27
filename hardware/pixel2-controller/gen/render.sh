#!/bin/bash
# render.sh OUTPREFIX [layers] : plot the board to a cropped PNG for review
set -euo pipefail
cd "$(dirname "$0")/.."
out="$1"; layers="${2:-F.Fab,F.CrtYd,Edge.Cuts}"
kicad-cli pcb export pdf --layers "$layers" --mode-single --sp --check-zones -o "$out.pdf" pixel2.kicad_pcb 2>&1 | sed -E '/[Ff]ontconfig|Plotted|Done/d'
# board occupies x 100..169.5 mm, y 60..95.5 mm on the A4 canvas; crop at 400 dpi
dpi=400; s=$(echo "$dpi/25.4" | bc -l)
x=$(printf '%.0f' "$(echo "98*$s" | bc -l)"); y=$(printf '%.0f' "$(echo "58*$s" | bc -l)")
w=$(printf '%.0f' "$(echo "73.5*$s" | bc -l)"); h=$(printf '%.0f' "$(echo "39.5*$s" | bc -l)")
pdftoppm -png -r $dpi -x "$x" -y "$y" -W "$w" -H "$h" -singlefile "$out.pdf" "$out"
echo "$out.png"
