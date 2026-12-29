// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
//
// A TETRAPOL receiver with one tuner: camps on a control channel, goes to the group calls sent in clear and comes back.
// Ciphered calls are listed, never followed nor played.
#ifndef TETRAPOL_RX_H
#define TETRAPOL_RX_H

#include "tetrapol_dl.h"
#include "tetrapol_fm.h"

#define TETRAPOL_CALLS_MAX	8u
#define TETRAPOL_GROUPS_MAX	16u
// A network's channels are 10 or 12.5 kHz apart (PAS 0001-2), and nothing it sends says which. Channel 0's place isn't in
// the PAS: measured in one network of 10 kHz, and as brmlab published it for one of 12.5
#define TETRAPOL_STEP_10K	10000u
#define TETRAPOL_BASE_10K	368645000u
#define TETRAPOL_STEP_12K5	12500u
#define TETRAPOL_BASE_12K5	358400000u

typedef enum {
	TETRAPOL_CONTROL,		// on a control channel, or waiting for one
	TETRAPOL_CALL,			// on a call's channel
	TETRAPOL_TRYING,		// the control channel faded: a neighbor's
	TETRAPOL_LOST,			// none answers: the owner searches the band and calls tetrapol_rx_start
} tetrapol_state_t;

typedef struct {
	tetrapol_call_t call;
	uint32_t ms;			// when it was last announced
	bool used;
} tetrapol_seen_t;

typedef struct {
	void (*tune)(void *ctx, uint32_t hz);
	void (*voice)(void *ctx, const uint8_t data[15], bool ok);	// a 20 ms speech frame to play (tetrapol_block_t)
	void *ctx;
	uint32_t base_hz, step_hz;
	tetrapol_state_t state;
	uint32_t hz, control_hz;
	uint8_t groups_n;		// 0: every group
	uint16_t groups[TETRAPOL_GROUPS_MAX];
	tetrapol_seen_t seen[TETRAPOL_CALLS_MAX];
	tetrapol_call_t call;		// the one followed, with TETRAPOL_CALL
	bool playing;			// speech went out within the last frames
	tetrapol_dl_t dl;		// the channel tuned
	tetrapol_dl_t cell;		// the control channel's, kept during a call
	uint32_t ms;			// time, counted in samples

	// Private from here on
	tetrapol_fm_t fm;
	tetrapol_frame_t fr;
	uint32_t rate;
	uint16_t counts;
	const int16_t *eq;
	uint8_t eq_n;
	uint32_t part;
	uint32_t tuned_ms, good_ms, voice_ms, skip_ms;
	uint16_t skip;			// a channel left in silence: not again before skip_ms
	uint8_t control_scr;
	uint8_t try_n, try_at;
	uint32_t try_hz[TETRAPOL_NB_MAX + 1];
} tetrapol_rx_t;

// rate_hz to eq_n: tetrapol_fm_open's; eq stays the caller's
bool tetrapol_rx_init(tetrapol_rx_t *r, uint32_t rate_hz, uint16_t counts_per_khz, const int16_t *eq, uint8_t eq_n,
	void (*tune)(void *ctx, uint32_t hz), void (*voice)(void *ctx, const uint8_t data[15], bool ok), void *ctx);
void tetrapol_rx_start(tetrapol_rx_t *r, uint32_t control_hz);
void tetrapol_rx_spacing(tetrapol_rx_t *r, uint32_t step_hz);	// TETRAPOL_STEP_*, 10 kHz until told; then start again
void tetrapol_rx_groups(tetrapol_rx_t *r, const uint16_t *group, uint8_t n);	// n 0: all
void tetrapol_rx_push(tetrapol_rx_t *r, const int16_t *x, unsigned n);		// the discriminator's samples
uint32_t tetrapol_rx_hz(const tetrapol_rx_t *r, uint16_t channel);
// tetrapol_rx_push's two halves, for the tests: a frame decoded, and the passing of time
void tetrapol_rx_block(tetrapol_rx_t *r, const tetrapol_block_t *b);
void tetrapol_rx_tick(tetrapol_rx_t *r);

#endif
