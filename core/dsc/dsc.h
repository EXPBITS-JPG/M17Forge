// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// Digital selective calling on VHF channel 70 (ITU-R M.493, docs/spec/dsc.md): 1200 bit/s, tones of 1300 and 2100 Hz on
// an FM carrier. Receive only. No RTOS, no board.
#ifndef DSC_H
#define DSC_H

#include <stdbool.h>
#include <stdint.h>

#define DSC_HZ		156525000u
#define DSC_RATE_HZ	32000u
#define DSC_SYMBOLS	40u
#define DSC_NO_POS	INT32_MIN

enum { DSC_DISTRESS = 112, DSC_ALL_SHIPS = 116, DSC_GROUP = 114, DSC_INDIVIDUAL = 120, DSC_AREA = 102, DSC_AUTO = 123 };
enum { DSC_ROUTINE = 100, DSC_SAFETY = 108, DSC_URGENCY = 110 };	// category, and DSC_DISTRESS

typedef struct {
	uint8_t format, category;
	uint32_t from, to;		// MMSI, 0 none
	uint8_t nature;			// of distress, 100..; 0 none
	uint8_t tc1, tc2;		// telecommands, 0 none
	uint16_t channel;		// the VHF channel to work on, 0 none
	int32_t lat_e6, lon_e6;		// DSC_NO_POS unknown
	uint8_t eos;			// 117 asks for an acknowledgment, 122 is one, 127 neither
} dsc_msg_t;

typedef void (*dsc_fn_t)(const dsc_msg_t *m, void *ctx);

typedef struct {
	dsc_fn_t fn;
	void *ctx;
	int32_t acc, dc;
	uint8_t nacc, at, ph;		// the decimator, the window's place, the tones' phase
	int16_t win[8][4];		// each sample times both tones, I and Q
	int32_t sum[4];
	uint16_t clock;
	bool level;
	uint32_t bits;			// the last 30, the newest lowest
	int8_t pos;			// the symbol coming in, -1: no phasing yet
	uint8_t nbit;
	uint8_t sym[2u * DSC_SYMBOLS + 20u];	// from the phasing on, 0xFF bad
	uint32_t synced, good;
} dsc_rx_t;

void dsc_init(dsc_rx_t *d, dsc_fn_t fn, void *ctx);
// Discriminator samples at DSC_RATE_HZ, any scale, either way up
void dsc_feed(dsc_rx_t *d, const int16_t *s, uint16_t n);
// n symbols from the format specifier (once) to the check symbol. False: not a message this reads
bool dsc_parse(const uint8_t *s, unsigned n, dsc_msg_t *m);

#endif
