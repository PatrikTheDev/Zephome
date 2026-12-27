/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Wire protocol between the XIAO and the PWM5 controller's STM32F030
 * coprocessor, over USART1 (115200 8N1). This one source is compiled into
 * the coprocessor firmware, the Zephyr driver and the host tests.
 *
 * The XIAO is the master: it sends a request and the coprocessor answers
 * with the same sequence number and the request's type | PWM5_RESPONSE, or
 * with PWM5_MSG_ERROR and a one-byte reason. The coprocessor never needs
 * the XIAO to keep its outputs: it holds the last output it was given.
 *
 * A frame is
 *
 *     type (1)  seq (1)  payload (0..PWM5_MAX_PAYLOAD)  CRC-16 (2, little endian)
 *
 * COBS-encoded and followed by a zero byte, so a zero always ends a frame
 * and a receiver that joins mid-frame resynchronises at the next one.
 * The CRC is CRC-16/CCITT-FALSE over type, seq and payload. Multi-byte
 * fields are little endian.
 *
 * No Zephyr dependencies.
 */

#ifndef ZEPHOME_PWM5_PROTO_H_
#define ZEPHOME_PWM5_PROTO_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Bump on any incompatible change. The driver reflashes a coprocessor whose
 * image differs from the one it carries, so the two always match; this is a
 * second check. */
#define PWM5_PROTO_VERSION 2

#define PWM5_CHANNELS 5
#define PWM5_BAUDRATE 115200

#define PWM5_MAX_PAYLOAD 40
/* type, seq, payload, CRC */
#define PWM5_MAX_FRAME (2 + PWM5_MAX_PAYLOAD + 2)
/* COBS adds one byte per 254, plus the terminating zero. */
#define PWM5_MAX_ENCODED (PWM5_MAX_FRAME + 2)

/* The PWM period in timer ticks at 48 MHz: 25 kHz. */
#define PWM5_PERIOD_TICKS 1920
#define PWM5_TICK_NS_NUM 125
#define PWM5_TICK_NS_DEN 6 /* 20.83 ns */
#define PWM5_PWM_HZ 25000

enum pwm5_msg {
	/* Request: pwm5_hello_req. Response: pwm5_hello. */
	PWM5_MSG_HELLO = 0x01,
	/* Request: pwm5_output. Response: pwm5_output_ack. */
	PWM5_MSG_SET_OUTPUT = 0x02,
	/* Request: pwm5_config. Response: empty. */
	PWM5_MSG_CONFIG = 0x03,
	/* Request: empty. Response: pwm5_status. */
	PWM5_MSG_STATUS = 0x04,
	/* Request: empty. Response: empty. Clears latched faults. */
	PWM5_MSG_CLEAR_FAULTS = 0x05,

	PWM5_MSG_ERROR = 0x7f,
};

#define PWM5_RESPONSE 0x80

enum pwm5_error {
	PWM5_ERR_UNKNOWN_TYPE = 1,
	PWM5_ERR_BAD_PAYLOAD = 2,
};

/* Why the coprocessor last started. */
enum pwm5_reset_cause {
	PWM5_RESET_POWER_ON = 0,
	/* NRST: the XIAO reset it (after flashing, or on request). */
	PWM5_RESET_PIN = 1,
	PWM5_RESET_WATCHDOG = 2,
	PWM5_RESET_SOFTWARE = 3,
	PWM5_RESET_OTHER = 4,
};

/* pwm5_hello.flags */
/* The output and configuration were restored after a watchdog or software
 * reset, so the light carried on. */
#define PWM5_HELLO_RESTORED 0x01
/* A configuration has been received (or restored) since power-on. */
#define PWM5_HELLO_CONFIGURED 0x02

/* Faults. Latched ones force every output to zero until
 * PWM5_MSG_CLEAR_FAULTS. */
#define PWM5_FAULT_OVERCURRENT(ch) (1u << (ch)) /* latched */
#define PWM5_FAULT_OVERCURRENT_TOTAL 0x0020 /* latched */
#define PWM5_FAULT_OVERTEMP 0x0040 /* latched: at or above temp_off_c */
#define PWM5_FAULT_THROTTLED 0x0080 /* now: output scaled down for temperature */
#define PWM5_FAULT_NTC 0x0100 /* now: thermistor reads open or shorted */
/* now: no configuration since the coprocessor started; send pwm5_config */
#define PWM5_FAULT_UNCONFIGURED 0x0200
/* latched: the board's hardware overcurrent trip switched the outputs off
 * (rev 0.3: DRIVE_OK low). Clearing it resets the trip latch. */
#define PWM5_FAULT_HW_TRIP 0x0400
#define PWM5_FAULT_LATCHED_MASK 0x047f

/* Board revisions (pwm5_config.board_rev). The firmware image is the same
 * for all of them: the host says which board it is on.
 *
 * Rev 0.1 (and 0.2, never built): single-ended current sense at 0.23 V/A,
 * whose readings move with the ground drop of the load (telemetry only);
 * V_IN / 11; one thermistor. PB1 and PB2 are not connected and stay
 * untouched.
 *
 * Rev 0.3: differential current sense at 0.2 V/A; V_IN / 19; three
 * thermistors (ADC6, ADC7, ADC8); a hardware overcurrent trip that pulls
 * DRIVE_OK (PB1) low and latches until FAULT_RST (PB2) is pulsed low. */
#define PWM5_BOARD_REV_0_1 1
#define PWM5_BOARD_REV_0_3 3
#define PWM5_MAX_NTCS 3
/* pwm5_status.temp_dc[] of a thermistor the board doesn't have. */
#define PWM5_TEMP_NONE INT16_MIN

struct pwm5_hello_req {
	/* The coprocessor answers with the CRC-32 of this many bytes from the
	 * start of its flash: the driver passes the length of the image it
	 * carries and compares. 0 skips the CRC. */
	uint32_t image_len;
};

struct pwm5_hello {
	uint8_t proto_version;
	uint8_t reset_cause;
	uint8_t flags;
	uint32_t image_crc;
	uint32_t uptime_ms;
};

struct pwm5_output {
	/* Linear duty per output (R, G, B, W1, W2 terminals), 0..65535. */
	uint16_t duty[PWM5_CHANNELS];
	/* The outputs move to the new duties linearly over this time, so a
	 * stream of frames comes out as one continuous motion. 0 is a step. */
	uint16_t ramp_ms;
};

struct pwm5_output_ack {
	uint16_t faults;
	/* Thermal scale applied to the duties, 32768 = 1. */
	uint16_t scale;
};

struct pwm5_config {
	/* Bit n set: output n is trail-aligned (its pulse ends at its timer's
	 * period end). Clear: lead-aligned (starts at the period start). */
	uint8_t trail_mask;
	/* Where the period of G/B's timer (TIM15) and W2's timer (TIM3) starts
	 * within the period of R/W1's timer (TIM1), in 1/65536 of a period. */
	uint16_t phase_gb;
	uint16_t phase_w2;
	/* Shortest pulse the output stage switches cleanly. Below it, the
	 * coprocessor sends pulses of this width on a share of the periods. */
	uint16_t min_pulse_ns;
	/* Trip when a channel's (or the total) average current stays above
	 * this for trip_ms. 0 disables. */
	uint16_t trip_channel_ma;
	uint16_t trip_total_ma;
	uint16_t trip_ms;
	/* Board temperature where the output starts scaling down, and where it
	 * reaches zero (latched fault). */
	int8_t temp_throttle_c;
	int8_t temp_off_c;
	/* PWM5_BOARD_REV_*. Until a configuration arrives the coprocessor
	 * behaves as on rev 0.1, which is safe on every board. */
	uint8_t board_rev;
};

struct pwm5_status {
	/* Average current per output, zero offset removed. */
	uint16_t current_ma[PWM5_CHANNELS];
	uint16_t vin_mv;
	/* Board temperatures in 0.1 degC: rev 0.1 has one thermistor; rev 0.3
	 * has three, beside the B, R and W2 MOSFETs. PWM5_TEMP_NONE where
	 * there is none. The hottest one drives the throttling. */
	int16_t temp_dc[PWM5_MAX_NTCS];
	uint16_t faults;
	/* The duties being output now (after ramp and thermal scale). */
	uint16_t duty[PWM5_CHANNELS];
	uint16_t scale;
};

uint16_t pwm5_crc16(const uint8_t *data, size_t len);
/* CRC-32 (IEEE 802.3). Continue a running CRC by passing the previous result. */
uint32_t pwm5_crc32(uint32_t crc, const uint8_t *data, size_t len);

/* Builds the encoded frame, terminating zero included. Returns its length,
 * or 0 if it doesn't fit (payload_len > PWM5_MAX_PAYLOAD or out too small:
 * PWM5_MAX_ENCODED + 1 always fits). */
size_t pwm5_frame_encode(uint8_t type, uint8_t seq, const uint8_t *payload, size_t payload_len, uint8_t *out,
			 size_t out_size);

/* Decodes an encoded frame (without its terminating zero). payload must hold
 * PWM5_MAX_PAYLOAD bytes. Returns false on a COBS, length or CRC error. */
bool pwm5_frame_decode(const uint8_t *in, size_t in_len, uint8_t *type, uint8_t *seq, uint8_t *payload,
		       size_t *payload_len);

/* Collects received bytes into frames. */
struct pwm5_rx {
	uint8_t buf[PWM5_MAX_ENCODED];
	uint8_t len;
	bool overflow;
};

/* Returns true when byte ended a frame: rx->buf[0..rx->len) is then the
 * encoded frame for pwm5_frame_decode(). Call pwm5_rx_reset() before
 * pushing more. Oversized frames are dropped. */
bool pwm5_rx_push(struct pwm5_rx *rx, uint8_t byte);
static inline void pwm5_rx_reset(struct pwm5_rx *rx)
{
	rx->len = 0;
	rx->overflow = false;
}

/* Payload codecs. *_pack returns the payload length; *_unpack returns false
 * if len is wrong. */
#define PWM5_HELLO_REQ_LEN 4
#define PWM5_HELLO_LEN 11
#define PWM5_OUTPUT_LEN 12
#define PWM5_OUTPUT_ACK_LEN 4
#define PWM5_CONFIG_LEN 16
#define PWM5_STATUS_LEN 32

size_t pwm5_hello_req_pack(const struct pwm5_hello_req *m, uint8_t *out);
bool pwm5_hello_req_unpack(const uint8_t *in, size_t len, struct pwm5_hello_req *m);
size_t pwm5_hello_pack(const struct pwm5_hello *m, uint8_t *out);
bool pwm5_hello_unpack(const uint8_t *in, size_t len, struct pwm5_hello *m);
size_t pwm5_output_pack(const struct pwm5_output *m, uint8_t *out);
bool pwm5_output_unpack(const uint8_t *in, size_t len, struct pwm5_output *m);
size_t pwm5_output_ack_pack(const struct pwm5_output_ack *m, uint8_t *out);
bool pwm5_output_ack_unpack(const uint8_t *in, size_t len, struct pwm5_output_ack *m);
size_t pwm5_config_pack(const struct pwm5_config *m, uint8_t *out);
bool pwm5_config_unpack(const uint8_t *in, size_t len, struct pwm5_config *m);
size_t pwm5_status_pack(const struct pwm5_status *m, uint8_t *out);
bool pwm5_status_unpack(const uint8_t *in, size_t len, struct pwm5_status *m);

#ifdef __cplusplus
}
#endif

#endif /* ZEPHOME_PWM5_PROTO_H_ */
