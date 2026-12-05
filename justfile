set shell := ["bash", "-euo", "pipefail", "-c"]

ncs := "v3.4.3"
ncs_dir := env("ZEPHOME_NCS_DIR", "/opt/nordic/ncs/" + ncs)
board := "xiao_ble/nrf52840"
build_dir := "build/zephome"
zap := "app/src/default_zap/zephome.zap"

# Run commands with the toolchain pinned to the NCS version, against that SDK checkout.
tc := "nrfutil sdk-manager toolchain launch --ncs-version " + ncs + " --chdir " + justfile_directory() + " --"
export ZEPHYR_BASE := ncs_dir / "zephyr"

# Show available commands.
default:
    @just --list

# Install the pinned SDK and toolchain (needs nrfutil: brew install --cask nrfutil).
setup:
    nrfutil install sdk-manager
    nrfutil sdk-manager install {{ncs}}

# Open a shell with the pinned toolchain on PATH.
shell:
    {{tc}} bash

# Generate the Matter data model from the ZAP file.
generate:
    mkdir -p app/src/default_zap/zap-generated
    {{tc}} west zap-generate -z {{zap}} -o app/src/default_zap/zap-generated

# Edit the Matter data model in the ZAP GUI.
zap-gui:
    {{tc}} west zap-gui -z {{zap}}

# Build firmware, preserving the stock UF2 bootloader.
build pristine="auto": generate
    {{tc}} west build --sysbuild -p {{pristine}} -b {{board}} app -d {{build_dir}}

# Memory report for the built firmware.
size:
    {{tc}} west build -d {{build_dir}} --domain app -t rom_report
    {{tc}} west build -d {{build_dir}} --domain app -t ram_report

# Interactive Kconfig editor for the app.
menuconfig:
    {{tc}} west build -d {{build_dir}} --domain app -t menuconfig

# Copy the UF2 to the XIAO bootloader drive (auto-detected under /Volumes unless given).
flash mountpoint="":
    bash scripts/flash.sh '{{mountpoint}}'

# Serial console over USB CDC (exit with Ctrl-A Ctrl-X).
monitor port="":
    #!/usr/bin/env bash
    set -euo pipefail
    port='{{port}}'
    if [[ -z "$port" ]]; then
        ports=(/dev/cu.usbmodem*)
        [[ -e "${ports[0]}" ]] || { echo "No /dev/cu.usbmodem* device found" >&2; exit 1; }
        (( ${#ports[@]} == 1 )) || { echo "Several serial ports, pass one: ${ports[*]}" >&2; exit 1; }
        port=${ports[0]}
    fi
    exec picocom -b 115200 "$port"
