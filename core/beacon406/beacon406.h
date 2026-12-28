// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Manuel - EA7JRS (WAVE-X+, b406.h)
// Copyright (c) 2026 M17Forge contributors
// Cospas-Sarsat 406 MHz distress beacons of the first generation: EPIRB, ELT and PLB (docs/spec/beacon406.md). Receive
// only. No RTOS, no board.
#ifndef BEACON406_H
#define BEACON406_H

#include <stdbool.h>
#include <stdint.h>

#define B406_HZ		406031000u	// the channels in use, 406.025 to 406.040 MHz, are within a 25 kHz receiver's reach
#define B406_RATE_HZ	32000u
#define B406_BITS	144u		// of a long message; a short one is 112
#define B406_SPB	20u		// samples a bit, after the decimator
#define B406_READERS	3u		// messages read at once: a sync half a bit off can look right until it isn't
#define B406_NO_POS	INT32_MIN

typedef struct {
	char id[24];			// who it is, as its protocol says it
	char hex_id[16];		// the 15 digits it is registered by, its position left out
	const char *type;		// "EPIRB" (ships), "ELT" (aircraft), "PLB" (people), "SSAS" or ""
	uint16_t country;		// the MID, as in an MMSI
	int32_t lat_e6, lon_e6;		// B406_NO_POS: not sent
	bool self_test, test;		// a self test, or a protocol for tests: no emergency
	uint8_t fixed;			// bits corrected
} b406_msg_t;

typedef void (*b406_fn_t)(const b406_msg_t *m, void *ctx);

typedef struct {
	bool on, inverted;
	uint8_t n;
	int16_t late;
	uint32_t at;
	int32_t size;
	uint8_t bit[B406_BITS], sure[B406_BITS];
} b406_reader_t;

typedef struct {
	b406_fn_t fn;
	void *ctx;
	int32_t acc, dc;
	uint8_t nacc;
	uint32_t at;			// samples so far
	int32_t phase[64];		// a ring
	uint32_t bits[B406_SPB], weak[B406_SPB];	// the last 32 decisions at each place of a bit
	int32_t size[B406_SPB];
	b406_reader_t reader[B406_READERS];
	uint32_t last_at;
	char last_id[16];
	uint32_t synced, good;
} b406_rx_t;

void b406_init(b406_rx_t *d, b406_fn_t fn, void *ctx);
// Discriminator samples at B406_RATE_HZ, any scale, either way up
void b406_feed(b406_rx_t *d, const int16_t *s, uint16_t n);
// A message's bits, one a byte, from the bit sync on. False: its check fails
bool b406_parse(const uint8_t *bits, unsigned n, b406_msg_t *m);

#endif
