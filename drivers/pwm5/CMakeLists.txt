# SPDX-License-Identifier: Apache-2.0

zephyr_library()
zephyr_include_directories(include)
zephyr_library_sources(pwm5.c pwm5_limit.c stm32_bootloader.c)
zephyr_library_sources_ifdef(CONFIG_SHELL pwm5_shell.c)

# The coprocessor firmware this driver carries and programs. "just build"
# builds it from coprocessor/pwm5 first and passes its path (through sysbuild
# as app_ZEPHOME_PWM5_COPRO_IMAGE).
zephyr_get(ZEPHOME_PWM5_COPRO_IMAGE SYSBUILD LOCAL)
if(NOT ZEPHOME_PWM5_COPRO_IMAGE)
  message(FATAL_ERROR
    "CONFIG_ZEPHOME_PWM5 needs the coprocessor firmware: build coprocessor/pwm5 and pass "
    "-DZEPHOME_PWM5_COPRO_IMAGE=<its zephyr.bin> (\"just build <device>\" does both)")
endif()
if(NOT EXISTS ${ZEPHOME_PWM5_COPRO_IMAGE})
  message(FATAL_ERROR "ZEPHOME_PWM5_COPRO_IMAGE: no file ${ZEPHOME_PWM5_COPRO_IMAGE}")
endif()
zephyr_library_include_directories(${CMAKE_CURRENT_BINARY_DIR})
generate_inc_file_for_target(
  ${ZEPHYR_CURRENT_LIBRARY}
  ${ZEPHOME_PWM5_COPRO_IMAGE}
  ${CMAKE_CURRENT_BINARY_DIR}/pwm5_copro.bin.inc
)
