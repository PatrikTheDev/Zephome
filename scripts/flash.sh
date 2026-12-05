#!/usr/bin/env bash
# Flash MCUboot and the signed application over SWD with pyOCD, through a
# CMSIS-DAP probe such as a Raspberry Pi Pico running debugprobe.
#   flash.sh <build dir> [erase]
# "erase" erases the whole chip first. It is needed once, to remove the stock
# UF2 bootloader, and it also erases the Matter fabrics (the device has to be
# commissioned again). Otherwise only the sectors being written are erased.
#
# pyOCD writes UICR.APPROTECT = HwDisabled on chips with hardened access port
# protection, so the debug port stays open after the firmware boots.
set -euo pipefail
build_dir=${1:-build/zephome}
erase=${2:-}
images=("$build_dir/mcuboot/zephyr/zephyr.hex" "$build_dir/app/zephyr/zephyr.signed.hex")
for f in "${images[@]}"; do
    [[ -f "$f" ]] || { echo "No $f, run just build first" >&2; exit 1; }
done

# The chip erase is its own pyOCD session: it also clears UICR, and the
# session that flashes writes UICR.APPROTECT again when it connects.
case $erase in
    "") ;;
    erase) echo "Erasing the whole chip"; pyocd erase --target nrf52840 --chip ;;
    *) echo "Unknown option: $erase (expected: erase)" >&2; exit 1 ;;
esac

echo "Flashing ${images[*]}"
pyocd load --target nrf52840 --erase sector "${images[@]}"
