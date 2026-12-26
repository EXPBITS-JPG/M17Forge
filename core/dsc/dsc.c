// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// Digital selective calling on VHF channel 70 (dsc.h)
#include <string.h>
#include "dsc/dsc.h"

#define STEP	4u			// to 8 kHz
#define WIN	7u			// samples of 8 kHz a tone is measured over, about a bit
#define BIT	(65536u * 1200u / (DSC_RATE_HZ / STEP))
#define FIRST	12u			// where the first format specifier is, after the phasing's six 125s
#define BAD	0xFFu

// sin(2 pi n / 80) x 256, a quarter: 1300 and 2100 Hz are 13 and 21 steps of 8000 / 80
static const int16_t quarter[21] = { 0, 20, 40, 60, 79, 98, 116, 134, 150, 166, 181, 195, 207, 218, 228, 237, 243, 249, 253, 255, 256 };

static int32_t sin80(unsigned n)
{
	n %= 80u;
	return n <= 20u ? quarter[n] : n <= 40u ? quarter[40u - n] : n <= 60u ? -quarter[n - 40u] : -quarter[80u - n];
}

void dsc_init(dsc_rx_t *d, dsc_fn_t fn, void *ctx)
{
	memset(d, 0, sizeof *d);
	d->fn = fn;
	d->ctx = ctx;
	d->pos = -1;
}

// Ten bits, the first sent highest: seven of information, lowest first, then how many of them are 0. BAD: they disagree
static uint8_t symbol(uint32_t b)
{
	uint8_t v = 0, zeros = 0;

	for (unsigned i = 0; i < 7; i++) {
		if (b >> (9u - i) & 1u)
			v |= (uint8_t)(1u << i);
		else
			zeros++;
	}
	return zeros == (b & 7u) ? v : BAD;
}

static uint32_t mmsi(const uint8_t *s)		// ten digits, the last a 0
{
	uint32_t v = 0;

	for (unsigned i = 0; i < 5; i++) {
		if (s[i] > 99u)
			return 0;
		v = i < 4u ? v * 100u + s[i] : v * 10u + s[i] / 10u;
	}
	return v;
}

static void place(const uint8_t *s, dsc_msg_t *m)	// quadrant, ddmm, dddmm
{
	uint8_t d[10];

	for (unsigned i = 0; i < 5; i++) {
		if (s[i] > 99u)
			return;
		d[2u * i] = s[i] / 10u;
		d[2u * i + 1u] = s[i] % 10u;
	}
	int32_t lat = d[1] * 10 + d[2], lam = d[3] * 10 + d[4], lon = d[5] * 100 + d[6] * 10 + d[7], lom = d[8] * 10 + d[9];

	if (d[0] > 3u || lat > 90 || lon > 180 || lam > 59 || lom > 59)
		return;				// all nines: not known
	lat = lat * 1000000 + lam * 1000000 / 60;
	lon = lon * 1000000 + lom * 1000000 / 60;
	m->lat_e6 = d[0] & 2u ? -lat : lat;
	m->lon_e6 = d[0] & 1u ? -lon : lon;
}

bool dsc_parse(const uint8_t *s, unsigned n, dsc_msg_t *m)
{
	uint8_t x = 0;
	unsigned i = 1;

	if (n < 9u)
		return false;
	for (unsigned k = 0; k + 1u < n; k++)
		x ^= s[k];
	if (x != s[n - 1u])
		return false;
	*m = (dsc_msg_t){ .format = s[0], .lat_e6 = DSC_NO_POS, .lon_e6 = DSC_NO_POS, .eos = s[n - 2u] };
	if (s[0] == DSC_DISTRESS) {
		if (n < 17u)
			return false;
		m->category = DSC_DISTRESS;
		m->from = mmsi(s + 1);
		m->nature = s[6];
		place(s + 7, m);
		return m->from != 0;
	}
	if (s[0] == DSC_GROUP || s[0] == DSC_INDIVIDUAL || s[0] == DSC_AUTO || s[0] == DSC_AREA) {
		if (n < 14u)
			return false;
		m->to = s[0] == DSC_AREA ? 0 : mmsi(s + 1);
		i = 6;
	} else if (s[0] != DSC_ALL_SHIPS) {
		return false;
	}
	m->category = s[i];
	m->from = mmsi(s + i + 1u);
	i += 6u;
	if (m->from == 0 || i + 2u > n)
		return false;
	m->tc1 = s[i];
	if (m->category == DSC_DISTRESS && i + 14u <= n) {	// a relay or an acknowledgment of another's: who, what, where
		m->to = mmsi(s + i + 1u);
		m->nature = s[i + 6u];
		place(s + i + 7u, m);
		return true;
	}
	m->tc2 = s[i + 1u];
	if (i + 7u <= n && s[i + 2u] == 90u && s[i + 3u] <= 99u && s[i + 4u] <= 99u)
		m->channel = (uint16_t)(s[i + 3u] * 100u + s[i + 4u]);
	else if (i + 6u <= n && s[i + 2u] == 55u)
		place(s + i + 3u, m);				// a position asked for
	return true;
}

// The symbols so far as a message: whether it is over
static bool message(dsc_rx_t *d)
{
	uint8_t s[DSC_SYMBOLS];
	unsigned n = 0;
	dsc_msg_t m;

	for (unsigned k = 0; k < DSC_SYMBOLS; k++) {
		unsigned p = FIRST + 2u * k, q = p + 5u;	// each is sent again five symbols later
		uint8_t a = p < (unsigned)d->pos ? d->sym[p] : BAD, b = q < (unsigned)d->pos ? d->sym[q] : BAD;

		if (q >= (unsigned)d->pos)
			return false;			// both must have come
		s[k] = a != BAD ? a : b;
		if (s[k] == BAD)
			return true;			// lost both ways
		n = k + 1u;
		if (k > 8u && (s[k - 1u] == 117u || s[k - 1u] == 122u || s[k - 1u] == 127u))
			break;				// the check symbol follows the end's
	}
	if (n == DSC_SYMBOLS || s[0] != s[1])
		return true;
	if (dsc_parse(s + 1, n - 1u, &m)) {
		d->good++;
		d->fn(&m, d->ctx);
	}
	return true;
}

// Phasing: 125 on the even places, 111 down to 104 on the odd ones. Three in a row right give the place
static int phasing(uint32_t b)
{
	uint8_t x = symbol(b >> 20 & 0x3FFu), y = symbol(b >> 10 & 0x3FFu), z = symbol(b & 0x3FFu);

	if (x == 125u && z == 125u && y >= 104u && y <= 111u)
		return (111 - y) * 2 + 3;		// the place after z
	if (y == 125u && x >= 105u && x <= 111u && z == x - 1u)
		return (111 - z) * 2 + 2;
	return -1;
}

static void bit(dsc_rx_t *d, bool one)
{
	d->bits = (d->bits << 1 | one) & 0x3FFFFFFFu;
	if (d->pos < 0) {
		int p = phasing(d->bits);

		if (p > 0) {
			memset(d->sym, BAD, sizeof d->sym);
			d->pos = (int8_t)p;
			d->nbit = 0;
			d->synced++;
		}
		return;
	}
	if (++d->nbit < 10u)
		return;
	d->nbit = 0;
	d->sym[d->pos++] = symbol(d->bits & 0x3FFu);
	if (d->pos >= (int)sizeof d->sym || (d->pos > (int)FIRST + 20 && message(d)))
		d->pos = -1;
}

static void sample(dsc_rx_t *d, int32_t v)
{
	int16_t *w = d->win[d->at];
	int32_t e[2];

	d->dc += v - (d->dc >> 6);
	v -= d->dc >> 6;
	v = v > 16383 ? 16383 : v < -16383 ? -16383 : v;
	for (unsigned i = 0; i < 4; i++) {
		unsigned p = d->ph * (i < 2u ? 13u : 21u) + (i & 1u ? 20u : 0);
		int16_t x = (int16_t)(v * sin80(p) >> 8);

		d->sum[i] += x - w[i];
		w[i] = x;
	}
	d->at = (uint8_t)((d->at + 1u) % WIN);
	d->ph = (uint8_t)((d->ph + 1u) % 80u);
	for (unsigned i = 0; i < 2; i++) {
		int32_t a = d->sum[2u * i], b = d->sum[2u * i + 1u];

		a = a < 0 ? -a : a;
		b = b < 0 ? -b : b;
		e[i] = a > b ? a + b * 3 / 8 : b + a * 3 / 8;
	}
	bool one = e[0] > e[1];			// 1300 Hz is a 1
	bool due = d->clock + BIT > 65535u;	// before the correction, which may take the clock back

	d->clock = (uint16_t)(d->clock + BIT);
	if (one != d->level) {			// a change belongs half a turn from where bits are read
		int16_t err = (int16_t)(d->clock - 32768u);

		d->clock = (uint16_t)(d->clock - err / (d->pos < 0 ? 4 : 10));
		d->level = one;
	}
	if (due)
		bit(d, one);
}

void dsc_feed(dsc_rx_t *d, const int16_t *s, uint16_t n)
{
	for (uint16_t i = 0; i < n; i++) {
		d->acc += s[i];
		if (++d->nacc < STEP)
			continue;
		sample(d, d->acc / (int32_t)STEP);
		d->acc = 0;
		d->nacc = 0;
	}
}
