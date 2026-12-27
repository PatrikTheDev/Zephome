/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Client for the STM32 ROM bootloader's USART protocol (ST AN3155), enough
 * to program an application image: synchronise, read the command set,
 * erase pages and write memory. The transport is passed in, so it runs
 * against a simulated bootloader in the host tests.
 *
 * The link must be 8 data bits, even parity, 1 stop bit, and the chip must
 * have been reset into the bootloader (BOOT0 high) by the caller.
 */

#ifndef ZEPHOME_STM32_BOOTLOADER_H_
#define ZEPHOME_STM32_BOOTLOADER_H_

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct stm32bl_io {
	/* Sends len bytes. Returns 0 or a negative errno. */
	int (*write)(void *ctx, const uint8_t *data, size_t len);
	/* Receives exactly len bytes within timeout_ms. Returns 0, or a
	 * negative errno (-ETIMEDOUT). */
	int (*read)(void *ctx, uint8_t *data, size_t len, uint32_t timeout_ms);
	/* Optional: called while programming, so the caller can feed a watchdog
	 * or log progress. */
	void (*progress)(void *ctx, size_t done, size_t total);
	void *ctx;
};

struct stm32bl_info {
	/* Bootloader version, as BCD (0x31 = 3.1). */
	uint8_t version;
	/* Product id (0x440 for STM32F030x8). */
	uint16_t product_id;
	/* The erase command it offers: 0x43 or 0x44 (extended). */
	uint8_t erase_cmd;
};

#define STM32BL_BLOCK 256

/* Sends the autobaud byte. 0 once the bootloader answers. */
int stm32bl_sync(const struct stm32bl_io *io);
int stm32bl_get_info(const struct stm32bl_io *io, struct stm32bl_info *info);
int stm32bl_erase_pages(const struct stm32bl_io *io, const struct stm32bl_info *info, uint16_t first,
			uint16_t count);
/* len: 1..STM32BL_BLOCK. */
int stm32bl_write(const struct stm32bl_io *io, uint32_t address, const uint8_t *data, size_t len);
int stm32bl_read(const struct stm32bl_io *io, uint32_t address, uint8_t *data, size_t len);

/* Erases the pages the image covers and writes it at base. The caller
 * checks the result by starting the image (the PWM5 firmware reports the
 * CRC of its own flash). Returns 0, -ETIMEDOUT (no answer), -EIO (the
 * bootloader refused: NACK, for example read protection) or -EPROTO. */
int stm32bl_program(const struct stm32bl_io *io, uint32_t base, uint32_t page_size, const uint8_t *image,
		    size_t len, struct stm32bl_info *info);

#ifdef __cplusplus
}
#endif

#endif /* ZEPHOME_STM32_BOOTLOADER_H_ */
