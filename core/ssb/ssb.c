// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// Single sideband and Morse (ssb.h). The sideband is taken as Weaver's receiver does: its middle mixed to zero, both
// halves through one low pass, and back up to where it was in the voice
#include <string.h>
#include "ssb/ssb.h"

#define OUT_HZ		(SSB_RATE_HZ / SSB_DECIM)
#define MIDDLE_HZ	1500u		// 200 to 2800 Hz
#define HALF_HZ		1300u
#define CW_HALF_HZ	180u
#define RTTY_HALF_HZ	210u
#define RTTY_PITCH_HZ	1000u		// of the middle between the tones
#define TARGET		9000		// the voice's peaks
#define ENV_MIN		(6u << 8)	// no more gain than this asks for
#define HANG		2400u		// 0.3 s
#define FALL		11u		// then 0.25 s

static const int16_t quarter[65] = {
	0, 402, 804, 1205, 1606, 2006, 2404, 2801, 3196, 3590, 3981, 4370, 4756, 5139, 5520, 5897, 6270, 6639, 7005, 7366, 7723,
	8076, 8423, 8765, 9102, 9434, 9760, 10080, 10394, 10702, 11003, 11297, 11585, 11866, 12140, 12406, 12665, 12916, 13160,
	13395, 13623, 13842, 14053, 14256, 14449, 14635, 14811, 14978, 15137, 15286, 15426, 15557, 15679, 15791, 15893, 15986,
	16069, 16143, 16207, 16261, 16305, 16340, 16364, 16379, 16384
};

static int32_t point(unsigned i)	// 256 a turn
{
	i &= 255u;
	return i <= 64u ? quarter[i] : i <= 128u ? quarter[128u - i] : i <= 192u ? -quarter[i - 128u] : -quarter[256u - i];
}

static int32_t sinq(uint32_t turn)	// between the points by a line
{
	int32_t a = point(turn >> 24), b = point((turn >> 24) + 1u);

	return a + ((b - a) * (int32_t)(turn >> 16 & 0xFFu) >> 8);
}

int32_t ssb_sin(uint32_t turn) { return sinq(turn); }

static uint32_t cosine(uint32_t turn) { return turn + 0x40000000u; }

static uint32_t step_of(uint32_t hz, uint32_t rate) { return (uint32_t)(((uint64_t)hz << 32) / rate); }

// Half of a symmetric low pass of n taps, Hamming's window, Q15, 1 at zero
static void low_pass(int16_t *h, unsigned n, uint32_t half_hz, uint32_t rate)
{
	float v[SSB_TAPS / 2u], sum = 0;

	for (unsigned i = 0; i < n / 2u; i++) {
		float x = (float)i + 0.5f;
		uint32_t t = (uint32_t)(((uint64_t)half_hz * (2u * i + 1u) << 31) / rate);
		uint32_t w = (uint32_t)(((uint64_t)(2u * i + 1u) << 31) / n);

		v[i] = (float)sinq(t) / x * (0.54f + 0.46f * (float)sinq(cosine(w)) / 16384.0f);
		sum += 2.0f * v[i];
	}
	for (unsigned i = 0; i < n / 2u; i++) {
		float q = v[i] / sum * 32768.0f;

		h[i] = (int16_t)(q < 0 ? q - 0.5f : q + 0.5f);
	}
}

static uint32_t root(uint32_t v)
{
	uint32_t r = 0, b = 1u << 30;

	while (b > v)
		b >>= 2;
	for (; b; b >>= 2) {
		if (v >= r + b) {
			v -= r + b;
			r = (r >> 1) + b;
		} else {
			r >>= 1;
		}
	}
	return r;
}

void ssb_tune(ssb_rx_t *r, uint32_t if_hz)
{
	uint32_t hz = r->mode == SSB_USB ? if_hz + MIDDLE_HZ : r->mode == SSB_LSB ? if_hz - MIDDLE_HZ :
		      r->mode == SSB_RTTY ? if_hz - RTTY_SHIFT_HZ / 2u : if_hz;	// the dial on the upper tone, mark

	r->step = step_of(hz, SSB_RATE_HZ);
}

void ssb_init(ssb_rx_t *r, ssb_mode_t mode, uint32_t if_hz, cw_char_t fn, void *ctx)
{
	memset(r, 0, sizeof *r);
	r->mode = mode;
	r->env = ENV_MIN;
	r->step2 = step_of(mode == SSB_CW ? SSB_PITCH_HZ : mode == SSB_RTTY ? RTTY_PITCH_HZ : MIDDLE_HZ, OUT_HZ);
	low_pass(r->pre_fir, SSB_PRE, 2800, SSB_RATE_HZ);
	low_pass(r->fir, SSB_TAPS, mode == SSB_CW ? CW_HALF_HZ : mode == SSB_RTTY ? RTTY_HALF_HZ : HALF_HZ, OUT_HZ);
	if (mode == SSB_RTTY)
		rtty_init(&r->rtty, fn, ctx);
	else
		cw_init(&r->cw, fn, ctx);
	ssb_tune(r, if_hz);
}

// Q15 over n samples in a row. 32 bits hold it: the taps' sizes sum to under 1.5
static int32_t filter(const int16_t *lo, const int16_t *fir, unsigned n)
{
	const int16_t *hi = lo + n / 2u;
	int32_t a = 0;

	lo = hi - 1;
	for (unsigned k = n / 2u; k; k--)	// from the middle to the ends
		a += (*lo-- + *hi++) * *fir++;
	return a;
}

static int16_t clip(int32_t v) { return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }

static int16_t level(ssb_rx_t *r, int32_t v)	// v x 16
{
	uint32_t a = (uint32_t)(v < 0 ? -v : v) << 4;

	if (a >= r->env) {
		r->env += (a - r->env) >> 3;	// 1 ms
		r->hang = HANG;
	} else if (r->hang) {
		r->hang--;
	} else if (r->env > ENV_MIN) {
		r->env -= (r->env >> FALL) + 1u;
	}
	int32_t o = (int32_t)((int64_t)v * 16 * TARGET / (int32_t)(r->env < ENV_MIN ? ENV_MIN : r->env));

	return (int16_t)(o > 32000 ? 32000 : o < -32000 ? -32000 : o);
}

uint16_t ssb_feed(ssb_rx_t *r, const int16_t *s, uint16_t n, int16_t *out)
{
	uint16_t made = 0;

	for (uint16_t i = 0; i < n; i++) {
		unsigned p = r->pat, h = r->hat;

		r->pre[0][p] = r->pre[0][p + SSB_PRE] = (int16_t)(s[i] * sinq(cosine(r->ph)) >> 14);
		r->pre[1][p] = r->pre[1][p + SSB_PRE] = (int16_t)(-(s[i] * sinq(r->ph)) >> 14);
		r->ph += r->step;
		r->pat = (uint8_t)(++p == SSB_PRE ? 0 : p);
		if (++r->phase < SSB_DECIM)
			continue;
		r->phase = 0;
		p = r->pat;
		// Half a carrier's size is in each half: twice that fits
		r->hist[0][h] = r->hist[0][h + SSB_TAPS] = clip(filter(r->pre[0] + p, r->pre_fir, SSB_PRE) >> 14);
		r->hist[1][h] = r->hist[1][h + SSB_TAPS] = clip(filter(r->pre[1] + p, r->pre_fir, SSB_PRE) >> 14);
		r->hat = (uint8_t)(++h == SSB_TAPS ? 0 : h);
		h = r->hat;

		int32_t re = filter(r->hist[0] + h, r->fir, SSB_TAPS) >> 12, im = filter(r->hist[1] + h, r->fir, SSB_TAPS) >> 12;

		if (r->mode == SSB_CW) {
			int32_t x = re >> 4, y = im >> 4;

			cw_feed(&r->cw, root((uint32_t)(x * x) + (uint32_t)(y * y)));
		}
		if (r->mode == SSB_RTTY) {
			r->tty[0] += re;
			r->tty[1] += im;
			if (++r->ntty == OUT_HZ / RTTY_RATE_HZ) {
				rtty_feed(&r->rtty, r->tty[0] >> 4, r->tty[1] >> 4);
				r->tty[0] = r->tty[1] = 0;
				r->ntty = 0;
			}
		}
		if (r->mode == SSB_LSB)
			im = -im;
		out[made++] = level(r, (int32_t)(((int64_t)re * sinq(cosine(r->ph2)) - (int64_t)im * sinq(r->ph2)) >> 13));
		r->ph2 += r->step2;
	}
	return made;
}

// --- Morse ---

#define TICK		16u		// 2 ms
#define RATIO_10	22		// the carrier's top over the noise's mean
#define DOT_FIRST	30u		// 60 ms, 20 words a minute
#define DOT_MIN		10u		// 60
#define DOT_MAX		120u		// 5

// Each code (a 1, then the elements) to its character
static const char codes[] =
	"\2E" "\3T" "\4I" "\5A" "\6N" "\7M" "\10S" "\11U" "\12R" "\13W" "\14D" "\15K" "\16G" "\17O" "\20H" "\21V" "\22F"
	"\24L" "\26P" "\27J" "\30B" "\31X" "\32C" "\33Y" "\34Z" "\35Q" "\40" "5" "\41" "4" "\43" "3" "\47" "2" "\52+" "\57"
	"1" "\60" "6" "\61=" "\62/" "\66(" "\70" "7" "\74" "8" "\76" "9" "\77" "0" "\114?" "\125." "\132@" "\141-" "\163,"
	"\170:";

void cw_init(cw_rx_t *c, cw_char_t fn, void *ctx)
{
	memset(c, 0, sizeof *c);
	c->fn = fn;
	c->ctx = ctx;
	c->dot = DOT_FIRST;
	c->spaced = true;
}

unsigned cw_wpm(const cw_rx_t *c) { return c->nmark == CW_MARKS ? 600u / c->dot : 0; }

static void put(cw_rx_t *c, char ch)
{
	if (c->fn != NULL)
		c->fn(ch, c->ctx);
}

static void letter(cw_rx_t *c)
{
	if (c->code > 1u) {
		char ch = '*';

		for (const char *p = codes; *p; p += 2)
			if ((uint8_t)p[0] == c->code)
				ch = p[1];
		put(c, ch);
		c->spaced = false;
	}
	c->code = 0;
}

// The dot's length from the last marks: the longest is a dash when it is over twice the shortest
static void mark(cw_rx_t *c, uint16_t t)
{
	uint16_t lo = 0xFFFFu, hi = 0;
	uint32_t sum = 0, n = 0;

	memmove(c->mark + 1, c->mark, sizeof c->mark - sizeof c->mark[0]);
	c->mark[0] = t;
	if (c->nmark < CW_MARKS)
		c->nmark++;
	for (unsigned i = 0; i < c->nmark; i++) {
		lo = c->mark[i] < lo ? c->mark[i] : lo;
		hi = c->mark[i] > hi ? c->mark[i] : hi;
	}
	if (hi > 2u * lo) {
		for (unsigned i = 0; i < c->nmark; i++) {
			bool dash = (uint32_t)c->mark[i] * c->mark[i] > (uint32_t)lo * hi;

			sum += c->mark[i];
			n += dash ? 3u : 1u;
		}
		c->dot = (uint16_t)(sum / n);
	} else if (lo > 5u * c->dot || 2u * hi < c->dot) {
		c->dot = lo > 5u * c->dot ? lo / 3u : hi;	// another speed, all of a kind so far
	}
	c->dot = c->dot < DOT_MIN ? DOT_MIN : c->dot > DOT_MAX ? DOT_MAX : c->dot;
	if (c->code == 0)
		c->code = 1;
	c->code = c->code & 0x80u ? 0xFFu : (uint8_t)(c->code << 1 | (t > 2u * c->dot));
}

static void tick(cw_rx_t *c, int32_t v)
{
	unsigned near = c->dot < DOT_FIRST ? c->dot : DOT_FIRST;	// a wrong slow dot must not hide a fast one

	c->avg += ((v << 8) - c->avg) / (int32_t)(near / 12u + 1u);
	v = c->avg;
	c->hi += v > c->hi ? (v - c->hi) >> 3 : (v - c->hi) >> 10;		// 16 ms, 2 s
	int32_t mid = c->lo + (c->hi - c->lo) / 2, gap = (c->hi - c->lo) / 8;

	if (v < mid)
		c->lo += (v - c->lo) >> 6;	// the noise's mean: its peaks stay under three times that
	bool there = c->hi > c->lo * RATIO_10 / 10 + (4 << 8);

	c->raw = there && v > (c->raw ? mid - gap : mid + gap);
	if (c->run < 0xFFFFu)
		c->run++;
	if (c->raw == c->on) {
		c->flip = 0;
	} else if (++c->flip > near / 4u) {		// it holds: the state changed when it began to
		uint16_t t = (uint16_t)(c->run - c->flip);

		if (c->on)
			mark(c, t);
		c->on = c->raw;
		c->run = c->flip;
		c->flip = 0;
	}
	if (!c->on && c->run == 2u * c->dot)
		letter(c);
	if (!c->on && c->run == 5u * c->dot && !c->spaced) {
		put(c, ' ');
		c->spaced = true;
	}
}

void cw_feed(cw_rx_t *c, uint32_t v)
{
	c->acc += v;
	if (++c->nacc == TICK) {
		tick(c, (int32_t)(c->acc / TICK));
		c->acc = 0;
		c->nacc = 0;
	}
}
