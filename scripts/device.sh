#!/usr/bin/env bash
# Paths for a device in devices/<name>/. An empty name is the bare Matter node.
#   device.sh dir <name>     device directory
#   device.sh zap <name>     ZAP data model
#   device.sh build <name>   build directory
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
what=$1
name=${2:-}

if [[ -n "$name" ]]; then
    dir=$root/devices/$name
    [[ -f "$dir/device.conf" && -f "$dir/device.overlay" && -f "$dir/device.zap" ]] ||
        { echo "No device '$name': devices/$name needs device.conf, device.overlay and device.zap" >&2; exit 1; }
fi

case $what in
    dir) [[ -n "$name" ]] || { echo "No device given" >&2; exit 1; }; echo "$dir" ;;
    zap) if [[ -n "$name" ]]; then echo "$dir/device.zap"; else echo "$root/app/src/default_zap/zephome.zap"; fi ;;
    build) echo "build/${name:-zephome}" ;;
    *) echo "Unknown query: $what" >&2; exit 1 ;;
esac
