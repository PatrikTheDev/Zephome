/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * Host tests for the PWM5 controller: the wire protocol, the coprocessor's
 * duty generator and protection logic, the driver's load limiter, and the
 * STM32 ROM bootloader client against a simulated bootloader.
 * Run with `just test`.
 */

#include "core.h"
#include "pwm5_limit.h"
#include "stm32_bootloader.h"

#include <zephome/pwm5_proto.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <vector>

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond, ...)                                                                           \
	do {                                                                                       \
		g_checks++;                                                                        \
		if (!(cond)) {                                                                     \
			g_failures++;                                                              \
			std::printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond);                \
			std::printf(__VA_ARGS__);                                                  \
			std::printf("\n");                                                         \
		}                                                                                  \
	} while (0)

/* ------------------------------------------------------------- protocol */

void TestChecksums()
{
	const uint8_t check[] = "123456789";

	CHECK(pwm5_crc16(check, 9) == 0x29b1, "CRC-16/CCITT-FALSE check value, got %04x", pwm5_crc16(check, 9));
	CHECK(pwm5_crc32(0, check, 9) == 0xcbf43926u, "CRC-32 check value, got %08x", pwm5_crc32(0, check, 9));
	CHECK(pwm5_crc32(pwm5_crc32(0, check, 4), check + 4, 5) == 0xcbf43926u, "CRC-32 continues across pieces");
}

void TestFrames()
{
	uint8_t payload[PWM5_MAX_PAYLOAD];
	uint8_t enc[PWM5_MAX_ENCODED + 1];
	uint8_t out[PWM5_MAX_PAYLOAD];
	uint8_t type;
	uint8_t seq;
	size_t out_len;

	/* Every payload length, with zeros in it. */
	for (size_t len = 0; len <= PWM5_MAX_PAYLOAD; len++) {
		for (size_t i = 0; i < len; i++) {
			payload[i] = static_cast<uint8_t>(i % 3 == 0 ? 0 : i * 37);
		}

		const size_t n = pwm5_frame_encode(0x42, static_cast<uint8_t>(len), payload, len, enc, sizeof(enc));

		CHECK(n > 0 && n <= sizeof(enc), "length %zu encodes", len);
		CHECK(enc[n - 1] == 0, "ends with the delimiter");
		CHECK(std::find(enc, enc + n - 1, 0) == enc + n - 1, "no zero inside the frame (length %zu)", len);
		CHECK(pwm5_frame_decode(enc, n - 1, &type, &seq, out, &out_len), "length %zu decodes", len);
		CHECK(type == 0x42 && seq == len && out_len == len && memcmp(out, payload, len) == 0,
		      "length %zu round-trips", len);
	}

	CHECK(pwm5_frame_encode(1, 1, payload, PWM5_MAX_PAYLOAD + 1, enc, sizeof(enc)) == 0, "oversized payload refused");
	CHECK(pwm5_frame_encode(1, 1, payload, 8, enc, 8) == 0, "small buffer refused");

	/* Any single corrupted byte is caught. */
	const size_t n = pwm5_frame_encode(PWM5_MSG_SET_OUTPUT, 7, payload, 12, enc, sizeof(enc));
	int accepted = 0;

	for (size_t i = 0; i + 1 < n; i++) {
		for (int bit = 0; bit < 8; bit++) {
			uint8_t bad[sizeof(enc)];

			memcpy(bad, enc, n);
			bad[i] ^= static_cast<uint8_t>(1 << bit);
			accepted += pwm5_frame_decode(bad, n - 1, &type, &seq, out, &out_len);
		}
	}
	CHECK(accepted == 0, "%d corrupted frames accepted", accepted);
	CHECK(!pwm5_frame_decode(enc, n - 2, &type, &seq, out, &out_len), "truncated frame refused");
}

void TestReceiver()
{
	struct pwm5_rx rx;
	uint8_t enc[PWM5_MAX_ENCODED + 1];
	uint8_t payload[4] = { 1, 0, 2, 0 };
	uint8_t type;
	uint8_t seq;
	uint8_t out[PWM5_MAX_PAYLOAD];
	size_t out_len;
	const size_t n = pwm5_frame_encode(PWM5_MSG_STATUS, 9, payload, sizeof(payload), enc, sizeof(enc));

	pwm5_rx_reset(&rx);

	/* Joining mid-frame: garbage up to the first delimiter is dropped (it
	 * fails to decode), the next frame is good. */
	int frames = 0;
	int good = 0;
	const uint8_t garbage[] = { 0x55, 0xaa, 0x13 };
	std::vector<uint8_t> stream(garbage, garbage + sizeof(garbage));

	stream.push_back(0);
	stream.push_back(0);
	stream.insert(stream.end(), enc, enc + n);
	/* An oversized run without delimiter, then a good frame. */
	stream.insert(stream.end(), 200, 0x77);
	stream.push_back(0);
	stream.insert(stream.end(), enc, enc + n);

	for (uint8_t byte : stream) {
		if (pwm5_rx_push(&rx, byte)) {
			frames++;
			good += pwm5_frame_decode(rx.buf, rx.len, &type, &seq, out, &out_len);
			pwm5_rx_reset(&rx);
		}
	}
	CHECK(frames == 3 && good == 2, "3 frames seen, 2 good: got %d, %d", frames, good);
	CHECK(type == PWM5_MSG_STATUS && seq == 9 && out_len == 4 && memcmp(out, payload, 4) == 0, "frame content");
}

void TestMessages()
{
	uint8_t buf[PWM5_MAX_PAYLOAD];

	const struct pwm5_hello_req req = { 0x12345678 };
	struct pwm5_hello_req req2;

	CHECK(pwm5_hello_req_pack(&req, buf) == PWM5_HELLO_REQ_LEN, "hello request length");
	CHECK(pwm5_hello_req_unpack(buf, PWM5_HELLO_REQ_LEN, &req2) && req2.image_len == req.image_len, "hello request");

	const struct pwm5_hello hello = { PWM5_PROTO_VERSION, PWM5_RESET_WATCHDOG, 3, 0xdeadbeef, 123456789 };
	struct pwm5_hello hello2;

	CHECK(pwm5_hello_pack(&hello, buf) == PWM5_HELLO_LEN, "hello length");
	CHECK(pwm5_hello_unpack(buf, PWM5_HELLO_LEN, &hello2) && hello2.proto_version == hello.proto_version &&
		      hello2.reset_cause == hello.reset_cause && hello2.flags == hello.flags &&
		      hello2.image_crc == hello.image_crc && hello2.uptime_ms == hello.uptime_ms,
	      "hello");
	CHECK(!pwm5_hello_unpack(buf, PWM5_HELLO_LEN - 1, &hello2), "short hello refused");

	const struct pwm5_output output = { { 0, 1, 32768, 65534, 65535 }, 10 };
	struct pwm5_output output2;

	CHECK(pwm5_output_pack(&output, buf) == PWM5_OUTPUT_LEN, "output length");
	CHECK(pwm5_output_unpack(buf, PWM5_OUTPUT_LEN, &output2) && memcmp(&output, &output2, sizeof(output)) == 0,
	      "output");

	const struct pwm5_output_ack ack = { 0x0123, 32768 };
	struct pwm5_output_ack ack2;

	CHECK(pwm5_output_ack_pack(&ack, buf) == PWM5_OUTPUT_ACK_LEN, "ack length");
	CHECK(pwm5_output_ack_unpack(buf, PWM5_OUTPUT_ACK_LEN, &ack2) && ack2.faults == ack.faults &&
		      ack2.scale == ack.scale,
	      "ack");

	struct pwm5_config config = {};
	struct pwm5_config config2 = {};

	config.trail_mask = 0x0a;
	config.phase_gb = 32768;
	config.phase_w2 = 123;
	config.min_pulse_ns = 250;
	config.trip_channel_ma = 9000;
	config.trip_total_ma = 12000;
	config.trip_ms = 50;
	config.temp_throttle_c = 80;
	config.temp_off_c = -5;
	config.board_rev = PWM5_BOARD_REV_0_3;
	CHECK(pwm5_config_pack(&config, buf) == PWM5_CONFIG_LEN, "config length");
	CHECK(pwm5_config_unpack(buf, PWM5_CONFIG_LEN, &config2) && config2.trail_mask == config.trail_mask &&
		      config2.phase_gb == config.phase_gb && config2.phase_w2 == config.phase_w2 &&
		      config2.min_pulse_ns == config.min_pulse_ns && config2.trip_channel_ma == config.trip_channel_ma &&
		      config2.trip_total_ma == config.trip_total_ma && config2.trip_ms == config.trip_ms &&
		      config2.temp_throttle_c == config.temp_throttle_c && config2.temp_off_c == config.temp_off_c &&
		      config2.board_rev == config.board_rev,
	      "config");

	const struct pwm5_status status = { { 1, 2, 3, 4, 65535 }, 24000, { -123, 456, PWM5_TEMP_NONE }, 0x0581, { 5, 6, 7, 8, 9 }, 30000 };
	struct pwm5_status status2;

	CHECK(pwm5_status_pack(&status, buf) == PWM5_STATUS_LEN, "status length");
	CHECK(pwm5_status_unpack(buf, PWM5_STATUS_LEN, &status2) && memcmp(&status, &status2, sizeof(status)) == 0,
	      "status");
	CHECK(PWM5_STATUS_LEN <= PWM5_MAX_PAYLOAD, "largest message fits");
}

/* ------------------------------------------------------------ generator */

struct GenRun {
	double mean_ticks[PWM5_CHANNELS];
	int min_nonzero[PWM5_CHANNELS];
	int max[PWM5_CHANNELS];
};

GenRun Run(struct pwm5_gen &gen, int periods)
{
	GenRun r;
	double sum[PWM5_CHANNELS] = {};

	for (int i = 0; i < PWM5_CHANNELS; i++) {
		r.min_nonzero[i] = PWM5_PERIOD_TICKS + 1;
		r.max[i] = 0;
	}
	for (int p = 0; p < periods; p++) {
		uint16_t t[PWM5_CHANNELS];

		pwm5_gen_step(&gen, t);
		for (int i = 0; i < PWM5_CHANNELS; i++) {
			sum[i] += t[i];
			r.max[i] = std::max<int>(r.max[i], t[i]);
			if (t[i] > 0) {
				r.min_nonzero[i] = std::min<int>(r.min_nonzero[i], t[i]);
			}
		}
	}
	for (int i = 0; i < PWM5_CHANNELS; i++) {
		r.mean_ticks[i] = sum[i] / periods;
	}
	return r;
}

void TestDutyConversion()
{
	CHECK(pwm5_duty_to_q(0, 32768) == 0, "zero");
	CHECK(pwm5_duty_to_q(65535, 32768) == PWM5_Q_FULL, "full scale is the whole period");
	CHECK(pwm5_duty_to_q(65535, 16384) < PWM5_Q_FULL / 2 + 65536 && pwm5_duty_to_q(65535, 16384) > PWM5_Q_FULL / 2 - 65536,
	      "half scale");
	CHECK(pwm5_duty_to_q(65535, 0) == 0, "zero scale");

	uint32_t prev = 0;
	bool monotonic = true;

	for (uint32_t d = 1; d <= 65535; d++) {
		const uint32_t q = pwm5_duty_to_q(static_cast<uint16_t>(d), 32768);

		monotonic &= q > prev;
		prev = q;
	}
	CHECK(monotonic, "every duty step is a distinct, larger on-time");
	CHECK(pwm5_q_to_duty(pwm5_duty_to_q(40000, 32768)) >= 39999 && pwm5_q_to_duty(pwm5_duty_to_q(40000, 32768)) <= 40000,
	      "q back to duty");
	CHECK(pwm5_q_to_duty(PWM5_Q_FULL) == 65535, "full back to duty");

	CHECK(pwm5_ns_to_ticks(250) == 12, "250 ns is 12 ticks, got %u", pwm5_ns_to_ticks(250));
	CHECK(pwm5_ns_to_ticks(0) == 1, "at least one tick");
	CHECK(pwm5_ns_to_ticks(60000) == PWM5_PERIOD_TICKS / 10, "capped at a tenth of the period");
}

void TestGeneratorAverage()
{
	/* The average on-time over a few thousand periods is the requested
	 * duty to within a hair, at every level: this is what gives the
	 * 1920-step timer its fine resolution. */
	const uint16_t duties[][PWM5_CHANNELS] = {
		{ 0, 1, 2, 3, 5 },	   { 7, 16, 40, 100, 250 },	   { 400, 409, 410, 420, 1000 },
		{ 4096, 20000, 32767, 32768, 50000 }, { 65000, 65500, 65533, 65534, 65535 },
	};
	const int periods = 1 << 16;
	double worst = 0;
	bool pulses_ok = true;

	for (const auto &set : duties) {
		struct pwm5_gen gen;
		uint32_t target[PWM5_CHANNELS];

		pwm5_gen_init(&gen, 250);
		for (int i = 0; i < PWM5_CHANNELS; i++) {
			target[i] = pwm5_duty_to_q(set[i], 32768);
		}
		pwm5_gen_set(&gen, target, 0);

		const GenRun r = Run(gen, periods);

		for (int i = 0; i < PWM5_CHANNELS; i++) {
			const double want = target[i] / 65536.0;

			worst = std::max(worst, std::fabs(r.mean_ticks[i] - want));
			/* No pulse shorter than the minimum, none longer than the period. */
			pulses_ok &= r.min_nonzero[i] >= gen.min_ticks && r.max[i] <= PWM5_PERIOD_TICKS;
			if (set[i] == 0) {
				pulses_ok &= r.max[i] == 0;
			}
			if (set[i] == 65535) {
				pulses_ok &= r.min_nonzero[i] == PWM5_PERIOD_TICKS;
			}
		}
	}
	/* Within one minimum pulse over the whole run. */
	CHECK(worst <= 12.0 / periods + 1e-9, "average on-time error %.6f ticks", worst);
	CHECK(pulses_ok, "pulse widths stay within [minimum, period]");
}

void TestGeneratorDitherRate()
{
	/* Above the minimum pulse, the dither alternates between two adjacent
	 * widths and repeats within 2^16 periods at most; in practice the
	 * pattern for a typical duty averages out within a few periods. Check
	 * that any 64-period window (2.6 ms) is within a tick of the mean. */
	struct pwm5_gen gen;
	uint32_t target[PWM5_CHANNELS];

	pwm5_gen_init(&gen, 250);
	for (int i = 0; i < PWM5_CHANNELS; i++) {
		target[i] = pwm5_duty_to_q(static_cast<uint16_t>(3000 + 1111 * i), 32768);
	}
	pwm5_gen_set(&gen, target, 0);

	double worst = 0;

	for (int window = 0; window < 200; window++) {
		const GenRun r = Run(gen, 64);

		for (int i = 0; i < PWM5_CHANNELS; i++) {
			worst = std::max(worst, std::fabs(r.mean_ticks[i] - target[i] / 65536.0));
			CHECK(r.max[i] - r.min_nonzero[i] <= 1, "dither uses two adjacent widths");
		}
	}
	CHECK(worst <= 1.0 / 64 + 1e-9, "64-period windows are within 1/64 tick: worst %.5f", worst);
}

void TestGeneratorRamp()
{
	struct pwm5_gen gen;
	uint32_t target[PWM5_CHANNELS] = {};

	pwm5_gen_init(&gen, 250);
	target[0] = pwm5_duty_to_q(60000, 32768);
	target[1] = pwm5_duty_to_q(100, 32768);
	pwm5_gen_set(&gen, target, 250);

	uint32_t prev = 0;
	bool monotonic = true;
	double max_step = 0;

	for (int p = 0; p < 250; p++) {
		uint16_t t[PWM5_CHANNELS];

		pwm5_gen_step(&gen, t);
		monotonic &= gen.ch[0].pos >= prev;
		max_step = std::max(max_step, (gen.ch[0].pos - prev) / 65536.0);
		prev = gen.ch[0].pos;
	}
	CHECK(monotonic, "ramp is monotonic");
	CHECK(gen.ch[0].pos == target[0] && gen.ch[1].pos == target[1], "ramp ends exactly on the target");
	CHECK(gen.ch[0].ramp_left == 0 && gen.ch[1].ramp_left == 0, "ramp finished");

	/* Another light's frame (same target for this channel) arriving
	 * mid-ramp doesn't restart or stretch this channel's ramp. */
	{
		struct pwm5_gen two;
		uint32_t a[PWM5_CHANNELS] = {};
		uint16_t ticks[PWM5_CHANNELS];

		pwm5_gen_init(&two, 250);
		a[0] = pwm5_duty_to_q(40000, 32768);
		pwm5_gen_set(&two, a, 250);
		for (int p = 0; p < 125; p++) {
			pwm5_gen_step(&two, ticks);
		}
		a[3] = pwm5_duty_to_q(20000, 32768);
		pwm5_gen_set(&two, a, 250);
		for (int p = 0; p < 125; p++) {
			pwm5_gen_step(&two, ticks);
		}
		CHECK(two.ch[0].pos == a[0], "first channel arrives on time");
		CHECK(two.ch[3].pos > a[3] / 2 - a[3] / 50 && two.ch[3].pos < a[3] / 2 + a[3] / 50,
		      "second channel is half way");
	}
	CHECK(max_step < target[0] / 65536.0 / 250 * 1.05 + 1, "ramp steps are even: largest %.2f ticks", max_step);

	/* A new target mid-ramp starts from where the output is. */
	uint32_t down[PWM5_CHANNELS] = {};

	pwm5_gen_set(&gen, down, 100);

	uint16_t t[PWM5_CHANNELS];

	pwm5_gen_step(&gen, t);
	CHECK(gen.ch[0].pos < target[0] && gen.ch[0].pos > target[0] - target[0] / 50, "continues from the current output");
	for (int p = 0; p < 99; p++) {
		pwm5_gen_step(&gen, t);
	}
	CHECK(gen.ch[0].pos == 0 && t[0] == 0, "reaches zero and is off");

	/* Targets above full scale are clamped. */
	uint32_t over[PWM5_CHANNELS] = { 0xffffffff, 0, 0, 0, 0 };

	pwm5_gen_set(&gen, over, 0);
	pwm5_gen_step(&gen, t);
	CHECK(t[0] == PWM5_PERIOD_TICKS, "clamped to the period");
}

/* ----------------------------------------------------------- measurement */

void TestConversions()
{
	bool fault;

	/* 1 A through 10 mOhm x 23 = 0.23 V = 285 counts. */
	const uint8_t r1 = PWM5_BOARD_REV_0_1;
	const uint8_t r3 = PWM5_BOARD_REV_0_3;

	CHECK(std::abs(pwm5_counts_to_ma(285, r1) - 1000) <= 4, "1 A: %u mA", pwm5_counts_to_ma(285, r1));
	CHECK(std::abs(pwm5_counts_to_ma(2854, r1) - 10000) <= 10, "10 A: %u mA", pwm5_counts_to_ma(2854, r1));
	/* 24 V / 11 = 2.182 V = 2707 counts. */
	CHECK(std::abs(pwm5_counts_to_vin_mv(2707, r1) - 24000) <= 20, "24 V: %u mV", pwm5_counts_to_vin_mv(2707, r1));
	CHECK(pwm5_ntc_count(r1) == 1 && pwm5_ntc_count(r3) == 3 && pwm5_ntc_count(0) == 1, "thermistor counts");

	/* Rev 0.3: 0.2 V/A, so 1 A is 248 counts and full scale is 16.5 A. */
	CHECK(std::abs(pwm5_counts_to_ma(248, r3) - 1000) <= 4, "rev 0.3 1 A: %u mA", pwm5_counts_to_ma(248, r3));
	CHECK(std::abs(pwm5_counts_to_ma(4095, r3) - 16500) <= 5, "rev 0.3 full scale: %u mA", pwm5_counts_to_ma(4095, r3));
	/* The hardware trip's 2.27 V is 11.3 A. */
	CHECK(std::abs(pwm5_counts_to_ma(2817, r3) - 11350) <= 10, "rev 0.3 trip level: %u mA", pwm5_counts_to_ma(2817, r3));
	/* 24 V / 19 = 1.263 V = 1567 counts; the ADC tops out at 62.7 V. */
	CHECK(std::abs(pwm5_counts_to_vin_mv(1567, r3) - 24000) <= 20, "rev 0.3 24 V: %u mV",
	      pwm5_counts_to_vin_mv(1567, r3));
	CHECK(pwm5_counts_to_vin_mv(4095, r3) == 62700, "rev 0.3 top of range: %u", pwm5_counts_to_vin_mv(4095, r3));
	CHECK(std::abs(pwm5_counts_to_temp_dc(2048, &fault) - 250) <= 5 && !fault, "25 C at mid-scale: %d",
	      pwm5_counts_to_temp_dc(2048, &fault));
	CHECK(std::abs(pwm5_counts_to_temp_dc(3633, &fault) - 800) <= 2, "80 C");
	CHECK(pwm5_counts_to_temp_dc(1500, &fault) < pwm5_counts_to_temp_dc(1600, &fault), "monotonic");
	pwm5_counts_to_temp_dc(0, &fault);
	CHECK(fault, "open thermistor is a fault");
	pwm5_counts_to_temp_dc(4095, &fault);
	CHECK(fault, "shorted thermistor is a fault");
}

struct pwm5_samples Samples(uint16_t current, uint16_t ntc)
{
	struct pwm5_samples s = {};

	for (uint16_t &c : s.current) {
		c = current;
	}
	s.vin = 2707;
	for (uint16_t &n : s.ntc) {
		n = ntc;
	}
	return s;
}

void TestProtection()
{
	struct pwm5_config cfg;
	struct pwm5_protect p;
	struct pwm5_status st;

	pwm5_config_default(&cfg);
	CHECK(cfg.trip_channel_ma == 0 && cfg.trip_total_ma == 0, "trips are off by default");
	cfg.trip_channel_ma = 5000;
	cfg.trip_total_ma = 12000;
	cfg.trip_ms = 20;
	pwm5_protect_init(&p, &cfg);

	/* Amplifier offset while everything is off is learnt as zero. */
	struct pwm5_samples s = Samples(40, 2048);

	for (int ms = 0; ms < 1000; ms++) {
		pwm5_protect_tick(&p, &s, true);
	}
	pwm5_protect_status(&p, &st);
	CHECK(st.current_ma[0] <= 10, "offset removed: %u mA", st.current_ma[0]);
	CHECK(pwm5_protect_scale(&p) == 32768 && p.faults == 0, "no faults");
	CHECK(std::abs(st.vin_mv - 24000) < 50, "input voltage %u", st.vin_mv);

	/* 1 A on every channel: reported, no trip. */
	s = Samples(40 + 285, 2048);
	for (int ms = 0; ms < 200; ms++) {
		pwm5_protect_tick(&p, &s, false);
	}
	pwm5_protect_status(&p, &st);
	CHECK(std::abs(st.current_ma[2] - 1000) < 30, "1 A reads %u mA", st.current_ma[2]);
	CHECK(p.faults == 0, "no trip at 1 A");

	/* 7 A on one channel: trips after the delay, and latches. */
	s.current[3] = 40 + 1998;
	for (int ms = 0; ms < 12; ms++) {
		pwm5_protect_tick(&p, &s, false);
	}
	CHECK(p.faults == 0, "a short spike doesn't trip");
	for (int ms = 0; ms < 60; ms++) {
		pwm5_protect_tick(&p, &s, false);
	}
	CHECK(p.faults == PWM5_FAULT_OVERCURRENT(3), "channel 3 tripped: 0x%04x", p.faults);
	CHECK(pwm5_protect_scale(&p) == 0, "outputs off while latched");
	s = Samples(40, 2048);
	for (int ms = 0; ms < 100; ms++) {
		pwm5_protect_tick(&p, &s, true);
	}
	CHECK(p.faults == PWM5_FAULT_OVERCURRENT(3), "stays latched");
	pwm5_protect_clear(&p);
	CHECK(p.faults == 0 && pwm5_protect_scale(&p) == 32768, "cleared");

	/* Total: 3 A on each of five is 15 A. */
	s = Samples(40 + 856, 2048);
	for (int ms = 0; ms < 100; ms++) {
		pwm5_protect_tick(&p, &s, false);
	}
	CHECK(p.faults == PWM5_FAULT_OVERCURRENT_TOTAL, "total tripped: 0x%04x", p.faults);
	pwm5_protect_clear(&p);

	/* Temperature: full below 80 C, scaling down to zero at 100 C. */
	s = Samples(40, 3745); /* 90 C */
	for (int ms = 0; ms < 2000; ms++) {
		pwm5_protect_tick(&p, &s, true);
	}
	CHECK(std::abs(pwm5_protect_scale(&p) - 16384) < 700, "half output at 90 C: %u", pwm5_protect_scale(&p));
	CHECK((p.faults & PWM5_FAULT_THROTTLED) && !(p.faults & PWM5_FAULT_LATCHED_MASK), "throttled, not latched");
	s = Samples(40, 3850); /* > 100 C */
	for (int ms = 0; ms < 2000; ms++) {
		pwm5_protect_tick(&p, &s, true);
	}
	CHECK(pwm5_protect_scale(&p) == 0 && (p.faults & PWM5_FAULT_OVERTEMP), "off and latched above 100 C");
	s = Samples(40, 2048);
	for (int ms = 0; ms < 2000; ms++) {
		pwm5_protect_tick(&p, &s, true);
	}
	CHECK(pwm5_protect_scale(&p) == 0, "stays off after cooling until cleared");
	pwm5_protect_clear(&p);
	CHECK(pwm5_protect_scale(&p) == 32768, "cleared once cool");

	/* A missing thermistor doesn't shut the light down, but is reported. */
	s = Samples(40, 0);
	for (int ms = 0; ms < 2000; ms++) {
		pwm5_protect_tick(&p, &s, true);
	}
	CHECK(pwm5_protect_scale(&p) == 32768 && (p.faults & PWM5_FAULT_NTC), "open thermistor: 0x%04x", p.faults);

	/* A hostile configuration is made safe. */
	struct pwm5_config bad = {};

	bad.trail_mask = 0xff;
	bad.min_pulse_ns = 65535;
	bad.temp_throttle_c = 127;
	bad.temp_off_c = -128;
	pwm5_config_sanitize(&bad);
	CHECK(bad.trail_mask == 0x1f && bad.min_pulse_ns <= 4000 && bad.temp_throttle_c <= 100 &&
		      bad.temp_off_c > bad.temp_throttle_c && bad.temp_off_c <= 110 && bad.trip_ms >= 1,
	      "configuration sanitized");
}

/* Rev 0.3: other scales, three thermistors, the hardware trip. */
void TestProtectionRev03()
{
	struct pwm5_config cfg;
	struct pwm5_protect p;
	struct pwm5_status st;

	pwm5_config_default(&cfg);
	CHECK(cfg.board_rev == PWM5_BOARD_REV_0_1, "rev 0.1 until told otherwise");
	cfg.board_rev = PWM5_BOARD_REV_0_3;
	cfg.trip_channel_ma = 10000;
	cfg.trip_total_ma = 12000;
	pwm5_config_sanitize(&cfg);
	CHECK(cfg.board_rev == PWM5_BOARD_REV_0_3, "rev 0.3 accepted");
	pwm5_protect_init(&p, &cfg);

	/* 5 A on one output at 0.2 V/A is 1241 counts; 24 V in is 1567. */
	struct pwm5_samples s = Samples(0, 2048);

	s.vin = 1567;
	for (int ms = 0; ms < 500; ms++) {
		pwm5_protect_tick(&p, &s, true);
	}
	s.current[0] = 1241;
	for (int ms = 0; ms < 200; ms++) {
		pwm5_protect_tick(&p, &s, false);
	}
	pwm5_protect_status(&p, &st);
	CHECK(std::abs(st.current_ma[0] - 5000) < 30, "5 A reads %u mA", st.current_ma[0]);
	CHECK(st.current_ma[1] == 0, "idle output reads %u mA", st.current_ma[1]);
	CHECK(std::abs(st.vin_mv - 24000) < 50, "input voltage %u", st.vin_mv);
	CHECK(st.temp_dc[0] != PWM5_TEMP_NONE && st.temp_dc[1] != PWM5_TEMP_NONE && st.temp_dc[2] != PWM5_TEMP_NONE,
	      "three thermistors reported");
	CHECK(p.faults == 0, "no faults at 5 A: 0x%04x", p.faults);

	/* The same counts on a rev 0.1 configuration read 4.35 A and one thermistor. */
	{
		struct pwm5_config cfg1;
		struct pwm5_protect p1;
		struct pwm5_status st1;

		pwm5_config_default(&cfg1);
		pwm5_protect_init(&p1, &cfg1);
		for (int ms = 0; ms < 200; ms++) {
			pwm5_protect_tick(&p1, &s, false);
		}
		pwm5_protect_status(&p1, &st1);
		CHECK(std::abs(st1.current_ma[0] - 4348) < 30, "rev 0.1 scale: %u mA", st1.current_ma[0]);
		CHECK(st1.temp_dc[0] != PWM5_TEMP_NONE && st1.temp_dc[1] == PWM5_TEMP_NONE &&
			      st1.temp_dc[2] == PWM5_TEMP_NONE,
		      "rev 0.1 has one thermistor");
		/* The hardware trip input is never raised on rev 0.1, and extra
		 * thermistor readings are ignored there. */
		s.ntc[1] = 3900;
		s.ntc[2] = 0;
		for (int ms = 0; ms < 2000; ms++) {
			pwm5_protect_tick(&p1, &s, false);
		}
		CHECK(p1.faults == 0 && pwm5_protect_scale(&p1) == 32768, "rev 0.1 ignores ADC7/ADC8: 0x%04x", p1.faults);
		s.ntc[1] = s.ntc[2] = 2048;
	}

	/* The hottest thermistor throttles: only the third is at 90 C. */
	s.ntc[2] = 3745;
	for (int ms = 0; ms < 2000; ms++) {
		pwm5_protect_tick(&p, &s, false);
	}
	pwm5_protect_status(&p, &st);
	CHECK(std::abs(pwm5_protect_scale(&p) - 16384) < 700, "half output with one hot spot: %u", pwm5_protect_scale(&p));
	CHECK(std::abs(st.temp_dc[2] - 900) < 10 && std::abs(st.temp_dc[0] - 250) < 10, "each reported: %d %d",
	      st.temp_dc[0], st.temp_dc[2]);

	/* One open thermistor is reported, and the others still protect. */
	s.ntc[0] = 0;
	for (int ms = 0; ms < 2000; ms++) {
		pwm5_protect_tick(&p, &s, false);
	}
	CHECK((p.faults & PWM5_FAULT_NTC) && std::abs(pwm5_protect_scale(&p) - 16384) < 700,
	      "open thermistor reported, throttling continues: 0x%04x %u", p.faults, pwm5_protect_scale(&p));
	s.ntc[0] = s.ntc[2] = 2048;
	for (int ms = 0; ms < 2000; ms++) {
		pwm5_protect_tick(&p, &s, false);
	}
	CHECK(p.faults == 0 && pwm5_protect_scale(&p) == 32768, "back to normal");

	/* The hardware trip latches a fault and holds the outputs at zero
	 * until cleared, even after DRIVE_OK is high again. */
	s.hw_trip = true;
	pwm5_protect_tick(&p, &s, false);
	CHECK(p.faults == PWM5_FAULT_HW_TRIP && pwm5_protect_scale(&p) == 0, "hardware trip: 0x%04x", p.faults);
	s.hw_trip = false;
	for (int ms = 0; ms < 100; ms++) {
		pwm5_protect_tick(&p, &s, true);
	}
	CHECK(p.faults == PWM5_FAULT_HW_TRIP && pwm5_protect_scale(&p) == 0, "stays latched");
	pwm5_protect_clear(&p);
	CHECK(p.faults == 0 && pwm5_protect_scale(&p) == 32768, "cleared");

	/* The software trip sits below the hardware one: 10.5 A average. */
	s.current[0] = 2606;
	for (int ms = 0; ms < 100; ms++) {
		pwm5_protect_tick(&p, &s, false);
	}
	CHECK(p.faults == PWM5_FAULT_OVERCURRENT(0), "software trip at 10.5 A: 0x%04x", p.faults);

	/* An unknown revision falls back to rev 0.1. */
	cfg.board_rev = 7;
	pwm5_config_sanitize(&cfg);
	CHECK(cfg.board_rev == PWM5_BOARD_REV_0_1, "unknown revision is rev 0.1");
}

/* --------------------------------------------------------------- limiter */

struct pwm5_limit_config Loads(float r, float g, float b, float w1, float w2)
{
	struct pwm5_limit_config cfg = {};

	cfg.load_ma[0] = r;
	cfg.load_ma[1] = g;
	cfg.load_ma[2] = b;
	cfg.load_ma[3] = w1;
	cfg.load_ma[4] = w2;
	return cfg;
}

void TestRipple()
{
	/* One channel: I x sqrt(d (1 - d)), worst at 50 %. */
	struct pwm5_limit_config one = Loads(10000, 0, 0, 0, 0);
	const float half[PWM5_CHANNELS] = { 0.5f, 0, 0, 0, 0 };
	const float quarter[PWM5_CHANNELS] = { 0.25f, 0, 0, 0, 0 };
	const float full[PWM5_CHANNELS] = { 1.0f, 0, 0, 0, 0 };

	CHECK(std::fabs(pwm5_ripple_ma(&one, half) - 5000) < 1, "10 A at 50 %%: %f", pwm5_ripple_ma(&one, half));
	CHECK(std::fabs(pwm5_ripple_ma(&one, quarter) - 4330) < 1, "10 A at 25 %%: %f", pwm5_ripple_ma(&one, quarter));
	CHECK(pwm5_ripple_ma(&one, full) < 1, "no ripple at 100 %%");
	CHECK(std::fabs(pwm5_average_ma(&one, quarter) - 2500) < 1, "average");

	/* Two 5 A channels switching together behave like one 10 A channel... */
	struct pwm5_limit_config both = Loads(0, 0, 0, 5000, 5000);
	const float cct_half[PWM5_CHANNELS] = { 0, 0, 0, 0.5f, 0.5f };

	CHECK(std::fabs(pwm5_ripple_ma(&both, cct_half) - 5000) < 1, "in phase: %f", pwm5_ripple_ma(&both, cct_half));

	/* ...but with one trail-aligned they take turns: at 50 % each the sum
	 * is constant, and the worst case over all mixes halves. */
	both.trail[3] = true;
	CHECK(pwm5_ripple_ma(&both, cct_half) < 1, "staggered at 50/50: %f", pwm5_ripple_ma(&both, cct_half));

	float worst_staggered = 0;
	float worst_in_phase = 0;
	struct pwm5_limit_config in_phase = Loads(0, 0, 0, 5000, 5000);

	for (int a = 0; a <= 100; a++) {
		for (int b = 0; b <= 100; b++) {
			const float d[PWM5_CHANNELS] = { 0, 0, 0, a / 100.0f, b / 100.0f };

			worst_staggered = std::max(worst_staggered, pwm5_ripple_ma(&both, d));
			worst_in_phase = std::max(worst_in_phase, pwm5_ripple_ma(&in_phase, d));
		}
	}
	CHECK(std::fabs(worst_in_phase - 5000) < 5, "in phase worst case 5 A: %f", worst_in_phase);
	CHECK(worst_staggered < 3600, "staggered worst case: %f", worst_staggered);

	/* A CCT light keeps cold + warm <= 100 %: then the two never overlap
	 * and the ripple is that of one 5 A channel, 2.5 A at most. */
	float worst_cct = 0;

	for (int a = 0; a <= 100; a++) {
		for (int b = 0; a + b <= 100; b++) {
			const float d[PWM5_CHANNELS] = { 0, 0, 0, a / 100.0f, b / 100.0f };

			worst_cct = std::max(worst_cct, pwm5_ripple_ma(&both, d));
		}
	}
	CHECK(std::fabs(worst_cct - 2500) < 5, "CCT pair worst case 2.5 A: %f", worst_cct);

	/* A timer phase moves a channel within the period. */
	struct pwm5_limit_config phased = Loads(5000, 5000, 0, 0, 0);
	const float rg[PWM5_CHANNELS] = { 0.5f, 0.5f, 0, 0, 0 };

	CHECK(std::fabs(pwm5_ripple_ma(&phased, rg) - 5000) < 1, "same phase");
	phased.phase[1] = 0.5f;
	CHECK(pwm5_ripple_ma(&phased, rg) < 1, "half a period apart: %f", pwm5_ripple_ma(&phased, rg));
	phased.phase[1] = 0.75f;
	CHECK(std::fabs(pwm5_ripple_ma(&phased, rg) - 3536) < 2, "wraps around the period end: %f",
	      pwm5_ripple_ma(&phased, rg));
}

void TestLimiter()
{
	/* Within every limit: untouched. */
	struct pwm5_limit_config cfg = Loads(2000, 2000, 2000, 2000, 2000);

	cfg.max_total_ma = 10000;
	cfg.max_channel_ma = 8000;
	cfg.max_ripple_ma = 0;

	const float all[PWM5_CHANNELS] = { 1, 1, 1, 1, 1 };

	CHECK(pwm5_limit(&cfg, all) == 1.0f, "10 A total at the limit passes");

	/* Total. */
	cfg = Loads(4000, 4000, 4000, 4000, 4000);
	cfg.max_total_ma = 10000;
	CHECK(std::fabs(pwm5_limit(&cfg, all) - 0.5f) < 1e-4f, "20 A scaled to 10 A: %f", pwm5_limit(&cfg, all));

	const float dim[PWM5_CHANNELS] = { 0.4f, 0.4f, 0.4f, 0.4f, 0.4f };

	CHECK(pwm5_limit(&cfg, dim) == 1.0f, "8 A average passes");

	/* One output's RMS current: a 10 A load is held to 8 A RMS, 64 % duty. */
	cfg = Loads(10000, 0, 0, 0, 0);
	cfg.max_channel_ma = 8000;

	const float one[PWM5_CHANNELS] = { 1, 0, 0, 0, 0 };

	CHECK(std::fabs(pwm5_limit(&cfg, one) - 0.64f) < 1e-4f, "10 A load limited to 64 %%: %f", pwm5_limit(&cfg, one));

	/* Ripple: a 6 A channel against 2 A of capacitor rating. The limiter
	 * finds the largest duty below the request that fits. */
	cfg = Loads(6000, 0, 0, 0, 0);
	cfg.max_ripple_ma = 2000;

	const float req[PWM5_CHANNELS] = { 0.5f, 0, 0, 0, 0 };
	const float scale = pwm5_limit(&cfg, req);
	const float limited[PWM5_CHANNELS] = { 0.5f * scale, 0, 0, 0, 0 };

	CHECK(scale < 1.0f && scale > 0.0f, "ripple limits: %f", scale);
	CHECK(pwm5_ripple_ma(&cfg, limited) <= 2000.5f, "result fits: %f", pwm5_ripple_ma(&cfg, limited));
	/* d (1 - d) = 1/9: d = 0.1273. */
	CHECK(std::fabs(0.5f * scale - 0.1273f) < 0.002f, "and is the boundary: duty %f", 0.5f * scale);

	/* The same channel near 100 % has little ripple and is left alone. */
	const float high[PWM5_CHANNELS] = { 0.95f, 0, 0, 0, 0 };

	CHECK(pwm5_limit(&cfg, high) == 1.0f, "95 %% passes: ripple %f", pwm5_ripple_ma(&cfg, high));

	/* Every limit together, over many requests: the result always fits. */
	cfg = Loads(3000, 2500, 2000, 6000, 6000);
	cfg.trail[1] = cfg.trail[3] = true;
	cfg.phase[1] = cfg.phase[2] = 0.5f;
	cfg.max_total_ma = 10000;
	cfg.max_channel_ma = 5000;
	cfg.max_ripple_ma = 3500;

	uint32_t rng = 12345;
	int violations = 0;
	int limited_count = 0;

	for (int n = 0; n < 3000; n++) {
		float d[PWM5_CHANNELS];
		float out[PWM5_CHANNELS];

		for (float &v : d) {
			rng = rng * 1664525u + 1013904223u;
			v = (rng >> 8) / 16777216.0f;
		}

		const float s = pwm5_limit(&cfg, d);

		limited_count += s < 1.0f;
		for (int i = 0; i < PWM5_CHANNELS; i++) {
			out[i] = d[i] * s;
			violations += cfg.load_ma[i] * std::sqrt(out[i]) > cfg.max_channel_ma + 1;
		}
		violations += s < 0.0f || s > 1.0f;
		violations += pwm5_average_ma(&cfg, out) > cfg.max_total_ma + 1;
		violations += pwm5_ripple_ma(&cfg, out) > cfg.max_ripple_ma + 1;
	}
	CHECK(violations == 0, "%d limit violations", violations);
	CHECK(limited_count > 100 && limited_count < 3000, "some requests limited, some not: %d", limited_count);

	/* All limits off. */
	cfg.max_total_ma = cfg.max_channel_ma = cfg.max_ripple_ma = 0;
	CHECK(pwm5_limit(&cfg, all) == 1.0f, "no limits");
}

/* ------------------------------------------------------------ bootloader */

/* An STM32F0 ROM bootloader (AN3155) on the other end of the transport. */
struct FakeRom {
	enum class State { kUnsynced, kIdle, kWriteAddress, kWriteData, kEraseList, kReadAddress, kReadLength };

	static constexpr uint32_t kBase = 0x08000000;
	static constexpr size_t kPage = 1024;
	static constexpr size_t kSize = 64 * 1024;

	State state = State::kUnsynced;
	std::vector<uint8_t> flash = std::vector<uint8_t>(kSize, 0x00);
	std::deque<uint8_t> replies;
	uint32_t address = 0;
	bool silent = false;
	bool read_protected = false;
	bool legacy_erase = false;
	int erased_pages = 0;
	int writes = 0;
	int bad_checksums = 0;

	void Ack() { replies.push_back(0x79); }
	void Nack()
	{
		replies.push_back(0x1f);
		state = State::kIdle;
	}

	static uint8_t Xor(const uint8_t *d, size_t n)
	{
		uint8_t x = 0;

		for (size_t i = 0; i < n; i++) {
			x ^= d[i];
		}
		return x;
	}

	void Write(const uint8_t *d, size_t n)
	{
		if (silent) {
			return;
		}
		switch (state) {
		case State::kUnsynced:
			if (n == 1 && d[0] == 0x7f) {
				Ack();
				state = State::kIdle;
			}
			break;
		case State::kIdle:
			if (n == 1 && d[0] == 0x7f) {
				Nack();
				break;
			}
			if (n != 2 || static_cast<uint8_t>(~d[0]) != d[1]) {
				Nack();
				break;
			}
			Command(d[0]);
			break;
		case State::kWriteAddress:
		case State::kReadAddress:
			if (n != 5 || Xor(d, 4) != d[4]) {
				bad_checksums++;
				Nack();
				break;
			}
			address = static_cast<uint32_t>(d[0]) << 24 | d[1] << 16 | d[2] << 8 | d[3];
			if (address < kBase || address >= kBase + kSize) {
				Nack();
				break;
			}
			Ack();
			state = state == State::kWriteAddress ? State::kWriteData : State::kReadLength;
			break;
		case State::kWriteData: {
			const size_t count = n >= 2 ? static_cast<size_t>(d[0]) + 1 : 0;

			if (n != count + 2 || count % 4 != 0 || Xor(d, n - 1) != d[n - 1] ||
			    address - kBase + count > kSize) {
				bad_checksums++;
				Nack();
				break;
			}
			for (size_t i = 0; i < count; i++) {
				/* Flash programming can only clear bits. */
				flash[address - kBase + i] &= d[1 + i];
			}
			writes++;
			Ack();
			state = State::kIdle;
			break;
		}
		case State::kEraseList: {
			const size_t width = legacy_erase ? 1 : 2;
			const size_t count =
				n >= width ? (legacy_erase ? d[0] : static_cast<size_t>(d[0]) << 8 | d[1]) + 1 : 0;

			if (n != width + count * width + 1 || Xor(d, n - 1) != d[n - 1]) {
				bad_checksums++;
				Nack();
				break;
			}
			for (size_t i = 0; i < count; i++) {
				const uint8_t *e = &d[width + i * width];
				const size_t page = legacy_erase ? e[0] : static_cast<size_t>(e[0]) << 8 | e[1];

				if (page >= kSize / kPage) {
					Nack();
					return;
				}
				std::fill_n(flash.begin() + page * kPage, kPage, 0xff);
				erased_pages++;
			}
			Ack();
			state = State::kIdle;
			break;
		}
		case State::kReadLength:
			if (n != 2 || static_cast<uint8_t>(~d[0]) != d[1]) {
				Nack();
				break;
			}
			Ack();
			for (size_t i = 0; i <= d[0]; i++) {
				replies.push_back(flash[address - kBase + i]);
			}
			state = State::kIdle;
			break;
		}
	}

	void Command(uint8_t cmd)
	{
		switch (cmd) {
		case 0x00: {
			const uint8_t erase = legacy_erase ? 0x43 : 0x44;
			const uint8_t cmds[] = { 0x00, 0x01, 0x02, 0x11, 0x21, 0x31, erase, 0x63, 0x73, 0x82, 0x92 };

			Ack();
			replies.push_back(sizeof(cmds));
			replies.push_back(0x31);
			replies.insert(replies.end(), cmds, cmds + sizeof(cmds));
			Ack();
			break;
		}
		case 0x02:
			Ack();
			replies.push_back(1);
			replies.push_back(0x04);
			replies.push_back(0x40);
			Ack();
			break;
		case 0x31:
			if (read_protected) {
				Nack();
				break;
			}
			Ack();
			state = State::kWriteAddress;
			break;
		case 0x11:
			if (read_protected) {
				Nack();
				break;
			}
			Ack();
			state = State::kReadAddress;
			break;
		case 0x43:
		case 0x44:
			if ((cmd == 0x43) != legacy_erase) {
				Nack();
				break;
			}
			Ack();
			state = State::kEraseList;
			break;
		default:
			Nack();
			break;
		}
	}
};

int RomWrite(void *ctx, const uint8_t *data, size_t len)
{
	static_cast<FakeRom *>(ctx)->Write(data, len);
	return 0;
}

int RomRead(void *ctx, uint8_t *data, size_t len, uint32_t)
{
	FakeRom *rom = static_cast<FakeRom *>(ctx);

	if (rom->replies.size() < len) {
		rom->replies.clear();
		return -ETIMEDOUT;
	}
	for (size_t i = 0; i < len; i++) {
		data[i] = rom->replies.front();
		rom->replies.pop_front();
	}
	return 0;
}

size_t g_progress_calls;

void RomProgress(void *, size_t, size_t)
{
	g_progress_calls++;
}

std::vector<uint8_t> Image(size_t len)
{
	std::vector<uint8_t> image(len);
	uint32_t rng = 99;

	for (uint8_t &b : image) {
		rng = rng * 1664525u + 1013904223u;
		b = static_cast<uint8_t>(rng >> 24);
	}
	return image;
}

void TestBootloader()
{
	for (int legacy = 0; legacy < 2; legacy++) {
		/* An image that ends mid-page and mid-word. */
		const std::vector<uint8_t> image = Image(16588 + 1);
		FakeRom rom;
		struct stm32bl_info info = {};
		const struct stm32bl_io io = { RomWrite, RomRead, RomProgress, &rom };

		rom.legacy_erase = legacy;
		g_progress_calls = 0;

		CHECK(stm32bl_sync(&io) == 0, "sync");
		CHECK(stm32bl_sync(&io) == 0, "a second sync (NACK) is fine too");

		const int err = stm32bl_program(&io, FakeRom::kBase, FakeRom::kPage, image.data(), image.size(), &info);

		CHECK(err == 0, "program: %d", err);
		CHECK(info.product_id == 0x440 && info.version == 0x31, "product 0x%03x, version 0x%02x", info.product_id,
		      info.version);
		CHECK(info.erase_cmd == (legacy ? 0x43 : 0x44), "erase command 0x%02x", info.erase_cmd);
		CHECK(memcmp(rom.flash.data(), image.data(), image.size()) == 0, "flash holds the image");
		CHECK(rom.erased_pages == 17, "17 pages erased, got %d", rom.erased_pages);
		CHECK(rom.flash[17 * FakeRom::kPage] == 0x00, "the page after the image is untouched");
		CHECK(rom.flash[image.size()] == 0xff && rom.flash[image.size() + 2] == 0xff, "padding is erased flash");
		CHECK(rom.bad_checksums == 0, "no checksum errors");
		CHECK(rom.writes == 65 && g_progress_calls == 65, "65 blocks: %d, %zu", rom.writes, g_progress_calls);
		CHECK(rom.replies.empty(), "no stray replies");

		/* Reading back. */
		uint8_t back[STM32BL_BLOCK];

		CHECK(stm32bl_read(&io, FakeRom::kBase + 1024, back, sizeof(back)) == 0 &&
			      memcmp(back, image.data() + 1024, sizeof(back)) == 0,
		      "read back");
	}

	/* Read protection: the bootloader refuses, and the client says so. */
	{
		FakeRom rom;
		struct stm32bl_info info = {};
		const struct stm32bl_io io = { RomWrite, RomRead, nullptr, &rom };
		const std::vector<uint8_t> image = Image(2000);

		rom.read_protected = true;
		CHECK(stm32bl_sync(&io) == 0, "sync");
		CHECK(stm32bl_program(&io, FakeRom::kBase, FakeRom::kPage, image.data(), image.size(), &info) == -EIO,
		      "refused write is -EIO");
	}

	/* Nothing there. */
	{
		FakeRom rom;
		struct stm32bl_info info = {};
		const struct stm32bl_io io = { RomWrite, RomRead, nullptr, &rom };
		const std::vector<uint8_t> image = Image(2000);

		rom.silent = true;
		CHECK(stm32bl_sync(&io) == -ETIMEDOUT, "no answer to sync");
		CHECK(stm32bl_program(&io, FakeRom::kBase, FakeRom::kPage, image.data(), image.size(), &info) ==
			      -ETIMEDOUT,
		      "no answer to program");
	}

	/* Arguments. */
	{
		FakeRom rom;
		const struct stm32bl_io io = { RomWrite, RomRead, nullptr, &rom };
		uint8_t byte = 0;
		struct stm32bl_info info = {};

		CHECK(stm32bl_write(&io, FakeRom::kBase, &byte, 0) == -EINVAL, "empty write");
		CHECK(stm32bl_write(&io, FakeRom::kBase, &byte, STM32BL_BLOCK + 1) == -EINVAL, "oversized write");
		CHECK(stm32bl_program(&io, FakeRom::kBase, FakeRom::kPage, &byte, 0, &info) == -EINVAL, "empty image");
	}
}

} // namespace

int main()
{
	TestChecksums();
	TestFrames();
	TestReceiver();
	TestMessages();
	TestDutyConversion();
	TestGeneratorAverage();
	TestGeneratorDitherRate();
	TestGeneratorRamp();
	TestConversions();
	TestProtection();
	TestProtectionRev03();
	TestRipple();
	TestLimiter();
	TestBootloader();

	std::printf("%d checks, %d failures\n", g_checks, g_failures);
	return g_failures ? 1 : 0;
}
