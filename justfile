set shell := ["bash", "-euo", "pipefail", "-c"]

ncs := "v3.4.3"
ncs_dir := env("ZEPHOME_NCS_DIR", "/opt/nordic/ncs/" + ncs)
board := "xiao_ble/nrf52840"

# Run commands with the toolchain pinned to the NCS version, against that SDK checkout.
tc := "nrfutil sdk-manager toolchain launch --ncs-version " + ncs + " --chdir " + justfile_directory() + " --"
export ZEPHYR_BASE := ncs_dir / "zephyr"

# Show available commands.
default:
    @just --list

# Install the pinned SDK and toolchain (needs nrfutil: brew install --cask nrfutil), and the STM32 HAL for coprocessor firmware.
setup:
    nrfutil install sdk-manager
    nrfutil sdk-manager install {{ncs}}
    bash scripts/fetch-hal-stm32.sh "{{ncs_dir}}"

# Build a coprocessor firmware from coprocessor/ (devices that need one build it themselves).
build-coprocessor name pristine="auto":
    #!/usr/bin/env bash
    set -euo pipefail
    hal="{{ncs_dir}}/modules/hal/stm32"
    [[ -d "$hal/stm32cube" ]] || { echo "No STM32 HAL in $hal, run: just setup" >&2; exit 1; }
    [[ -f "coprocessor/{{name}}/board" ]] || { echo "No coprocessor '{{name}}': coprocessor/{{name}}/board names its board" >&2; exit 1; }
    {{tc}} west build --no-sysbuild -p {{pristine}} -b "$(cat "coprocessor/{{name}}/board")" "coprocessor/{{name}}" \
        -d "build/coprocessor-{{name}}" -- "-DZEPHYR_EXTRA_MODULES=$hal"

# Open a shell with the pinned toolchain on PATH.
shell:
    {{tc}} bash

# Generate the Matter data model from a device's ZAP file (no device: the bare node).
generate device="":
    #!/usr/bin/env bash
    set -euo pipefail
    zap=$(bash scripts/device.sh zap '{{device}}')
    out=$(dirname "$zap")/zap-generated
    mkdir -p "$out"
    {{tc}} west zap-generate -z "$zap" -o "$out"

# Edit a device's Matter data model in the ZAP GUI.
zap-gui device="":
    {{tc}} west zap-gui -z "$(bash scripts/device.sh zap '{{device}}')"

# Generate the MCUboot signing key (once). Keep a copy outside the repo: OTA images must be signed with it.
keygen:
    #!/usr/bin/env bash
    set -euo pipefail
    key=keys/mcuboot-ecdsa-p256.pem
    [[ ! -e "$key" ]] || { echo "$key already exists, not overwriting it" >&2; exit 1; }
    mkdir -p keys
    {{tc}} python3 "{{ncs_dir}}/bootloader/mcuboot/scripts/imgtool.py" keygen -k "$key" -t ecdsa-p256
    echo "Created $key. Back it up: without it, flashed devices only accept new firmware over SWD."

# Build MCUboot, the signed firmware and matter.ota for a device in devices/ (no device: the bare node).
build device="" pristine="auto": (generate device)
    #!/usr/bin/env bash
    set -euo pipefail
    [[ -f keys/mcuboot-ecdsa-p256.pem ]] || { echo "No MCUboot signing key, run: just keygen" >&2; exit 1; }
    args=()
    if [[ -n '{{device}}' ]]; then
        dir=$(bash scripts/device.sh dir '{{device}}')
        overlays="$dir/device.overlay"
        args=(-- "-Dapp_EXTRA_CONF_FILE=$dir/device.conf")
        # boot.overlay: devicetree for MCUboot and the app both (pins held low from reset).
        if [[ -f "$dir/boot.overlay" ]]; then
            overlays="$overlays;$dir/boot.overlay"
            args+=("-Dmcuboot_EXTRA_DTC_OVERLAY_FILE=$dir/boot.overlay")
        fi
        args+=("-Dapp_EXTRA_DTC_OVERLAY_FILE=$overlays")
        # coprocessor: the firmware (in coprocessor/) the device carries and programs into its coprocessor.
        if [[ -f "$dir/coprocessor" ]]; then
            copro=$(cat "$dir/coprocessor")
            just build-coprocessor "$copro" '{{pristine}}'
            args+=("-Dapp_ZEPHOME_$(echo "$copro" | tr '[:lower:]' '[:upper:]')_COPRO_IMAGE={{justfile_directory()}}/build/coprocessor-$copro/zephyr/zephyr.bin")
        fi
    fi
    {{tc}} west build --sysbuild -p {{pristine}} -b {{board}} app -d "$(bash scripts/device.sh build '{{device}}')" ${args[@]+"${args[@]}"}

# Memory report for the built firmware.
size device="":
    {{tc}} west build -d "$(bash scripts/device.sh build '{{device}}')" --domain app -t rom_report
    {{tc}} west build -d "$(bash scripts/device.sh build '{{device}}')" --domain app -t ram_report

# Interactive Kconfig editor for the app.
menuconfig device="":
    {{tc}} west build -d "$(bash scripts/device.sh build '{{device}}')" --domain app -t menuconfig

# Flash over SWD with a Pico debugprobe; "erase" wipes the chip first (once, removes UF2; also the pairing).
flash device="" erase="":
    {{tc}} bash scripts/flash.sh "$(bash scripts/device.sh build '{{device}}')" '{{erase}}'

# Host unit tests: the light colour model and transition engine, and the PWM5 protocol, coprocessor logic, limiter and programmer.
test:
    #!/usr/bin/env bash
    set -euo pipefail
    mkdir -p build/tests
    c++ -std=c++17 -O1 -Wall -Wextra -Wshadow -Werror -Ilib/light/include \
        lib/light/src/color.cpp lib/light/src/engine.cpp lib/light/src/power.cpp tests/light/main.cpp -o build/tests/light
    build/tests/light
    cflags="-O1 -Wall -Wextra -Wshadow -Werror -Ilib/pwm5_proto/include -Icoprocessor/pwm5/src -Idrivers/pwm5"
    for src in lib/pwm5_proto/src/pwm5_proto.c coprocessor/pwm5/src/core.c drivers/pwm5/pwm5_limit.c drivers/pwm5/stm32_bootloader.c; do
        cc -std=c11 $cflags -c "$src" -o "build/tests/$(basename "$src" .c).o"
    done
    c++ -std=c++17 $cflags tests/pwm5/main.cpp build/tests/pwm5_proto.o build/tests/core.o build/tests/pwm5_limit.o \
        build/tests/stm32_bootloader.o -o build/tests/pwm5
    build/tests/pwm5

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
