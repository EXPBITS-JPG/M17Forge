// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// QR code, version 3-L (qr.h)
#include <string.h>
#include "qr/qr.h"

#define DATA	55u
#define CHECK	15u
#define FORMAT	0x77C4u			// level L, mask 0, with its BCH and mask

static uint8_t mul(uint8_t a, uint8_t b)	// GF(256), 0x11D
{
	uint8_t r = 0;

	for (; b; b >>= 1) {
		if (b & 1u)
			r ^= a;
		a = (uint8_t)(a << 1 ^ (a & 0x80u ? 0x1Du : 0u));
	}
	return r;
}

static void check(const uint8_t *d, uint8_t *c)
{
	uint8_t g[CHECK] = { 0 }, root = 1;

	g[CHECK - 1u] = 1;			// the generator, its first coefficient (1) left out
	for (unsigned i = 0; i < CHECK; i++) {
		for (unsigned j = 0; j < CHECK; j++)
			g[j] = (uint8_t)(mul(g[j], root) ^ (j + 1u < CHECK ? g[j + 1u] : 0u));
		root = mul(root, 2);
	}
	memset(c, 0, CHECK);
	for (unsigned i = 0; i < DATA; i++) {
		uint8_t f = d[i] ^ c[0];

		memmove(c, c + 1, CHECK - 1u);
		c[CHECK - 1u] = 0;
		for (unsigned j = 0; j < CHECK; j++)
			c[j] ^= mul(g[j], f);
	}
}

static void set(qr_t *q, unsigned x, unsigned y, bool dark)
{
	if (dark)
		q->row[y] |= 1u << x;
	else
		q->row[y] &= ~(1u << x);
}

// Finders with their borders and the format, the timing lines, the alignment mark
static bool fixed(unsigned x, unsigned y)
{
	return (x < 9u && y < 9u) || (x >= QR_SIDE - 8u && y < 9u) || (x < 9u && y >= QR_SIDE - 8u) || x == 6u || y == 6u ||
	       (x >= 20u && x <= 24u && y >= 20u && y <= 24u);
}

static void square(qr_t *q, unsigned cx, unsigned cy, unsigned r)	// rings around a middle
{
	for (unsigned y = cy - r; y <= cy + r; y++)
		for (unsigned x = cx - r; x <= cx + r; x++) {
			unsigned dx = x > cx ? x - cx : cx - x, dy = y > cy ? y - cy : cy - y, d = dx > dy ? dx : dy;

			set(q, x, y, d == r || d + 2u <= r);
		}
}

bool qr_make(qr_t *q, const char *text)
{
	uint8_t w[DATA + CHECK];
	size_t n = strlen(text);
	unsigned at = 0;

	if (n > QR_TEXT)
		return false;
	memset(w, 0, sizeof w);
	w[0] = (uint8_t)(0x40u | n >> 4);		// bytes, how many, then each across two codewords
	w[1] = (uint8_t)(n << 4);
	for (size_t i = 0; i < n; i++) {
		w[i + 1u] |= (uint8_t)text[i] >> 4;
		w[i + 2u] = (uint8_t)((uint8_t)text[i] << 4);
	}
	for (size_t i = n + 2u; i < DATA; i++)
		w[i] = (i - n) & 1u ? 0x11u : 0xECu;
	check(w, w + DATA);

	memset(q, 0, sizeof *q);
	for (unsigned i = 8; i < QR_SIDE - 8u; i++) {
		set(q, i, 6, !(i & 1u));
		set(q, 6, i, !(i & 1u));
	}
	square(q, 3, 3, 3);
	square(q, QR_SIDE - 4u, 3, 3);
	square(q, 3, QR_SIDE - 4u, 3);
	square(q, 22, 22, 2);
	set(q, 8, QR_SIDE - 8u, true);
	for (unsigned i = 0; i < 15u; i++) {		// the format twice, its lowest bit first
		bool b = (FORMAT >> i & 1u) != 0;

		set(q, 8, i < 6u ? i : i < 8u ? i + 1u : QR_SIDE - 15u + i, b);
		set(q, i < 8u ? QR_SIDE - 1u - i : i == 8u ? 7u : 14u - i, 8, b);
	}
	for (unsigned c = 0; c < (QR_SIDE - 1u) / 2u; c++) {	// pairs of columns from the right, up and down in turn
		unsigned right = QR_SIDE - 1u - 2u * c;

		if (right <= 6u)
			right--;
		for (unsigned i = 0; i < QR_SIDE; i++)
			for (unsigned k = 0; k < 2u; k++) {
				unsigned x = right - k, y = c & 1u ? i : QR_SIDE - 1u - i;

				if (fixed(x, y))
					continue;
				bool b = at < sizeof w * 8u && (w[at / 8u] >> (7u - at % 8u) & 1u);

				at++;
				set(q, x, y, b != (((x + y) & 1u) == 0));
			}
	}
	return true;
}
