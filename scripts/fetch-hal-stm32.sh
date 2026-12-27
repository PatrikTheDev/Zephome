#!/usr/bin/env bash
# Fetch the STM32 HAL module for the coprocessor firmware (coprocessor/).
# nRF Connect SDK leaves hal_stm32 out of its west manifest, so this checks
# it out where west would have put it, at the revision the SDK's Zephyr pins,
# with only the STM32F0 files (the full module is over 1 GB).
#   fetch-hal-stm32.sh <ncs dir>
set -euo pipefail
ncs_dir=${1:?usage: fetch-hal-stm32.sh <ncs dir>}
dest=$ncs_dir/modules/hal/stm32
manifest=$ncs_dir/zephyr/west.yml

rev=$(awk '/- name: hal_stm32$/ { found = 1; next } found && /revision:/ { print $2; exit }' "$manifest")
[[ $rev =~ ^[0-9a-f]{40}$ ]] || { echo "No hal_stm32 revision in $manifest" >&2; exit 1; }

if [[ -d $dest/.git ]] && [[ $(git -C "$dest" rev-parse HEAD) == "$rev" ]]; then
    echo "hal_stm32 $rev already in $dest"
    exit 0
fi

mkdir -p "$dest"
git -C "$dest" init -q
git -C "$dest" remote remove origin 2>/dev/null || true
git -C "$dest" remote add origin https://github.com/zephyrproject-rtos/hal_stm32
git -C "$dest" config core.sparseCheckout true
git -C "$dest" sparse-checkout init --no-cone
# Everything outside stm32cube/, and within it only the F0 family and the
# shared files.
git -C "$dest" sparse-checkout set --no-cone \
    '/*' '!/stm32cube/*/' '/stm32cube/stm32f0xx/' '/stm32cube/common_ll/'
git -C "$dest" fetch -q --depth 1 --filter=blob:none origin "$rev"
git -C "$dest" checkout -q FETCH_HEAD
echo "hal_stm32 $rev checked out in $dest"
