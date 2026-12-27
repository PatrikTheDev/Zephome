# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.20.0)

# The repository root is a Zephyr module (the shared protocol library), and
# it holds the coprocessor's board definition.
get_filename_component(ZEPHOME_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../.. ABSOLUTE)
list(APPEND ZEPHYR_EXTRA_MODULES ${ZEPHOME_ROOT})
list(APPEND BOARD_ROOT ${ZEPHOME_ROOT})

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(pwm5_coprocessor)

target_sources(app PRIVATE src/main.c src/core.c)
