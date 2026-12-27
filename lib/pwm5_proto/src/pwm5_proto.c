/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephome/pwm5_proto.h>

#include <string.h>

uint16_t pwm5_crc16(const uint8_t *data, size_t len)
{
	uint16_t crc = 0xffff;

	while (len--) {
		crc ^= (uint16_t)(*data++) << 8;
		for (int i = 0; i < 8; i++) {
			crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
		}
	}
	return crc;
}

uint32_t pwm5_crc32(uint32_t crc, const uint8_t *data, size_t len)
{
	crc = ~crc;
	while (len--) {
		crc ^= *data++;
		for (int i = 0; i < 8; i++) {
			crc = (crc & 1) ? (crc >> 1) ^ 0xedb88320u : crc >> 1;
		}
	}
	return ~crc;
}

size_t pwm5_frame_encode(uint8_t type, uint8_t seq, const uint8_t *payload, size_t payload_len, uint8_t *out,
			 size_t out_size)
{
	uint8_t raw[PWM5_MAX_FRAME];

	if (payload_len > PWM5_MAX_PAYLOAD) {
		return 0;
	}

	size_t raw_len = 0;

	raw[raw_len++] = type;
	raw[raw_len++] = seq;
	if (payload_len) {
		memcpy(&raw[raw_len], payload, payload_len);
		raw_len += payload_len;
	}

	const uint16_t crc = pwm5_crc16(raw, raw_len);

	raw[raw_len++] = (uint8_t)crc;
	raw[raw_len++] = (uint8_t)(crc >> 8);

	/* COBS: raw_len < 254, so there is one code byte and no long runs. */
	if (out_size < raw_len + 2) {
		return 0;
	}

	size_t code_at = 0;
	size_t o = 1;
	uint8_t code = 1;

	for (size_t i = 0; i < raw_len; i++) {
		if (raw[i] == 0) {
			out[code_at] = code;
			code_at = o++;
			code = 1;
		} else {
			out[o++] = raw[i];
			code++;
		}
	}
	out[code_at] = code;
	out[o++] = 0;
	return o;
}

bool pwm5_frame_decode(const uint8_t *in, size_t in_len, uint8_t *type, uint8_t *seq, uint8_t *payload,
		       size_t *payload_len)
{
	uint8_t raw[PWM5_MAX_FRAME];
	size_t raw_len = 0;
	size_t i = 0;

	if (in_len < 5 || in_len > PWM5_MAX_FRAME + 1) {
		return false;
	}

	while (i < in_len) {
		const uint8_t code = in[i++];

		if (code == 0 || i + (size_t)(code - 1) > in_len) {
			return false;
		}
		for (uint8_t n = 1; n < code; n++) {
			if (in[i] == 0 || raw_len >= sizeof(raw)) {
				return false;
			}
			raw[raw_len++] = in[i++];
		}
		if (i < in_len) {
			if (raw_len >= sizeof(raw)) {
				return false;
			}
			raw[raw_len++] = 0;
		}
	}

	if (raw_len < 4) {
		return false;
	}

	const uint16_t crc = (uint16_t)(raw[raw_len - 2] | (raw[raw_len - 1] << 8));

	if (pwm5_crc16(raw, raw_len - 2) != crc) {
		return false;
	}

	*type = raw[0];
	*seq = raw[1];
	*payload_len = raw_len - 4;
	if (*payload_len) {
		memcpy(payload, &raw[2], *payload_len);
	}
	return true;
}

bool pwm5_rx_push(struct pwm5_rx *rx, uint8_t byte)
{
	if (byte == 0) {
		if (rx->overflow || rx->len == 0) {
			pwm5_rx_reset(rx);
			return false;
		}
		return true;
	}
	if (rx->len >= sizeof(rx->buf)) {
		rx->overflow = true;
		return false;
	}
	rx->buf[rx->len++] = byte;
	return false;
}

static uint8_t *put16(uint8_t *p, uint16_t v)
{
	*p++ = (uint8_t)v;
	*p++ = (uint8_t)(v >> 8);
	return p;
}

static uint8_t *put32(uint8_t *p, uint32_t v)
{
	p = put16(p, (uint16_t)v);
	return put16(p, (uint16_t)(v >> 16));
}

static const uint8_t *get16(const uint8_t *p, uint16_t *v)
{
	*v = (uint16_t)(p[0] | (p[1] << 8));
	return p + 2;
}

static const uint8_t *get32(const uint8_t *p, uint32_t *v)
{
	uint16_t lo;
	uint16_t hi;

	p = get16(p, &lo);
	p = get16(p, &hi);
	*v = lo | ((uint32_t)hi << 16);
	return p;
}

size_t pwm5_hello_req_pack(const struct pwm5_hello_req *m, uint8_t *out)
{
	return (size_t)(put32(out, m->image_len) - out);
}

bool pwm5_hello_req_unpack(const uint8_t *in, size_t len, struct pwm5_hello_req *m)
{
	if (len != PWM5_HELLO_REQ_LEN) {
		return false;
	}
	get32(in, &m->image_len);
	return true;
}

size_t pwm5_hello_pack(const struct pwm5_hello *m, uint8_t *out)
{
	uint8_t *p = out;

	*p++ = m->proto_version;
	*p++ = m->reset_cause;
	*p++ = m->flags;
	p = put32(p, m->image_crc);
	p = put32(p, m->uptime_ms);
	return (size_t)(p - out);
}

bool pwm5_hello_unpack(const uint8_t *in, size_t len, struct pwm5_hello *m)
{
	if (len != PWM5_HELLO_LEN) {
		return false;
	}
	m->proto_version = *in++;
	m->reset_cause = *in++;
	m->flags = *in++;
	in = get32(in, &m->image_crc);
	get32(in, &m->uptime_ms);
	return true;
}

size_t pwm5_output_pack(const struct pwm5_output *m, uint8_t *out)
{
	uint8_t *p = out;

	for (int i = 0; i < PWM5_CHANNELS; i++) {
		p = put16(p, m->duty[i]);
	}
	p = put16(p, m->ramp_ms);
	return (size_t)(p - out);
}

bool pwm5_output_unpack(const uint8_t *in, size_t len, struct pwm5_output *m)
{
	if (len != PWM5_OUTPUT_LEN) {
		return false;
	}
	for (int i = 0; i < PWM5_CHANNELS; i++) {
		in = get16(in, &m->duty[i]);
	}
	get16(in, &m->ramp_ms);
	return true;
}

size_t pwm5_output_ack_pack(const struct pwm5_output_ack *m, uint8_t *out)
{
	uint8_t *p = out;

	p = put16(p, m->faults);
	p = put16(p, m->scale);
	return (size_t)(p - out);
}

bool pwm5_output_ack_unpack(const uint8_t *in, size_t len, struct pwm5_output_ack *m)
{
	if (len != PWM5_OUTPUT_ACK_LEN) {
		return false;
	}
	in = get16(in, &m->faults);
	get16(in, &m->scale);
	return true;
}

size_t pwm5_config_pack(const struct pwm5_config *m, uint8_t *out)
{
	uint8_t *p = out;

	*p++ = m->trail_mask;
	p = put16(p, m->phase_gb);
	p = put16(p, m->phase_w2);
	p = put16(p, m->min_pulse_ns);
	p = put16(p, m->trip_channel_ma);
	p = put16(p, m->trip_total_ma);
	p = put16(p, m->trip_ms);
	*p++ = (uint8_t)m->temp_throttle_c;
	*p++ = (uint8_t)m->temp_off_c;
	*p++ = m->board_rev;
	return (size_t)(p - out);
}

bool pwm5_config_unpack(const uint8_t *in, size_t len, struct pwm5_config *m)
{
	if (len != PWM5_CONFIG_LEN) {
		return false;
	}
	m->trail_mask = *in++;
	in = get16(in, &m->phase_gb);
	in = get16(in, &m->phase_w2);
	in = get16(in, &m->min_pulse_ns);
	in = get16(in, &m->trip_channel_ma);
	in = get16(in, &m->trip_total_ma);
	in = get16(in, &m->trip_ms);
	m->temp_throttle_c = (int8_t)*in++;
	m->temp_off_c = (int8_t)*in++;
	m->board_rev = *in++;
	return true;
}

size_t pwm5_status_pack(const struct pwm5_status *m, uint8_t *out)
{
	uint8_t *p = out;

	for (int i = 0; i < PWM5_CHANNELS; i++) {
		p = put16(p, m->current_ma[i]);
	}
	p = put16(p, m->vin_mv);
	for (int i = 0; i < PWM5_MAX_NTCS; i++) {
		p = put16(p, (uint16_t)m->temp_dc[i]);
	}
	p = put16(p, m->faults);
	for (int i = 0; i < PWM5_CHANNELS; i++) {
		p = put16(p, m->duty[i]);
	}
	p = put16(p, m->scale);
	return (size_t)(p - out);
}

bool pwm5_status_unpack(const uint8_t *in, size_t len, struct pwm5_status *m)
{
	uint16_t temp;

	if (len != PWM5_STATUS_LEN) {
		return false;
	}
	for (int i = 0; i < PWM5_CHANNELS; i++) {
		in = get16(in, &m->current_ma[i]);
	}
	in = get16(in, &m->vin_mv);
	for (int i = 0; i < PWM5_MAX_NTCS; i++) {
		in = get16(in, &temp);
		m->temp_dc[i] = (int16_t)temp;
	}
	in = get16(in, &m->faults);
	for (int i = 0; i < PWM5_CHANNELS; i++) {
		in = get16(in, &m->duty[i]);
	}
	get16(in, &m->scale);
	return true;
}
