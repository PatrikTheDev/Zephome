/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Bring-up commands: drive channels directly to check the strip's channel
 * order and to measure the LEDs for calibration.
 */

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/shell/shell.h>

#define CHANNELS 5

int zephome_light_count(void);
const char *zephome_light_name(int light);
void zephome_light_set_raw(int light, const uint8_t channels[CHANNELS]);
int zephome_light_set_markers(int light);
int zephome_light_set_dither(int light, int mode);
void zephome_light_clear_raw(int light);
bool zephome_light_status(int light, uint16_t output[CHANNELS], uint16_t *brightness, uint32_t *current_ma,
			  uint16_t *limit_scale);

/* The light the commands act on ("light select"). */
static int selected;

static const char *const names[CHANNELS] = { "red", "green", "blue", "cold white", "warm white" };

static int cmd_raw(const struct shell *sh, size_t argc, char **argv)
{
	uint8_t values[CHANNELS];

	for (int i = 0; i < CHANNELS; i++) {
		char *end;
		long v = strtol(argv[i + 1], &end, 0);

		if (*end != '\0' || v < 0 || v > 255) {
			shell_error(sh, "%s: expected 0-255, got %s", names[i], argv[i + 1]);
			return -EINVAL;
		}
		values[i] = (uint8_t)v;
	}
	zephome_light_set_raw(selected, values);
	shell_print(sh, "Raw output on; \"light auto\" returns control to Matter.");
	return 0;
}

static int cmd_markers(const struct shell *sh, size_t argc, char **argv)
{
	if (zephome_light_set_markers(selected) != 0) {
		shell_error(sh, "This light has no pixels to count.");
		return -ENOTSUP;
	}
	shell_print(sh, "Counting pattern: every 10th pixel from the data input is red (10), green (20),");
	shell_print(sh, "blue (30), magenta (40), cyan (50), yellow (60); the rest dim warm white.");
	shell_print(sh, "\"light auto\" returns control to Matter.");
	return 0;
}

static int cmd_dither(const struct shell *sh, size_t argc, char **argv)
{
	static const char *const modes[] = { "none", "spatial", "temporal" };

	for (int i = 0; i < ARRAY_SIZE(modes); i++) {
		if (strcmp(argv[1], modes[i]) == 0) {
			if (zephome_light_set_dither(selected, i) != 0) {
				shell_error(sh, "This light's output does its own dithering.");
				return -ENOTSUP;
			}
			return 0;
		}
	}
	shell_error(sh, "expected none, spatial or temporal, got %s", argv[1]);
	return -EINVAL;
}

static int cmd_auto(const struct shell *sh, size_t argc, char **argv)
{
	zephome_light_clear_raw(selected);
	return 0;
}

static int cmd_status(const struct shell *sh, size_t argc, char **argv)
{
	uint16_t out[CHANNELS];
	uint16_t brightness;
	uint32_t current_ma;
	uint16_t scale;
	bool raw = zephome_light_status(selected, out, &brightness, &current_ma, &scale);

	shell_print(sh, "light %d (%s), mode: %s", selected, zephome_light_name(selected), raw ? "raw" : "matter");
	shell_print(sh, "estimated current: %u mA", current_ma);
	if (scale < 10000) {
		shell_print(sh, "current limiter: active, output at %u.%02u %%", scale / 100, scale % 100);
	}
	shell_print(sh, "brightness (perceptual): %u.%02u %%", brightness / 100, brightness % 100);
	for (int i = 0; i < CHANNELS; i++) {
		shell_print(sh, "%-10s %3u.%02u %% (after limiter)", names[i], out[i] / 100, out[i] % 100);
	}
	return 0;
}

static int cmd_select(const struct shell *sh, size_t argc, char **argv)
{
	char *end;
	long v = strtol(argv[1], &end, 0);

	if (*end != '\0' || v < 0 || v >= zephome_light_count()) {
		shell_error(sh, "expected 0-%d, got %s", zephome_light_count() - 1, argv[1]);
		return -EINVAL;
	}
	selected = (int)v;
	shell_print(sh, "light %d (%s)", selected, zephome_light_name(selected));
	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(light_cmds,
	SHELL_CMD_ARG(select, NULL, "Pick the light the other commands act on: select <n>", cmd_select, 2, 0),
	SHELL_CMD_ARG(raw, NULL,
		      "Drive channels directly: raw <red> <green> <blue> <cold white> <warm white> (0-255)",
		      cmd_raw, 6, 0),
	SHELL_CMD(markers, NULL, "Light every 10th pixel in a colour, to count the strip's pixels", cmd_markers),
	SHELL_CMD_ARG(dither, NULL, "Dithering mode until reboot: dither <none|spatial|temporal>", cmd_dither, 2, 0),
	SHELL_CMD(auto, NULL, "Return control to Matter", cmd_auto),
	SHELL_CMD(status, NULL, "Show the channel outputs", cmd_status),
	SHELL_SUBCMD_SET_END);

SHELL_CMD_REGISTER(light, &light_cmds, "Zephome light", NULL);
