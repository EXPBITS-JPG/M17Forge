// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Manuel - EA7JRS (WAVE-X+, b406_test.c)
// Copyright (c) 2026 M17Forge contributors
// 406 MHz beacons (core/beacon406): the messages, then bursts through a modeled radio: 160 ms of carrier, biphase-L of
// +-1.1 rad with 150 us transitions, white noise, a 25 kHz channel filter, a discriminator and its samples at 32 kHz.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "beacon406/beacon406.h"

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void put(uint8_t *b, unsigned from, unsigned to, uint32_t v)
{
	for (unsigned n = from; n <= to; n++)
		b[n - 1u] = (uint8_t)(v >> (to - n) & 1u);
}

// The check bits by long division, not as the decoder does it
static void seal(uint8_t *b, unsigned from, unsigned to, const char *gen)
{
	uint8_t w[B406_BITS + 32] = { 0 };
	unsigned n = to - from + 1u, g = (unsigned)strlen(gen);

	memcpy(w, b + from - 1u, n);
	for (unsigned i = 0; i < n; i++)
		if (w[i])
			for (unsigned k = 0; k < g; k++)
				w[i + k] ^= (uint8_t)(gen[k] - '0');
	memcpy(b + to, w + n, g - 1u);
}

static void seal_all(uint8_t *b)
{
	seal(b, 25, 85, "1001101101100111100011");
	if (b[24])
		seal(b, 107, 132, "1010100111001");
}

static void begin(uint8_t *b, bool wide, bool user, unsigned country, bool self_test)
{
	memset(b, 0, B406_BITS);
	put(b, 1, 15, 0x7FFF);
	put(b, 16, 24, self_test ? 0x0D0 : 0x02F);
	b[24] = wide;
	b[25] = user;
	put(b, 27, 36, country);
}

// A ship's beacon off Tarifa: 36 07 00 N, 5 21 00 W, sent as 36 00 + 7 min and 5 15 + 6 min
static void ship(uint8_t *b, bool self_test, bool position)
{
	begin(b, true, false, 224, self_test);
	put(b, 37, 40, 2);
	put(b, 41, 60, 123456);
	put(b, 65, 74, position ? 36 * 4 : 0x1FF);
	put(b, 75, 85, position ? 1u << 10 | (5 * 4 + 1) : 0x3FF);
	put(b, 107, 112, 0x37);
	put(b, 113, 122, position ? 1u << 9 | 7u << 4 : 0x20F);
	put(b, 123, 132, position ? 1u << 9 | 6u << 4 : 0x20F);
	seal_all(b);
}

static double gauss(void)
{
	double u = (rand() + 1.0) / (RAND_MAX + 2.0), v = (rand() + 1.0) / (RAND_MAX + 2.0);

	return sqrt(-2 * log(u)) * cos(2 * M_PI * v);
}

static int got;
static b406_msg_t last;
static void on_beacon(const b406_msg_t *m, void *ctx) { (void)ctx; got++; last = *m; }

#define TAPS	65
static int air(const uint8_t *bits, unsigned n, double cn_db, double offset, double clock, bool turned, unsigned seed)
{
	static b406_rx_t rx;
	const double fs = 64000, spb = fs / (400.0 * (1 + clock)), noise = sqrt(pow(10, -cn_db / 10) * fs / 25000 / 2);
	double h[TAPS], zr[TAPS] = { 0 }, zi[TAPS] = { 0 }, sum = 0, ph = .7, mod = 0, lr = 1, li = 0;
	int lead = (int)(.4 * fs), carrier = (int)(.16 * fs), total = 2 * lead + (n ? carrier + (int)(n * spb) : 0), fill = 0;
	int16_t out[256];

	srand(seed);
	got = 0;
	b406_init(&rx, on_beacon, NULL);
	for (int i = 0; i < TAPS; i++) {
		double t = i - TAPS / 2, x = 25000 / fs;

		h[i] = (t == 0 ? x : sin(M_PI * x * t) / (M_PI * t)) * (.54 - .46 * cos(2 * M_PI * i / (TAPS - 1)));
		sum += h[i];
	}
	for (int k = 0; k < total; k++) {
		bool on = n && k >= lead && k < total - lead;
		double target = 0, re = 0, im = 0;

		if (on && k >= lead + carrier) {
			double t = (k - lead - carrier) / spb;
			unsigned i = (unsigned)t < n ? (unsigned)t : n - 1u;

			target = (bits[i] == 1) == (t - i < .5) ? 1.1 : -1.1;
		}
		mod += (target - mod) * (1 - exp(-1 / (fs * 50e-6)));
		ph += 2 * M_PI * offset / fs;
		zr[k % TAPS] = (on ? cos(ph + mod) : 0) + noise * gauss();
		zi[k % TAPS] = (on ? sin(ph + mod) : 0) + noise * gauss();
		if (k & 1)
			continue;	// the filter's output at 32 kHz
		for (int i = 0; i < TAPS; i++) {
			re += h[i] / sum * zr[(k + TAPS - i) % TAPS];
			im += h[i] / sum * zi[(k + TAPS - i) % TAPS];
		}
		double d = atan2(im * lr - re * li, re * lr + im * li) * 32000 / (2 * M_PI);
		lr = re;
		li = im;
		out[fill++] = (int16_t)(turned ? -d : d);
		if (fill == 256) {
			b406_feed(&rx, out, 256);
			fill = 0;
		}
	}
	b406_feed(&rx, out, (uint16_t)fill);
	return got;
}

static void test_messages(void)
{
	uint8_t b[B406_BITS], bad[B406_BITS];
	b406_msg_t m;

	// The identity another decoder, the APRS LoRa+ app, gives for this beacon
	ship(b, false, true);
	CHECK(b406_parse(b, 144, &m), "check");
	CHECK(!strcmp(m.type, "EPIRB") && m.country == 224 && !strcmp(m.id, "MMSI 224123456"), "%s %u %s", m.type, m.country, m.id);
	CHECK(!strcmp(m.hex_id, "1C043C4800FFBFF"), "identity %s", m.hex_id);
	CHECK(abs(m.lat_e6 - 36116667) < 20 && abs(m.lon_e6 + 5350000) < 20, "position %d %d", (int)m.lat_e6, (int)m.lon_e6);
	CHECK(!m.self_test && !m.test, "an alert");
	for (unsigned i = 24; i < 144; i++) {
		memcpy(bad, b, sizeof bad);
		bad[i] ^= 1;
		CHECK(!b406_parse(bad, 144, &m) || (i == 24), "bit %u changed", i + 1);
	}
	ship(b, true, false);
	CHECK(b406_parse(b, 144, &m) && m.self_test && m.lat_e6 == B406_NO_POS && !strcmp(m.hex_id, "1C043C4800FFBFF"), "self test %s",
	      m.hex_id);

	// Short: a person's, by its serial number; a ship's by its call sign, EA7JRS
	begin(b, false, true, 224, false);
	put(b, 37, 39, 3);
	put(b, 40, 42, 6);
	put(b, 44, 63, 98765);
	seal_all(b);
	CHECK(b406_parse(b, 112, &m) && !strcmp(m.type, "PLB") && !strcmp(m.id, "#98765") && m.lat_e6 == B406_NO_POS, "PLB %s", m.id);
	begin(b, false, true, 224, false);
	put(b, 37, 39, 6);
	static const uint8_t call[6] = { 060, 070, 034, 072, 052, 064 };	// E A 7 J R S
	for (unsigned k = 0; k < 6; k++)
		put(b, 40 + 6 * k, 45 + 6 * k, call[k]);
	seal_all(b);
	CHECK(b406_parse(b, 112, &m) && !strcmp(m.type, "EPIRB") && !strcmp(m.id, "EA7JRS"), "call %s", m.id);
	// An aircraft's 24-bit address, south and east: 33 45 S less 2 min, 151 00 E and 12 min 8 s
	begin(b, true, false, 503, false);
	put(b, 37, 40, 3);
	put(b, 41, 64, 0x7C1234);
	put(b, 65, 74, 1u << 9 | (33 * 4 + 3));
	put(b, 75, 85, 151 * 4);
	put(b, 107, 112, 0x37);
	put(b, 113, 122, 2u << 4);
	put(b, 123, 132, 1u << 9 | 12u << 4 | 2);
	seal_all(b);
	CHECK(b406_parse(b, 144, &m) && !strcmp(m.type, "ELT") && !strcmp(m.id, "7C1234"), "ELT %s", m.id);
	CHECK(abs(m.lat_e6 + 33716667) < 20 && abs(m.lon_e6 - 151202222) < 20, "position %d %d", (int)m.lat_e6, (int)m.lon_e6);
	// National location: 42 30 N, 1 32 E, 1 min 4 s more and 0 min 8 s less
	begin(b, true, false, 202, false);
	put(b, 37, 40, 11);
	put(b, 41, 58, 777);
	put(b, 59, 71, 42u << 5 | 15);
	put(b, 72, 85, 1u << 5 | 16);
	put(b, 107, 111, 0x1B);
	put(b, 112, 118, 1u << 6 | 1u << 4 | 1);
	put(b, 119, 125, 2);
	seal_all(b);
	CHECK(b406_parse(b, 144, &m) && !strcmp(m.type, "PLB") && !strcmp(m.id, "#777"), "national %s", m.id);
	CHECK(abs(m.lat_e6 - 42517778) < 20 && abs(m.lon_e6 - 1531111) < 20, "position %d %d", (int)m.lat_e6, (int)m.lon_e6);
}

static void test_air(void)
{
	uint8_t b[B406_BITS], s[B406_BITS];
	int n = 0;

	ship(b, false, true);
	ship(s, true, false);
	CHECK(air(b, 144, 30, 0, 0, false, 1) == 1 && !strcmp(last.id, "MMSI 224123456") && last.fixed == 0, "clean %d", got);
	CHECK(air(b, 144, 30, 0, 0, true, 1) == 1, "upside down");
	CHECK(air(b, 144, 20, 6000, 0, false, 2) == 1, "6 kHz off");
	CHECK(air(b, 144, 20, -6000, .01, false, 3) == 1, "-6 kHz off, clock 1 %% fast");
	CHECK(air(b, 144, 20, 2000, -.01, false, 4) == 1, "clock 1 %% slow");
	CHECK(air(s, 144, 20, 0, 0, false, 5) == 1 && last.self_test, "a self test");
	begin(s, false, true, 224, false);
	put(s, 37, 39, 3);
	put(s, 40, 42, 6);
	put(s, 44, 63, 98765);
	seal_all(s);
	CHECK(air(s, 112, 20, 0, 0, false, 6) == 1 && !strcmp(last.id, "#98765"), "a short message");
	for (unsigned k = 0; k < 10; k++)
		n += air(b, 144, 12, 3000, 0, false, 100 + k) == 1;
	CHECK(n >= 9, "C/N 12 dB: %d of 10", n);
	n = 0;
	for (unsigned k = 0; k < 40; k++)
		n += air(NULL, 0, 0, 0, 0, false, 200 + k);
	CHECK(n == 0, "%d out of noise", n);
}

int main(int argc, char **argv)
{
	if (argc > 1) {		// a sweep
		uint8_t b[B406_BITS];

		ship(b, false, true);
		for (double c = 4; c <= 14; c += 2) {
			int n = 0;

			for (unsigned k = 0; k < 40; k++)
				n += air(b, 144, c, (k % 5 - 2.) * 2500, (k % 3 - 1.) * .008, false, 1000 + k) == 1;
			printf("C/N %4.1f dB in 25 kHz: %d of 40\n", c, n);
		}
		return argv[1] == NULL;
	}
	test_messages();
	test_air();
	printf("# %s beacon406Test: %d checks, %d failures\n", fails ? "FAILED" : "PASSED", checks, fails);
	return fails != 0;
}
