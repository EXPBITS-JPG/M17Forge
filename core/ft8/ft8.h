// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// FT8 receive (docs/spec/ft8.md): the sound of a 15 second slot kept at 3 bits a sample, its spectra worked out a strip
// of frequencies at a time, whole numbers only. No RTOS, no board. The search and the bits' likelihoods follow ft8_lib
// (https://github.com/kgoba/ft8_lib, Copyright (c) 2018 Karlis Goba, MIT)
#ifndef FT8_H
#define FT8_H

#include <stdbool.h>
#include <stdint.h>

#define FT8_IN_HZ	32000u
#define FT8_RATE_HZ	3200u		// of the pairs kept: 1300 Hz to each side of 1500
#define FT8_SYMBOL	512u
#define FT8_TAPS	160u
#define FT8_RING	56320u		// pairs, 17.6 s: a slot, and the time to read it
#ifndef FT8_STRIP
#define FT8_STRIP	50u		// tones (6.25 Hz) worked out at a time, the last 7 only as tops
#endif
#define FT8_ROWS	188u		// half symbols
#define FT8_FFT		256u		// at a quarter of the pairs' rate
#define FT8_ZOOM	24u		// taps of a strip's filter
#define FT8_CALLS	32u

typedef struct {
	int8_t snr;			// dB in 2500 Hz
	int16_t dt_ms;			// how late it began, against half a second into the slot (as other programs give it)
	uint16_t hz;			// its lowest tone, in the sound
	char text[37];
} ft8_msg_t;

typedef void (*ft8_fn_t)(const ft8_msg_t *m, void *ctx);

typedef struct {
	// Taking the sound in
	volatile uint32_t step;
	uint32_t ph;
	int16_t hist[2][2u * FT8_TAPS];
	uint8_t at, phase;
	int16_t fir[FT8_TAPS / 2u];
	uint32_t size;			// the noise's mean size, x 256
	uint8_t pack[4], npack;
	volatile uint32_t n;		// pairs since the start, whole fours
	uint8_t ring[FT8_RING / 4u * 3u];
	// Reading it
	union {			// first the strip's spectra, then its messages
		struct {
			int16_t re[FT8_FFT], im[FT8_FFT];
			int32_t zoom[FT8_FFT];		// a strip's band: re << 16 + im, a ring
			int32_t part[FT8_ZOOM][2][8];	// each tap by each value of re, of im
		};
		struct {
			int8_t llr[174], msg[83][7];
			int16_t post[174];
		};
	};
	uint8_t mag[FT8_ROWS][2][FT8_STRIP];	// half dB
	struct { uint32_t hash; char call[12]; } calls[FT8_CALLS];
	uint8_t ncalls;
	uint8_t noise;			// the strip's, half dB
	uint32_t seen[24];
	uint8_t nseen;
	uint16_t tried, failed;		// candidates of the last slot
} ft8_t;

void ft8_init(ft8_t *f, uint32_t if_hz);
void ft8_tune(ft8_t *f, uint32_t if_hz);	// where the dial's frequency is in the samples; any task
void ft8_feed(ft8_t *f, const int16_t *s, uint16_t n);
void ft8_keep(ft8_t *f, int32_t re, int32_t im);	// a pair at FT8_RATE_HZ, as ft8_feed makes them

// The slot that began at the pair start (of f->n; before the first one: silence). Ready from FT8_READY pairs after.
// yield (or NULL) is called between pieces of work of some ms; false stops it
#define FT8_READY	(FT8_RATE_HZ * 144u / 10u)
void ft8_decode(ft8_t *f, uint32_t start, ft8_fn_t fn, void *ctx, bool (*yield)(void));

// 77 bits, the first highest of p[0], as text. False: a kind this doesn't read
bool ft8_text(ft8_t *f, const uint8_t p[10], char out[37]);

// Who sent a text and, when it says so, from where (grid empty: it doesn't). False: free text, or a call not known
bool ft8_from(const char *text, char call[12], char grid[5]);

#endif
