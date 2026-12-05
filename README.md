# Zephome

Modular Matter firmware on Zephyr (nRF Connect SDK), for Matter over Thread/Wi-Fi devices built from small XIAO boards. Device functions such as lights, relays and sensors are meant to be configured per device through devicetree and Kconfig, in the spirit of ESPHome.

Current state: a bare Matter node (root endpoint only) for the Seeed XIAO nRF52840, based on Nordic's Matter template sample from NCS v3.4.3.

## Setup (macOS)

```sh
brew install --cask nrfutil
just setup        # installs sdk-manager, then NCS v3.4.3 and its toolchain into /opt/nordic/ncs
```

Set `ZEPHOME_NCS_DIR` to use an SDK checkout elsewhere.

## Usage

```sh
just build        # generate the Matter data model, then build build/zephome
just size         # ROM/RAM report
just flash        # copy the UF2 to the XIAO bootloader drive (double-tap reset first)
just monitor      # USB serial console, exit with Ctrl-A Ctrl-X
just zap-gui      # edit the Matter data model
just shell        # shell with the pinned toolchain on PATH
```

`just build always` forces a pristine rebuild.

The `.zap` file finds the Matter SDK through `$ZEPHYR_BASE`, which the justfile exports. Set it yourself when running ZAP tools outside `just`.

## XIAO nRF52840 notes

- The stock Seeed UF2 bootloader and partitions are kept. The application slot is 788 KiB.
- MCUboot, Matter OTA and factory data are disabled for this USB-first baseline. The device uses test onboarding credentials and the test Product ID `0x8000`.
- The Matter onboarding code is printed on the USB console at boot.

## Licenses

Application code is Apache-2.0. Files derived from Nordic's samples (the ZAP/IDL model, `Kconfig`, `chip_project_config.h`) are under LicenseRef-Nordic-5-Clause, see `LICENSE.nordic`.
