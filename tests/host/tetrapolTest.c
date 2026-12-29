// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// TETRAPOL's bits and frames (core/tetrapol/tetrapol_fm.c, tetrapol_frame.c) against a made-up transmitter
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tetrapol/tetrapol_fm.h"
#include "tetrapol/tetrapol_frame.h"

static int checks, failures;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

#define FRAMES	400
static uint8_t air[FRAMES * 160 + 16], info[FRAMES][126];

static uint8_t crc(const uint8_t *b, int n, int len)	// PAS 0001-2: data 5 bits, voice 3
{
	uint8_t r[5] = { 0 };
	for (int i = 0; i < n; i++) {
		uint8_t inv = b[i] ^ r[0];
		for (int k = 0; k < len - 1; k++)
			r[k] = r[k + 1];
		r[len - 1] = inv;
		r[len == 5 ? 2 : 1] ^= inv;
	}
	uint8_t v = 0;
	for (int k = 0; k < len; k++)
		v |= (uint8_t)(r[k] << k);
	return v;
}

static void encode(const uint8_t *b, int n, uint8_t *c)
{
	for (int i = 0; i < n; i++) {
		c[2 * i] = b[i] ^ b[(i + n - 1) % n] ^ b[(i + n - 2) % n];
		c[2 * i + 1] = b[i] ^ b[(i + n - 2) % n];
	}
}

// A frame's 152 bits as sent, before the channel's own differential coding is applied to them
static void frame(uint8_t *out, uint8_t *b, bool data, uint8_t scr)
{
	uint8_t c[152], o[152], y[152];
	b[0] = data;
	if (data) {
		b[74] = b[75] = 0;
		uint8_t v = crc(b, 69, 5);
		for (int i = 0; i < 5; i++)
			b[69 + i] = v >> i & 1;
		encode(b, 26, c);
		encode(b + 26, 50, c + 52);
	} else {
		for (int v = 0; v < 8; v++) {		// the three check bits that leave the receiver's register at 0, 1, 0
			for (int i = 0; i < 3; i++)
				b[23 + i] = v >> i & 1;
			if (crc(b, 26, 3) == 2)
				break;
		}
		encode(b, 26, c);
		memcpy(c + 52, b + 26, 100);
	}
	for (int j = 0; j < 152; j++)
		o[(data ? tetrapol_il_data : tetrapol_il_voice)[j]] = c[j];
	for (int j = 0; j < 152; j++)
		y[j] = o[j] ^ (j ? y[j - tetrapol_precode((unsigned)j)] : 0);
	for (int j = 0; j < 152; j++)
		if (scr)
			y[j] ^= tetrapol_scramble((unsigned)j + scr);
	for (int j = 0; j < 152; j++)
		out[j] = y[j] ^ (j ? y[j - 1] : 0);
}

static double gauss(void)
{
	return sqrt(-2 * log((rand() + 1.0) / (RAND_MAX + 1.0))) * cos(2 * M_PI * rand() / RAND_MAX);
}

typedef struct { int out, ok, wrong, first; uint8_t scr; int32_t off; } result_t;

// GMSK, BT 0.25, through a discriminator. noise: of the discriminator's samples, Hz; ppm: the sender's clock
static result_t run(int rate, int counts, double off_hz, double noise, double ppm, uint8_t scr)
{
	result_t r = { .first = -1 };
	tetrapol_fm_t m;
	tetrapol_frame_t f;
	tetrapol_block_t b;
	CHECK(tetrapol_fm_open(&m, (uint32_t)rate, (uint16_t)counts), "open");
	tetrapol_frame_open(&f, scr);
	double spb = rate / 8000.0 * (1 + ppm / 1e6);
	for (long i = 0;; i++) {
		double t = i / spb;
		int k = (int)t;
		if (k >= FRAMES * 160)
			break;
		double dev = 0, s = 0.1325 / 0.25;	// the Gaussian's sigma in bits
		for (int q = k - 2; q <= k + 2; q++)
			if (q >= 0)
				dev += (air[q] ? 2000 : -2000) * 0.5 * (erf((t - q) / s / M_SQRT2) - erf((t - q - 1) / s / M_SQRT2));
		int8_t soft;
		double x = (dev + off_hz + noise * gauss()) * counts / 1000;
		if (!tetrapol_fm_push(&m, (int16_t)lrint(x), &soft) || !tetrapol_frame_push(&f, soft, &b))
			continue;
		int n = (int)((t - 4) / 160) - 1;	// this frame ended with the sync word after it
		r.out++;
		if (!b.ok || n < 0)
			continue;
		if (r.first < 0)
			r.first = n;
		r.ok++;
		bool same = b.type == info[n][0];
		int len = b.type == TETRAPOL_DATA ? 64 : 20;
		for (int j = 0; same && j < len; j++)
			same = tetrapol_bit(b.data, (unsigned)j) == info[n][(b.type == TETRAPOL_DATA ? 3 : 1) + j];
		for (int j = 0; same && b.type == TETRAPOL_VOICE && noise == 0 && j < 100; j++)
			same = tetrapol_bit(b.data, 20u + (unsigned)j) == info[n][26 + j];
		r.wrong += !same;
	}
	r.scr = f.scr;
	r.off = tetrapol_fm_offset(&m);
	return r;
}

// kind 0: data and voice; 1: one data frame repeated, as an idle channel sends
static void send(int kind, uint8_t scr)
{
	for (int n = 0; n < FRAMES; n++) {
		if (kind == 0 || n == 0)
			for (int j = 0; j < 126; j++)
				info[n][j] = rand() >> 8 & 1;
		else
			memcpy(info[n], info[0], 126);
		uint8_t *p = air + n * 160;
		p[0] = rand() >> 8 & 1;
		memcpy(p + 1, (const uint8_t[7]){ 1, 0, 1, 0, 0, 1, 1 }, 7);
		frame(p + 8, info[n], kind == 1 || n % 3 == 0, scr);
	}
}

int main(void)
{
	static const uint8_t scrs[] = { 0, 1, 30, 90, 126, 127 };
	srand(1);
	for (unsigned i = 0; i < sizeof scrs; i++) {
		send(0, scrs[i]);
		result_t r = run(32000, 1000, 0, 0, 0, TETRAPOL_SCR_NONE);
		CHECK(r.ok >= FRAMES - 6 && !r.wrong && r.scr == scrs[i], "scr %d: %d good, %d wrong, found %d", scrs[i], r.ok, r.wrong, r.scr);
	}
	send(0, 90);
	static const struct { int rate, counts; double off, ppm; } tap[] = {
		{ 32000, 1000, 500, 0 }, { 32000, 1000, -500, 20 }, { 32000, 250, 200, -20 }, { 24000, 1000, 0, 5 }, { 48000, 1000, 0, -5 } };
	for (unsigned i = 0; i < sizeof tap / sizeof *tap; i++) {
		result_t r = run(tap[i].rate, tap[i].counts, tap[i].off, 0, tap[i].ppm, 90);
		CHECK(r.ok >= FRAMES - 6 && !r.wrong, "tap %u: %d good, %d wrong", i, r.ok, r.wrong);
		CHECK(abs(r.off * 1000 / tap[i].counts - (int)tap[i].off) < 80, "tap %u: offset %d", i, (int)r.off);
	}
	// Noise the code corrects: nothing wrong may come out as good
	result_t r = run(32000, 1000, 100, 900, 0, 90);
	CHECK(r.ok > FRAMES * 8 / 10 && r.wrong <= 2, "noise: %d good, %d wrong", r.ok, r.wrong);
	// An idle channel's repeated frame doesn't pull the clock or the middle away
	for (int i = 0; i < 8; i++) {
		send(1, 88);
		r = run(32000, 1000, i % 2 ? 300 : -300, 0, 0, TETRAPOL_SCR_NONE);
		CHECK(r.ok >= FRAMES - 20 && !r.wrong, "idle %d: %d good, %d wrong", i, r.ok, r.wrong);
	}
	// Noise alone is no channel
	tetrapol_fm_t m;
	tetrapol_frame_t f;
	tetrapol_block_t b;
	int8_t soft;
	int n = 0;
	tetrapol_fm_open(&m, 32000, 1000);
	tetrapol_frame_open(&f, TETRAPOL_SCR_NONE);
	for (long i = 0; i < 32000 * 60; i++)
		n += tetrapol_fm_push(&m, (int16_t)(2500 * gauss()), &soft) && tetrapol_frame_push(&f, soft, &b) && b.ok;
	CHECK(n == 0, "noise: %d frames", n);
	CHECK(!tetrapol_fm_open(&m, 8000, 1000), "8 kHz is too slow");
	printf("tetrapolTest: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
