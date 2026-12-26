// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// The sideband receiver and the Morse decoder (core/ssb): each sideband alone, the filter's edges, the gain, and text
// at several speeds and noises
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ssb/ssb.h"

static int checks, fails;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

static double gauss(void)
{
	double u = (rand() + 1.0) / (RAND_MAX + 2.0), v = rand() / (double)RAND_MAX;

	return sqrt(-2 * log(u)) * cos(2 * M_PI * v);
}

// How much of hz there is in v
static double tone(const int16_t *v, int n, double hz)
{
	double a = 0, b = 0;

	for (int i = 0; i < n; i++) {
		a += v[i] * cos(2 * M_PI * hz * i / 8000);
		b += v[i] * sin(2 * M_PI * hz * i / 8000);
	}
	return 2 * hypot(a, b) / n;
}

// A strong reference holds the gain, so a second tone's level shows the filter: its size against the reference's
static double pass(ssb_mode_t mode, double ref, double other, double heard)
{
	enum { N = 32000 };
	static int16_t in[N], out[N / 4 + 1];
	ssb_rx_t r;

	ssb_init(&r, mode, 6000, NULL, NULL);
	for (int i = 0; i < N; i++)
		in[i] = (int16_t)lrint(3000 * sin(2 * M_PI * (6000 + ref) * i / 32000) + 1000 * sin(2 * M_PI * (6000 + other) * i / 32000));
	int n = 0;

	for (int i = 0; i < N; i += 64)
		n += ssb_feed(&r, in + i, 64, out + n);
	CHECK(n == N / 4);
	double a = tone(out + 4000, 4000, fabs(ref)), b = tone(out + 4000, 4000, heard);

	CHECK(a > 3000 && a < 12000);
	return 20 * log10(3 * b / a + 1e-9);
}

static char text[400];
static unsigned ntext;
static void on_char(char c, void *ctx) { (void)ctx; if (ntext < sizeof text - 1) text[ntext++] = c; text[ntext] = 0; }

static const char *morse(char c)
{
	static const char *const l[] = { ".-", "-...", "-.-.", "-..", ".", "..-.", "--.", "....", "..", ".---", "-.-", ".-..", "--", "-.",
		"---", ".--.", "--.-", ".-.", "...", "-", "..-", "...-", ".--", "-..-", "-.--", "--.." };
	static const char *const d[] = { "-----", ".----", "..---", "...--", "....-", ".....", "-....", "--...", "---..", "----." };

	return c >= 'A' && c <= 'Z' ? l[c - 'A'] : c >= '0' && c <= '9' ? d[c - '0'] : c == '/' ? "-..-." : c == '?' ? "..--.." : "";
}

// Sends msg at wpm, the carrier off by off Hz and amp counts high, with noise; whether want comes out
static bool sent(const char *msg, double wpm, double off, double amp, double noise, const char *want, double sloppy)
{
	ssb_rx_t r;
	int16_t in[64], out[17];
	double dot = 1.2 / wpm * 32000, ph = 0, edge = 0;
	int fill = 0;

	ntext = 0;
	text[0] = 0;
	ssb_init(&r, SSB_CW, 6000, on_char, NULL);
#define FOR(units, key) for (int k = (int)((units) * dot * (1 + sloppy * (rand() / (double)RAND_MAX - 0.5))); k > 0; k--) { \
		edge += ((key) - edge) / 100; ph += 2 * M_PI * (6000 + off) / 32000; \
		in[fill++] = (int16_t)lrint(amp * edge * sin(ph) + noise * gauss()); \
		if (fill == 64) { ssb_feed(&r, in, 64, out); fill = 0; } }
	FOR(20, 0)
	for (const char *p = msg; *p; p++) {
		if (*p == ' ') {
			FOR(4, 0)
			continue;
		}
		for (const char *e = morse(*p); *e; e++) {
			FOR(*e == '.' ? 1 : 3, 1)
			FOR(1, 0)
		}
		FOR(2, 0)
	}
	FOR(20, 0)
	bool ok = strstr(text, want) != NULL;

	if (!ok)
		printf("  %g wpm noise %g: '%s'\n", wpm, noise, text);
	return ok;
}

int main(void)
{
	// The wanted sideband flat, its edges, the other one gone
	for (double f = 400; f <= 2600; f += 200) {
		CHECK(fabs(pass(SSB_USB, 1000, f + 50, f + 50)) < 1.5);
		CHECK(fabs(pass(SSB_LSB, -1000, -(f + 50), f + 50)) < 1.5);
	}
	for (double f = 300; f <= 2700; f += 300) {
		CHECK(pass(SSB_USB, 1000, -f - 50, f + 50) < -40);
		CHECK(pass(SSB_LSB, -1000, f + 50, f + 50) < -40);
	}
	CHECK(pass(SSB_USB, 1000, 3300, 3300) < -40);
	CHECK(pass(SSB_USB, 1000, 8450, 450) < -40);	// 8 kHz on, what the decimator folds

	// The gain: signals 40 dB apart come out alike
	double lev[2];
	for (int k = 0; k < 2; k++) {
		ssb_rx_t r;
		static int16_t in[32000], out[8001];

		ssb_init(&r, SSB_USB, 6000, NULL, NULL);
		for (int i = 0; i < 32000; i++)
			in[i] = (int16_t)lrint((k ? 10000 : 100) * sin(2 * M_PI * 7000 * i / 32000));
		ssb_feed(&r, in, 32000, out);
		lev[k] = tone(out + 4000, 4000, 1000);
	}
	CHECK(fabs(20 * log10(lev[1] / lev[0])) < 1);

	const char *m = "CQ CQ DE C31AG C31AG TEST 73";
	for (double w = 8; w <= 40; w += 4) {
		CHECK(sent(m, w, 0, 3000, 100, "C31AG TEST 73", 0));
		CHECK(sent(m, w, 60, 3000, 100, "C31AG TEST 73", 0.2));	// the first word finds the speed
	}
	int good = 0;		// 1200 high in noise of 2000 rms: +8 dB in the filter's 360 Hz
	for (int k = 0; k < 10; k++)
		good += sent(m, 18, 0, 1200, 2000, "C31AG", 0.1);
	printf("weak: %d of 10\n", good);
	CHECK(good >= 8);
	// Noise alone writes next to nothing
	{
		ssb_rx_t r;
		int16_t in[64], out[17];

		ntext = 0;
		ssb_init(&r, SSB_CW, 6000, on_char, NULL);
		for (int i = 0; i < 32000 * 30 / 64; i++) {
			for (int k = 0; k < 64; k++)
				in[k] = (int16_t)lrint(2000 * gauss());
			ssb_feed(&r, in, 64, out);
		}
		printf("noise, 30 s: %u characters '%s'\n", ntext, text);
		CHECK(ntext < 20);
	}
	printf("ssbTest: %d checks, %d failures\n", checks, fails);
	return fails != 0;
}
