# SPDX-License-Identifier: Apache-2.0

# MCUboot builds the Zephome module too, for the boot-hold-low pins of a
# device's boot.overlay (see dts/bindings/gpio/zephome,boot-hold-low.yaml).
get_filename_component(ZEPHOME_ROOT ${CMAKE_CURRENT_LIST_DIR}/.. ABSOLUTE)
list(APPEND mcuboot_EXTRA_ZEPHYR_MODULES ${ZEPHOME_ROOT})
set(mcuboot_EXTRA_ZEPHYR_MODULES "${mcuboot_EXTRA_ZEPHYR_MODULES}" CACHE INTERNAL "Zephome module for MCUboot")
