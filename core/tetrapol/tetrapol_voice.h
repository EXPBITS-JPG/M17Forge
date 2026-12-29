// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
//
// TETRAPOL speech decoder (RP-CELP, 6 kbit/s): 120 bits to 160 samples at 8 kHz, every 20 ms. Integer arithmetic.
// The codec's tables are not in this repository: the caller brings them.
#ifndef TETRAPOL_VOICE_H
#define TETRAPOL_VOICE_H

#include <stdbool.h>
#include <stdint.h>

#define TETRAPOL_PCM		160u
#define TETRAPOL_PAST		128u	// the longest lag, 105, and the interpolation filter's 16

typedef struct {
	uint8_t order[120];		// which bit of the frame each parameter bit is, from its high bit; the parameters:
					// 10 log area ratios, then lag, gain, pulse gain, pulse spacing and pulses of 3 parts
	int16_t lar[10][2];		// their first and last values, Q12
	uint16_t gain[8];		// long term gains, Q12
	uint16_t pulse[32];		// pulse gains
	int16_t third[32];		// a third of a sample back, Q15; for two thirds it is read backwards
	uint8_t phase_bits[4], pulses[4], spacing[4];
} tetrapol_voice_tables_t;

typedef struct {
	const tetrapol_voice_tables_t *t;
	int32_t exc[TETRAPOL_PAST + TETRAPOL_PCM];	// Q4
	int32_t lat[11];		// the lattice's delays, Q4
	int16_t lar[10];
	uint8_t last[15];
	uint8_t lost;
	int32_t dc;
} tetrapol_voice_t;

void tetrapol_voice_open(tetrapol_voice_t *v, const tetrapol_voice_tables_t *t);
// data: a voice block's (tetrapol_block_t). Not ok: the last good frame goes on, and fades
void tetrapol_voice_decode(tetrapol_voice_t *v, const uint8_t data[15], bool ok, int16_t pcm[TETRAPOL_PCM]);

#endif
