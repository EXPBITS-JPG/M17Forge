// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// TETRAPOL downlink bits from an FM discriminator: GMSK (PAS 0001-2), 8000 bit/s in a 12.5 kHz channel, receive only.
// The deviation's sign is the bit as sent; how far it is from zero says how sure the bit is, for the decoder.
#ifndef TETRAPOL_FM_H
#define TETRAPOL_FM_H

#include <stdbool.h>
#include <stdint.h>

#define TETRAPOL_BIT_RATE	8000u
#define TETRAPOL_FM_TAPS_MAX	32	// a power of two
#define TETRAPOL_FM_EQ_MAX	16
#define TETRAPOL_SOFT_MAX	31	// a soft bit: -31 a sure 0, 31 a sure 1

typedef struct {
	int16_t tap[TETRAPOL_FM_TAPS_MAX], in[2 * TETRAPOL_FM_TAPS_MAX];	// each sample twice: the newest n in one piece
	uint8_t n_taps, pos;
	int32_t step, next;		// samples a bit; to the next half bit's instant from the newest sample; Q16
	int32_t last, mid, cross;	// the filtered sample before; at the half bit; at the half bit before
	uint8_t bits;			// the last ones, the newest in bit 0
	int32_t dc, span;		// the carrier's offset; how far from it the second of two equal bits comes out; Q8
	int32_t top, bot;		// the highest and lowest since the last window began
	uint8_t win;			// bits into the window
	uint8_t loose;			// how far crossings are from the middle, averaged: 0 on it, 255 the whole deviation
	bool held;			// the clock is on the bits
	bool half;
} tetrapol_fm_t;

// rate_hz: 24000 to 48000. counts_per_khz: the samples for 1 kHz of deviation, through eq. eq: the tap's inverse, up to
// TETRAPOL_FM_EQ_MAX taps, Q14, the newest sample first (hal_baseband_t.rx_wide_eq), or NULL
bool tetrapol_fm_open(tetrapol_fm_t *m, uint32_t rate_hz, uint16_t counts_per_khz, const int16_t *eq, uint8_t eq_n);
// One sample; true: a bit is out, in soft
bool tetrapol_fm_push(tetrapol_fm_t *m, int16_t x, int8_t *soft);
// The carrier's offset, in the tap's counts
int32_t tetrapol_fm_offset(const tetrapol_fm_t *m);

#endif
