#!/usr/bin/env bash
# Copy the UF2 image to the XIAO's bootloader drive (double-tap reset to mount it).
set -euo pipefail
uf2=build/zephome/app/zephyr/zephyr.uf2
[[ -f "$uf2" ]] || { echo "Run just build first" >&2; exit 1; }

mountpoint=${1:-}
if [[ -z "$mountpoint" ]]; then
    drives=()
    for info in /Volumes/*/INFO_UF2.TXT; do
        [[ -f "$info" ]] && drives+=("$(dirname "$info")")
    done
    case ${#drives[@]} in
        0) echo "No UF2 bootloader drive found. Double-tap reset on the XIAO." >&2; exit 1 ;;
        1) mountpoint=${drives[0]} ;;
        *) echo "Several UF2 drives found, pass one: ${drives[*]}" >&2; exit 1 ;;
    esac
fi
[[ -f "$mountpoint/INFO_UF2.TXT" ]] || { echo "$mountpoint is not a UF2 bootloader drive" >&2; exit 1; }

echo "Flashing $uf2 to $mountpoint"
cp -X "$uf2" "$mountpoint/"
sync
