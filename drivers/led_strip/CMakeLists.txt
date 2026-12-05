# SPDX-License-Identifier: Apache-2.0
zephyr_library_amend()
zephyr_library_sources_ifdef(CONFIG_WS2805_STRIP_SPI ws2805_spi.c)
