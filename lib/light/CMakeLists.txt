# SPDX-License-Identifier: Apache-2.0

zephyr_library()
zephyr_include_directories(include)
zephyr_library_sources(
  src/color.cpp
  src/engine.cpp
  src/power.cpp
  src/light.cpp
)
zephyr_library_sources_ifdef(CONFIG_ZEPHOME_LIGHT_SHELL src/shell.c)
