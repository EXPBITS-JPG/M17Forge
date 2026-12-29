// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
//
// TETRAPOL speech decoder (RP-CELP, 6 kbit/s): 120 bits to 160 samples at 8 kHz, every 20 ms. Integer arithmetic.
// Three of the codec's tables are the TETRAPOL Forum's and not in this repository: the user takes them from the published
// specification (tools/tetrapol_tables.py).
#ifndef TETRAPOL_VOICE_H
#define TETRAPOL_VOICE_H

#include <stdbool.h>
#include <stdint.h>

#define TETRAPOL_PCM		160u
#define TETRAPOL_PAST		128u	// the longest lag, 105, and the interpolation filter's 5
#define TETRAPOL_TABLES_MAGIC	0x4C505443u	// "CTPL" little-endian
#define TETRAPOL_TABLES_VERSION	1u

typedef struct {			// as tools/tetrapol_tables.py writes them, little-endian
	uint32_t magic, version, len, crc;	// len: bytes after crc; crc: CRC-32 of those
	uint16_t gain[8];		// long term gains, Q12 (PAS 0001-7 table 6)
	uint16_t pulse[32];		// pulse gains (table 8)
	int16_t third[10];		// a third of a sample back, Q13; for two thirds it is read backwards (table 5)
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

// The room an image keeps for them, filled in on the user's computer; as built, empty
const tetrapol_voice_tables_t *tetrapol_tables_room(void);
bool tetrapol_tables_ok(const tetrapol_voice_tables_t *t);

void tetrapol_voice_open(tetrapol_voice_t *v, const tetrapol_voice_tables_t *t);
// data: a voice block's (tetrapol_block_t). Not ok: the last good frame goes on, and fades
void tetrapol_voice_decode(tetrapol_voice_t *v, const uint8_t data[15], bool ok, int16_t pcm[TETRAPOL_PCM]);

#endif
