// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// The FT8 receiver (core/ft8): messages packed and coded here, sent through the front end with noise, several at once,
// early and late; and the text of each kind
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ft8/ft8.h"
#include "ft8/ft8_ldpc.h"

static int checks, fails;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

enum { IN = 32000 * 15 };

static ft8_t f;
static double air[IN];
static ft8_msg_t got[32];
static unsigned ngot;

static double gauss(void)
{
	double u = (rand() + 1.0) / (RAND_MAX + 2.0), v = rand() / (double)RAND_MAX;

	return sqrt(-2 * log(u)) * cos(2 * M_PI * v);
}

static void put(uint8_t *p, unsigned at, unsigned n, uint64_t v)
{
	for (unsigned i = 0; i < n; i++, at++)
		if (v >> (n - 1u - i) & 1u)
			p[at / 8] |= (uint8_t)(0x80u >> at % 8);
}

// --- The sender ---

static uint32_t pack_call(const char *c6)	// six places, the digit third
{
	static const char s[] = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
	uint32_t v = (uint32_t)(strchr(s, c6[0]) - s);

	v = v * 36 + (uint32_t)(strchr(s, c6[1]) - s) - 1;
	v = v * 10 + (uint32_t)(c6[2] - '0');
	for (int i = 3; i < 6; i++)
		v = v * 27 + (c6[i] == ' ' ? 0 : (uint32_t)(c6[i] - 'A' + 1));
	return v + 2063592u + 4194304u;
}

static void standard(uint8_t p[12], uint32_t to, uint32_t from, unsigned r, uint32_t g)
{
	memset(p, 0, 12);
	put(p, 0, 28, to);
	put(p, 29, 28, from);
	put(p, 58, 1, r);
	put(p, 59, 15, g);
	put(p, 74, 3, 1);
}

static uint32_t grid(const char *g) { return (uint32_t)(((g[0] - 'A') * 18 + g[1] - 'A') * 100 + (g[2] - '0') * 10 + g[3] - '0'); }

static void code(const uint8_t p[12], uint8_t tones[79])
{
	static const uint8_t costas[7] = { 3, 1, 4, 0, 6, 5, 2 }, gray[8] = { 0, 1, 3, 2, 5, 6, 4, 7 };
	static uint8_t row[83][175];
	uint8_t bit[174] = { 0 };
	uint16_t crc = 0;

	for (unsigned i = 0; i < 77; i++)
		bit[i] = p[i / 8] >> (7 - i % 8) & 1;
	for (unsigned i = 0; i < 82; i++) {
		unsigned top = (crc >> 13 & 1u) ^ (i < 77 ? bit[i] : 0u);	// a bit at a time

		crc = (uint16_t)((crc << 1 ^ (top ? 0x2757u : 0u)) & 0x3FFFu);
	}
	for (unsigned i = 0; i < 14; i++)
		bit[77 + i] = crc >> (13 - i) & 1;
	// The parity bits, from the checks: 83 equations, 83 unknowns
	memset(row, 0, sizeof row);
	for (unsigned c = 0; c < 83; c++)
		for (unsigned k = 0; k < 7 && ft8_checks[c][k]; k++) {
			unsigned b = ft8_checks[c][k] - 1u;

			if (b < 91)
				row[c][174] ^= bit[b];
			else
				row[c][b] ^= 1;
		}
	for (unsigned c = 0; c < 83; c++) {
		unsigned r = c;

		while (r < 83 && !row[r][91 + c])
			r++;
		CHECK(r < 83);
		if (r == 83)
			return;
		for (unsigned k = 91; k < 175; k++) {
			uint8_t t = row[c][k];

			row[c][k] = row[r][k];
			row[r][k] = t;
		}
		for (r = 0; r < 83; r++)
			if (r != c && row[r][91 + c])
				for (unsigned k = 91; k < 175; k++)
					row[r][k] ^= row[c][k];
	}
	for (unsigned c = 0; c < 83; c++)
		bit[91 + c] = row[c][174];
	for (unsigned i = 0, k = 0; i < 79; i++) {
		if (i % 36 < 7) {
			tones[i] = costas[i % 36];
			continue;
		}
		tones[i] = gray[bit[k] << 2 | bit[k + 1] << 1 | bit[k + 2]];
		k += 3;
	}
}

// At the dial's 6000 Hz of IF. The noise is 1 a sample: 2500 Hz of the 16000 hold 2500 / 16000 of it
static void add(const uint8_t p[12], double hz, double late_s, double snr)
{
	uint8_t tones[79];
	double a = sqrt(2 * 2500.0 / 16000 * pow(10, snr / 10)), ph = 0;
	long at = lrint(late_s * 32000);

	code(p, tones);
	for (long i = 0; i < 79 * 5120; i++) {
		ph += 2 * M_PI * (6000 + hz + 6.25 * tones[i / 5120]) / 32000;
		if (at + i >= 0 && at + i < IN)
			air[at + i] += a * sin(ph);
	}
}

static void quiet(void)
{
	for (int i = 0; i < IN; i++)
		air[i] = gauss();
}

static void on(const ft8_msg_t *m, void *ctx)
{
	(void)ctx;
	if (ngot < 32)
		got[ngot++] = *m;
}

static void receive(void)
{
	static int16_t in[IN];

	for (int i = 0; i < IN; i++)
		in[i] = (int16_t)lrint(400 * air[i]);
	ft8_init(&f, 6000);
	for (int i = 0; i < IN; i += 128)
		ft8_feed(&f, in + i, 128);
	ngot = 0;
	ft8_decode(&f, 0, on, NULL, NULL);
}

static const ft8_msg_t *find(const char *t)
{
	for (unsigned i = 0; i < ngot; i++)
		if (strcmp(got[i].text, t) == 0)
			return &got[i];
	return NULL;
}

int main(void)
{
	uint8_t p[12];
	char t[37];
	const ft8_msg_t *m;

	// Text alone: each kind
	ft8_init(&f, 6000);
	standard(p, 2, pack_call(" K1ABC"), 0, grid("FN42"));
	CHECK(ft8_text(&f, p, t) && strcmp(t, "CQ K1ABC FN42") == 0);
	standard(p, pack_call(" K1ABC"), pack_call(" W9XYZ"), 1, 32400 + 35 - 11);
	CHECK(ft8_text(&f, p, t) && strcmp(t, "K1ABC W9XYZ R-11") == 0);
	standard(p, pack_call(" K1ABC"), pack_call(" W9XYZ"), 0, 32400 + 35 + 7);
	CHECK(ft8_text(&f, p, t) && strcmp(t, "K1ABC W9XYZ +07") == 0);
	standard(p, pack_call(" K1ABC"), pack_call(" W9XYZ"), 0, 32400 + 3);
	CHECK(ft8_text(&f, p, t) && strcmp(t, "K1ABC W9XYZ RR73") == 0);
	standard(p, pack_call(" K1ABC"), pack_call(" W9XYZ"), 0, 32401);
	CHECK(ft8_text(&f, p, t) && strcmp(t, "K1ABC W9XYZ") == 0);
	standard(p, 3 + 73, pack_call(" W9XYZ"), 0, grid("EN37"));
	CHECK(ft8_text(&f, p, t) && strcmp(t, "CQ 073 W9XYZ EN37") == 0);
	standard(p, 1003 + 4 * 27 + 24, pack_call(" W9XYZ"), 0, grid("EN37"));
	CHECK(ft8_text(&f, p, t) && strcmp(t, "CQ DX W9XYZ EN37") == 0);
	standard(p, 2063591, pack_call(" W9XYZ"), 0, 0);
	CHECK(!ft8_text(&f, p, t));		// a token nobody defined

	// Free text: "TNC 73" at the right of 13 places, in base 42
	static const char set[] = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ+-./?";
	uint64_t v = 0;

	for (const char *c = "TNC 73"; *c; c++)
		v = v * 42 + (uint64_t)(strchr(set, *c) - set);
	memset(p, 0, 12);
	put(p, 7, 64, v);
	CHECK(ft8_text(&f, p, t) && strcmp(t, "TNC 73") == 0);

	// A call that isn't standard, and then its hash alone
	static const char c38[] = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ/";
	uint64_t w = 0, h = 0;

	for (const char *c = "PJ4/K1ABC"; *c; c++)
		w = w * 38 + (uint64_t)(strchr(c38, *c) - c38);
	for (int i = 0; i < 11; i++)
		h = h * 38 + (i < 9 ? (uint64_t)(strchr(c38, "PJ4/K1ABC"[i]) - c38) : 0);
	h = h * 47055833459ull >> 42;
	standard(p, 2063592u + (uint32_t)h, pack_call(" W9XYZ"), 0, 32404);
	CHECK(ft8_text(&f, p, t) && strcmp(t, "<...> W9XYZ 73") == 0);	// not heard yet
	memset(p, 0, 12);
	put(p, 12, 58, w);
	put(p, 73, 1, 1);
	put(p, 74, 3, 4);
	CHECK(ft8_text(&f, p, t) && strcmp(t, "CQ PJ4/K1ABC") == 0);
	standard(p, 2063592u + (uint32_t)h, pack_call(" W9XYZ"), 0, 32404);
	CHECK(ft8_text(&f, p, t) && strcmp(t, "<PJ4/K1ABC> W9XYZ 73") == 0);

	// Who and where from
	static const struct { const char *text, *call, *grid; } who[] = {
		{ "CQ K1ABC FN42", "K1ABC", "FN42" }, { "CQ DX K1ABC FN42", "K1ABC", "FN42" }, { "CQ PJ4/K1ABC", "PJ4/K1ABC", "" },
		{ "K1ABC W9XYZ EN37", "W9XYZ", "EN37" }, { "K1ABC W9XYZ R EN37", "W9XYZ", "EN37" }, { "K1ABC W9XYZ R-11", "W9XYZ", "" },
		{ "K1ABC W9XYZ RR73", "W9XYZ", "" }, { "K1ABC W9XYZ", "W9XYZ", "" }, { "<...> W9XYZ 73", "W9XYZ", "" },
		{ "W9XYZ <PJ4/K1ABC> -03", "PJ4/K1ABC", "" }, { "W9XYZ <...> -03", NULL, NULL }, { "TNC 73", NULL, NULL },
		{ "TU 73 GL", NULL, NULL }, { "HELLO", NULL, NULL }, { "GL 2 ALL 73", NULL, NULL },
	};
	for (unsigned i = 0; i < sizeof who / sizeof who[0]; i++) {
		char c12[12], g5[5];
		bool ok = ft8_from(who[i].text, c12, g5);

		CHECK(ok == (who[i].call != NULL) && (!ok || (strcmp(c12, who[i].call) == 0 && strcmp(g5, who[i].grid) == 0)));
	}

	// Noise alone says nothing
	srand(1);
	quiet();
	receive();
	CHECK(ngot == 0);

	// Six at once, weak and strong, early and late, at the band's ends; two 60 Hz apart
	static const struct { double hz, late, snr; } s[6] = {
		{ 206, 0.5, -10 }, { 900, -0.2, -8 }, { 960, 1.2, -8 }, { 1500, 0.0, 5 }, { 2100, 0.7, -14 }, { 2750, 0.3, -10 },
	};
	char call[8] = " K1ABA", want[6][24];

	quiet();
	for (int i = 0; i < 6; i++) {
		call[5] = (char)('A' + i);
		standard(p, 2, pack_call(call), 0, grid("FN42"));
		(void)snprintf(want[i], sizeof want[i], "CQ %s FN42", call + 1);
		add(p, s[i].hz, s[i].late, s[i].snr);
	}
	receive();
	for (int i = 0; i < 6; i++) {
		m = find(want[i]);
		CHECK(m != NULL);
		if (m == NULL) {
			printf("  %s\n", want[i]);
			continue;
		}
		printf("  %.0f dB read as %d\n", s[i].snr, m->snr);
		CHECK(fabs(m->hz - s[i].hz) <= 4);
		CHECK(fabs(m->dt_ms - (s[i].late * 1000 - 500)) <= 90);
		CHECK(fabs(m->snr - s[i].snr) <= 4);
	}
	CHECK(ngot == 6);

	// How weak: ten slots at each level
	static const struct { double snr; int least; } weak[3] = { { -15, 9 }, { -17, 7 }, { -25, 0 } };

	for (int l = 0; l < 3; l++) {
		int ok = 0;

		for (int i = 0; i < 10; i++) {
			quiet();
			standard(p, 2, pack_call(" K1ABC"), 0, grid("FN42"));
			add(p, 700 + 131.3 * i, 0.08 * i, weak[l].snr);
			receive();
			ok += find("CQ K1ABC FN42") != NULL;
			CHECK(ngot <= 1);
		}
		printf("%.0f dB: %d of 10\n", weak[l].snr, ok);
		CHECK(ok >= weak[l].least);
	}
	printf("ft8Test: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
