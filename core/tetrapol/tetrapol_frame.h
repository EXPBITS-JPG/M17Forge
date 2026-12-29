// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// Frame layout, interleaving and scrambling after tetrapol-kit, by its authors (GPL-2.0, no version named)
//
// TETRAPOL downlink frames (PAS 0001-2 6.2, UHF): 160 bits every 20 ms, 8 of them synchronization. Soft bits in,
// decoded blocks out. The scrambling constant (SCR) is found from the signal when it isn't given.
#ifndef TETRAPOL_FRAME_H
#define TETRAPOL_FRAME_H

#include <stdbool.h>
#include <stdint.h>

#define TETRAPOL_FRAME_BITS	160u
#define TETRAPOL_CODED_BITS	152u
#define TETRAPOL_VOICE_BITS	120u
#define TETRAPOL_SCR_NONE	0xffu	// not known: look for it

enum { TETRAPOL_VOICE, TETRAPOL_DATA };

typedef struct {
	uint8_t type;		// TETRAPOL_VOICE or _DATA
	bool ok;		// its CRC is right
	uint8_t errs;		// coded bits corrected
	uint8_t fn;		// data: which block of a message this is, 0 to 3
	uint8_t asb;		// the two auxiliary signaling bits
	uint8_t data[15];	// data: 64 bits, voice: 120; the first in bit 0 of data[0]
} tetrapol_block_t;

typedef struct {
	int8_t in[168];		// the last soft bits: a sync word, a frame, the next sync word
	uint8_t pos;
	uint8_t left;		// bits until the next frame is in, while synchronized
	bool sync;
	uint8_t miss;		// sync words missed in a row
	uint8_t scr;		// TETRAPOL_SCR_NONE while looking
	uint8_t scr_try, scr_hits;
	uint8_t bad;		// frames that made no sense in a row
	bool scr_given;
} tetrapol_frame_t;

void tetrapol_frame_open(tetrapol_frame_t *f, uint8_t scr);
// One soft bit (tetrapol_fm.h); true: a frame is in, decoded in b
bool tetrapol_frame_push(tetrapol_frame_t *f, int8_t soft, tetrapol_block_t *b);
// A frame's 152 soft bits, for one scrambling constant
void tetrapol_frame_decode(const int8_t raw[TETRAPOL_CODED_BITS], uint8_t scr, tetrapol_block_t *b);
// A bit of a block
static inline uint8_t tetrapol_bit(const uint8_t *data, unsigned i) { return (data[i / 8u] >> (i & 7u)) & 1u; }

// The scrambling sequence, bit k (0 to 126), and the interleavers, for the test's transmitter
extern const uint8_t tetrapol_il_voice[TETRAPOL_CODED_BITS], tetrapol_il_data[TETRAPOL_CODED_BITS];
uint8_t tetrapol_scramble(unsigned k);
uint8_t tetrapol_precode(unsigned j);	// how many bits back bit j is precoded from, 1 or 2

#endif
