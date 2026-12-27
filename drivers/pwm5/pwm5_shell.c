/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Bring-up commands for the PWM5 controller.
 */

#include <zephome/pwm5.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/shell/shell.h>

#include <errno.h>
#include <stdlib.h>

static const struct device *const pwm5 = DEVICE_DT_GET(DT_COMPAT_GET_ANY_STATUS_OKAY(zephome_pwm5));
static const char *const names[PWM5_CHANNELS] = { "R", "G", "B", "W1", "W2" };

static int cmd_status(const struct shell *sh, size_t argc, char **argv)
{
	static const char *const causes[] = { "power-on", "reset pin", "watchdog", "software", "other" };
	struct zephome_pwm5_info info;
	struct pwm5_status st;
	uint32_t total = 0;

	zephome_pwm5_info(pwm5, &info);
	shell_print(sh, "carried image: %u bytes, CRC %08x; programmed %u time(s) this boot", info.image_len,
		    info.image_crc, info.flashed);

	const int err = zephome_pwm5_status(pwm5, &st);

	if (err) {
		shell_error(sh, "coprocessor: no link (%d)", err);
		return err;
	}
	zephome_pwm5_info(pwm5, &info);
	shell_print(sh, "coprocessor: up, board rev 0.%u, last reset: %s", info.board_rev,
		    info.reset_cause < ARRAY_SIZE(causes) ? causes[info.reset_cause] : "?");
	shell_print(sh, "input %u.%02u V, faults 0x%04x%s, thermal scale %u %%", st.vin_mv / 1000,
		    (st.vin_mv % 1000) / 10, st.faults,
		    (st.faults & PWM5_FAULT_HW_TRIP) ? " (hardware overcurrent trip)" : "", st.scale * 100u / 32768u);
	for (int i = 0; i < PWM5_MAX_NTCS; i++) {
		if (st.temp_dc[i] != PWM5_TEMP_NONE) {
			shell_print(sh, "thermistor %d: %d.%d C", i + 1, st.temp_dc[i] / 10, abs(st.temp_dc[i] % 10));
		}
	}
	for (int i = 0; i < PWM5_CHANNELS; i++) {
		const uint32_t pct = st.duty[i] * 10000u / 65535u;

		shell_print(sh, "%-2s  duty %3u.%02u %%  measured %5u mA", names[i], pct / 100, pct % 100,
			    st.current_ma[i]);
		total += st.current_ma[i];
	}
	shell_print(sh, "measured total %u mA%s", total,
		    info.board_rev == PWM5_BOARD_REV_0_1 ? " (rev 0.1: not reliable, see the README)" : "");
	return 0;
}

static int cmd_raw(const struct shell *sh, size_t argc, char **argv)
{
	uint16_t duty[PWM5_CHANNELS];

	for (int i = 0; i < PWM5_CHANNELS; i++) {
		char *end;
		const long v = strtol(argv[i + 1], &end, 0);

		if (*end != '\0' || v < 0 || v > 65535) {
			shell_error(sh, "%s: expected 0-65535, got %s", names[i], argv[i + 1]);
			return -EINVAL;
		}
		duty[i] = (uint16_t)v;
	}

	const int err = zephome_pwm5_raw(pwm5, duty);

	if (err) {
		shell_error(sh, "failed: %d", err);
		return err;
	}
	shell_print(sh, "Raw outputs on, no current limiter; \"pwm5 auto\" returns control to the lights.");
	return 0;
}

static int cmd_auto(const struct shell *sh, size_t argc, char **argv)
{
	return zephome_pwm5_raw(pwm5, NULL);
}

static int cmd_flash(const struct shell *sh, size_t argc, char **argv)
{
	shell_print(sh, "Programming the coprocessor; the outputs are off meanwhile.");

	const int err = zephome_pwm5_flash(pwm5);

	if (err) {
		shell_error(sh, "failed: %d", err);
	}
	return err;
}

static int cmd_clear(const struct shell *sh, size_t argc, char **argv)
{
	return zephome_pwm5_clear_faults(pwm5);
}

SHELL_STATIC_SUBCMD_SET_CREATE(pwm5_cmds,
	SHELL_CMD(status, NULL, "Link, measurements and output duties", cmd_status),
	SHELL_CMD_ARG(raw, NULL, "Drive the outputs directly: raw <R> <G> <B> <W1> <W2> (0-65535)", cmd_raw, 6, 0),
	SHELL_CMD(auto, NULL, "Return the outputs to the lights", cmd_auto),
	SHELL_CMD(flash, NULL, "Program the coprocessor with the carried image", cmd_flash),
	SHELL_CMD(clear, NULL, "Clear latched coprocessor faults", cmd_clear),
	SHELL_SUBCMD_SET_END);

SHELL_CMD_REGISTER(pwm5, &pwm5_cmds, "PWM5 controller", NULL);
