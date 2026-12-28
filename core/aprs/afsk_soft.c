// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Manuel - EA7JRS (the decoder of WAVE-X+, afsk12.c)
// Copyright (c) 2026 The M17Forge Authors (at 8 kHz, with 3 slicers, in this core's interface)
// Bell 202 AFSK receive for weak signals (afsk.h, docs/spec/aprs.md 5), from github.com/EA7JRS/wavexplus. The audio is
// leveled and goes through a narrow band pass; each tone is mixed to zero and filtered with a root raised cosine; three
// slicers decide on the two amplitudes, one with each tone against its own peak and valley, two with the space tone
// weighed, for audio whose tones come out uneven. Each slicer has its bit clock and keeps the raw bits of the frame and
// which were the least certain: when the FCS doesn't check, those are tried changed, one and two at a time, and what
// then checks is taken only if it also reads as an APRS frame. Integer only.
#include <string.h>
#include "config.h"
#if CONFIG_APRS_RX_SOFT
#include "aprs/afsk.h"
#include "aprs/afsk_soft_tab.h"

#define RATE		8000u
#define STEP		644245094u	// a bit of the clock's counter (2^32) a sample: 1200 / 8000
#define SPB_Q8		1707u		// samples a bit, Q8
#define PULL		10		// a tone change pulls the clock 1/10 of its error
#define RATE_SHIFT	13		// and its rate 2^-13 of it: follows a clock 2.5 % off
#define RATE_FORGET	8		// of which 2^-8 is forgotten each change, as noise pushes too
#define LEVEL		20000		// the leveled audio's peak
#define GAIN_MAX	64
#define SPLIT_WORST	6		// bits tried on a frame that isn't whole bytes (an error in a stuffed bit)
#define SAME		(6u * SPB_Q8 >> 8)	// slicers close the same frame within this many samples
#define HOLD		((uint32_t)AFSK_SOFT_BITS * SPB_Q8 >> 8)	// the longest a frame that is under way lasts

#define FRAME_BYTES_MIN	(2u * AX25_ADDR_BYTES + 2u + 2u)

static const uint8_t weight[AFSK_SLICERS] = { 0, 12, 28 };	// the space tone's, Q4; 0: each tone against itself

bool afsk_demod_init(afsk_demod_t *d, uint32_t rate, afsk_frame_fn fn, void *ctx)
{
	memset(d, 0, sizeof(*d));
	if (rate != RATE) {
		return false;
	}
	d->fn = fn;
	d->ctx = ctx;
	d->level = LEVEL / GAIN_MAX;
	hdlc_dec_init(&d->whole);
	return true;
}

static uint32_t bits_samples(uint32_t bits)
{
	return bits * SPB_Q8 >> 8;
}

static uint32_t root(uint32_t v, uint32_t r)	// r: the last sample's, which is near
{
	if (v == 0) {
		return 0;
	}
	if (r == 0) {
		r = 1;
		while (r < 46340u && r * r < v) {
			r <<= 1;
		}
	}
	for (int k = 0; k < 3 && r != 0; k++) {
		r = (r + v / r) >> 1;
	}
	return r;
}

static bool bit_at(const uint8_t *b, uint32_t i)
{
	return ((b[i >> 3] >> (i & 7u)) & 1u) != 0;
}

static void bit_put(uint8_t *b, uint32_t i, bool v)
{
	uint8_t m = (uint8_t)(1u << (i & 7u));
	b[i >> 3] = v ? (uint8_t)(b[i >> 3] | m) : (uint8_t)(b[i >> 3] & ~m);
}

// Whether two stretches of audio share more than 20 bits
static bool overlap(const afsk_demod_t *d, uint32_t from1, uint32_t to1, uint32_t from2, uint32_t to2)
{
	int32_t a1 = (int32_t)(from1 - d->samples), b1 = (int32_t)(to1 - d->samples);
	int32_t a2 = (int32_t)(from2 - d->samples), b2 = (int32_t)(to2 - d->samples);
	return (b1 < b2 ? b1 : b2) - (a1 > a2 ? a1 : a2) > (int32_t)bits_samples(20);
}

// A frame that ended at sample `at` and took `lasted`. One stretch of audio gives one frame: the other slicers' copy
// is dropped, and so is what waits of the same stretch, a piece of it cut by a false flag that could check by chance
static void deliver(afsk_demod_t *d, const uint8_t *f, size_t n, uint32_t at, uint32_t lasted)
{
	for (int i = 0; i < AFSK_SOFT_TRIES; i++) {
		afsk_try_t *t = &d->tries[i];
		if (t->state != 0 && overlap(d, t->at - bits_samples(t->nbits), t->at, at - lasted, at + SAME)) {
			t->state = 0;
		}
	}
	uint16_t fcs = ax25_fcs(f, n);
	for (int i = 0; i < AFSK_SOFT_DONE; i++) {
		if (d->done[i].len == n && d->done[i].fcs == fcs && at - d->done[i].to + 2u * SAME <= 3u * SAME) {
			d->dups++;
			return;
		}
	}
	memmove(&d->done[1], &d->done[0], sizeof(d->done[0]) * (AFSK_SOFT_DONE - 1));
	d->done[0].len = (uint16_t)n;
	d->done[0].fcs = fcs;
	d->done[0].from = at - lasted;
	d->done[0].to = at + SAME;
	d->frames++;
	if (d->fn != NULL) {
		d->fn(f, n, d->ctx);
	}
}

// The raw bits up to nbits (the first is the opening flag's last): NRZI and stuffing undone into d->frame. The length
// without the FCS when it checks; -1 when these are whole bytes and it doesn't; 0 when this isn't a frame
static int read_bits(afsk_demod_t *d, const uint8_t *bits, uint32_t nbits)
{
	uint32_t ones = 0, nb = 0, n = 0;
	uint8_t acc = 0;
	bool last = bit_at(bits, 0);
	for (uint32_t i = 1; i < nbits; i++) {
		bool b = bit_at(bits, i), one = b == last;
		last = b;
		if (one) {
			if (++ones > 5u) {
				return 0;
			}
		} else {
			bool stuffed = ones == 5u;
			ones = 0;
			if (stuffed) {
				continue;
			}
		}
		acc = (uint8_t)((acc >> 1) | (one ? 0x80u : 0u));
		if (++nb == 8u) {
			nb = 0;
			d->frame[n++] = acc;	// raw bits are never fewer than the frame's: it fits
		}
	}
	if (nb != 0 || n < FRAME_BYTES_MIN) {
		return 0;
	}
	uint16_t fcs = ax25_fcs(d->frame, n - 2u);
	return d->frame[n - 2u] == (fcs & 0xFFu) && d->frame[n - 1u] == (fcs >> 8) ? (int)n - 2 : -1;
}

// A corrected frame counts only if it reads as APRS: letters and digits in the addresses, UI without a protocol, and
// ASCII text. The FCS alone isn't enough: of some 80 tries on each slicer, one in 65,536 checks by chance. The price:
// frames with text outside ASCII are taken only when they come in clean
static bool plausible(const uint8_t *f, size_t n)
{
	size_t a = 0;
	while (a < n && a < AX25_ADDR_BYTES * (2u + AX25_MAX_DIGIS) && (f[a] & 1u) == 0) {
		a++;
	}
	if (a >= n || (a + 1u) % AX25_ADDR_BYTES != 0 || a + 1u < 2u * AX25_ADDR_BYTES || a + 3u > n || f[a + 1u] != 0x03u ||
	    f[a + 2u] != 0xF0u) {
		return false;
	}
	for (size_t i = 0; i < a; i += AX25_ADDR_BYTES) {
		bool pad = false;
		for (size_t k = 0; k < 6u; k++) {
			char c = (char)(f[i + k] >> 1);
			if (c == ' ' && k != 0) {
				pad = true;
			} else if (pad || !((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) {
				return false;
			}
		}
	}
	for (size_t i = a + 3u; i < n; i++) {
		if ((f[i] < 0x1Cu && f[i] != '\r' && f[i] != '\n') || f[i] > 0x7Fu) {
			return false;
		}
	}
	return true;
}

// Keep a frame that didn't check, with its least certain bits, for try_work. whole: it is whole bytes, so likelier a
// frame than noise, and may take the place of one that isn't
static void keep(afsk_demod_t *d, const afsk_slicer_t *s, uint32_t nbits, bool whole)
{
	for (int i = 0; i < AFSK_SOFT_DONE; i++) {
		if (d->done[i].len != 0 &&
		    overlap(d, d->samples - bits_samples(nbits), d->samples, d->done[i].from, d->done[i].to)) {
			return;		// this stretch gave its frame
		}
	}
	afsk_try_t *t = NULL;
	for (int i = 0; i < AFSK_SOFT_TRIES && t == NULL; i++) {
		t = d->tries[i].state == 0 ? &d->tries[i] : NULL;
	}
	for (int i = 0; i < AFSK_SOFT_TRIES && t == NULL && whole; i++) {
		t = !d->tries[i].whole && d->tries[i].state == 1 ? &d->tries[i] : NULL;
	}
	if (t == NULL) {
		return;
	}
	t->state = 0;
	t->n = 0;
	uint32_t max = whole ? AFSK_SOFT_WORST : SPLIT_WORST;
	for (uint32_t i = 0; i < s->nworst && t->n < max; i++) {
		if (s->worst_at[i] < nbits) {	// the last ones may be of the closing flag
			t->worst[t->n++] = s->worst_at[i];
		}
	}
	if (t->n == 0) {
		return;
	}
	memcpy(t->bits, s->bits, (nbits + 7u) >> 3);
	t->nbits = (uint16_t)nbits;
	t->whole = whole;
	t->i = 0;
	t->j = 0;		// j == i: bit i alone
	t->at = d->samples;
	t->state = 1;
}

static int try_one(afsk_demod_t *d, afsk_try_t *t)
{
	uint16_t a = t->worst[t->i], b = t->worst[t->j];
	for (int k = 0; k < 2; k++) {
		bit_put(t->bits, a, !bit_at(t->bits, a));
		if (a != b) {
			bit_put(t->bits, b, !bit_at(t->bits, b));
		}
		if (k == 0) {
			int n = read_bits(d, t->bits, t->nbits);
			t->hit = n > 0 && plausible(d->frame, (size_t)n) ? (uint16_t)n : 0;
		}
	}
	return t->hit;
}

// The tries, spread out: budget is in raw bits read. A frame found waits HOLD, as the longer one it could be a piece of
// may still end well
static void try_work(afsk_demod_t *d, int32_t budget)
{
	for (int k = 0; k < 2 * AFSK_SOFT_TRIES; k++) {
		afsk_try_t *t = &d->tries[k % AFSK_SOFT_TRIES];
		if (t->state == 0 || t->whole != (k < AFSK_SOFT_TRIES)) {	// whole bytes first
			continue;
		}
		if (t->state == 2) {
			if ((int32_t)(d->samples - t->at - HOLD) >= 0) {
				int n = try_one(d, t);
				t->state = 0;
				if (n > 0) {
					d->fixed++;
					deliver(d, d->frame, (size_t)n, t->at, bits_samples(t->nbits));
				}
			}
			continue;
		}
		while (t->state == 1 && budget > 0) {
			budget -= t->nbits;
			if (try_one(d, t) > 0) {
				t->state = 2;
			} else if (t->i == t->j) {		// each alone, then every pair
				if (++t->i >= t->n) {
					t->i = 0;
					t->j = 1;
					t->state = t->n > 1u ? 1 : 0;
				} else {
					t->j = t->i;
				}
			} else if (++t->j >= t->n) {
				t->i++;
				t->j = (uint8_t)(t->i + 1u);
				t->state = t->j < t->n ? 1 : 0;
			}
		}
	}
}

// Start the next frame at the bit just stored, the opening flag's last
static void restart(afsk_slicer_t *s, bool mark)
{
	bit_put(s->bits, 0, mark);
	s->n = 1;
	s->nworst = 0;
}

static void slicer_bit(afsk_demod_t *d, afsk_slicer_t *s, bool mark, uint8_t sure)
{
	if (s->n >= AFSK_SOFT_BITS) {
		restart(s, s->last);
		s->shift = 0;
	}
	bit_put(s->bits, s->n, mark);
	// among the least certain, in order
	uint32_t k = s->nworst < AFSK_SOFT_NOTED ? s->nworst++ : AFSK_SOFT_NOTED;
	if (k < AFSK_SOFT_NOTED || sure < s->worst[AFSK_SOFT_NOTED - 1u]) {
		k = k < AFSK_SOFT_NOTED ? k : AFSK_SOFT_NOTED - 1u;
		while (k > 0 && s->worst[k - 1u] > sure) {
			s->worst[k] = s->worst[k - 1u];
			s->worst_at[k] = s->worst_at[k - 1u];
			k--;
		}
		s->worst[k] = sure;
		s->worst_at[k] = s->n;
	}
	s->n++;
	s->shift = (uint8_t)((s->shift >> 1) | (mark == s->last ? 0x80u : 0u));
	s->last = mark;
	if (s->shift != HDLC_FLAG) {
		return;
	}
	uint32_t nbits = s->n - 8u;		// without the flag
	if (s->n > 8u && nbits > FRAME_BYTES_MIN * 8u) {
		int n = read_bits(d, s->bits, nbits);
		if (n > 0) {
			deliver(d, d->frame, (size_t)n, d->samples, bits_samples(nbits));
		} else {
			d->bad += n < 0 && s == &d->slicer[0];
			keep(d, s, nbits, n < 0);
		}
	}
	restart(s, mark);
}

static void slicer_sample(afsk_demod_t *d, afsk_slicer_t *s, int32_t v, uint32_t total)
{
	bool mark = v > 0;
	int32_t was = s->clock;
	s->clock = (int32_t)((uint32_t)s->clock + STEP + (uint32_t)s->rate);
	if (mark != (s->v > 0)) {
		// The edge is between the last sample and this one, where a line between them crosses zero: the clock
		// should read 0 there
		uint32_t a = (uint32_t)(v < 0 ? -v : v), b = (uint32_t)(s->v < 0 ? -s->v : s->v);
		uint32_t since = (a << 8) / (a + b + 1u);		// of a sample, Q8
		int32_t err = (int32_t)((uint32_t)s->clock - (STEP >> 8) * since);
		s->clock = (int32_t)((uint32_t)s->clock - (uint32_t)(err / PULL));
		s->rate -= (err >> RATE_SHIFT) + (s->rate >> RATE_FORGET);
		int32_t lim = (int32_t)(STEP / 32u);
		s->rate = s->rate > lim ? lim : s->rate < -lim ? -lim : s->rate;
	}
	if (was > 0 && s->clock < 0) {				// past the middle of the bit: its value there
		uint32_t past = ((uint32_t)s->clock - 0x80000000u) / (STEP >> 8);
		int32_t m = v - (((v - s->v) >> 8) * (int32_t)(past > 256u ? 256u : past));
		uint32_t a = (uint32_t)(m < 0 ? -m : m), sure = a / ((total >> 8) + 1u);
		mark = m > 0;
		slicer_bit(d, s, mark, sure > 255u ? 255u : (uint8_t)sure);
		if (s == &d->slicer[0]) {
			d->bits++;
			// for the frames too long for a slicer's bits: the others come twice, and the copy is dropped
			size_t n = hdlc_dec_bit(&d->whole, mark);
			if (n != 0) {
				deliver(d, d->whole.buf, n, d->samples, bits_samples((uint32_t)n * 8u));
			}
		}
	}
	s->v = v;
}

static void sample(afsk_demod_t *d, int32_t x)
{
	// one level: up with a peak at once, down in a fifth of a second
	int32_t a = x < 0 ? -x : x;
	d->level = a > d->level ? a : d->level - (d->level >> 10) - 1;
	if (d->level < LEVEL / GAIN_MAX) {
		d->level = LEVEL / GAIN_MAX;
	}
	x = x * (LEVEL * 256 / d->level) / 256;

	d->in[d->in_pos] = d->in[d->in_pos + AFSK_SOFT_BAND] = (int16_t)x;
	d->in_pos = (uint8_t)(d->in_pos + 1u == AFSK_SOFT_BAND ? 0 : d->in_pos + 1u);
	const int16_t *h = &d->in[d->in_pos];
	int32_t y = band_pass[AFSK_SOFT_BAND / 2] * h[AFSK_SOFT_BAND / 2];
	for (int i = 0; i < AFSK_SOFT_BAND / 2; i++) {		// symmetric
		y += band_pass[i] * (h[i] + h[AFSK_SOFT_BAND - 1 - i]);
	}
	y >>= 15;		// half of it, to stay in 16 bits

	const int32_t osc[4] = { mark_cos[d->tone_pos], mark_sin[d->tone_pos], space_cos[d->tone_pos], space_sin[d->tone_pos] };
	d->tone_pos = (uint8_t)(d->tone_pos + 1u == 40u ? 0 : d->tone_pos + 1u);
	uint8_t pos = d->mix_pos;
	d->mix_pos = (uint8_t)(pos + 1u == AFSK_SOFT_LOW ? 0 : pos + 1u);
	int32_t iq[4];
	for (int k = 0; k < 4; k++) {
		d->mix[k][pos] = d->mix[k][pos + AFSK_SOFT_LOW] = (int16_t)((y * osc[k]) >> 14);
		const int16_t *m = &d->mix[k][d->mix_pos];
		int32_t sum = low_pass[AFSK_SOFT_LOW / 2] * m[AFSK_SOFT_LOW / 2];
		for (int i = 0; i < AFSK_SOFT_LOW / 2; i++) {
			sum += low_pass[i] * (m[i] + m[AFSK_SOFT_LOW - 1 - i]);
		}
		iq[k] = sum >> 15;
	}
	int32_t half[2], off[2];
	for (int t = 0; t < 2; t++) {
		int32_t i = iq[2 * t], q = iq[2 * t + 1];
		d->amp[t] = root((uint32_t)(i * i) + (uint32_t)(q * q), d->amp[t]);
		// peak and valley (Q8): quick toward the signal, slow back
		int32_t v = (int32_t)(d->amp[t] << 8);
		d->peak[t] += v > d->peak[t] ? ((v - d->peak[t]) >> 8) * 212 : (v - d->peak[t]) >> 11;
		d->valley[t] += v < d->valley[t] ? ((v - d->valley[t]) >> 8) * 212 : (v - d->valley[t] + 2047) >> 11;
		half[t] = (d->peak[t] - d->valley[t]) >> 9;
		off[t] = (int32_t)d->amp[t] - ((d->peak[t] + d->valley[t]) >> 9);
	}
	d->samples++;
	for (int i = 0; i < AFSK_SLICERS; i++) {
		int32_t v = 0;
		uint32_t total = 1;
		if (weight[i] != 0) {
			int32_t m = (int32_t)d->amp[0] << 4, s = (int32_t)weight[i] * (int32_t)d->amp[1];
			v = m - s;
			total = (uint32_t)(m + s);
		} else if (half[0] > 0 && half[1] > 0) {	// each tone's place between its valley and peak, less the other's
			v = (off[0] * half[1] - off[1] * half[0]) >> 8;
			total = (uint32_t)(half[0] * half[1]) >> 8;
		}
		slicer_sample(d, &d->slicer[i], v, total);
	}
}

void afsk_demod(afsk_demod_t *d, const int16_t *s, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		sample(d, s[i]);
	}
	try_work(d, (int32_t)n * 50);
}

uint32_t afsk_demod_fcs_errors(const afsk_demod_t *d)
{
	return d->bad;
}

uint32_t afsk_demod_aborts(const afsk_demod_t *d)
{
	return d->whole.aborts;
}
#endif
