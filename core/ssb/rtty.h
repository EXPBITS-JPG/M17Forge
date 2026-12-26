// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// Radioteletype to text (docs/spec/ssb.md 3): 45.45 baud, 170 Hz apart, ITA2. Fed with the signal at zero, both halves,
// the middle between the two tones at 0 Hz. No RTOS, no board.
#ifndef RTTY_H
#define RTTY_H

#include <stdbool.h>
#include <stdint.h>

#define RTTY_RATE_HZ	2000u
#define RTTY_BIT	44u		// samples
#define RTTY_SHIFT_HZ	170u
#define RTTY_OFFS	7u		// tunings listened to at once, 20 Hz apart
#define RTTY_HOLD	4u		// characters kept back until the text is believed

typedef void (*rtty_char_t)(char c, void *ctx);

typedef struct {			// one side up, or the other
	uint8_t state, wait;		// 0 waits for a start bit, 1 to 7 the bits
	uint8_t code, trust, held;
	bool figures, was;
	char hold[RTTY_HOLD];
} rtty_uart_t;

typedef struct {
	rtty_char_t fn;
	void *ctx;
	int16_t x[2][RTTY_BIT];		// the last bit's samples
	uint8_t at, off;
	uint16_t since;
	uint32_t n;
	int32_t sum[RTTY_OFFS][2][2];	// each tuning's two tones over the last bit
	int32_t size[RTTY_OFFS];	// how much of the signal they take
	int32_t level;			// all of the signal, in the same units
	int32_t peak[2];
	rtty_uart_t u[2];
	uint8_t side;			// the one that writes
} rtty_rx_t;

void rtty_init(rtty_rx_t *r, rtty_char_t fn, void *ctx);
void rtty_feed(rtty_rx_t *r, int32_t re, int32_t im);	// a sample
bool rtty_reading(const rtty_rx_t *r);
int rtty_off_hz(const rtty_rx_t *r);	// where the signal is from the tuning

#endif
