// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// ACARS, the text messages of airliners (ARINC 618, docs/spec/acars.md): 2400 bit/s MSK on an AM carrier of the air
// band, from its envelope. Receive only. No RTOS, no board.
#ifndef ACARS_H
#define ACARS_H

#include <stdbool.h>
#include <stdint.h>

#define ACARS_RATE_HZ	32000u
#define ACARS_TAPS	28u
#define ACARS_FRAME	244u		// mode to the check, 220 of text

typedef struct {
	char reg[8];			// aircraft, without its leading dots
	char flight[7];			// downlinks, or empty
	char label[3];
	char mode, block;		// block: a digit from an aircraft, a letter from the ground
	bool more;			// another block follows
	uint8_t fixed;			// characters repaired
	char text[221];
} acars_msg_t;

typedef void (*acars_fn_t)(const acars_msg_t *m, void *ctx);

typedef struct {
	acars_fn_t fn;
	void *ctx;
	int16_t hist[ACARS_TAPS];
	uint8_t at;
	bool odd;
	int32_t dc, level;		// the mean, x 256, and the mean size past it
	int32_t mix[32][2];		// the audio against 1800 Hz
	uint8_t mat;
	uint32_t time;			// in bits, Q16: the carrier's phase is 3/4 turn of each
	uint32_t due;			// the time of the next bit, half past
	uint32_t sub;			// what is left of it below Q16
	int32_t was[3];			// the axis read two bits ago, the last bit's, and its other axis
	uint32_t bits;
	bool in;
	uint8_t settle;			// bits until the phase's error counts again
	uint8_t nbit, bad;
	uint16_t n, end;		// characters; where the check starts, 0 not yet
	uint8_t frame[ACARS_FRAME];
	acars_msg_t msg;
	uint32_t synced, good;
} acars_rx_t;

void acars_init(acars_rx_t *d, acars_fn_t fn, void *ctx);
void acars_feed(acars_rx_t *d, const int16_t *s, uint16_t n);

#endif
