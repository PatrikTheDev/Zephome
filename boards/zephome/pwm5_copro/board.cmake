# SPDX-License-Identifier: Apache-2.0

# The XIAO flashes the coprocessor through its ROM bootloader. For SWD on J4:
board_runner_args(pyocd "--target=stm32f030c8tx")
board_runner_args(probe-rs "--chip=STM32F030C8Tx")

include(${ZEPHYR_BASE}/boards/common/pyocd.board.cmake)
include(${ZEPHYR_BASE}/boards/common/probe-rs.board.cmake)
