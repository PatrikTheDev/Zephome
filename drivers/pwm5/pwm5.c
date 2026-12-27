/*
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT zephome_pwm5

#include "pwm5_limit.h"
#include "stm32_bootloader.h"

#include <zephome/pwm5.h>
#include <zephome/pwm5_proto.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <errno.h>
#include <string.h>

LOG_MODULE_REGISTER(pwm5, CONFIG_ZEPHOME_PWM5_LOG_LEVEL);

/* The coprocessor firmware, built from coprocessor/pwm5 (see CMakeLists.txt). */
static const uint8_t copro_image[] = {
#include <pwm5_copro.bin.inc>
};

/* STM32F030C8: flash at 0x08000000 in 1 KiB pages. */
#define COPRO_FLASH_BASE 0x08000000u
#define COPRO_PAGE_SIZE 1024u

#define REPLY_TIMEOUT_MS 60
/* The first hello after a start computes the image CRC (tens of ms). */
#define HELLO_TIMEOUT_MS 400
#define MAX_FLASH_ATTEMPTS 3
#define RETRY_INTERVAL_MS 10000
/* Failed exchanges in a row before the link counts as down. */
#define MAX_FAILURES 3

struct pwm5_dev_config {
	const struct device *uart;
	struct gpio_dt_spec reset;
	struct gpio_dt_spec boot0;
	struct pwm5_limit_config limit;
	struct pwm5_config copro;
};

struct pwm5_dev_data {
	const struct device *dev;
	struct k_mutex lock;
	struct k_msgq rx_q;
	char rx_buf[128];
	uint32_t rx_dropped;
	/* The frame being sent, a chunk per TX interrupt. */
	const uint8_t *tx_ptr;
	size_t tx_left;
	struct k_sem tx_done;

	uint32_t image_crc;
	bool link_up;
	uint8_t seq;
	uint8_t failures;
	uint8_t flash_attempts;
	uint8_t flashed;
	bool retry_scheduled;
	int64_t retry_at_ms;
	struct pwm5_hello hello;

	uint16_t requested[PWM5_CHANNELS];
	bool raw_active;
	uint16_t raw[PWM5_CHANNELS];
	uint16_t faults;
};

/* ------------------------------------------------------------------ UART */

static void uart_cb(const struct device *uart, void *user_data)
{
	struct pwm5_dev_data *data = user_data;

	if (!uart_irq_update(uart)) {
		return;
	}

	while (uart_irq_rx_ready(uart)) {
		uint8_t buf[16];
		const int n = uart_fifo_read(uart, buf, sizeof(buf));

		if (n <= 0) {
			break;
		}
		for (int i = 0; i < n; i++) {
			if (k_msgq_put(&data->rx_q, &buf[i], K_NO_WAIT) != 0) {
				data->rx_dropped++;
			}
		}
	}

	if (uart_irq_tx_ready(uart)) {
		if (data->tx_left) {
			const int n = uart_fifo_fill(uart, data->tx_ptr, data->tx_left);

			if (n > 0) {
				data->tx_ptr += n;
				data->tx_left -= n;
			}
		} else {
			/* The last chunk has gone out. */
			uart_irq_tx_disable(uart);
			k_sem_give(&data->tx_done);
		}
	}
}

/* Sends a whole frame from the TX interrupt, in as few transfers as the
 * UART takes, and waits until it is out. Polling byte by byte would cost
 * up to a millisecond per byte on the nRF UARTE. */
static int send(const struct device *dev, const uint8_t *bytes, size_t len)
{
	const struct pwm5_dev_config *cfg = dev->config;
	struct pwm5_dev_data *data = dev->data;

	if (len == 0) {
		return 0;
	}
	k_sem_reset(&data->tx_done);
	data->tx_ptr = bytes;
	data->tx_left = len;
	uart_irq_tx_enable(cfg->uart);

	/* 115200 baud is 11.5 bytes per ms. */
	if (k_sem_take(&data->tx_done, K_MSEC(50 + len)) != 0) {
		uart_irq_tx_disable(cfg->uart);
		data->tx_left = 0;
		return -ETIMEDOUT;
	}
	return 0;
}

static int set_parity(const struct device *dev, enum uart_config_parity parity)
{
	const struct pwm5_dev_config *cfg = dev->config;
	struct uart_config uc;
	int err = uart_config_get(cfg->uart, &uc);

	if (err) {
		return err;
	}
	uc.baudrate = PWM5_BAUDRATE;
	uc.parity = parity;
	uc.data_bits = UART_CFG_DATA_BITS_8;
	uc.stop_bits = UART_CFG_STOP_BITS_1;
	uc.flow_ctrl = UART_CFG_FLOW_CTRL_NONE;
	err = uart_configure(cfg->uart, &uc);
	if (err) {
		LOG_ERR("UART configuration failed: %d", err);
	}
	return err;
}

/* ------------------------------------------------------------- protocol */

/* One request and its response. resp may be NULL when the response has no
 * payload. Returns 0, -ETIMEDOUT, or -EPROTO (the coprocessor refused). */
static int transact(const struct device *dev, uint8_t type, const uint8_t *payload, size_t len, uint8_t *resp,
		    size_t *resp_len, uint32_t timeout_ms)
{
	struct pwm5_dev_data *data = dev->data;
	uint8_t out[PWM5_MAX_ENCODED + 1];
	const uint8_t seq = ++data->seq;
	const size_t n = pwm5_frame_encode(type, seq, payload, len, out, sizeof(out));
	struct pwm5_rx rx;

	if (n == 0) {
		return -EINVAL;
	}

	k_msgq_purge(&data->rx_q);
	pwm5_rx_reset(&rx);

	const int err = send(dev, out, n);

	if (err) {
		return err;
	}

	const k_timepoint_t deadline = sys_timepoint_calc(K_MSEC(timeout_ms));

	while (true) {
		uint8_t byte;

		if (k_msgq_get(&data->rx_q, &byte, sys_timepoint_timeout(deadline)) != 0) {
			return -ETIMEDOUT;
		}
		if (!pwm5_rx_push(&rx, byte)) {
			continue;
		}

		uint8_t rtype;
		uint8_t rseq;
		uint8_t rpayload[PWM5_MAX_PAYLOAD];
		size_t rlen;
		const bool ok = pwm5_frame_decode(rx.buf, rx.len, &rtype, &rseq, rpayload, &rlen);

		pwm5_rx_reset(&rx);
		if (!ok || rseq != seq) {
			/* Noise, or the answer to an earlier request. */
			continue;
		}
		if (rtype == (PWM5_MSG_ERROR | PWM5_RESPONSE)) {
			LOG_ERR("Coprocessor refused message 0x%02x: reason %u", type, rlen ? rpayload[0] : 0);
			return -EPROTO;
		}
		if (rtype != (type | PWM5_RESPONSE)) {
			continue;
		}
		if (resp_len) {
			*resp_len = rlen;
		}
		if (resp && rlen) {
			memcpy(resp, rpayload, rlen);
		}
		return 0;
	}
}

/* An exchange on a link that is up: one retry, and the link goes down after
 * a run of failures. */
static int exchange(const struct device *dev, uint8_t type, const uint8_t *payload, size_t len, uint8_t *resp,
		    size_t *resp_len)
{
	struct pwm5_dev_data *data = dev->data;
	int err = transact(dev, type, payload, len, resp, resp_len, REPLY_TIMEOUT_MS);

	if (err == -ETIMEDOUT) {
		err = transact(dev, type, payload, len, resp, resp_len, REPLY_TIMEOUT_MS);
	}
	if (err == 0) {
		data->failures = 0;
	} else if (++data->failures >= MAX_FAILURES) {
		LOG_ERR("Coprocessor stopped answering (%d)", err);
		data->link_up = false;
		data->failures = 0;
	}
	return err;
}

static int hello(const struct device *dev, struct pwm5_hello *out)
{
	const struct pwm5_hello_req req = { .image_len = sizeof(copro_image) };
	uint8_t payload[PWM5_MAX_PAYLOAD];
	uint8_t resp[PWM5_MAX_PAYLOAD];
	size_t resp_len = 0;
	int err = -ETIMEDOUT;

	for (int attempt = 0; attempt < 3 && err == -ETIMEDOUT; attempt++) {
		err = transact(dev, PWM5_MSG_HELLO, payload, pwm5_hello_req_pack(&req, payload), resp, &resp_len,
			       HELLO_TIMEOUT_MS);
	}
	if (err) {
		return err;
	}
	return pwm5_hello_unpack(resp, resp_len, out) ? 0 : -EPROTO;
}

static int send_config(const struct device *dev)
{
	const struct pwm5_dev_config *cfg = dev->config;
	uint8_t payload[PWM5_MAX_PAYLOAD];

	return exchange(dev, PWM5_MSG_CONFIG, payload, pwm5_config_pack(&cfg->copro, payload), NULL, NULL);
}

/* ------------------------------------------------------------ programming */

static int bl_write(void *ctx, const uint8_t *bytes, size_t len)
{
	return send(ctx, bytes, len);
}

static int bl_read(void *ctx, uint8_t *bytes, size_t len, uint32_t timeout_ms)
{
	const struct device *dev = ctx;
	struct pwm5_dev_data *data = dev->data;
	const k_timepoint_t deadline = sys_timepoint_calc(K_MSEC(timeout_ms));

	for (size_t i = 0; i < len; i++) {
		if (k_msgq_get(&data->rx_q, &bytes[i], sys_timepoint_timeout(deadline)) != 0) {
			return -ETIMEDOUT;
		}
	}
	return 0;
}

static void reset_pulse(const struct device *dev)
{
	const struct pwm5_dev_config *cfg = dev->config;

	gpio_pin_set_dt(&cfg->reset, 1);
	k_msleep(20);
	gpio_pin_set_dt(&cfg->reset, 0);
}

/* Programs the carried image through the ROM bootloader. The outputs are
 * off from the reset until the new firmware is given its duties again. */
static int program(const struct device *dev)
{
	const struct pwm5_dev_config *cfg = dev->config;
	struct pwm5_dev_data *data = dev->data;
	const struct stm32bl_io io = { .write = bl_write, .read = bl_read, .ctx = (void *)dev };
	struct stm32bl_info info = { 0 };
	const int64_t start = k_uptime_get();
	int err;

	LOG_INF("Programming the coprocessor: %u bytes, CRC %08x", (unsigned int)sizeof(copro_image),
		data->image_crc);

	/* BOOT0 high through a reset starts the ROM bootloader, which talks
	 * 8E1 and finds the baud rate from the first byte. */
	gpio_pin_set_dt(&cfg->boot0, 1);
	reset_pulse(dev);
	k_msleep(100);
	err = set_parity(dev, UART_CFG_PARITY_EVEN);
	if (err == 0) {
		k_msgq_purge(&data->rx_q);
		err = -ETIMEDOUT;
		for (int attempt = 0; attempt < 5 && err; attempt++) {
			err = stm32bl_sync(&io);
			if (err) {
				k_msleep(50);
				k_msgq_purge(&data->rx_q);
			}
		}
		if (err) {
			LOG_ERR("ROM bootloader did not answer: %d", err);
			/* Nothing there (no board power yet?), not a failed attempt. */
			err = -ENODEV;
		} else {
			err = stm32bl_program(&io, COPRO_FLASH_BASE, COPRO_PAGE_SIZE, copro_image, sizeof(copro_image),
					      &info);
			if (err) {
				LOG_ERR("Programming failed: %d (bootloader %x.%x, product 0x%03x)", err,
					info.version >> 4, info.version & 0xf, info.product_id);
			}
		}
	}

	/* Back to the application, whatever happened. */
	gpio_pin_set_dt(&cfg->boot0, 0);
	set_parity(dev, UART_CFG_PARITY_NONE);
	reset_pulse(dev);
	k_msleep(150);
	k_msgq_purge(&data->rx_q);

	if (err == 0) {
		data->flashed++;
		LOG_INF("Coprocessor programmed in %d ms", (int)(k_uptime_get() - start));
	}
	return err;
}

/* Brings the link up: finds the coprocessor, programs it if it isn't
 * running the carried image, and configures it. */
static int ensure_link(const struct device *dev)
{
	struct pwm5_dev_data *data = dev->data;

	if (data->link_up) {
		return 0;
	}
	if (data->retry_scheduled && k_uptime_get() < data->retry_at_ms) {
		return -ENOTCONN;
	}

	int err;

	while (true) {
		struct pwm5_hello h;

		err = hello(dev, &h);
		if (err == 0 && h.proto_version == PWM5_PROTO_VERSION && h.image_crc == data->image_crc) {
			data->hello = h;
			data->link_up = true;
			data->failures = 0;
			err = send_config(dev);
			if (err == 0) {
				data->retry_scheduled = false;
				data->flash_attempts = 0;
				LOG_INF("Coprocessor up (board rev 0.%u): reset cause %u, flags 0x%02x, up %u ms",
					((const struct pwm5_dev_config *)dev->config)->copro.board_rev, h.reset_cause,
					h.flags, h.uptime_ms);
				return 0;
			}
			data->link_up = false;
			break;
		}

		if (err == 0) {
			LOG_WRN("Coprocessor runs another image (CRC %08x, protocol %u)", h.image_crc,
				h.proto_version);
		} else {
			LOG_WRN("Coprocessor did not answer: %d", err);
		}
		if (data->flash_attempts >= MAX_FLASH_ATTEMPTS) {
			err = err ? err : -EIO;
			break;
		}
		data->flash_attempts++;
		err = program(dev);
		if (err == -ENODEV) {
			data->flash_attempts--;
		}
		if (err) {
			break;
		}
	}

	LOG_ERR("No link to the coprocessor (%d), trying again in %d s", err, RETRY_INTERVAL_MS / 1000);
	data->retry_scheduled = true;
	data->retry_at_ms = k_uptime_get() + RETRY_INTERVAL_MS;
	return -ENOTCONN;
}

/* ---------------------------------------------------------------- output */

static void note_faults(const struct device *dev, uint16_t faults)
{
	struct pwm5_dev_data *data = dev->data;
	const uint16_t changed = faults ^ data->faults;

	if (changed & PWM5_FAULT_LATCHED_MASK) {
		if (faults & PWM5_FAULT_LATCHED_MASK) {
			LOG_ERR("Coprocessor fault 0x%04x%s: outputs off until the light is switched off and on",
				faults, (faults & PWM5_FAULT_HW_TRIP) ? " (hardware overcurrent trip)" : "");
		} else {
			LOG_INF("Coprocessor faults cleared");
		}
	}
	if (changed & PWM5_FAULT_THROTTLED) {
		LOG_WRN("Thermal throttling %s", (faults & PWM5_FAULT_THROTTLED) ? "on" : "off");
	}
	if (changed & PWM5_FAULT_NTC & faults) {
		LOG_WRN("Board thermistor reads open or shorted: no thermal protection");
	}
	data->faults = faults;
}

/* Sends the outputs (raw override, or the merged requests through the
 * limiter). Called with the lock held. */
static int push_output(const struct device *dev, uint16_t ramp_ms, struct zephome_pwm5_result *result)
{
	const struct pwm5_dev_config *cfg = dev->config;
	struct pwm5_dev_data *data = dev->data;
	struct pwm5_output out = { .ramp_ms = ramp_ms };
	float duty[PWM5_CHANNELS];
	float scale = 1.0f;
	bool all_off = true;
	int err = ensure_link(dev);

	if (err) {
		return err;
	}

	if (data->raw_active) {
		/* Bring-up: exactly what was asked, no limiter. */
		memcpy(out.duty, data->raw, sizeof(out.duty));
	} else {
		for (int i = 0; i < PWM5_CHANNELS; i++) {
			duty[i] = data->requested[i] / 65535.0f;
		}
		scale = pwm5_limit(&cfg->limit, duty);
		for (int i = 0; i < PWM5_CHANNELS; i++) {
			out.duty[i] = (uint16_t)(data->requested[i] * scale + 0.5f);
		}
	}
	for (int i = 0; i < PWM5_CHANNELS; i++) {
		duty[i] = out.duty[i] / 65535.0f;
		all_off &= out.duty[i] == 0;
	}

	uint8_t payload[PWM5_MAX_PAYLOAD];
	uint8_t resp[PWM5_MAX_PAYLOAD];
	size_t resp_len = 0;
	struct pwm5_output_ack ack;

	err = exchange(dev, PWM5_MSG_SET_OUTPUT, payload, pwm5_output_pack(&out, payload), resp, &resp_len);
	if (err) {
		return err;
	}
	if (!pwm5_output_ack_unpack(resp, resp_len, &ack)) {
		return -EPROTO;
	}
	note_faults(dev, ack.faults);
	/* A latched fault holds the outputs off. Switching everything off
	 * acknowledges it, so off and on again is the way to retry. Only once
	 * the coprocessor has the zero duties: clearing re-applies what it was
	 * last given. */
	if (all_off && (ack.faults & PWM5_FAULT_LATCHED_MASK)) {
		err = exchange(dev, PWM5_MSG_CLEAR_FAULTS, NULL, 0, NULL, NULL);
		if (err) {
			return err;
		}
		note_faults(dev, ack.faults & ~PWM5_FAULT_LATCHED_MASK);
	}
	if (ack.faults & PWM5_FAULT_UNCONFIGURED) {
		/* It restarted without its configuration (a brown-out). */
		LOG_WRN("Coprocessor lost its configuration, sending it again");
		err = send_config(dev);
		if (err) {
			return err;
		}
	}

	if (result) {
		result->limit_scale = scale;
		result->current_ma = pwm5_average_ma(&cfg->limit, duty);
		result->faults = ack.faults;
	}
	return 0;
}

int zephome_pwm5_set(const struct device *dev, uint8_t mask, const uint16_t duty[PWM5_CHANNELS],
		     uint16_t ramp_ms, struct zephome_pwm5_result *result)
{
	struct pwm5_dev_data *data = dev->data;

	k_mutex_lock(&data->lock, K_FOREVER);
	for (int i = 0; i < PWM5_CHANNELS; i++) {
		if (mask & BIT(i)) {
			data->requested[i] = duty[i];
		}
	}

	const int err = push_output(dev, ramp_ms, result);

	k_mutex_unlock(&data->lock);
	return err;
}

int zephome_pwm5_raw(const struct device *dev, const uint16_t duty[PWM5_CHANNELS])
{
	struct pwm5_dev_data *data = dev->data;

	k_mutex_lock(&data->lock, K_FOREVER);
	data->raw_active = duty != NULL;
	if (duty) {
		memcpy(data->raw, duty, sizeof(data->raw));
	}

	const int err = push_output(dev, 0, NULL);

	k_mutex_unlock(&data->lock);
	return err;
}

int zephome_pwm5_status(const struct device *dev, struct pwm5_status *status)
{
	struct pwm5_dev_data *data = dev->data;
	uint8_t resp[PWM5_MAX_PAYLOAD];
	size_t resp_len = 0;

	k_mutex_lock(&data->lock, K_FOREVER);

	int err = ensure_link(dev);

	if (err == 0) {
		err = exchange(dev, PWM5_MSG_STATUS, NULL, 0, resp, &resp_len);
	}
	if (err == 0 && !pwm5_status_unpack(resp, resp_len, status)) {
		err = -EPROTO;
	}
	if (err == 0) {
		note_faults(dev, status->faults);
	}
	k_mutex_unlock(&data->lock);
	return err;
}

int zephome_pwm5_info(const struct device *dev, struct zephome_pwm5_info *info)
{
	struct pwm5_dev_data *data = dev->data;

	k_mutex_lock(&data->lock, K_FOREVER);
	info->link_up = data->link_up;
	info->image_crc = data->image_crc;
	info->image_len = sizeof(copro_image);
	info->flashed = data->flashed;
	info->board_rev = ((const struct pwm5_dev_config *)dev->config)->copro.board_rev;
	info->reset_cause = data->hello.reset_cause;
	info->uptime_ms = data->hello.uptime_ms;
	k_mutex_unlock(&data->lock);
	return 0;
}

int zephome_pwm5_flash(const struct device *dev)
{
	struct pwm5_dev_data *data = dev->data;

	k_mutex_lock(&data->lock, K_FOREVER);
	data->link_up = false;
	data->retry_scheduled = false;
	data->flash_attempts = 0;

	int err = program(dev);

	if (err == 0) {
		err = ensure_link(dev);
	}
	if (err == 0) {
		/* The new firmware starts dark: give it the outputs back. */
		err = push_output(dev, 0, NULL);
	}
	k_mutex_unlock(&data->lock);
	return err;
}

int zephome_pwm5_clear_faults(const struct device *dev)
{
	struct pwm5_dev_data *data = dev->data;

	k_mutex_lock(&data->lock, K_FOREVER);

	int err = ensure_link(dev);

	if (err == 0) {
		err = exchange(dev, PWM5_MSG_CLEAR_FAULTS, NULL, 0, NULL, NULL);
	}
	k_mutex_unlock(&data->lock);
	return err;
}

static int pwm5_init(const struct device *dev)
{
	const struct pwm5_dev_config *cfg = dev->config;
	struct pwm5_dev_data *data = dev->data;
	int err;

	data->dev = dev;
	k_mutex_init(&data->lock);
	k_msgq_init(&data->rx_q, data->rx_buf, 1, sizeof(data->rx_buf));
	k_sem_init(&data->tx_done, 0, 1);
	data->image_crc = pwm5_crc32(0, copro_image, sizeof(copro_image));

	if (!device_is_ready(cfg->uart) || !gpio_is_ready_dt(&cfg->reset) || !gpio_is_ready_dt(&cfg->boot0)) {
		LOG_ERR("UART or GPIO not ready");
		return -ENODEV;
	}

	/* Released (high-Z) and low: the coprocessor keeps running through
	 * this firmware's own resets, so its outputs hold. */
	err = gpio_pin_configure_dt(&cfg->reset, GPIO_OUTPUT_INACTIVE);
	if (err == 0) {
		err = gpio_pin_configure_dt(&cfg->boot0, GPIO_OUTPUT_INACTIVE);
	}
	if (err) {
		LOG_ERR("GPIO configuration failed: %d", err);
		return err;
	}

	err = set_parity(dev, UART_CFG_PARITY_NONE);
	if (err) {
		return err;
	}
	err = uart_irq_callback_user_data_set(cfg->uart, uart_cb, data);
	if (err) {
		LOG_ERR("UART interrupt API not available: %d", err);
		return err;
	}
	uart_irq_rx_enable(cfg->uart);
	return 0;
}

#define OUTPUT_PHASE(inst, output)                                                                                     \
	((output) == 1 || (output) == 2	  ? DT_INST_PROP(inst, phase_gb_permille) / 1000.0f                            \
	 : (output) == 4		  ? DT_INST_PROP(inst, phase_w2_permille) / 1000.0f                            \
					  : 0.0f)
#define TRAIL_BIT(node, prop, idx) | BIT(DT_PROP_BY_IDX(node, prop, idx))
#define TRAIL_MASK(inst)                                                                                               \
	(0 COND_CODE_1(DT_INST_NODE_HAS_PROP(inst, trail_outputs),                                                     \
		       (DT_INST_FOREACH_PROP_ELEM(inst, trail_outputs, TRAIL_BIT)), ()))
#define OUTPUT_TRAIL(inst, output) ((TRAIL_MASK(inst) & BIT(output)) != 0)

/* Matches the order of the board-revision enum in the binding. */
#define BOARD_REV(inst) (DT_INST_ENUM_IDX(inst, board_revision) == 1 ? PWM5_BOARD_REV_0_3 : PWM5_BOARD_REV_0_1)
/* The coprocessor's own trips work from its current measurement, which is
 * only trustworthy from rev 0.3 on. */
#define TRIP_DEFAULT(inst, ma) (BOARD_REV(inst) == PWM5_BOARD_REV_0_3 ? (ma) : 0)

#define PWM5_DEFINE(inst)                                                                                              \
	BUILD_ASSERT(DT_INST_PROP_LEN(inst, output_current_ma) == PWM5_CHANNELS,                                       \
		     "output-current-ma needs 5 entries (R, G, B, W1, W2)");                                           \
	BUILD_ASSERT(TRAIL_MASK(inst) < BIT(PWM5_CHANNELS), "trail-outputs entries are 0..4");                         \
	BUILD_ASSERT(DT_INST_PROP(inst, phase_gb_permille) < 1000 && DT_INST_PROP(inst, phase_w2_permille) < 1000,     \
		     "phases are 0..999 permille");                                                                    \
	static const struct pwm5_dev_config pwm5_config_##inst = {                                                     \
		.uart = DEVICE_DT_GET(DT_INST_BUS(inst)),                                                              \
		.reset = GPIO_DT_SPEC_INST_GET(inst, reset_gpios),                                                     \
		.boot0 = GPIO_DT_SPEC_INST_GET(inst, boot0_gpios),                                                     \
		.limit = {                                                                                             \
			.load_ma = DT_INST_PROP(inst, output_current_ma),                                              \
			.phase = { OUTPUT_PHASE(inst, 0), OUTPUT_PHASE(inst, 1), OUTPUT_PHASE(inst, 2),                \
				   OUTPUT_PHASE(inst, 3), OUTPUT_PHASE(inst, 4) },                                     \
			.trail = { OUTPUT_TRAIL(inst, 0), OUTPUT_TRAIL(inst, 1), OUTPUT_TRAIL(inst, 2),                \
				   OUTPUT_TRAIL(inst, 3), OUTPUT_TRAIL(inst, 4) },                                     \
			.max_total_ma = DT_INST_PROP(inst, max_total_current_ma),                                      \
			.max_channel_ma = DT_INST_PROP(inst, max_output_current_ma),                                   \
			.max_ripple_ma = DT_INST_PROP(inst, max_ripple_current_ma),                                    \
		},                                                                                                     \
		.copro = {                                                                                             \
			.trail_mask = TRAIL_MASK(inst),                                                                \
			.phase_gb = (DT_INST_PROP(inst, phase_gb_permille) * 65536u) / 1000u,                          \
			.phase_w2 = (DT_INST_PROP(inst, phase_w2_permille) * 65536u) / 1000u,                          \
			.min_pulse_ns = DT_INST_PROP(inst, min_pulse_ns),                                              \
			.trip_channel_ma = DT_INST_PROP_OR(inst, trip_output_current_ma, TRIP_DEFAULT(inst, 10000)),   \
			.trip_total_ma = DT_INST_PROP_OR(inst, trip_total_current_ma, TRIP_DEFAULT(inst, 12000)),      \
			.trip_ms = DT_INST_PROP(inst, trip_time_ms),                                                   \
			.temp_throttle_c = DT_INST_PROP(inst, throttle_temperature_c),                                 \
			.temp_off_c = DT_INST_PROP(inst, off_temperature_c),                                           \
			.board_rev = BOARD_REV(inst),                                                                  \
		},                                                                                                     \
	};                                                                                                             \
	static struct pwm5_dev_data pwm5_data_##inst;                                                                  \
	DEVICE_DT_INST_DEFINE(inst, pwm5_init, NULL, &pwm5_data_##inst, &pwm5_config_##inst, POST_KERNEL,              \
			      CONFIG_ZEPHOME_PWM5_INIT_PRIORITY, NULL);

DT_INST_FOREACH_STATUS_OKAY(PWM5_DEFINE)
