/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Drives the zephome,boot-hold-low pins low as early as possible after a
 * reset. Built into MCUboot and the application (see the binding).
 */

#define DT_DRV_COMPAT zephome_boot_hold_low

#include <zephyr/devicetree.h>
#include <zephyr/init.h>

#include <hal/nrf_gpio.h>
#include <soc.h>

#define HOLD_LOW_PIN(node_id, prop, idx)                                                           \
	nrf_gpio_pin_clear(NRF_DT_GPIOS_TO_PSEL_BY_IDX(node_id, prop, idx));                       \
	nrf_gpio_cfg_output(NRF_DT_GPIOS_TO_PSEL_BY_IDX(node_id, prop, idx));

#define HOLD_LOW_NODE(inst) DT_INST_FOREACH_PROP_ELEM(inst, gpios, HOLD_LOW_PIN)

static int boot_hold_init(void)
{
	/* Output latch first, then direction: the pin never drives high. */
	DT_INST_FOREACH_STATUS_OKAY(HOLD_LOW_NODE)
	return 0;
}

SYS_INIT(boot_hold_init, PRE_KERNEL_1, 0);
