/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * PWM5 controller coprocessor (STM32F030C8T6).
 *
 * Generates the five LED PWM outputs at 25 kHz, measures the channel
 * currents, input voltage and board temperature, and takes its duties from
 * the XIAO over USART1 (see zephome/pwm5_proto.h). It holds the last output
 * on its own: the XIAO can reboot, update or be unplugged and the light
 * stays as it was.
 *
 *   R   PA8   TIM1_CH1      current PA0 (ADC0)
 *   G   PB14  TIM15_CH1     current PA1
 *   B   PB15  TIM15_CH2     current PA2
 *   W1  PA11  TIM1_CH4      current PA3
 *   W2  PB4   TIM3_CH1      current PA4
 *   V_IN PA5, NTC PA6, status LED PB5, USART1 PA9 (TX) / PA10 (RX)
 *
 * One image serves every board revision; the host's configuration says
 * which one this is (pwm5_config.board_rev), and until it does the firmware
 * touches only what rev 0.1 has. Rev 0.3 adds:
 *
 *   PA7 (ADC7), PB0 (ADC8)  two more NTCs
 *   PB1  DRIVE_OK, input: low while the hardware overcurrent trip holds
 *        the gate drivers off. Never driven high.
 *   PB2  FAULT_RST, output, idle high: a low pulse clears the latched trip
 *
 * The three timers run from the same 48 MHz clock with the same period, so
 * they never drift, and each starts its period at its own point of the
 * 40 us frame. A channel is either lead-aligned (on from its timer's period
 * start) or trail-aligned (on until the period end). Spreading the channels
 * this way keeps their on-times apart, so the input capacitors carry less
 * ripple current than with every channel switching on together. The host
 * picks the layout (pwm5_config).
 *
 * Zephyr provides start-up, the clock tree, the kernel tick and the UART;
 * timers, ADC and watchdog are programmed directly, since the PWM scheme
 * needs register-level control anyway.
 */

#include "core.h"

#include <zephome/pwm5_proto.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/irq.h>
#include <zephyr/kernel.h>
#include <zephyr/linker/section_tags.h>

#include <soc.h>

#include <string.h>

#define PWM_IRQ TIM1_BRK_UP_TRG_COM_IRQn
#define FLASH_BASE_ADDR DT_REG_ADDR(DT_CHOSEN(zephyr_flash))
#define FLASH_SIZE_BYTES DT_REG_SIZE(DT_CHOSEN(zephyr_flash))

/* ADC inputs. The second and third NTC exist on rev 0.3 only. */
#define ADC_VIN 5
static const uint8_t adc_ntc[PWM5_MAX_NTCS] = { 6, 7, 8 };

/* Rev 0.3 pins on port B. */
#define PIN_DRIVE_OK 1
#define PIN_FAULT_RST 2
/* After a FAULT_RST pulse DRIVE_OK rises through its pull-up: don't read it
 * as a new trip for this long. */
#define TRIP_HOLDOFF_MS 5

static const struct device *const uart = DEVICE_DT_GET(DT_NODELABEL(usart1));

/* ----------------------------------------------------------------- state */

static struct pwm5_gen gen;
static struct pwm5_protect protect;
/* Outputs with trail alignment; read by the PWM interrupt. */
static uint8_t trail_mask;

/* What the host asked for, before the thermal scale. */
static uint16_t requested[PWM5_CHANNELS];
static uint16_t applied_scale = 32768;
static bool configured;
static bool restored;
static uint8_t reset_cause;
/* The revision whose pins are set up (rev 0.1: none). */
static uint8_t board_rev = PWM5_BOARD_REV_0_1;
static uint8_t trip_holdoff_ms;

/* Survives watchdog and software resets (not cleared at boot), so the
 * light carries on after the firmware restarts itself. */
struct retained {
	uint32_t magic;
	struct pwm5_config cfg;
	uint16_t duty[PWM5_CHANNELS];
	/* Latched faults and the learnt zero offsets: a restart must not
	 * switch a tripped output back on, or read every current high. */
	uint16_t faults;
	uint32_t zero_f[PWM5_CHANNELS];
	uint8_t configured;
	uint16_t crc;
};
#define RETAINED_MAGIC 0x50574d35 /* "PWM5" */
static __noinit struct retained retained;

/* UART receive: the interrupt collects one frame and hands it over. */
static struct pwm5_rx rx;
static uint8_t frame[PWM5_MAX_ENCODED];
static uint8_t frame_len;
static K_SEM_DEFINE(frame_sem, 0, 1);

/* ------------------------------------------------------------------- PWM */

ISR_DIRECT_DECLARE(pwm_isr)
{
	uint16_t t[PWM5_CHANNELS];
	const uint8_t trail = trail_mask;

	TIM1->SR = ~TIM_SR_UIF;
	pwm5_gen_step(&gen, t);

	/* Compare registers are preloaded: these take effect at each timer's
	 * next period start. Lead: on while the counter is below the value.
	 * Trail: on from the value to the period end. */
	TIM1->CCR1 = (trail & BIT(0)) ? PWM5_PERIOD_TICKS - t[0] : t[0];
	TIM15->CCR1 = (trail & BIT(1)) ? PWM5_PERIOD_TICKS - t[1] : t[1];
	TIM15->CCR2 = (trail & BIT(2)) ? PWM5_PERIOD_TICKS - t[2] : t[2];
	TIM1->CCR4 = (trail & BIT(3)) ? PWM5_PERIOD_TICKS - t[3] : t[3];
	TIM3->CCR1 = (trail & BIT(4)) ? PWM5_PERIOD_TICKS - t[4] : t[4];
	return 0;
}

/* PWM mode 1 (lead) or 2 (trail), with the compare register preloaded. */
static uint32_t oc_mode(const struct pwm5_config *cfg, int ch)
{
	return ((cfg->trail_mask & BIT(ch)) ? 7u : 6u) << 4 | BIT(3);
}

static uint32_t phase_to_cnt(uint16_t phase)
{
	const uint32_t ticks = ((uint32_t)phase * PWM5_PERIOD_TICKS) >> 16;

	/* The timer's period starts `ticks` after TIM1's. */
	return (PWM5_PERIOD_TICKS - ticks) % PWM5_PERIOD_TICKS;
}

/* (Re)starts the three timers with the layout in cfg. The outputs keep
 * their duties; the running pattern is interrupted for a few microseconds. */
static void timers_configure(const struct pwm5_config *cfg)
{
	irq_disable(PWM_IRQ);

	TIM1->CR1 = 0;
	TIM15->CR1 = 0;
	TIM3->CR1 = 0;

	trail_mask = cfg->trail_mask;

	TIM_TypeDef *const timers[] = { TIM1, TIM15, TIM3 };

	for (size_t i = 0; i < ARRAY_SIZE(timers); i++) {
		timers[i]->PSC = 0;
		timers[i]->ARR = PWM5_PERIOD_TICKS - 1;
	}

	TIM1->CCMR1 = oc_mode(cfg, 0);
	TIM1->CCMR2 = oc_mode(cfg, 3) << 8;
	TIM1->CCER = TIM_CCER_CC1E | TIM_CCER_CC4E;
	TIM1->BDTR = TIM_BDTR_MOE;

	TIM15->CCMR1 = oc_mode(cfg, 1) | oc_mode(cfg, 2) << 8;
	TIM15->CCER = TIM_CCER_CC1E | TIM_CCER_CC2E;
	TIM15->BDTR = TIM_BDTR_MOE;

	TIM3->CCMR1 = oc_mode(cfg, 4);
	TIM3->CCER = TIM_CCER_CC1E;

	/* Load the compare values for the new alignment now, so no period runs
	 * with a stale value under a new mode. */
	for (int ch = 0; ch < PWM5_CHANNELS; ch++) {
		const uint16_t ticks = (uint16_t)(gen.ch[ch].pos >> 16);
		const uint16_t ccr = (trail_mask & BIT(ch)) ? PWM5_PERIOD_TICKS - ticks : ticks;

		switch (ch) {
		case 0:
			TIM1->CCR1 = ccr;
			break;
		case 1:
			TIM15->CCR1 = ccr;
			break;
		case 2:
			TIM15->CCR2 = ccr;
			break;
		case 3:
			TIM1->CCR4 = ccr;
			break;
		default:
			TIM3->CCR1 = ccr;
			break;
		}
	}
	for (size_t i = 0; i < ARRAY_SIZE(timers); i++) {
		timers[i]->CR1 = TIM_CR1_ARPE;
		timers[i]->EGR = TIM_EGR_UG;
	}

	TIM1->CNT = 0;
	TIM15->CNT = phase_to_cnt(cfg->phase_gb);
	TIM3->CNT = phase_to_cnt(cfg->phase_w2);

	TIM1->SR = 0;
	TIM1->DIER = TIM_DIER_UIE;

	/* A few clock cycles apart: under 1 % of the period, and constant. */
	const unsigned int key = irq_lock();

	TIM1->CR1 = TIM_CR1_ARPE | TIM_CR1_CEN;
	TIM15->CR1 = TIM_CR1_ARPE | TIM_CR1_CEN;
	TIM3->CR1 = TIM_CR1_ARPE | TIM_CR1_CEN;
	irq_unlock(key);

	irq_enable(PWM_IRQ);
}

static void clocks_init(void)
{
	RCC->AHBENR |= RCC_AHBENR_GPIOAEN | RCC_AHBENR_GPIOBEN;
	RCC->APB2ENR |= RCC_APB2ENR_TIM1EN | RCC_APB2ENR_TIM15EN | RCC_APB2ENR_ADC1EN;
	RCC->APB1ENR |= RCC_APB1ENR_TIM3EN;
}

static void pwm_init(const struct pwm5_config *cfg)
{
	IRQ_DIRECT_CONNECT(PWM_IRQ, 0, pwm_isr, 0);
	timers_configure(cfg);

	/* Only now hand the pins to the timers: until here they float and the
	 * gate drivers' pull-downs keep the LEDs off. AF2: TIM1 on PA8 and
	 * PA11. AF1: TIM15 on PB14 and PB15, TIM3 on PB4. High speed. */
	GPIOA->AFR[1] = (GPIOA->AFR[1] & ~(0xfu << 0 | 0xfu << 12)) | 2u << 0 | 2u << 12;
	GPIOA->OSPEEDR |= 3u << (8 * 2) | 3u << (11 * 2);
	GPIOA->MODER = (GPIOA->MODER & ~(3u << (8 * 2) | 3u << (11 * 2))) | 2u << (8 * 2) | 2u << (11 * 2);

	GPIOB->AFR[0] = (GPIOB->AFR[0] & ~(0xfu << 16)) | 1u << 16;
	GPIOB->AFR[1] = (GPIOB->AFR[1] & ~(0xfu << 24 | 0xfu << 28)) | 1u << 24 | 1u << 28;
	GPIOB->OSPEEDR |= 3u << (4 * 2) | 3u << (14 * 2) | 3u << (15 * 2);
	GPIOB->MODER = (GPIOB->MODER & ~(3u << (4 * 2) | 3u << (14 * 2) | 3u << (15 * 2))) | 2u << (4 * 2) |
		       2u << (14 * 2) | 2u << (15 * 2);

	/* Status LED, PB5. */
	GPIOB->MODER = (GPIOB->MODER & ~(3u << (5 * 2))) | 1u << (5 * 2);
}

static void led_set(bool on)
{
	GPIOB->BSRR = on ? BIT(5) : BIT(5 + 16);
}

/* Sends the requested duties, scaled for temperature and faults, to the
 * generator. */
static void output_apply(uint16_t ramp_ms)
{
	uint32_t target[PWM5_CHANNELS];
	const uint16_t scale = pwm5_protect_scale(&protect);

	for (int i = 0; i < PWM5_CHANNELS; i++) {
		target[i] = pwm5_duty_to_q(requested[i], scale);
	}
	applied_scale = scale;

	irq_disable(PWM_IRQ);
	pwm5_gen_set(&gen, target, (uint32_t)ramp_ms * (PWM5_PWM_HZ / 1000));
	irq_enable(PWM_IRQ);
}

static bool output_off(void)
{
	for (int i = 0; i < PWM5_CHANNELS; i++) {
		if (requested[i] != 0 || gen.ch[i].pos != 0) {
			return false;
		}
	}
	return true;
}

/* ------------------------------------------------------------------- ADC */

static void adc_init(void)
{
	/* PA0..PA6 analog. */
	GPIOA->MODER |= 0x3fff;

	/* The ADC's own 14 MHz oscillator. */
	RCC->CR2 |= RCC_CR2_HSI14ON;
	while (!(RCC->CR2 & RCC_CR2_HSI14RDY)) {
	}
	ADC1->CFGR2 = 0;

	ADC1->CR = ADC_CR_ADCAL;
	while (ADC1->CR & ADC_CR_ADCAL) {
	}
	ADC1->ISR = ADC_ISR_ADRDY;
	do {
		ADC1->CR |= ADC_CR_ADEN;
	} while (!(ADC1->ISR & ADC_ISR_ADRDY));

	/* 71.5 cycles sampling: 6 us per conversion. Every input has a filter
	 * capacitor, so the source impedance is low. */
	ADC1->SMPR = 6;
}

static uint16_t adc_read(int channel)
{
	ADC1->CHSELR = BIT(channel);
	ADC1->CR |= ADC_CR_ADSTART;
	while (!(ADC1->ISR & ADC_ISR_EOC)) {
	}
	return (uint16_t)ADC1->DR;
}

/* ------------------------------------------------------- board revision */

/* Clears the hardware overcurrent latch (rev 0.3). The pulse must be at
 * least 100 ns. */
static void fault_rst_pulse(void)
{
	if (board_rev != PWM5_BOARD_REV_0_3) {
		return;
	}
	GPIOB->BSRR = BIT(PIN_FAULT_RST + 16);
	k_busy_wait(2);
	GPIOB->BSRR = BIT(PIN_FAULT_RST);
	trip_holdoff_ms = TRIP_HOLDOFF_MS;
}

static bool hw_trip_active(void)
{
	if (board_rev != PWM5_BOARD_REV_0_3) {
		return false;
	}
	if (trip_holdoff_ms) {
		trip_holdoff_ms--;
		return false;
	}
	return (GPIOB->IDR & BIT(PIN_DRIVE_OK)) == 0;
}

/*
 * Sets up the pins a revision has beyond rev 0.1. On rev 0.1 PB1, PB2, PA7
 * and PB0 are not connected and are left exactly as they come out of reset.
 *
 * clear_latch: on rev 0.3 the trip can latch falsely at power-up (its
 * threshold rises more slowly than the amplifier outputs), and the outputs
 * stay disabled until FAULT_RST is pulsed. So the latch is cleared once
 * when the revision becomes known after power-on, before any output is
 * given a duty. Not after the firmware restarted itself: a real trip must
 * survive that.
 */
static void board_apply(uint8_t rev, bool clear_latch)
{
	if (rev == board_rev) {
		return;
	}

	if (rev == PWM5_BOARD_REV_0_3) {
		/* PA7 and PB0 analog. */
		GPIOA->MODER |= 3u << (7 * 2);
		GPIOB->MODER |= 3u << (0 * 2);
		/* DRIVE_OK stays an input. FAULT_RST: high first, then output. */
		GPIOB->BSRR = BIT(PIN_FAULT_RST);
		GPIOB->MODER = (GPIOB->MODER & ~(3u << (PIN_FAULT_RST * 2))) | 1u << (PIN_FAULT_RST * 2);
		board_rev = rev;
		if (clear_latch) {
			fault_rst_pulse();
		}
		trip_holdoff_ms = TRIP_HOLDOFF_MS;
	} else {
		/* Back to how reset leaves them. */
		GPIOB->MODER &= ~(3u << (PIN_FAULT_RST * 2) | 3u << (0 * 2));
		GPIOA->MODER &= ~(3u << (7 * 2));
		board_rev = PWM5_BOARD_REV_0_1;
	}
}

/* -------------------------------------------------------------- watchdog */

static void watchdog_start(void)
{
	IWDG->KR = 0xcccc;
	IWDG->KR = 0x5555;
	/* 40 kHz / 32 = 1250 Hz: about 1 s. */
	IWDG->PR = 3;
	IWDG->RLR = 1250;
	while (IWDG->SR) {
	}
	IWDG->KR = 0xaaaa;
}

static void watchdog_feed(void)
{
	IWDG->KR = 0xaaaa;
}

static uint8_t read_reset_cause(void)
{
	const uint32_t csr = RCC->CSR;

	RCC->CSR |= RCC_CSR_RMVF;
	/* The pin flag is set by every reset, so check it last. */
	if (csr & RCC_CSR_PORRSTF) {
		return PWM5_RESET_POWER_ON;
	}
	if (csr & (RCC_CSR_IWDGRSTF | RCC_CSR_WWDGRSTF)) {
		return PWM5_RESET_WATCHDOG;
	}
	if (csr & RCC_CSR_SFTRSTF) {
		return PWM5_RESET_SOFTWARE;
	}
	if (csr & RCC_CSR_PINRSTF) {
		return PWM5_RESET_PIN;
	}
	return PWM5_RESET_OTHER;
}

/* -------------------------------------------------------------- retained */

static uint16_t retained_crc(void)
{
	return pwm5_crc16((const uint8_t *)&retained, offsetof(struct retained, crc));
}

static void retained_save(void)
{
	retained.magic = RETAINED_MAGIC;
	retained.cfg = protect.cfg;
	memcpy(retained.duty, requested, sizeof(retained.duty));
	retained.faults = protect.faults & PWM5_FAULT_LATCHED_MASK;
	memcpy(retained.zero_f, protect.zero_f, sizeof(retained.zero_f));
	retained.configured = configured;
	retained.crc = retained_crc();
}

/* ------------------------------------------------------------------ link */

static uint16_t faults_now(void)
{
	return protect.faults | (configured ? 0 : PWM5_FAULT_UNCONFIGURED);
}

static void uart_isr(const struct device *dev, void *user_data)
{
	ARG_UNUSED(user_data);

	while (uart_irq_update(dev) && uart_irq_rx_ready(dev)) {
		uint8_t byte;

		if (uart_fifo_read(dev, &byte, 1) != 1) {
			break;
		}
		if (pwm5_rx_push(&rx, byte)) {
			/* One frame at a time: the host waits for each answer. */
			if (frame_len == 0) {
				memcpy(frame, rx.buf, rx.len);
				frame_len = rx.len;
				k_sem_give(&frame_sem);
			}
			pwm5_rx_reset(&rx);
		}
	}
}

static void respond(uint8_t type, uint8_t seq, const uint8_t *payload, size_t len)
{
	uint8_t out[PWM5_MAX_ENCODED + 1];
	const size_t n = pwm5_frame_encode(type, seq, payload, len, out, sizeof(out));

	for (size_t i = 0; i < n; i++) {
		uart_poll_out(uart, out[i]);
	}
}

static void respond_error(uint8_t seq, uint8_t reason)
{
	respond(PWM5_MSG_ERROR | PWM5_RESPONSE, seq, &reason, 1);
}

static uint32_t image_crc(uint32_t len)
{
	static uint32_t cached_len;
	static uint32_t cached_crc;

	if (len == 0 || len > FLASH_SIZE_BYTES) {
		return 0;
	}
	if (len != cached_len) {
		uint32_t crc = 0;

		/* In pieces, so the watchdog is fed on the way. */
		for (uint32_t at = 0; at < len; at += 4096) {
			crc = pwm5_crc32(crc, (const uint8_t *)(FLASH_BASE_ADDR + at), MIN(4096, len - at));
			watchdog_feed();
		}
		cached_len = len;
		cached_crc = crc;
	}
	return cached_crc;
}

static void handle_frame(const uint8_t *encoded, size_t encoded_len)
{
	uint8_t type;
	uint8_t seq;
	uint8_t payload[PWM5_MAX_PAYLOAD];
	uint8_t out[PWM5_MAX_PAYLOAD];
	size_t len;

	if (!pwm5_frame_decode(encoded, encoded_len, &type, &seq, payload, &len)) {
		/* Corrupt: stay silent, the host retries. */
		return;
	}

	switch (type) {
	case PWM5_MSG_HELLO: {
		struct pwm5_hello_req req;

		if (!pwm5_hello_req_unpack(payload, len, &req)) {
			respond_error(seq, PWM5_ERR_BAD_PAYLOAD);
			return;
		}

		const struct pwm5_hello hello = {
			.proto_version = PWM5_PROTO_VERSION,
			.reset_cause = reset_cause,
			.flags = (uint8_t)((restored ? PWM5_HELLO_RESTORED : 0) |
					   (configured ? PWM5_HELLO_CONFIGURED : 0)),
			.image_crc = image_crc(req.image_len),
			.uptime_ms = k_uptime_get_32(),
		};

		respond(type | PWM5_RESPONSE, seq, out, pwm5_hello_pack(&hello, out));
		break;
	}
	case PWM5_MSG_SET_OUTPUT: {
		struct pwm5_output req;

		if (!pwm5_output_unpack(payload, len, &req)) {
			respond_error(seq, PWM5_ERR_BAD_PAYLOAD);
			return;
		}
		memcpy(requested, req.duty, sizeof(requested));
		output_apply(req.ramp_ms);
		retained_save();

		const struct pwm5_output_ack ack = {
			.faults = faults_now(),
			.scale = applied_scale,
		};

		respond(type | PWM5_RESPONSE, seq, out, pwm5_output_ack_pack(&ack, out));
		break;
	}
	case PWM5_MSG_CONFIG: {
		struct pwm5_config cfg;

		if (!pwm5_config_unpack(payload, len, &cfg)) {
			respond_error(seq, PWM5_ERR_BAD_PAYLOAD);
			return;
		}
		pwm5_config_sanitize(&cfg);

		const struct pwm5_config old = protect.cfg;

		protect.cfg = cfg;
		board_apply(cfg.board_rev, true);
		configured = true;
		if (cfg.min_pulse_ns != old.min_pulse_ns) {
			const uint16_t ticks = pwm5_ns_to_ticks(cfg.min_pulse_ns);

			irq_disable(PWM_IRQ);
			gen.min_ticks = ticks;
			gen.min_q = (uint32_t)ticks << 16;
			irq_enable(PWM_IRQ);
		}
		/* Leave a running pattern alone unless the layout changed. */
		if (cfg.trail_mask != old.trail_mask || cfg.phase_gb != old.phase_gb ||
		    cfg.phase_w2 != old.phase_w2) {
			timers_configure(&cfg);
		}
		retained_save();
		respond(type | PWM5_RESPONSE, seq, NULL, 0);
		break;
	}
	case PWM5_MSG_STATUS: {
		struct pwm5_status st;

		if (len != 0) {
			respond_error(seq, PWM5_ERR_BAD_PAYLOAD);
			return;
		}
		pwm5_protect_status(&protect, &st);
		st.faults = faults_now();
		for (int i = 0; i < PWM5_CHANNELS; i++) {
			st.duty[i] = pwm5_q_to_duty(gen.ch[i].pos);
		}
		respond(type | PWM5_RESPONSE, seq, out, pwm5_status_pack(&st, out));
		break;
	}
	case PWM5_MSG_CLEAR_FAULTS:
		if (len != 0) {
			respond_error(seq, PWM5_ERR_BAD_PAYLOAD);
			return;
		}
		/* Rev 0.3: release the hardware trip too. This only runs when the
		 * host asks (the light switched off and on), so a persisting
		 * short is not retried in a loop. */
		fault_rst_pulse();
		pwm5_protect_clear(&protect);
		output_apply(0);
		retained_save();
		respond(type | PWM5_RESPONSE, seq, NULL, 0);
		break;
	default:
		respond_error(seq, PWM5_ERR_UNKNOWN_TYPE);
		break;
	}
}

/* ------------------------------------------------------------------ main */

/* Every millisecond: measure, protect, and follow the thermal scale. */
static void tick(uint32_t now_ms)
{
	struct pwm5_samples s;

	for (int i = 0; i < PWM5_CHANNELS; i++) {
		s.current[i] = adc_read(i);
	}
	s.vin = adc_read(ADC_VIN);
	for (int i = 0; i < PWM5_MAX_NTCS; i++) {
		s.ntc[i] = i < pwm5_ntc_count(board_rev) ? adc_read(adc_ntc[i]) : 0;
	}
	s.hw_trip = hw_trip_active();
	pwm5_protect_tick(&protect, &s, output_off());

	const uint16_t scale = pwm5_protect_scale(&protect);
	const int diff = (int)scale - (int)applied_scale;

	if (scale == 0 && applied_scale != 0) {
		/* A fault: off at once. */
		output_apply(0);
	} else if (diff > 328 || diff < -328 || (scale == 32768 && applied_scale != 32768)) {
		/* Throttling moves slowly; follow it in 1 % steps. */
		output_apply(100);
	}

	/* Keep the faults and zero offsets for a restart. */
	if ((protect.faults & PWM5_FAULT_LATCHED_MASK) != retained.faults || now_ms % 1000 == 0) {
		retained_save();
	}

	/* Heartbeat: 1 Hz, or 5 Hz with a latched fault. */
	const uint32_t half = (protect.faults & PWM5_FAULT_LATCHED_MASK) ? 100 : 500;

	led_set((now_ms / half) & 1);
}

int main(void)
{
	struct pwm5_config cfg;

	reset_cause = read_reset_cause();
	pwm5_config_default(&cfg);

	/* After the firmware restarted itself, carry on with what was on show.
	 * After power-on or a reset from the XIAO, start dark. */
	if ((reset_cause == PWM5_RESET_WATCHDOG || reset_cause == PWM5_RESET_SOFTWARE) &&
	    retained.magic == RETAINED_MAGIC && retained.crc == retained_crc()) {
		cfg = retained.cfg;
		pwm5_config_sanitize(&cfg);
		memcpy(requested, retained.duty, sizeof(requested));
		configured = retained.configured;
		restored = true;
	}

	pwm5_protect_init(&protect, &cfg);
	if (restored) {
		protect.faults = retained.faults & PWM5_FAULT_LATCHED_MASK;
		memcpy(protect.zero_f, retained.zero_f, sizeof(protect.zero_f));
	}
	pwm5_gen_init(&gen, cfg.min_pulse_ns);

	watchdog_start();
	clocks_init();
	adc_init();
	/* A restored configuration says which board this is; otherwise the
	 * host's first configuration does. */
	board_apply(cfg.board_rev, !restored);
	pwm_init(&cfg);
	output_apply(0);
	retained_save();

	if (device_is_ready(uart)) {
		uart_irq_callback_user_data_set(uart, uart_isr, NULL);
		uart_irq_rx_enable(uart);
	}

	uint32_t next_ms = k_uptime_get_32();

	while (true) {
		if (k_sem_take(&frame_sem, K_MSEC(1)) == 0) {
			handle_frame(frame, frame_len);
			frame_len = 0;
		}

		const uint32_t now = k_uptime_get_32();

		if ((int32_t)(now - next_ms) > 20) {
			/* Fell behind (an image CRC): don't replay the ticks. */
			next_ms = now;
		}
		while ((int32_t)(now - next_ms) >= 0) {
			tick(next_ms);
			next_ms++;
		}
		watchdog_feed();
	}
	return 0;
}
