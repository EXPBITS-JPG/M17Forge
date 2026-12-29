// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
#include "tetrapol_rx.h"

#include <string.h>

#define CALL_SYNC_MS	1500u	// for a call's channel to give its first good frame, and the longest without one
#define HANG_MS		8000u	// nobody speaks: back to see what else there is
#define SKIP_MS		3000u	// a call left: long enough to hear every other one announced
#define SKIP_CIPHERED_MS 15000u	// announced in clear and ciphered on its channel: it is announced until it ends
#define CONTROL_MS	5000u	// a control channel without a good frame
#define TRY_MS		4500u	// a neighbor: its system information comes every 2 s
#define SETTLE_MS	1000u	// a channel may still say it is idle just after the call is sent to it
#define PLAY_MS		200u

uint32_t tetrapol_rx_hz(const tetrapol_rx_t *r, uint16_t channel)
{
	return r->base_hz + channel * r->step_hz;
}

void tetrapol_rx_spacing(tetrapol_rx_t *r, uint32_t step_hz)
{
	bool wide = step_hz == TETRAPOL_STEP_12K5;
	r->step_hz = wide ? TETRAPOL_STEP_12K5 : TETRAPOL_STEP_10K;
	r->base_hz = wide ? TETRAPOL_BASE_12K5 : TETRAPOL_BASE_10K;
}

static void go(tetrapol_rx_t *r, tetrapol_state_t state, uint32_t hz, uint8_t scr)
{
	r->state = state;
	r->hz = hz;
	r->tuned_ms = r->good_ms = r->voice_ms = r->ms;
	r->playing = false;
	(void)tetrapol_fm_open(&r->fm, r->rate, r->counts, r->eq, r->eq_n);
	tetrapol_frame_open(&r->fr, scr);
	tetrapol_dl_open(&r->dl, state == TETRAPOL_CALL);
	r->tune(r->ctx, hz);
}

bool tetrapol_rx_init(tetrapol_rx_t *r, uint32_t rate_hz, uint16_t counts_per_khz, const int16_t *eq, uint8_t eq_n,
	void (*tune)(void *ctx, uint32_t hz), void (*voice)(void *ctx, const uint8_t data[15], bool ok), void *ctx)
{
	memset(r, 0, sizeof *r);
	r->rate = rate_hz;
	r->counts = counts_per_khz;
	r->eq = eq;
	r->eq_n = eq_n;
	r->tune = tune;
	r->voice = voice;
	r->ctx = ctx;
	tetrapol_rx_spacing(r, TETRAPOL_STEP_10K);
	r->state = TETRAPOL_LOST;
	return tetrapol_fm_open(&r->fm, rate_hz, counts_per_khz, eq, eq_n);
}

void tetrapol_rx_start(tetrapol_rx_t *r, uint32_t control_hz)
{
	r->control_hz = control_hz;
	r->control_scr = TETRAPOL_SCR_NONE;
	r->skip_ms = r->ms;
	memset(r->seen, 0, sizeof r->seen);
	tetrapol_dl_open(&r->cell, false);
	go(r, TETRAPOL_CONTROL, control_hz, TETRAPOL_SCR_NONE);
}

static bool wanted(const tetrapol_rx_t *r, uint16_t group)
{
	for (unsigned i = 0; i < r->groups_n; i++)
		if (r->groups[i] == group)
			return true;
	return r->groups_n == 0;
}

static void back(tetrapol_rx_t *r)
{
	go(r, TETRAPOL_CONTROL, r->control_hz, r->control_scr);
	// The cell is the same one: the next call needn't wait for its system information
	r->dl.cell_ok = r->cell.cell_ok;
	r->dl.cell = r->cell.cell;
	r->dl.nb_n = r->cell.nb_n;
	memcpy(r->dl.nb, r->cell.nb, sizeof r->dl.nb);
}

void tetrapol_rx_groups(tetrapol_rx_t *r, const uint16_t *group, uint8_t n)
{
	if (n > TETRAPOL_GROUPS_MAX)
		n = TETRAPOL_GROUPS_MAX;
	if (n)
		memcpy(r->groups, group, n * sizeof *group);
	r->groups_n = n;
	if (r->state == TETRAPOL_CALL && !wanted(r, r->call.group))
		back(r);
}

// The calls on the air, one a channel; the oldest gives its place
static void see(tetrapol_rx_t *r, const tetrapol_call_t *c)
{
	tetrapol_seen_t *at = NULL;
	for (unsigned i = 0; i < TETRAPOL_CALLS_MAX && !(at && at->used && at->call.channel == c->channel); i++) {
		tetrapol_seen_t *s = &r->seen[i];
		if ((s->used && s->call.channel == c->channel) || !at || (at->used && (!s->used || r->ms - s->ms > r->ms - at->ms)))
			at = s;
	}
	*at = (tetrapol_seen_t){ .call = *c, .ms = r->ms, .used = true };
}

static void leave(tetrapol_rx_t *r, uint32_t skip_ms)
{
	r->skip = r->call;
	r->skip_ms = r->ms + skip_ms;
	back(r);
}

// The call just left, still announced. The next one on its channel comes with another SCR: that is the answer, and waits
// for nothing
static bool skipped(const tetrapol_rx_t *r, const tetrapol_call_t *c)
{
	return (int32_t)(r->skip_ms - r->ms) > 0 && c->channel == r->skip.channel && c->scr == r->skip.scr && c->group == r->skip.group;
}

static void control_block(tetrapol_rx_t *r, const tetrapol_block_t *b)
{
	tetrapol_msg_t m;
	bool got = tetrapol_dl_push(&r->dl, b, &m);
	r->cell = r->dl;
	if (!got || !r->dl.cell_ok)
		return;
	r->control_scr = r->fr.scr;
	if (r->state == TETRAPOL_TRYING) {
		r->state = TETRAPOL_CONTROL;
		r->control_hz = r->hz;
	}
	if (m.data[0] != TETRAPOL_D_GROUP_ACTIVATION)
		return;
	see(r, &m.call);
	if (m.call.key_index || !wanted(r, m.call.group) || m.call.scr > 127u)
		return;
	if (skipped(r, &m.call))
		return;
	r->call = m.call;
	go(r, TETRAPOL_CALL, tetrapol_rx_hz(r, m.call.channel), m.call.scr);
}

static void call_block(tetrapol_rx_t *r, const tetrapol_block_t *b)
{
	if (b->type == TETRAPOL_VOICE) {
		tetrapol_msg_t none;
		(void)tetrapol_dl_push(&r->dl, b, &none);
		if (r->dl.turn == TETRAPOL_TURN_CIPHERED || (!b->ok && !r->playing))
			return;
		r->voice_ms = r->ms;
		r->playing = true;
		r->voice(r->ctx, b->data, b->ok);
		return;
	}
	tetrapol_msg_t m;
	bool got = tetrapol_dl_push(&r->dl, b, &m);
	if (r->dl.turn == TETRAPOL_TURN_CIPHERED) {
		leave(r, SKIP_CIPHERED_MS);
		return;
	}
	if (!got)
		return;
	switch (m.data[0]) {
	case TETRAPOL_D_BACK_CCH:
	case TETRAPOL_D_RELEASE:
	case TETRAPOL_D_GROUP_END:
	case TETRAPOL_D_GROUP_IDLE:
		if (r->ms - r->tuned_ms > SETTLE_MS)
			leave(r, SKIP_MS);
		break;
	default:
		break;
	}
}

void tetrapol_rx_block(tetrapol_rx_t *r, const tetrapol_block_t *b)
{
	if (b->ok)
		r->good_ms = r->ms;
	if (r->state == TETRAPOL_CALL)
		call_block(r, b);
	else if (r->state != TETRAPOL_LOST)
		control_block(r, b);
}

static void next(tetrapol_rx_t *r)
{
	if (r->try_at < r->try_n)
		go(r, TETRAPOL_TRYING, r->try_hz[r->try_at++], TETRAPOL_SCR_NONE);
	else
		r->state = TETRAPOL_LOST;
}

void tetrapol_rx_tick(tetrapol_rx_t *r)
{
	if (r->playing && r->ms - r->voice_ms > PLAY_MS)
		r->playing = false;
	switch (r->state) {
	case TETRAPOL_CALL:
		if (r->ms - r->good_ms > CALL_SYNC_MS || r->ms - r->voice_ms > HANG_MS)
			leave(r, SKIP_MS);
		break;
	case TETRAPOL_CONTROL:
		if (r->ms - r->good_ms <= CONTROL_MS)
			break;
		r->try_n = r->try_at = 0;
		for (unsigned i = 0; i < r->cell.nb_n; i++)
			r->try_hz[r->try_n++] = tetrapol_rx_hz(r, r->cell.nb[i].channel);
		r->try_hz[r->try_n++] = r->control_hz;
		next(r);
		break;
	case TETRAPOL_TRYING:
		if (r->ms - r->tuned_ms > TRY_MS || r->ms - r->good_ms > CALL_SYNC_MS)
			next(r);
		break;
	default:
		break;
	}
}

void tetrapol_rx_push(tetrapol_rx_t *r, const int16_t *x, unsigned n)
{
	for (unsigned i = 0; i < n && r->state != TETRAPOL_LOST; i++) {
		r->part += 1000u;
		if (r->part >= r->rate) {
			r->part -= r->rate;
			r->ms++;
		}
		int8_t soft;
		tetrapol_block_t b;
		uint32_t hz = r->hz;
		if (tetrapol_fm_push(&r->fm, x[i], &soft) && tetrapol_frame_push(&r->fr, soft, &b))
			tetrapol_rx_block(r, &b);
		if (r->hz != hz)
			return;		// what's left of these samples is the old channel's
	}
	tetrapol_rx_tick(r);
}
