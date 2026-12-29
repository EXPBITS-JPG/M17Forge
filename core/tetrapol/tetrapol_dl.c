// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// Message layouts after tetrapol-kit, by its authors (GPL-2.0, no version named)
#include "tetrapol_dl.h"

#include <string.h>

#define LOST	0xffu
#define CMD_UI	0x03u		// HDLC unnumbered information, its poll bit (0x10) apart
#define CMD_UI_CD	0xa3u		// on a call's channel, opens and closes each turn
#define CMD_UI_VCH	0xc3u		// the state of the voice channel
#define CD_CLEAR	0xf0u		// seen in every turn in clear; 0xa0 in the ciphered ones (not in the PAS)

enum { FN_ONE = 0, FN_EDGE = 1, FN_NEXT = 2, FN_MID = 3 };	// the first bit sent is the low one

// len bits from bit skip on. Bytes come low bit first; numbers are read from their high bit
static uint32_t bits(const uint8_t *p, unsigned skip, unsigned len)
{
	uint32_t v = 0;
	for (unsigned i = skip; i < skip + len; i++)
		v = v << 1 | (p[i / 8u] >> (7u - i % 8u) & 1u);
	return v;
}

// PAS 0001-3-3 7.4.1.1: x^16+x^12+x^5+1 over the frame and its check bits, low bit of each byte first
static bool fcs_ok(const uint8_t *p, unsigned len)
{
	uint16_t r = 0xffff;
	for (unsigned i = 0; i < len; i++) {
		r ^= p[i];
		for (int k = 0; k < 8; k++)
			r = r & 1u ? (uint16_t)(r >> 1 ^ 0x8408u) : (uint16_t)(r >> 1);
	}
	return r == 0xf0b8;
}

void tetrapol_dl_open(tetrapol_dl_t *d, bool traffic)
{
	memset(d, 0, sizeof *d);
	d->traffic = traffic;
	d->frame = TETRAPOL_FRAME_UNKNOWN;
	d->bad = LOST;
}

static void restart(tetrapol_dl_t *d)
{
	d->n = 0;
	d->bad = LOST;
}

// One block more. Returns how many blocks of 8 bytes a finished message has, 0: not finished.
// A message is one block (00), two (01 11), or more: 01 10 11... 10 and a parity block 01, the XOR of the others, which
// gives back one lost.
static unsigned join(tetrapol_dl_t *d, const tetrapol_block_t *b)
{
	uint8_t fn = b->ok ? b->fn : LOST;
	if (d->n && !b->ok) {
		if (d->bad != LOST) {
			restart(d);
			return 0;
		}
	} else if (d->n) {
		bool fits;
		switch (d->n) {
		case 1:
		case 2:
			fits = fn == FN_MID || fn == FN_NEXT;
			break;
		default:
			fits = d->last == LOST ? fn != FN_ONE : fn == FN_EDGE ? d->last == FN_NEXT : d->last == FN_MID && fn != FN_ONE;
			break;
		}
		if (!fits)
			restart(d);
	}
	if (!d->n) {
		if (fn != FN_ONE && fn != FN_EDGE)
			return 0;
		memcpy(d->blk[0], b->data, 8);
		d->bad = LOST;
		if (fn == FN_ONE)
			return 1;
		d->n = 1;
		d->last = fn;
		return 0;
	}
	if (d->n > TETRAPOL_BLOCKS_MAX) {
		restart(d);
		return 0;
	}
	uint8_t was = d->last;
	if (fn == LOST)
		d->bad = d->n;
	else
		memcpy(d->blk[d->n], b->data, 8);
	d->last = fn;
	d->n++;
	if (d->n == 2 && fn == FN_MID) {
		restart(d);
		return 2;
	}
	if (d->n < 4 || !(fn == FN_EDGE || (fn == LOST && was == FN_NEXT)))
		return 0;
	unsigned n = d->n - 1u;
	if (d->bad < n) {
		memcpy(d->blk[d->bad], d->blk[n], 8);
		for (unsigned i = 0; i < n; i++)
			for (unsigned k = 0; i != d->bad && k < 8; k++)
				d->blk[d->bad][k] ^= d->blk[i][k];
	}
	restart(d);
	return n;
}

// PAS 0001-3-2 5.3.21: which half names the base station depends on the format
static void cell_id(tetrapol_cell_t *c, uint8_t type, uint8_t six, uint8_t four)
{
	c->bs = type == 1 ? four : six;
	c->rsw = type == 1 ? six : four;
}

static bool system_info(tetrapol_dl_t *d, const uint8_t *p, unsigned len)
{
	if (len < 9)
		return false;
	tetrapol_cell_t c = { .mode = p[1] >> 5 };
	if (c.mode == 0) {
		if (len < 17)
			return false;
		c.country = p[3];
		c.network = p[4] >> 4;
		c.version = p[4] & 15u;
		c.bn = p[6];
		cell_id(&c, p[7] >> 6, p[7] & 63u, p[8] >> 4);
		c.access = p[12] & 15u;
	} else {
		cell_id(&c, p[2] >> 6, p[2] & 63u, p[1] & 15u);
		c.bn = p[3];
		c.access = p[6] & 15u;
	}
	d->cell = c;
	d->cell_ok = true;
	return true;
}

static void neighbors(tetrapol_dl_t *d, const uint8_t *p, unsigned len)
{
	unsigned n = len < 2 ? 0 : p[1] & 15u;
	if (len < 2 || (n && len < 3 + 3 * n))
		return;
	d->nb_n = 0;
	for (unsigned i = 0; i < n; i++) {
		const uint8_t *q = p + 3 + 3 * i;
		d->nb[d->nb_n++] = (tetrapol_nb_t){ .channel = (uint16_t)bits(q, 4, 12), .access = q[2] & 15u };
	}
}

static bool message(tetrapol_dl_t *d, const uint8_t *p, unsigned len, unsigned blocks, tetrapol_msg_t *m)
{
	if (!len)
		return false;
	*m = (tetrapol_msg_t){ .data = p, .len = (uint16_t)len };
	switch (p[0]) {
	case TETRAPOL_D_SYSTEM_INFO:
		// Sent from frame 0 or 100 on, and this is its last block (the parity one with three or more)
		if (system_info(d, p, len) && !d->traffic && d->cell.mode == 0)
			d->frame = (uint8_t)((p[1] >> 4 & 1u) * 100u + blocks - (blocks < 3));
		break;
	case TETRAPOL_D_NEIGHBOURING_CELL:
		neighbors(d, p, len);
		break;
	case TETRAPOL_D_GROUP_ACTIVATION:
		if (len < 9)
			return false;
		m->call = (tetrapol_call_t){
			.group = (uint16_t)bits(p + 1, 4, 12), .channel = (uint16_t)bits(p + 4, 4, 12),
			.scr = p[7], .key_type = p[8] >> 4, .key_index = p[8] & 15u };
		break;
	default:
		break;
	}
	return true;
}

// PAS 0001-3-3 9.5: an unnumbered frame's unit, whole or a segment. Segments are taken in order
static bool unit(tetrapol_dl_t *d, const uint8_t *p, unsigned len, unsigned blocks, tetrapol_msg_t *m)
{
	if (len < 1)
		return false;
	bool ext = p[0] >> 7, more = p[0] >> 6 & 1u;
	if (!ext) {
		if (more)
			return false;
		if (len <= 3)
			return message(d, p + 1, len - 1, blocks, m);
		return p[1] <= len - 2 && message(d, p + 2, p[1], blocks, m);
	}
	if (len < 4 || !(p[1] >> 7) || p[2] >> 7)
		return false;
	uint8_t ref = p[1] & 127u, no = p[2] & 63u;
	if (no == 0) {
		d->seg_on = true;
		d->seg_ref = ref;
		d->seg_next = 0;
		d->seg_len = 0;
	}
	if (!d->seg_on || ref != d->seg_ref || no != d->seg_next)
		return false;
	p += 3;
	len -= 3;
	if (!more) {
		if (p[0] > len - 1) {
			d->seg_on = false;
			return false;
		}
		len = p[0];
		p++;
	}
	if (d->seg_len + len > sizeof d->msg) {
		d->seg_on = false;
		return false;
	}
	memcpy(d->msg + d->seg_len, p, len);
	d->seg_len = (uint16_t)(d->seg_len + len);
	d->seg_next++;
	if (more)
		return false;
	d->seg_on = false;
	return message(d, d->msg, d->seg_len, blocks, m);
}

bool tetrapol_dl_push(tetrapol_dl_t *d, const tetrapol_block_t *b, tetrapol_msg_t *m)
{
	if (d->frame != TETRAPOL_FRAME_UNKNOWN) {
		d->frame = (uint8_t)((d->frame + 1u) % 200u);
		// The random access answers and the paging blocks are no part of the messages around them
		if (d->frame % 25u == 14u || d->frame % 100u >= 98u)
			return false;
	}
	if (b->ok && b->type != TETRAPOL_DATA) {
		restart(d);
		return false;
	}
	unsigned blocks = join(d, b);
	if (!blocks)
		return false;
	const uint8_t *p = d->blk[0];
	unsigned len = blocks * 8u;
	if (!fcs_ok(p, len)) {
		d->frames_bad++;
		return false;
	}
	d->frames_ok++;
	if (p[2] == CMD_UI_CD && blocks == 2)
		d->turn = p[4] == CD_CLEAR ? TETRAPOL_TURN_CLEAR : TETRAPOL_TURN_CIPHERED;
	else if (p[2] == CMD_UI_VCH && p[3] <= 1)
		d->turn = TETRAPOL_TURN_FREE;
	// Address (2), command, unit, check bits (2)
	return (p[2] & 0xefu) == CMD_UI && unit(d, p + 3, len - 5, blocks, m);
}
