// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// ACARS receiver (acars.h)
#include <string.h>
#include "acars/acars.h"

#define RATE	2516582u	// bits a sample of 16 kHz, Q24
#define PULL_SEEK	2	// of the phase's error into the time, looking for a message and inside one
#define PULL_IN	1
#define SYNC	0x011616u	// SYN SYN SOH, the first sent lowest
#define ETX	0x83u		// these two with their parity
#define ETB	0x97u

// Low pass, 4.3 kHz at 32 kHz, one half
static const int16_t fir[ACARS_TAPS / 2u] = { -57, -70, -33, 99, 288, 343, 31, -651, -1275, -1094, 474, 3317, 6467, 8544 };
// cos x 1024, a quarter turn in 64
static const int16_t quarter[65] = {
	1024, 1024, 1023, 1021, 1019, 1016, 1013, 1009, 1004, 999, 993, 987, 980, 972, 964, 955, 946, 936, 926, 915, 
	903, 891, 878, 865, 851, 837, 822, 807, 792, 775, 759, 742, 724, 706, 688, 669, 650, 630, 610, 590, 569, 548, 
	526, 505, 483, 460, 438, 415, 392, 369, 345, 321, 297, 273, 249, 224, 200, 175, 150, 125, 100, 75, 50, 25, 0
};

static int32_t cosq(uint32_t turn)		// Q16 turns
{
	unsigned i = (turn >> 8) & 0xFFu;

	return i <= 64u ? quarter[i] : i <= 128u ? -quarter[128u - i] : i <= 192u ? -quarter[i - 128u] : quarter[256u - i];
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

void acars_init(acars_rx_t *d, acars_fn_t fn, void *ctx)
{
	memset(d, 0, sizeof *d);
	d->fn = fn;
	d->ctx = ctx;
	d->time = 65536u;
	d->due = 98304u;
}

static unsigned ones(uint32_t v)
{
	unsigned n = 0;

	for (; v; v &= v - 1u)
		n++;
	return n;
}

static uint16_t crc(const uint8_t *s, unsigned n)
{
	uint16_t c = 0;

	while (n--) {
		c ^= *s++;
		for (int i = 0; i < 8; i++)
			c = (uint16_t)(c & 1u ? c >> 1 ^ 0x8408u : c >> 1);
	}
	return c;
}

// Whether the frame's check is right, up to two characters with a wrong parity repaired
static bool check(acars_rx_t *d)
{
	unsigned bad[2], n = 0;

	if (crc(d->frame, d->end + 2u) == 0)
		return true;
	for (unsigned i = 0; i < d->end; i++)
		if (!(ones(d->frame[i]) & 1u)) {
			if (n == 2u)
				return false;
			bad[n++] = i;
		}
	if (n == 0)
		return false;
	for (unsigned a = 0; a < 8; a++) {
		d->frame[bad[0]] ^= (uint8_t)(1u << a);
		for (unsigned b = 0; b < (n == 2u ? 8u : 1u); b++) {
			if (n == 2u)
				d->frame[bad[1]] ^= (uint8_t)(1u << b);
			if (crc(d->frame, d->end + 2u) == 0) {
				d->msg.fixed = (uint8_t)n;
				return true;
			}
			if (n == 2u)
				d->frame[bad[1]] ^= (uint8_t)(1u << b);
		}
		d->frame[bad[0]] ^= (uint8_t)(1u << a);
	}
	return false;
}

static char plain(uint8_t c)
{
	c &= 0x7Fu;
	return c >= 32u && c < 127u ? (char)c : ' ';
}

static void message(acars_rx_t *d)
{
	const uint8_t *f = d->frame;
	acars_msg_t *m = &d->msg;
	unsigned i = 0, n = 0;

	memset(m, 0, sizeof *m);
	if (!check(d))
		return;
	m->mode = plain(f[0]);
	while (i < 6u && (f[1u + i] & 0x7Fu) == '.')
		i++;
	for (; i < 7u; i++)
		m->reg[n++] = plain(f[1u + i]);
	m->label[0] = plain(f[9]);
	m->label[1] = (f[10] & 0x7Fu) == 0x7Fu ? 'd' : plain(f[10]);
	m->block = plain(f[11]);
	m->more = f[d->end - 1u] == ETB;
	i = 13;					// past STX
	if (m->block >= '0' && m->block <= '9' && d->end >= 24u) {
		for (n = 0; n < 6u; n++)
			m->flight[n] = plain(f[17u + n]);
		i = 23;				// after the sequence and the flight
	}
	for (n = 0; i + 1u < d->end && n < sizeof m->text - 1u; i++)
		m->text[n++] = plain(f[i]);
	d->good++;
	d->fn(m, d->ctx);
}

static void bit(acars_rx_t *d, bool one)
{
	d->bits = (d->bits >> 1 | (uint32_t)one << 23) & 0xFFFFFFu;
	if (!d->in) {
		unsigned e = ones(d->bits ^ SYNC);

		if (e > 2u)
			return;
		d->in = true;
		d->nbit = d->bad = 0;
		d->n = d->end = 0;
		d->synced++;
		return;
	}
	if (++d->nbit < 8u)
		return;
	d->nbit = 0;
	uint8_t c = (uint8_t)(d->bits >> 16);

	d->frame[d->n++] = c;
	if (d->end == 0) {
		if (!(ones(c) & 1u) && ++d->bad > 4u) {
			d->in = false;
			return;
		}
		if (d->n > 12u && (c == ETX || c == ETB))
			d->end = d->n;
	} else if (d->n == d->end + 2u) {
		message(d);
		d->in = false;
		return;
	}
	if (d->n >= ACARS_FRAME)
		d->in = false;
}

// A bit is due: its middle is 1.5 bits and frac (Q16) before the newest sample
static void decide(acars_rx_t *d, uint32_t frac)
{
	int32_t re = 0, im = 0;

	// Half a cosine two bits long
	for (unsigned k = 0; k < 18u; k++) {
		int32_t t = (int32_t)(k * (65536u * 3u / 20u)) - 98304 - (int32_t)frac;	// -1 .. 1 bit

		if (t <= -65536 || t >= 65536)
			continue;
		int32_t h = cosq((uint32_t)(t < 0 ? -t : t) / 4u);
		const int32_t *m = d->mix[(d->mat + 31u - k) & 31u];

		re += m[0] * h >> 10;
		im += m[1] * h >> 10;
	}
	unsigned s = ((d->due >> 16) + 2u) & 3u;
	int32_t v = s & 1u ? im : re, q = s & 1u ? re : im;
	int32_t mag = (int32_t)root((uint32_t)((re >> 2) * (re >> 2) + (im >> 2) * (im >> 2))) * 4 + 1;

	v = v * 1024 / mag;
	q = q * 1024 / mag;
	// The phase's error at the bit before: what it left on the other axis past the 1/pi of each neighbor there
	int32_t err = d->was[2] - ((d->was[0] >= 0 ? 326 : -326) + (v >= 0 ? 326 : -326));

	err = (d->was[1] >= 0) == ((s & 1u) != 0) ? err : -err;
	err = err > 1024 ? 1024 : err < -1024 ? -1024 : err;
	d->was[0] = d->was[1];
	d->was[1] = v;
	d->was[2] = q;
	if (d->settle) {
		d->settle--;
		err = 0;
	}
	d->time = (uint32_t)((int32_t)d->time + err * (d->in ? PULL_IN : PULL_SEEK) / 2);
	bit(d, (v >= 0) != ((s & 2u) != 0));
	// The lead-in, all ones, is a plain tone: the phase also locks half a bit away, where it reads as zeros
	if (!d->in && (d->bits >> 8) == 0) {
		d->time -= 32768u;
		d->bits = 0xFFFFFFu;
		for (unsigned k = 0; k < 32u; k++) {	// 3/8 of a turn for the samples held too
			int32_t *m = d->mix[k], x = m[0], y = m[1];

			m[0] = -(x + y) * 181 / 256;
			m[1] = (x - y) * 181 / 256;
		}
		d->settle = 3;
	}
}

static void audio(acars_rx_t *d, int32_t v)
{

	d->sub += RATE;
	d->time += d->sub >> 8;
	d->sub &= 0xFFu;
	uint32_t turn = (uint32_t)((uint64_t)d->time * 3u / 4u) + 32768u;	// a bit starts where the tone crosses 0

	d->mix[d->mat][0] = v * cosq(turn) >> 6;
	d->mix[d->mat][1] = -(v * cosq(turn + 49152u)) >> 6;
	d->mat = (uint8_t)((d->mat + 1u) & 31u);
	if ((int32_t)(d->time - d->due) >= 0) {
		d->due += 65536u;
		decide(d, d->time + 65536u - d->due);
	}
	if (d->time >= 0x10000000u) {
		d->time -= 0x0FFC0000u;			// whole turns of the carrier: 4 bits are 3
		d->due -= 0x0FFC0000u;
	}
}

void acars_feed(acars_rx_t *d, const int16_t *s, uint16_t n)
{
	for (uint16_t i = 0; i < n; i++) {
		d->hist[d->at] = s[i];
		d->at = (uint8_t)((d->at + 1u) % ACARS_TAPS);
		d->odd = !d->odd;
		if (d->odd)
			continue;
		int32_t v = 0;
		unsigned p = d->at;

		for (unsigned k = 0; k < ACARS_TAPS; k++) {
			v += d->hist[p] * fir[k < ACARS_TAPS / 2u ? k : ACARS_TAPS - 1u - k] >> 8;
			if (++p == ACARS_TAPS)
				p = 0;
		}
		v >>= 7;
		d->dc += v - (d->dc >> 8);
		v -= d->dc >> 8;
		d->level += (v < 0 ? -v : v) - (d->level >> 8);
		v = v * 512 / ((d->level >> 8) + 1);
		audio(d, v > 2047 ? 2047 : v < -2048 ? -2048 : v);
	}
}
