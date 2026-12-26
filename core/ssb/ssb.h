// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// Single sideband and Morse (docs/spec/ssb.md), from a receiver's raw output (hal_baseband_t.rx_wide_tap, HAL_WIDE_IF)
// tuned some kHz below: the oscillator, the filter and the gain are software. Receive only. No RTOS, no board.
#ifndef SSB_H
#define SSB_H

#include <stdbool.h>
#include <stdint.h>
#include "ssb/rtty.h"

#define SSB_RATE_HZ	32000u		// in
#define SSB_DECIM	4u		// to 8 kHz, what comes out
#define SSB_PRE		24u
#define SSB_TAPS	96u
#define SSB_PITCH_HZ	700u		// of a Morse carrier on the frequency
#define CW_MARKS	8u

typedef enum { SSB_USB, SSB_LSB, SSB_CW, SSB_RTTY, SSB_MODES } ssb_mode_t;

// Morse to text
typedef void (*cw_char_t)(char c, void *ctx);
typedef struct {
	cw_char_t fn;
	void *ctx;
	uint32_t acc;
	uint8_t nacc;
	int32_t avg, lo, hi;		// the level, the noise's mean and the carrier's top, x 256
	bool on, raw;
	uint16_t run, flip;		// this state's length, and how long the other has shown, in ticks of 2 ms
	uint16_t mark[CW_MARKS];	// the last ones
	uint8_t nmark;
	uint16_t dot;
	uint8_t code;			// a 1, then the elements: 0 dot, 1 dash
	bool spaced;
} cw_rx_t;

typedef struct {
	ssb_mode_t mode;
	volatile uint32_t step;		// of the first oscillator, a turn is 2^32
	uint32_t ph, ph2, step2;
	int16_t pre[2][2u * SSB_PRE];	// the two halves, each sample twice: the last ones are always in a row
	uint8_t pat, phase;
	int16_t hist[2][2u * SSB_TAPS];
	uint8_t hat;
	int16_t pre_fir[SSB_PRE / 2u], fir[SSB_TAPS / 2u];
	uint32_t env;			// what the gain follows, x 256
	uint16_t hang;
	union {
		cw_rx_t cw;
		rtty_rx_t rtty;
	};
	int32_t tty[2];			// four samples' sum
	uint8_t ntty;
} ssb_rx_t;

void ssb_init(ssb_rx_t *r, ssb_mode_t mode, uint32_t if_hz, cw_char_t fn, void *ctx);
void ssb_tune(ssb_rx_t *r, uint32_t if_hz);	// where the dial's frequency is in the samples; any task
// n samples in, at most n / SSB_DECIM + 1 out, at 8 kHz; returns how many
uint16_t ssb_feed(ssb_rx_t *r, const int16_t *s, uint16_t n, int16_t *out);

int32_t ssb_sin(uint32_t turn);		// Q14, a turn is 2^32

void cw_init(cw_rx_t *c, cw_char_t fn, void *ctx);
void cw_feed(cw_rx_t *c, uint32_t level);	// the carrier's size, 8000 a second
unsigned cw_wpm(const cw_rx_t *c);		// 0 not known

#endif
