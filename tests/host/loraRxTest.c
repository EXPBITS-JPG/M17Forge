// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// The LoRa receiver (core/lora): packets made by lora_tx.c through one mixer branch 21 kHz wide at 32 kHz, off
// frequency, with noise; a corrupted one; the feeder ahead of the worker
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lora/lora_rx.h"
#include "lora/lora_tx.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("%s:%d: %s\n", __func__, __LINE__, #c); fails++; } } while (0)

#define OVER	4u			// samples made for one kept
#define TUNED	2000
static lora_rx_t rx;
static lora_rx_packet_t got;
static unsigned ngot, nbad;
static double clock_ppm;		// the sender's symbols, besides what its carrier says

static void on(const lora_rx_packet_t *p, void *ctx)
{
	(void)ctx;
	if (!p->crc_ok) {
		nbad++;
		return;
	}
	got = *p;
	ngot++;
}

static double gauss(void)
{
	double u = (rand() + 1.0) / (RAND_MAX + 2.0), v = rand() / (double)RAND_MAX;

	return sqrt(-2 * log(u)) * cos(2 * M_PI * v);
}

// Turns of the packet's chirps, t s into it: the exact integral, as a jump of the frequency falls between two samples
static double turns(const uint16_t *syms, unsigned n, double t)
{
	double c = t * LORA_BW, s = 0, dir = 1;
	unsigned k = (unsigned)(c / LORA_CHIPS);

	if (k >= LORA_PREAMBLE + 2 && k < LORA_PREAMBLE + 4) {
		dir = -1;
	} else if (k >= LORA_PREAMBLE + 4) {
		c -= (LORA_PREAMBLE + 4) * (double)LORA_CHIPS;
		if (c < LORA_CHIPS / 4) {
			return -(c * c / (2.0 * LORA_CHIPS) - c / 2);
		}
		c -= LORA_CHIPS / 4;
		k = (unsigned)(c / LORA_CHIPS);
		if (k >= n)
			return 0;
		s = syms[k];
	} else if (k >= LORA_PREAMBLE) {
		s = 8 * (k - LORA_PREAMBLE + 1);
	}
	c = fmod(c, LORA_CHIPS) + s;
	if (c >= LORA_CHIPS)
		c -= LORA_CHIPS;
	return dir * (c * c / (2.0 * LORA_CHIPS) - c / 2 - (s * s / (2.0 * LORA_CHIPS) - s / 2));
}

// The packet, off Hz away on a carrier of 433 MHz, snr dB in 125 kHz (the noise that falls in the window), lead s of
// silence before. A 2 x 4th order low pass at 10.5 kHz stands for the radio's
static void send(const uint8_t *p, uint8_t len, double off, double snr, double lead, unsigned spoil, bool late)
{
	uint16_t syms[LORA_SYMS_MAX], n = lora_symbols(p, len, syms);
	double fs = LORA_RX_HZ * OVER, ph = 0.4, z[4][2] = { { 0 } }, air = lora_air_us(n) * 1e-6;
	double nd = sqrt(pow(10, -snr / 10) * fs / 2 / 125000), k = 1 / tan(M_PI * 10500 / fs);
	long total = (long)((lead + air + 0.15) * fs) / OVER * OVER;
	int16_t block[64];
	unsigned fill = 0;

	if (spoil)
		for (unsigned i = 20; i < 20 + spoil; i++)
			syms[i] ^= 0x5A8;
	for (long i = 0; i < total; i++) {
		double t = i / fs - lead, x = 0;

		t *= 1 + off / 433.775e6 + clock_ppm * 1e-6;
		if (t >= 0 && t < air) {
			ph = 0.4 + 2 * M_PI * (turns(syms, n, t) + (off + TUNED) * (i / fs - lead));
			x = cos(ph);
		}
		x = 0.7 * x + 0.7 * nd * gauss();
		for (unsigned s = 0; s < 4; s++) {	// Butterworth, order 8
			double q = 2 * cos(M_PI * (2 * s + 1) / 16), a0 = k * k + q * k + 1;
			double y = x / a0 + z[s][0];

			z[s][0] = 2 * x / a0 - 2 * (1 - k * k) / a0 * y + z[s][1];
			z[s][1] = x / a0 - (k * k - q * k + 1) / a0 * y;
			x = y;
		}
		if (i % OVER)
			continue;
		x *= 4000 / (1 + nd);
		block[fill++] = (int16_t)(x > 32767 ? 32767 : x < -32768 ? -32768 : x);
		if (fill == 64) {
			fill = 0;
			lora_rx_feed(&rx, block, 64);
			// late: only when 60 ms wait, as a worker held up
			if (!late || rx.head - rx.next > 2900u)
				while (lora_rx_work(&rx)) { }
		}
	}
}

int main(void)
{
	static const char text[] = "<\xff\x01TEST-7>APLRT1,WIDE1-1:!4100.00N/00200.00E>LoRa receive test";
	const uint8_t *p = (const uint8_t *)text;
	uint8_t len = sizeof text - 1;
	static const struct { double off, snr; } at[] = {
		{ 0, 30 }, { 2500, 20 }, { -2500, 10 }, { 900, 0 }, { -1500, 0 }, { 4000, 10 }, { -4300, 10 }, { 1300, -5 }, { -700, -4 }, { 600, -13 },
		{ -2100, -13 },
	};

	srand(7);
	for (unsigned i = 0; i < sizeof at / sizeof at[0]; i++) {
		lora_rx_open(&rx, 433, TUNED, on, NULL);
		ngot = 0;
		send(p, len, at[i].off, at[i].snr, 0.2 + 0.0137 * i, 0, i & 1);
		if (ngot != 1)
			printf("off %.0f Hz, %.0f dB: %u packets, %u starts\n", at[i].off, at[i].snr, ngot, (unsigned)rx.tries);
		CHECK(ngot == 1 && got.len == len && memcmp(got.p, p, len) == 0);
		CHECK(abs(got.off_hz - (int)at[i].off) < 150);
		CHECK(rx.lost == 0);
	}
	// Clocks that are off apart from the carrier, either way
	for (int i = -1; i <= 1; i += 2) {
		lora_rx_open(&rx, 433, TUNED, on, NULL);
		ngot = 0;
		clock_ppm = 12 * i;
		send(p, len, 1500, 0, 0.2, 0, false);
		CHECK(ngot == 1 && got.len == len && memcmp(got.p, p, len) == 0);
	}
	clock_ppm = 0;
	// Short, and right after another one, with no reset between
	lora_rx_open(&rx, 433, TUNED, on, NULL);
	ngot = 0;
	send(p, 6, 100, 15, 0.1, 0, false);
	send(p, 20, 100, 15, 0.05, 0, false);
	CHECK(ngot == 2 && got.len == 20);
	// Whole symbols wrong: heard, not passed for good
	ngot = nbad = 0;
	send(p, len, 100, 15, 0.1, 12, false);
	CHECK(ngot == 0 && nbad == 1);
	// Noise alone, and nothing at all
	ngot = nbad = 0;
	send(p, 6, 100, -60, 2, 0, false);
	CHECK(ngot == 0 && nbad == 0);
	int16_t zero[64] = { 0 };
	for (unsigned i = 0; i < 1000; i++) {
		lora_rx_feed(&rx, zero, 64);
		while (lora_rx_work(&rx)) { }
	}
	CHECK(ngot == 0 && nbad == 0);
	// The worker away for longer than the ring
	for (unsigned i = 0; i < 200; i++)
		lora_rx_feed(&rx, zero, 64);
	while (lora_rx_work(&rx)) { }
	CHECK(rx.lost == 1);
	printf(fails ? "loraRxTest: %d failures\n" : "loraRxTest: OK\n", fails);
	return fails != 0;
}
