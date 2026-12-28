// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2022 Tapparel Joachim @EPFL,TCL (github.com/tapparelj/gr-lora_sdr)
// Copyright (c) 2026 M17Forge contributors
// A LoRa packet as a list of chirps (lora_tx.h)
#include <stdbool.h>
#include "lora_tx.h"

#define ROWS		(LORA_SF - 2u)		// bits a symbol carries, the two lowest left out
#define CR		1u			// 4/5
#define SYNC		0x12u

static uint16_t crc16(const uint8_t *p, uint8_t n)
{
	uint16_t c = 0;

	for (uint8_t i = 0; i + 2u < n; i++) {
		c ^= (uint16_t)(p[i] << 8);
		for (uint8_t b = 0; b < 8; b++)
			c = (uint16_t)(c << 1 ^ (c & 0x8000u ? 0x1021u : 0u));
	}
	return (uint16_t)(c ^ p[n - 1u] ^ p[n - 2u] << 8);
}

static uint8_t bit(uint8_t v, uint8_t i) { return v >> i & 1u; }

// Nibble i of the frame: the header's 5, the payload whitened, low nibble first, the CRC
typedef struct {
	const uint8_t *p;
	uint8_t len, white;
	uint16_t crc;
} frame_t;

static uint8_t nibble(frame_t *f, uint16_t i)
{
	uint8_t a = f->len >> 4, b = f->len & 15u, c = CR << 1 | 1u;

	switch (i) {
	case 0: return a;
	case 1: return b;
	case 2: return c;
	case 3: return bit(a, 3) ^ bit(a, 2) ^ bit(a, 1) ^ bit(a, 0);
	case 4:
		return (uint8_t)((bit(a, 3) ^ bit(b, 3) ^ bit(b, 2) ^ bit(b, 1) ^ bit(c, 0)) << 3 |
				 (bit(a, 2) ^ bit(b, 3) ^ bit(b, 0) ^ bit(c, 3) ^ bit(c, 1)) << 2 |
				 (bit(a, 1) ^ bit(b, 2) ^ bit(b, 0) ^ bit(c, 2) ^ bit(c, 1) ^ bit(c, 0)) << 1 |
				 (bit(a, 0) ^ bit(b, 1) ^ bit(c, 3) ^ bit(c, 2) ^ bit(c, 1) ^ bit(c, 0)));
	default: break;
	}
	i = (uint16_t)(i - 5u);
	if (i < 2u * f->len) {
		uint8_t v = f->p[i / 2u] ^ f->white;
		if (i & 1u) {
			uint8_t w = f->white;
			f->white = (uint8_t)(w << 1 | (bit(w, 7) ^ bit(w, 5) ^ bit(w, 4) ^ bit(w, 3)));
			return v >> 4;
		}
		return v & 15u;
	}
	i = (uint16_t)(i - 2u * f->len);
	return i < 4u ? f->crc >> 4u * i & 15u : 0u;
}

// The codeword, its first bit sent highest: 4/8 in the header's block, 4/5 after it
static uint8_t code(uint8_t n, bool head)
{
	uint8_t d = (uint8_t)(bit(n, 0) << 3 | bit(n, 1) << 2 | bit(n, 2) << 1 | bit(n, 3));

	if (!head)
		return (uint8_t)(d << 1 | (bit(n, 0) ^ bit(n, 1) ^ bit(n, 2) ^ bit(n, 3)));
	return (uint8_t)(d << 4 | (bit(n, 0) ^ bit(n, 1) ^ bit(n, 2)) << 3 | (bit(n, 1) ^ bit(n, 2) ^ bit(n, 3)) << 2 |
			 (bit(n, 0) ^ bit(n, 1) ^ bit(n, 3)) << 1 | (bit(n, 0) ^ bit(n, 2) ^ bit(n, 3)));
}

uint16_t lora_symbols(const uint8_t *p, uint8_t len, uint16_t out[LORA_SYMS_MAX])
{
	if (len < 2u || len > LORA_LEN_MAX)
		return 0;
	frame_t f = { .p = p, .len = len, .white = 0xFF, .crc = crc16(p, len) };
	uint16_t total = LORA_SYMS(len), n = 0, at = 0;

	while (n < total) {
		uint8_t cw[ROWS], cols = n == 0 ? 8u : 4u + CR;
		for (uint8_t i = 0; i < ROWS; i++)
			cw[i] = code(nibble(&f, at++), n == 0);
		for (uint8_t i = 0; i < cols; i++) {		// the diagonal interleaver, a parity bit and a zero
			uint16_t v = 0, g;
			uint8_t par = 0;
			for (uint8_t j = 0; j < ROWS; j++) {
				uint8_t b = bit(cw[(i + 2u * ROWS - j - 1u) % ROWS], (uint8_t)(cols - 1u - i));
				v = (uint16_t)(v << 1 | b);
				par ^= b;
			}
			g = v = (uint16_t)((v << 1 | par) << 1);
			for (uint8_t s = 1; s < LORA_SF; s++)
				g ^= v >> s;
			out[n++] = (uint16_t)((g + 1u) & (LORA_CHIPS - 1u));
		}
	}
	return n;
}

#define HEAD_CHIPS	((LORA_PREAMBLE + 4u) * LORA_CHIPS + LORA_CHIPS / 4u)

uint32_t lora_air_us(uint16_t nsyms) { return (HEAD_CHIPS + nsyms * LORA_CHIPS) * 8u; }

int32_t lora_offset_hz(const uint16_t *syms, uint16_t nsyms, uint32_t t_us)
{
	const uint32_t down = (LORA_PREAMBLE + 2u) * LORA_SYM_US, data = HEAD_CHIPS * 8u;
	uint32_t sym = 0, at;

	if (t_us >= data) {
		uint32_t n = (t_us - data) / LORA_SYM_US;
		at = (t_us - data) % LORA_SYM_US;
		sym = n < nsyms ? syms[n] : 0u;
	} else {
		at = t_us >= down ? (t_us - down) % LORA_SYM_US : t_us % LORA_SYM_US;
		if (t_us < down && t_us >= LORA_PREAMBLE * LORA_SYM_US)
			sym = t_us < (LORA_PREAMBLE + 1u) * LORA_SYM_US ? (SYNC >> 4) << 3 : (SYNC & 15u) << 3;
	}
	at = (at + sym * 8u) % LORA_SYM_US;
	int32_t hz = (int32_t)(at * 15625u / 4096u) - (int32_t)(LORA_BW / 2u);	// 125 kHz in 32768 us
	return t_us >= down && t_us < data ? -hz : hz;
}

uint32_t lora_phase(const uint16_t *syms, uint16_t nsyms, uint32_t t16)
{
	const uint32_t sym16 = LORA_SYM_US * 16u, down = (LORA_PREAMBLE + 2u) * sym16, data = HEAD_CHIPS * 8u * 16u;
	uint32_t t = t16 / sym16, at, s = 0;

	if (t16 >= data) {
		t = (t16 - data) / sym16;
		at = (t16 - data) % sym16;
		s = t < nsyms ? syms[t] : 0u;
	} else {
		at = t16 >= down ? (t16 - down) % sym16 : t16 % sym16;
		if (t16 < down && t >= LORA_PREAMBLE)
			s = t == LORA_PREAMBLE ? (SYNC >> 4) << 3 : (SYNC & 15u) << 3;
	}
	// (x^2 / T - x) / 16 cycles, x in us from the chirp's low end; a whole chirp adds none, all of it modulo a cycle
	uint32_t from = s * 128u, x = at + from;
	uint32_t ph = (x * x << 5) - (x << 24) - ((from * from << 5) - (from << 24));
	if (x >= sym16)
		ph -= (x - sym16) << 25;
	return t16 >= down && t16 < data ? 0u - ph : ph;
}
