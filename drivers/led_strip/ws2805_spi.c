/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * WS2805 RGBCW LED strip driver over SPI.
 *
 * Every data bit becomes a fixed number of SPI bits (bit-period-ns at the
 * SPI clock), high for t0h-ns or t1h-ns and low for the rest. The latch time
 * is appended to the same transfer as zero bytes, so a frame is one EasyDMA
 * transfer and the timing never depends on the CPU.
 */

#define DT_DRV_COMPAT worldsemi_ws2805_spi

#include <string.h>

#include <zephyr/device.h>
#include <zephyr/drivers/led_strip.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(ws2805_spi, CONFIG_LED_STRIP_LOG_LEVEL);

#define WS2805_CHANNELS 5

#define SPI_OPER (SPI_OP_MODE_MASTER | SPI_TRANSFER_MSB | SPI_WORD_SET(8))

struct ws2805_spi_cfg {
	struct spi_dt_spec bus;
	uint8_t *buf;
	size_t length;
	size_t reset_bytes;
	/* SPI bits per data bit, and how many of them are high. */
	uint8_t symbol_bits;
	uint8_t one_high;
	uint8_t zero_high;
};

struct ws2805_spi_data {
	struct k_mutex lock;
	/* SPI bit pattern for each 4-bit nibble, right-aligned, MSB first. */
	uint64_t nibble_lut[16];
};

/* MSB-first bit writer into the frame buffer. */
struct bit_writer {
	uint8_t *out;
	uint64_t acc;
	unsigned int bits;
};

static void put_byte(const struct ws2805_spi_cfg *cfg, const struct ws2805_spi_data *data,
		     struct bit_writer *w, uint8_t value)
{
	const unsigned int nibble_bits = 4U * cfg->symbol_bits;

	for (int shift = 4; shift >= 0; shift -= 4) {
		w->acc = (w->acc << nibble_bits) | data->nibble_lut[(value >> shift) & 0x0f];
		w->bits += nibble_bits;
		while (w->bits >= 8) {
			w->bits -= 8;
			*w->out++ = (uint8_t)(w->acc >> w->bits);
		}
	}
}

/*
 * Low SPI bytes sent before the first data bit. The nRF SPIM puts the first
 * bit on MOSI before its clock starts, so without a lead-in the first high
 * pulse of a frame runs long and the first pixel reads its first bit as a 1.
 * With the lead-in, that delay only lengthens the idle time before the frame.
 */
#define WS2805_LEAD_IN_BYTES 2

static struct bit_writer frame_start(const struct ws2805_spi_cfg *cfg)
{
	memset(cfg->buf, 0, WS2805_LEAD_IN_BYTES);
	return (struct bit_writer){ .out = cfg->buf + WS2805_LEAD_IN_BYTES };
}

static int transmit(const struct device *dev, struct bit_writer *w)
{
	const struct ws2805_spi_cfg *cfg = dev->config;

	if (w->bits) {
		/* Pad the last byte low; the line idles low anyway. */
		*w->out++ = (uint8_t)(w->acc << (8 - w->bits));
	}
	memset(w->out, 0, cfg->reset_bytes);

	const struct spi_buf buf = {
		.buf = cfg->buf,
		.len = (w->out - cfg->buf) + cfg->reset_bytes,
	};
	const struct spi_buf_set tx = { .buffers = &buf, .count = 1 };

	int err = spi_write_dt(&cfg->bus, &tx);

	if (err) {
		LOG_ERR("SPI write failed: %d", err);
	}
	return err;
}

static int ws2805_update_channels(const struct device *dev, uint8_t *channels, size_t num_channels)
{
	const struct ws2805_spi_cfg *cfg = dev->config;
	struct ws2805_spi_data *data = dev->data;

	if (num_channels > cfg->length * WS2805_CHANNELS) {
		return -ERANGE;
	}

	k_mutex_lock(&data->lock, K_FOREVER);

	struct bit_writer w = frame_start(cfg);

	for (size_t i = 0; i < num_channels; i++) {
		put_byte(cfg, data, &w, channels[i]);
	}

	int err = transmit(dev, &w);

	k_mutex_unlock(&data->lock);
	return err;
}

/* Compatibility path: wire bytes 0..2 get r, g, b; both whites are off. */
static int ws2805_update_rgb(const struct device *dev, struct led_rgb *pixels, size_t num_pixels)
{
	const struct ws2805_spi_cfg *cfg = dev->config;
	struct ws2805_spi_data *data = dev->data;

	if (num_pixels > cfg->length) {
		return -ERANGE;
	}

	k_mutex_lock(&data->lock, K_FOREVER);

	struct bit_writer w = frame_start(cfg);

	for (size_t i = 0; i < num_pixels; i++) {
		put_byte(cfg, data, &w, pixels[i].r);
		put_byte(cfg, data, &w, pixels[i].g);
		put_byte(cfg, data, &w, pixels[i].b);
		put_byte(cfg, data, &w, 0);
		put_byte(cfg, data, &w, 0);
	}

	int err = transmit(dev, &w);

	k_mutex_unlock(&data->lock);
	return err;
}

static size_t ws2805_length(const struct device *dev)
{
	const struct ws2805_spi_cfg *cfg = dev->config;

	return cfg->length;
}

static int ws2805_spi_init(const struct device *dev)
{
	const struct ws2805_spi_cfg *cfg = dev->config;
	struct ws2805_spi_data *data = dev->data;

	if (!spi_is_ready_dt(&cfg->bus)) {
		LOG_ERR("SPI bus %s not ready", cfg->bus.bus->name);
		return -ENODEV;
	}

	for (unsigned int nibble = 0; nibble < 16; nibble++) {
		uint64_t pattern = 0;

		for (unsigned int bit = 0; bit < 4; bit++) {
			const unsigned int high = (nibble & BIT(3 - bit)) ? cfg->one_high : cfg->zero_high;
			/* high ones followed by (symbol_bits - high) zeros */
			const uint64_t symbol = (BIT64(high) - 1) << (cfg->symbol_bits - high);

			pattern = (pattern << cfg->symbol_bits) | symbol;
		}
		data->nibble_lut[nibble] = pattern;
	}

	k_mutex_init(&data->lock);

	/*
	 * No frame at init. The pixels latch their last frame and hold it as
	 * long as they are powered, so after a reboot (an update, a crash) the
	 * strip still shows what it showed before. Blanking it here would
	 * flash it off; the first frame is the user's call (after a power
	 * cycle the strip starts dark anyway).
	 */
	return 0;
}

static DEVICE_API(led_strip, ws2805_spi_api) = {
	.update_rgb = ws2805_update_rgb,
	.update_channels = ws2805_update_channels,
	.length = ws2805_length,
};

/* Nanoseconds to SPI bits at the configured clock, rounded. */
#define WS2805_NS_TO_BITS(idx, ns)                                                                 \
	(((uint64_t)(ns) * DT_INST_PROP(idx, spi_max_frequency) + NSEC_PER_SEC / 2) / NSEC_PER_SEC)

#define WS2805_SYMBOL_BITS(idx) WS2805_NS_TO_BITS(idx, DT_INST_PROP(idx, bit_period_ns))
#define WS2805_ONE_HIGH(idx)    WS2805_NS_TO_BITS(idx, DT_INST_PROP(idx, t1h_ns))
#define WS2805_ZERO_HIGH(idx)   WS2805_NS_TO_BITS(idx, DT_INST_PROP(idx, t0h_ns))

/* Low bytes covering reset-delay microseconds, rounded up. */
#define WS2805_RESET_BYTES(idx)                                                                    \
	DIV_ROUND_UP((uint64_t)DT_INST_PROP(idx, reset_delay) *                                    \
			     DT_INST_PROP(idx, spi_max_frequency),                                 \
		     8ULL * USEC_PER_SEC)

#define WS2805_BUF_BYTES(idx)                                                                      \
	(WS2805_LEAD_IN_BYTES +                                                                    \
	 DIV_ROUND_UP(DT_INST_PROP(idx, chain_length) * WS2805_CHANNELS * 8 *                      \
			      WS2805_SYMBOL_BITS(idx),                                             \
		      8) +                                                                         \
	 WS2805_RESET_BYTES(idx))

#define WS2805_SPI_DEVICE(idx)                                                                     \
	BUILD_ASSERT(WS2805_SYMBOL_BITS(idx) >= 2 && WS2805_SYMBOL_BITS(idx) <= 14,                \
		     "bit-period-ns must be 2..14 SPI clocks");                                    \
	BUILD_ASSERT(WS2805_ZERO_HIGH(idx) >= 1 && WS2805_ZERO_HIGH(idx) < WS2805_ONE_HIGH(idx) && \
			     WS2805_ONE_HIGH(idx) < WS2805_SYMBOL_BITS(idx),                       \
		     "need 0 < t0h-ns < t1h-ns < bit-period-ns at the SPI clock resolution");      \
	static uint8_t ws2805_spi_##idx##_buf[WS2805_BUF_BYTES(idx)];                              \
	static struct ws2805_spi_data ws2805_spi_##idx##_data;                                     \
	static const struct ws2805_spi_cfg ws2805_spi_##idx##_cfg = {                              \
		.bus = SPI_DT_SPEC_INST_GET(idx, SPI_OPER),                                        \
		.buf = ws2805_spi_##idx##_buf,                                                     \
		.length = DT_INST_PROP(idx, chain_length),                                         \
		.reset_bytes = WS2805_RESET_BYTES(idx),                                            \
		.symbol_bits = WS2805_SYMBOL_BITS(idx),                                            \
		.one_high = WS2805_ONE_HIGH(idx),                                                  \
		.zero_high = WS2805_ZERO_HIGH(idx),                                                \
	};                                                                                         \
	DEVICE_DT_INST_DEFINE(idx, ws2805_spi_init, NULL, &ws2805_spi_##idx##_data,                \
			      &ws2805_spi_##idx##_cfg, POST_KERNEL,                                \
			      CONFIG_LED_STRIP_INIT_PRIORITY, &ws2805_spi_api);

DT_INST_FOREACH_STATUS_OKAY(WS2805_SPI_DEVICE)
