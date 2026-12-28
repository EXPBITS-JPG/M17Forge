// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Manuel - EA7JRS (WAVE-X+, b406.c)
// Copyright (c) 2026 M17Forge contributors
// 406 MHz beacon receiver (beacon406.h), from github.com/EA7JRS/wavexplus. After ITU-R M.633 and Cospas-Sarsat T.001.
// A discriminator turns each phase step into a pulse, so the samples are summed back into the phase. A bit is the first
// half's phase less the second's, at the 20 places a bit can start; the sync is looked for at each, either way up. A
// message is then read with its timing kept on the transition in the middle of every bit. Where a check fails, the
// least sure bits are tried changed.
#include "beacon406/beacon406.h"
#include <string.h>
#include "ui/fmt.h"

#define SYNC_NORMAL	0x02Fu
#define SYNC_SELF_TEST	0x0D0u
#define RING		64u
#define BCH1		0x26D9E3u	// bits 25-85, 21 of check
#define BCH2		0x1539u		// bits 107-132, 12 of check

// Bits are numbered from 1, as the specification does
static uint32_t field(const uint8_t *b, unsigned from, unsigned to)
{
	uint32_t v = 0;

	for (unsigned n = from; n <= to; n++)
		v = v << 1 | (b[n - 1u] & 1u);
	return v;
}

static bool check(const uint8_t *b, unsigned from, unsigned to, uint32_t gen, unsigned deg)
{
	uint32_t r = 0, top = 1u << deg;

	for (unsigned n = from; n <= to; n++) {
		bool fb = ((r >> (deg - 1u)) ^ b[n - 1u]) & 1u;

		r = r << 1 & (top - 1u);
		if (fb)
			r ^= gen & (top - 1u);
	}
	return r == field(b, to + 1u, to + deg);
}

static bool check1(const uint8_t *b) { return check(b, 25, 85, BCH1, 21); }
static bool check2(const uint8_t *b) { return check(b, 107, 132, BCH2, 12); }

// The modified Baudot code, 6 bits a character
static char letter(uint32_t v)
{
	static const uint8_t code[] = { 070, 063, 056, 062, 060, 066, 053, 045, 054, 072, 076, 051, 047, 046, 043, 055, 075, 052, 064, 041,
					074, 057, 071, 067, 065, 061, 015, 035, 031, 020, 012, 001, 025, 034, 014, 003, 030, 027, 044 };
	static const char name[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-/ ";

	for (unsigned i = 0; i < sizeof code; i++)
		if (code[i] == v)
			return name[i];
	return '?';
}

static void hex(sbuf_t *s, uint32_t v, unsigned digits)
{
	while (digits--)
		sb_chr(s, "0123456789ABCDEF"[v >> (4u * digits) & 15u]);
}

static int32_t degrees(bool minus, uint32_t deg, uint32_t sec, int32_t more_sec)
{
	int32_t v = (int32_t)(deg * 1000000u) + ((int32_t)sec + more_sec) * 2500 / 9;	// 1e6 / 3600

	return minus ? -v : v;
}

// 6 bits with a sign first: minutes in m bits, then 4 of 4 seconds. A sign bit of 1 adds
static int32_t offset(const uint8_t *b, unsigned at, unsigned m)
{
	int32_t v = (int32_t)(field(b, at + 1u, at + m) * 60u + field(b, at + m + 1u, at + m + 4u) * 4u);

	return field(b, at, at) ? v : -v;
}

static void place(b406_msg_t *m, int32_t lat, int32_t lon)
{
	if (lat >= -90000000 && lat <= 90000000 && lon >= -180000000 && lon <= 180000000) {
		m->lat_e6 = lat;
		m->lon_e6 = lon;
	}
}

static void user_protocol(const uint8_t *b, bool wide, b406_msg_t *m, sbuf_t *s)
{
	static const char *const serial_type[8] = { "ELT", "ELT", "EPIRB", "ELT", "EPIRB", "", "PLB", "" };
	uint32_t code = field(b, 37, 39);

	m->test = code == 7u;
	if (code == 1u || code == 2u || code == 6u) {	// an aircraft's registration; a ship's MMSI or call sign
		for (unsigned k = 0; k < (code == 1u ? 7u : 6u); k++)
			sb_chr(s, letter(field(b, 40u + 6u * k, 45u + 6u * k)));
		m->type = code == 1u ? "ELT" : "EPIRB";
	} else if (code == 3u) {
		m->type = serial_type[field(b, 40, 42)];
		sb_chr(s, '#');
		sb_u32(s, field(b, 44, 63), 1);
	}
	if (wide && (field(b, 108, 119) != 0xFFFu || field(b, 120, 132) != 0x1FFFu))
		place(m, degrees(field(b, 108, 108), field(b, 109, 115), field(b, 116, 119) * 240u, 0),
		      degrees(field(b, 120, 120), field(b, 121, 128), field(b, 129, 132) * 240u, 0));
}

static void put(uint8_t *b, unsigned from, unsigned to, uint32_t v)
{
	for (unsigned n = from; n <= to; n++)
		b[n - 1u] = v >> (to - n) & 1u;
}

// A location protocol: the message carries the position, coarse under the first check and the rest under the second.
// In the identity the position reads as none (b is changed)
static void location_protocol(uint8_t *b, bool wide, b406_msg_t *m, sbuf_t *s)
{
	static const char *const type[16] = { "", "", "EPIRB", "ELT", "ELT", "ELT", "EPIRB", "PLB", "ELT", "ELT", "EPIRB", "PLB", "SSAS", "", "", "" };
	uint32_t code = field(b, 37, 40);
	int32_t la = 0, lo = 0;

	m->type = type[code];
	m->test = code == 14u || code == 15u;
	if (code == 8u || code == 10u || code == 11u || code == 15u) {	// national
		sb_chr(s, '#');
		sb_u32(s, field(b, 41, 58), 1);
		if (wide && field(b, 107, 109) == 6u) {
			la = offset(b, 112, 2);
			lo = offset(b, 119, 2);
		}
		if (field(b, 59, 71) != 0x0FE0u || field(b, 72, 85) != 0x1FE0u)
			place(m, degrees(field(b, 59, 59), field(b, 60, 66), field(b, 67, 71) * 120u, la),
			      degrees(field(b, 72, 72), field(b, 73, 80), field(b, 81, 85) * 120u, lo));
		put(b, 59, 71, 0x0FE0);
		put(b, 72, 85, 0x1FE0);
		return;
	}
	if (code == 2u || code == 12u) {	// the MMSI without its country
		sb_str(s, "MMSI ");
		sb_u32(s, m->country, 3);
		sb_u32(s, field(b, 41, 60), 6);
	} else if (code == 3u) {		// the aircraft's 24-bit address
		hex(s, field(b, 41, 64), 6);
	} else if (code == 4u || code == 6u || code == 7u) {	// the type approval's number and the beacon's
		sb_u32(s, field(b, 41, 50), 1);
		sb_str(s, " #");
		sb_u32(s, field(b, 51, 64), 1);
	} else {
		hex(s, field(b, 41, 64), 6);
	}
	if (code == 9u || code == 13u)		// their position is laid out otherwise: not read
		return;
	if (wide && field(b, 107, 110) == 13u) {
		la = offset(b, 113, 5);
		lo = offset(b, 123, 5);
	}
	if (field(b, 65, 74) != 0x1FFu || field(b, 75, 85) != 0x3FFu) {	// quarters of a degree
		uint32_t a = field(b, 66, 74), o = field(b, 76, 85);

		place(m, degrees(field(b, 65, 65), a / 4u, a % 4u * 900u, la), degrees(field(b, 75, 75), o / 4u, o % 4u * 900u, lo));
	}
	put(b, 65, 74, 0x1FF);
	put(b, 75, 85, 0x3FF);
}

bool b406_parse(const uint8_t *bits, unsigned n, b406_msg_t *m)
{
	uint8_t b[B406_BITS] = { 0 };
	sbuf_t s;

	memset(m, 0, sizeof *m);
	m->type = "";
	m->lat_e6 = m->lon_e6 = B406_NO_POS;
	if (n < 112u)
		return false;
	memcpy(b, bits, n < B406_BITS ? n : B406_BITS);
	bool wide = (b[24] & 1u) && n >= B406_BITS;
	if (!check1(b) || (wide && !check2(b)))
		return false;
	m->self_test = field(b, 16, 24) == SYNC_SELF_TEST;
	m->country = (uint16_t)field(b, 27, 36);
	sb_init(&s, m->id, sizeof m->id);
	if (b[25] & 1u)
		user_protocol(b, wide, m, &s);
	else
		location_protocol(b, wide, m, &s);
	sb_init(&s, m->hex_id, sizeof m->hex_id);
	for (unsigned k = 26; k < 86u; k += 4u)
		hex(&s, field(b, k, k + 3u), 1);
	return true;
}

// --- The receiver ---

static unsigned ones(uint32_t v)
{
	unsigned n = 0;

	for (; v; v &= v - 1u)
		n++;
	return n;
}

static int32_t phase(const b406_rx_t *d, uint32_t at) { return d->phase[at & (RING - 1u)]; }

// Two of the 5 least sure bits changed, at most. The bits changed, -1: it won't check
static int correct(b406_reader_t *r, unsigned from, unsigned to, bool (*ok)(const uint8_t *))
{
	uint8_t low[5];
	unsigned n = 0;

	if (ok(r->bit))
		return 0;
	for (unsigned i = from - 1u; i < to; i++) {
		unsigned k = n < 5u ? n++ : 5u;

		for (; k > 0 && r->sure[low[k - 1u]] > r->sure[i]; k--)
			if (k < 5u)
				low[k] = low[k - 1u];
		if (k < 5u)
			low[k] = (uint8_t)i;
	}
	for (unsigned i = 0; i < 5u; i++)
		for (unsigned j = i; j < 5u; j++) {	// i alone first
			r->bit[low[i]] ^= 1u;
			if (j != i)
				r->bit[low[j]] ^= 1u;
			if (ok(r->bit))
				return j == i ? 1 : 2;
			r->bit[low[i]] ^= 1u;
			if (j != i)
				r->bit[low[j]] ^= 1u;
		}
	return -1;
}

static void finish(b406_rx_t *d, b406_reader_t *r)
{
	b406_msg_t m;
	int one, two = 0;

	r->on = false;
	one = correct(r, 25, 106, check1);
	if (one >= 0 && r->bit[24] && r->n >= B406_BITS)
		two = correct(r, 107, 144, check2);
	if (one < 0 || two < 0 || !b406_parse(r->bit, r->bit[24] ? r->n : 112u, &m))
		return;
	m.fixed = (uint8_t)(one + two);
	if (d->good && d->at - d->last_at < 4000u && strcmp(d->last_id, m.hex_id) == 0)
		return;		// the same burst read at two places
	d->last_at = d->at;
	memcpy(d->last_id, m.hex_id, sizeof d->last_id);
	d->good++;
	d->fn(&m, d->ctx);
}

static void halves(const b406_rx_t *d, uint32_t end, int32_t *first, int32_t *second)
{
	*first = *second = 0;
	for (uint32_t k = 0; k < B406_SPB / 2u; k++) {
		*first += phase(d, end - B406_SPB + 1u + k);
		*second += phase(d, end - B406_SPB / 2u + 1u + k);
	}
}

static void read_bit(b406_rx_t *d, b406_reader_t *r)
{
	int32_t a, c, half, sure;

	halves(d, r->at, &a, &c);
	int32_t v = r->inverted ? c - a : a - c;

	sure = (v < 0 ? -v : v) / (r->size / 64 + 1);
	r->bit[r->n] = v > 0;
	r->sure[r->n] = (uint8_t)(sure > 255 ? 255 : sure);
	r->n++;
	// The transition falls between the 10th sample and the 11th: at the first half's level still, the bit is late
	half = (a - c) / (int32_t)(B406_SPB / 2u);
	if (half > 2 || half < -2) {
		int32_t mid = phase(d, r->at - B406_SPB / 2u) + phase(d, r->at - B406_SPB / 2u + 1u);
		int32_t e = (mid - (a + c) / (int32_t)(B406_SPB / 2u)) * 32 / half;

		r->late = (int16_t)(r->late + (e > 32 ? 32 : e < -32 ? -32 : e));
	}
	r->at += B406_SPB;
	if (r->late >= 48 || r->late <= -48) {
		r->at += r->late > 0 ? 1u : ~0u;
		r->late = 0;
	}
	if (r->n >= (r->bit[24] || r->n < 25u ? B406_BITS : 112u))
		finish(d, r);
}

static void start(b406_rx_t *d, uint32_t bits, bool inverted, int32_t size)
{
	b406_reader_t *r = NULL;

	for (unsigned k = 0; k < B406_READERS; k++) {
		if (d->reader[k].on) {
			uint32_t off = (d->reader[k].at - d->at) % B406_SPB;

			if (off <= 6u || off >= B406_SPB - 6u)
				return;		// it is being read
		} else if (r == NULL) {
			r = &d->reader[k];
		}
	}
	if (r == NULL)
		return;
	r->on = true;
	r->inverted = inverted;
	r->late = 0;
	r->size = size;
	r->at = d->at + B406_SPB;
	for (r->n = 0; r->n < 24u; r->n++) {
		r->bit[r->n] = bits >> (23u - r->n) & 1u;
		r->sure[r->n] = 255;
	}
	d->synced++;
}

static void sample(b406_rx_t *d, int32_t x)
{
	int32_t last = phase(d, d->at - 1u), a, c, size;
	unsigned at = d->at % B406_SPB;

	d->dc += (x * 256 - d->dc) >> 9;		// the carrier's offset, over 64 ms
	d->phase[d->at & (RING - 1u)] = last - (last >> 6) + ((x * 256 - d->dc) >> 8);
	for (unsigned k = 0; k < B406_READERS; k++)
		if (d->reader[k].on && d->reader[k].at == d->at)
			read_bit(d, &d->reader[k]);
	halves(d, d->at, &a, &c);
	size = a > c ? a - c : c - a;
	d->bits[at] = d->bits[at] << 1 | (a > c);
	d->weak[at] = d->weak[at] << 1 | (size < d->size[at] / 3);	// half a bit off, 10 and 01 read as nothing
	d->size[at] += (size - d->size[at]) >> 3;
	if (ones(d->weak[at] & 0xFFFFFFu) <= 1u)
		for (unsigned k = 0; k < 2u; k++) {
			uint32_t q = (k ? ~d->bits[at] : d->bits[at]) & 0xFFFFFFu, sync = q & 0x1FFu;

			if ((sync == SYNC_NORMAL || sync == SYNC_SELF_TEST) && ones((q >> 9) ^ 0x7FFFu) <= 1u)
				start(d, q, k != 0, d->size[at]);
		}
	d->at++;
}

void b406_init(b406_rx_t *d, b406_fn_t fn, void *ctx)
{
	memset(d, 0, sizeof *d);
	d->fn = fn;
	d->ctx = ctx;
	for (unsigned k = 0; k < B406_SPB; k++)
		d->weak[k] = ~0u;		// nothing before the first 24 bits
}

void b406_feed(b406_rx_t *d, const int16_t *s, uint16_t n)
{
	for (uint16_t i = 0; i < n; i++) {
		d->acc += s[i];
		if (++d->nacc == B406_RATE_HZ / (400u * B406_SPB)) {
			sample(d, d->acc / 4);
			d->acc = 0;
			d->nacc = 0;
		}
	}
}
