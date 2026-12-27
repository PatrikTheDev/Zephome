/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include "stm32_bootloader.h"

#include <errno.h>
#include <string.h>

#define ACK 0x79
#define NACK 0x1f

#define CMD_GET 0x00
#define CMD_GET_ID 0x02
#define CMD_READ 0x11
#define CMD_WRITE 0x31
#define CMD_ERASE 0x43
#define CMD_ERASE_EXT 0x44

#define TIMEOUT_MS 500
/* A page erase takes up to 40 ms on STM32F0. */
#define ERASE_PAGE_MS 100
#define ERASE_BASE_MS 1000

static int wait_ack(const struct stm32bl_io *io, uint32_t timeout_ms)
{
	uint8_t b;
	const int err = io->read(io->ctx, &b, 1, timeout_ms);

	if (err) {
		return err;
	}
	if (b == ACK) {
		return 0;
	}
	return b == NACK ? -EIO : -EPROTO;
}

static int command(const struct stm32bl_io *io, uint8_t cmd)
{
	const uint8_t out[2] = { cmd, (uint8_t)~cmd };
	const int err = io->write(io->ctx, out, sizeof(out));

	return err ? err : wait_ack(io, TIMEOUT_MS);
}

static int send_address(const struct stm32bl_io *io, uint32_t address)
{
	uint8_t out[5] = { (uint8_t)(address >> 24), (uint8_t)(address >> 16), (uint8_t)(address >> 8),
			   (uint8_t)address, 0 };

	out[4] = out[0] ^ out[1] ^ out[2] ^ out[3];

	const int err = io->write(io->ctx, out, sizeof(out));

	return err ? err : wait_ack(io, TIMEOUT_MS);
}

int stm32bl_sync(const struct stm32bl_io *io)
{
	const uint8_t sync = 0x7f;
	uint8_t b;
	int err = io->write(io->ctx, &sync, 1);

	if (err) {
		return err;
	}
	err = io->read(io->ctx, &b, 1, 200);
	if (err) {
		return err;
	}
	/* ACK: baud rate detected. NACK: it was already listening and took the
	 * byte as a bad command. Either way it is there. */
	return (b == ACK || b == NACK) ? 0 : -EPROTO;
}

int stm32bl_get_info(const struct stm32bl_io *io, struct stm32bl_info *info)
{
	uint8_t n;
	uint8_t buf[32];
	int err = command(io, CMD_GET);

	if (err) {
		return err;
	}
	/* N = number of bytes to follow - 1: the version, then the commands. */
	err = io->read(io->ctx, &n, 1, TIMEOUT_MS);
	if (err) {
		return err;
	}
	if ((size_t)n + 1 > sizeof(buf)) {
		return -EPROTO;
	}
	err = io->read(io->ctx, buf, (size_t)n + 1, TIMEOUT_MS);
	if (err) {
		return err;
	}
	err = wait_ack(io, TIMEOUT_MS);
	if (err) {
		return err;
	}

	info->version = buf[0];
	info->erase_cmd = 0;
	for (size_t i = 1; i < (size_t)n + 1; i++) {
		if (buf[i] == CMD_ERASE || buf[i] == CMD_ERASE_EXT) {
			info->erase_cmd = buf[i];
		}
	}
	if (info->erase_cmd == 0) {
		return -EPROTO;
	}

	err = command(io, CMD_GET_ID);
	if (err) {
		return err;
	}
	err = io->read(io->ctx, &n, 1, TIMEOUT_MS);
	if (err) {
		return err;
	}
	if (n != 1) {
		return -EPROTO;
	}
	err = io->read(io->ctx, buf, 2, TIMEOUT_MS);
	if (err) {
		return err;
	}
	info->product_id = (uint16_t)(buf[0] << 8 | buf[1]);
	return wait_ack(io, TIMEOUT_MS);
}

int stm32bl_erase_pages(const struct stm32bl_io *io, const struct stm32bl_info *info, uint16_t first,
			uint16_t count)
{
	uint8_t out[2 + 2 * 64 + 1];
	size_t len = 0;
	uint8_t sum = 0;

	if (count == 0 || count > 64) {
		return -EINVAL;
	}

	int err = command(io, info->erase_cmd);

	if (err) {
		return err;
	}

	if (info->erase_cmd == CMD_ERASE_EXT) {
		out[len++] = (uint8_t)((count - 1) >> 8);
		out[len++] = (uint8_t)(count - 1);
		for (uint16_t p = first; p < first + count; p++) {
			out[len++] = (uint8_t)(p >> 8);
			out[len++] = (uint8_t)p;
		}
	} else {
		if (first + count > 256) {
			return -EINVAL;
		}
		out[len++] = (uint8_t)(count - 1);
		for (uint16_t p = first; p < first + count; p++) {
			out[len++] = (uint8_t)p;
		}
	}
	for (size_t i = 0; i < len; i++) {
		sum ^= out[i];
	}
	out[len++] = sum;

	err = io->write(io->ctx, out, len);
	return err ? err : wait_ack(io, ERASE_BASE_MS + (uint32_t)count * ERASE_PAGE_MS);
}

int stm32bl_write(const struct stm32bl_io *io, uint32_t address, const uint8_t *data, size_t len)
{
	uint8_t out[1 + STM32BL_BLOCK + 1];
	/* The bootloader wants a multiple of 4 bytes: pad with erased flash. */
	const size_t padded = (len + 3) & ~(size_t)3;
	uint8_t sum;

	if (len == 0 || len > STM32BL_BLOCK) {
		return -EINVAL;
	}

	int err = command(io, CMD_WRITE);

	if (err) {
		return err;
	}
	err = send_address(io, address);
	if (err) {
		return err;
	}

	out[0] = (uint8_t)(padded - 1);
	memcpy(&out[1], data, len);
	memset(&out[1 + len], 0xff, padded - len);
	sum = 0;
	for (size_t i = 0; i < padded + 1; i++) {
		sum ^= out[i];
	}
	out[1 + padded] = sum;

	err = io->write(io->ctx, out, padded + 2);
	return err ? err : wait_ack(io, 2 * TIMEOUT_MS);
}

int stm32bl_read(const struct stm32bl_io *io, uint32_t address, uint8_t *data, size_t len)
{
	if (len == 0 || len > STM32BL_BLOCK) {
		return -EINVAL;
	}

	int err = command(io, CMD_READ);

	if (err) {
		return err;
	}
	err = send_address(io, address);
	if (err) {
		return err;
	}

	const uint8_t n = (uint8_t)(len - 1);
	const uint8_t out[2] = { n, (uint8_t)~n };

	err = io->write(io->ctx, out, sizeof(out));
	if (err) {
		return err;
	}
	err = wait_ack(io, TIMEOUT_MS);
	if (err) {
		return err;
	}
	return io->read(io->ctx, data, len, 2 * TIMEOUT_MS);
}

int stm32bl_program(const struct stm32bl_io *io, uint32_t base, uint32_t page_size, const uint8_t *image,
		    size_t len, struct stm32bl_info *info)
{
	if (len == 0 || page_size == 0) {
		return -EINVAL;
	}

	int err = stm32bl_get_info(io, info);

	if (err) {
		return err;
	}

	const size_t pages = (len + page_size - 1) / page_size;

	/* In runs of 64 pages, the most one erase command here carries. */
	for (size_t first = 0; first < pages; first += 64) {
		const size_t count = pages - first < 64 ? pages - first : 64;

		err = stm32bl_erase_pages(io, info, (uint16_t)first, (uint16_t)count);
		if (err) {
			return err;
		}
	}

	for (size_t at = 0; at < len; at += STM32BL_BLOCK) {
		const size_t chunk = len - at < STM32BL_BLOCK ? len - at : STM32BL_BLOCK;

		err = stm32bl_write(io, base + (uint32_t)at, &image[at], chunk);
		if (err) {
			return err;
		}
		if (io->progress) {
			io->progress(io->ctx, at + chunk, len);
		}
	}
	return 0;
}
