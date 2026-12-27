# SPDX-License-Identifier: Apache-2.0
add_subdirectory_ifdef(CONFIG_LED_STRIP led_strip)
add_subdirectory_ifdef(CONFIG_ZEPHOME_PWM5 pwm5)
