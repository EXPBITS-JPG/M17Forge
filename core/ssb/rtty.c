// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// Radioteletype (rtty.h). Each tone's size over a bit, at seven tunings; the best one's difference goes to two
// receivers, one taking it upside down: the one whose stop bits are right writes
#include <string.h>
#include "ssb/rtty.h"
#include "ssb/ssb.h"

#define STEP_HZ		20
#define MAX		16000
#define TRUST		4u		// good characters
#define TRUST_MAX	12u

static const char letters[] = "\0E\nA SIU\rDRJNFCKTZLWHYPQOBG\0MXV";
static const char figures[] = "\0003\n- '87\r$4\a,!:(5\")2#6019?&\0./;";

void rtty_init(rtty_rx_t *r, rtty_char_t fn, void *ctx)
{
	memset(r, 0, sizeof *r);
	r->fn = fn;
	r->ctx = ctx;
	r->off = RTTY_OFFS / 2u;
}

int rtty_off_hz(const rtty_rx_t *r) { return ((int)r->off - (int)(RTTY_OFFS / 2u)) * STEP_HZ; }
bool rtty_reading(const rtty_rx_t *r) { return r->u[r->side].trust >= TRUST; }

// Noise alone gives the larger tone some fifth of the signal, a teletype nearly all of it
static bool there(const rtty_rx_t *r) { return r->size[r->off] > r->level / 100 * 45; }

static int32_t size(const int32_t v[2])		// within 4 %
{
	int32_t a = v[0] < 0 ? -v[0] : v[0], b = v[1] < 0 ? -v[1] : v[1];
	int32_t hi = a > b ? a : b, lo = a > b ? b : a, m = hi - (hi >> 3) + (lo >> 1);

	return m > hi ? m : hi;
}

static void put(rtty_rx_t *r, rtty_uart_t *u, char c)
{
	if (u->trust >= TRUST && u == &r->u[r->side]) {
		for (uint8_t i = 0; i < u->held; i++)
			r->fn(u->hold[i], r->ctx);
		u->held = 0;
		r->fn(c, r->ctx);
		return;
	}
	if (u->held == RTTY_HOLD) {
		memmove(u->hold, u->hold + 1, RTTY_HOLD - 1u);
		u->held--;
	}
	u->hold[u->held++] = c;
}

static void character(rtty_rx_t *r, rtty_uart_t *u, bool stop)
{
	uint8_t mine = (uint8_t)(u - r->u);

	if (!stop || !there(r)) {
		u->trust = u->trust > 3u ? (uint8_t)(u->trust - 3u) : 0;
		return;
	}
	if (u->trust < TRUST_MAX)
		u->trust++;
	if (mine != r->side && u->trust >= r->u[r->side].trust + TRUST)	// some letters read well either way up: RY does
		r->side = mine;
	if (u->code == 0x1Fu || u->code == 0x1Bu) {
		u->figures = u->code == 0x1Bu;
		return;
	}
	char c = (u->figures ? figures : letters)[u->code];

	if (c == ' ')
		u->figures = false;		// a lost LTRS spoils one word only
	if (c != '\0' && c != '\r' && c != '\a' && r->fn != NULL)
		put(r, u, c == '\n' ? ' ' : c);
}

// v: over 0 mark. A bit is best seen when its last sample is in, half a bit after the sign changed
static void uart(rtty_rx_t *r, rtty_uart_t *u, int32_t v)
{
	bool mark = v > 0;

	if (u->state == 0) {
		if (!mark && u->was) {
			u->state = 1;
			u->wait = RTTY_BIT / 2u;
		}
	} else if (--u->wait == 0) {
		if (u->state == 1u) {
			u->code = 0;
			u->state = mark ? 0 : 2u;
		} else if (u->state < 7u) {
			u->code |= (uint8_t)(mark << (u->state - 2u));
			u->state++;
		} else {
			character(r, u, mark);
			u->state = 0;
		}
		u->wait = RTTY_BIT;
	}
	u->was = mark;
}

void rtty_feed(rtty_rx_t *r, int32_t re, int32_t im)
{
	int32_t a[2] = { r->x[0][r->at], r->x[1][r->at] };
	int32_t b[2] = { re > MAX ? MAX : re < -MAX ? -MAX : re, im > MAX ? MAX : im < -MAX ? -MAX : im };

	r->x[0][r->at] = (int16_t)b[0];
	r->x[1][r->at] = (int16_t)b[1];
	r->at = (uint8_t)((r->at + 1u) % RTTY_BIT);
	for (unsigned i = 0; i < RTTY_OFFS; i++) {
		int32_t s[2];

		for (unsigned t = 0; t < 2u; t++) {	// 0 the upper tone
			int32_t hz = ((int32_t)i - (int32_t)(RTTY_OFFS / 2u)) * STEP_HZ + (t ? -1 : 1) * (int32_t)(RTTY_SHIFT_HZ / 2u);
			uint32_t step = (uint32_t)(hz * (int32_t)(0x80000000u / (RTTY_RATE_HZ / 2u)));
			int32_t *v = r->sum[i][t];

			// The sample a bit ago goes out as it came in: the sums never drift
			for (int k = 1; k >= 0; k--) {
				uint32_t ph = (r->n - (k ? RTTY_BIT : 0)) * step;
				int32_t c = ssb_sin(ph + 0x40000000u), n = ssb_sin(ph);
				const int32_t *x = k ? a : b;
				int32_t p = (x[0] * c + x[1] * n) >> 7, q = (x[1] * c - x[0] * n) >> 7;

				v[0] += k ? -p : p;
				v[1] += k ? -q : q;
			}
			s[t] = size(v);
		}
		r->size[i] += ((s[0] > s[1] ? s[0] : s[1]) - r->size[i]) / 1024;	// half a second
		if (i == r->off) {
			for (unsigned t = 0; t < 2u; t++) {
				int32_t *p = &r->peak[t];

				*p += s[t] > *p ? (s[t] - *p) >> 3 : -(*p >> 11);	// 1 s
			}
			// Each tone by its own size, as one may fade alone; a tone not heard for long counts a quarter of the other
			int32_t p0 = r->peak[0], p1 = r->peak[1];

			p0 = p0 < p1 / 4 ? p1 / 4 : p0;
			p1 = p1 < p0 / 4 ? p0 / 4 : p1;
			int64_t d = (int64_t)s[0] * (p1 + 1) - (int64_t)s[1] * (p0 + 1);

			uart(r, &r->u[0], d > 0 ? 1 : -1);
			uart(r, &r->u[1], d > 0 ? -1 : 1);
		}
	}
	r->level += (size(b) * (int32_t)(RTTY_BIT * 128u) - r->level) / 1024;
	r->n++;
	if (++r->since < RTTY_RATE_HZ / 4u)
		return;
	r->since = 0;
	unsigned best = r->off;

	for (unsigned i = 0; i < RTTY_OFFS; i++)
		if (r->size[i] > r->size[best])
			best = i;
	if (r->size[best] - r->size[best] / 32 > r->size[r->off])
		r->off = (uint8_t)best;
}
