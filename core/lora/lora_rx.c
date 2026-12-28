// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2022 Tapparel Joachim @EPFL,TCL (github.com/tapparelj/gr-lora_sdr: the coding, undone here)
// Copyright (c) 2026 M17Forge contributors
// LoRa through a narrow window (lora_rx.h). A block of one symbol is correlated with an up-chirp, all its shifts at
// once: in the spectrum a chirp of 125 kHz in 32.768 ms is a flat band with the phase n * n / 8192 turns at the bin n
#include <string.h>
#include "lora/lora_rx.h"

#ifndef LORA_THR
#define LORA_THR	(4u * 256u)
#endif
enum { SEARCH, DOWN, DATA };
#define N	LORA_RX_N
#define M	LORA_RX_FFT

static const int16_t quarter[65] = {	// a quarter of a sine, Q14
	0, 402, 804, 1205, 1606, 2006, 2404, 2801, 3196, 3590, 3981, 4370, 4756, 5139, 5520, 5897, 6270, 6639, 7005, 7366,
	7723, 8076, 8423, 8765, 9102, 9434, 9760, 10080, 10394, 10702, 11003, 11297, 11585, 11866, 12140, 12406, 12665, 12916,
	13160, 13395, 13623, 13842, 14053, 14256, 14449, 14635, 14811, 14978, 15137, 15286, 15426, 15557, 15679, 15791, 15893,
	15986, 16069, 16143, 16207, 16261, 16305, 16340, 16364, 16379, 16384 };

void lora_rx_open(lora_rx_t *m, uint32_t mhz, int16_t tuned_hz, lora_rx_fn fn, void *ctx)
{
	memset(m, 0, sizeof *m);
	m->mhz = mhz;
	m->tuned_hz = tuned_hz;
	m->fn = fn;
	m->ctx = ctx;
	for (unsigned i = 0; i < M / 4u; i++) {
		int32_t a = quarter[i >> 3], b = quarter[(i >> 3) + 1u];

		m->sine[i] = (int16_t)(a + (((b - a) * (int32_t)(i & 7u) + 4) >> 3));
	}
	m->sine[M / 4u] = 16384;
	for (unsigned i = 0; i <= LORA_RX_BINS / LORA_RX_BAND; i++)
		m->gain[i] = 64;
}

static uint32_t mag(int32_t v) { return (uint32_t)(v ^ v >> 31); }	// or one less

static int32_t sine(const lora_rx_t *m, unsigned a)	// a: M a turn
{
	a &= M - 1u;
	if (a >= M / 2u)
		return a > 3u * M / 4u ? -m->sine[M - a] : -m->sine[a - M / 2u];
	return m->sine[a > M / 4u ? M / 2u - a : a];
}

// The two at 0 and h, the second turned by c + i s; what they leave, for the next stage's room
static inline uint32_t butterfly(int16_t *re, int16_t *im, unsigned h, int32_t c, int32_t s, unsigned sh)
{
	int32_t p = re[h], q = im[h], u = re[0], v = im[0], x = (p * c - q * s) >> 14, y = (p * s + q * c) >> 14;
	int32_t e = (u + x) >> sh, f = (v + y) >> sh, g = (u - x) >> sh, w = (v - y) >> sh;

	re[0] = (int16_t)e;
	im[0] = (int16_t)f;
	re[h] = (int16_t)g;
	im[h] = (int16_t)w;
	return mag(e) | mag(f) | mag(g) | mag(w);
}

// In place, 2^bits points; halved at a stage only when it could overflow
static void fft(lora_rx_t *m, unsigned bits, bool inverse)
{
	int16_t *re = m->re, *im = m->im;
	unsigned n = 1u << bits, turn = M >> bits;

	for (unsigned i = 1, j = 0; i < n; i++) {
		unsigned b = n >> 1;

		for (; j & b; b >>= 1)
			j ^= b;
		j ^= b;
		if (i < j) {
			int16_t t = re[i];

			re[i] = re[j];
			re[j] = t;
			t = im[i];
			im[i] = im[j];
			im[j] = t;
		}
	}
	uint32_t top = 0;

	for (unsigned i = 0; i < n; i++)
		top |= mag(re[i]) | mag(im[i]);
	for (unsigned h = 1, stage = 0; h < n; h *= 2u, stage++) {
		unsigned sh = top < 0x3400u ? 0u : top < 0x6800u ? 1u : 2u;	// 1 + sqrt 2 times it still fits

		top = 0;
		for (unsigned i = 0; i < n; i += 2u * h) {		// no turn: no product
			unsigned j = i + h;
			int32_t x = re[j], y = im[j], u = re[i], v = im[i];

			re[i] = (int16_t)((u + x) >> sh);
			im[i] = (int16_t)((v + y) >> sh);
			re[j] = (int16_t)((u - x) >> sh);
			im[j] = (int16_t)((v - y) >> sh);
			top |= mag(re[i]) | mag(im[i]) | mag(re[j]) | mag(im[j]);
		}
		// k and k + h / 2 are a quarter turn apart: one look at the table for both
		unsigned half = h / 2u, step = (n / 2u >> stage) * turn;

		for (unsigned k = 0; k < half; k++) {
			int32_t c = m->sine[M / 4u - k * step], s = inverse ? m->sine[k * step] : -m->sine[k * step];

			if (k != 0)
				for (unsigned i = k; i < n; i += 2u * h)
					top |= butterfly(re + i, im + i, h, c, s, sh);
			for (unsigned i = k + half; i < n; i += 2u * h)
				top |= inverse ? butterfly(re + i, im + i, h, -s, c, sh) : butterfly(re + i, im + i, h, s, -c, sh);
		}
	}
}

static uint32_t root(uint32_t v)
{
	uint32_t r = 0;

	for (uint32_t b = 1u << 15; b != 0; b >>= 1)
		if ((r | b) * (r | b) <= v)
			r |= b;
	return r;
}

// The radio's filter falls 25 dB and more towards the window's ends, on the signal and on the noise alike, so each
// band is worth the same once the noise is level in it: the receiver learns the filter from the noise, each radio its
// own. From the search's own spectrum
static void learn(lora_rx_t *m)
{
	uint32_t top = 1;

	for (unsigned i = 0; i < LORA_RX_BINS / LORA_RX_BAND; i++) {
		uint32_t e = 0;

		for (unsigned k = i * LORA_RX_BAND; k < (i + 1u) * LORA_RX_BAND; k++) {
			int32_t a = m->re[k], b = m->im[k];

			e += (uint32_t)(a * a + b * b) / LORA_RX_BAND;
		}
		// Blocks are scaled apart: each counts by its shape, the total put to 2^24 below
		m->re[N / 2u + 2u * i] = (int16_t)(e >> 16);	// unused bins: the window ends before
		m->im[N / 2u + 2u * i] = (int16_t)(uint16_t)e;
		top += e >> 5;
	}
	for (unsigned i = 0; i < LORA_RX_BINS / LORA_RX_BAND; i++) {
		uint32_t e = (uint32_t)(uint16_t)m->re[N / 2u + 2u * i] << 16 | (uint16_t)m->im[N / 2u + 2u * i];
		uint32_t v = (uint32_t)(((uint64_t)e << 20) / top);

		m->hush[i] = m->hush[i] == 0 ? v : m->hush[i] - m->hush[i] / 16u + v / 16u;
	}
	uint32_t ref = root(m->hush[0]);

	for (unsigned i = 0; i < LORA_RX_BINS / LORA_RX_BAND; i++) {
		uint32_t r = root(m->hush[i]), g = r == 0 ? 64u * 64u : ref * 64u / r;

		m->gain[i] = (uint16_t)(g > 64u * 64u ? 64u * 64u : g);
	}
	m->gain[LORA_RX_BINS / LORA_RX_BAND] = m->gain[LORA_RX_BINS / LORA_RX_BAND - 1u];
}

// The gain at bin b: a band's holds at its middle
static int32_t level(const lora_rx_t *m, unsigned b)
{
	unsigned at = b + LORA_RX_BAND / 2u, i = at / LORA_RX_BAND, f = at % LORA_RX_BAND;
	int32_t a = m->gain[i == 0 ? 0 : i - 1u], c = m->gain[i];

	return a + (c - a) * (int32_t)f / (int32_t)LORA_RX_BAND;
}

// The N samples from at, correlated with an up-chirp at every sample, p chips (a quarter of a sample) on, or at every
// half sample (fine, p 0): the power, in re as unsigned. Its mean over the points is given back, 129 to 256
static uint32_t correlate(lora_rx_t *m, uint32_t at, int32_t p, bool fine)
{
	unsigned pts = fine ? M : N;
	int32_t top = 1, mean = 0;
	unsigned sh = 0;
	uint32_t e = 0;

	for (unsigned i = 0; i < N; i++)
		mean += m->ring[(at + i) & (LORA_RX_RING - 1u)];
	mean /= (int32_t)N;
	for (unsigned i = 0; i < N; i++) {
		int32_t v = m->ring[(at + i) & (LORA_RX_RING - 1u)] - mean;

		top |= v < 0 ? -v : v;
	}
	while (top << (sh + 1u) < 0x2000)
		sh++;
	for (unsigned i = 0; i < N; i++) {
		int32_t v = (m->ring[(at + i) & (LORA_RX_RING - 1u)] - mean) * (1 << sh);

		// The sender's part of a turn a symbol taken away: a symbol that crosses the window at its two ends would
		// come in halves that cancel
		unsigned a = (unsigned)((m->turn * (int32_t)i) >> 15);

		m->re[i] = (int16_t)((v * sine(m, a + M / 4u)) >> 14);
		m->im[i] = (int16_t)(-(v * sine(m, a)) >> 14);
	}
	fft(m, 10, false);
	if (m->state == SEARCH)
		learn(m);
	// The bins -BINS to BINS alone, level and turned
	if (fine) {
		memcpy(&m->re[M - LORA_RX_BINS], &m->re[N - LORA_RX_BINS], LORA_RX_BINS * sizeof m->re[0]);
		memcpy(&m->im[M - LORA_RX_BINS], &m->im[N - LORA_RX_BINS], LORA_RX_BINS * sizeof m->im[0]);
	}
	memset(&m->re[LORA_RX_BINS], 0, (pts - 2u * LORA_RX_BINS) * sizeof m->re[0]);
	memset(&m->im[LORA_RX_BINS], 0, (pts - 2u * LORA_RX_BINS) * sizeof m->im[0]);
	top = 1;
	for (unsigned i = 0; i < 2u * LORA_RX_BINS; i++) {
		unsigned j = i < LORA_RX_BINS ? i : pts - 2u * LORA_RX_BINS + i, b = i < LORA_RX_BINS ? i : 2u * LORA_RX_BINS - i;
		// n * n / 8192 of a turn and n * p / 4096, in M ths
		unsigned a = (unsigned)(((int32_t)(b * b) + 2 * (i < LORA_RX_BINS ? (int32_t)b : -(int32_t)b) * p) >> 2);
		int32_t c = sine(m, a + M / 4u), s = sine(m, a), g = level(m, b), x = m->re[j] * g / 64, y = m->im[j] * g / 64;

		x = x > 23000 ? 23000 : x < -23000 ? -23000 : x;
		y = y > 23000 ? 23000 : y < -23000 ? -23000 : y;
		int32_t u = (x * c - y * s) >> 15, v = (x * s + y * c) >> 15;	// halved: turned, it can grow

		if (b & 1u) {				// half a symbol: the place found is the chirp's start
			u = -u;
			v = -v;
		}

		m->re[j] = (int16_t)u;
		m->im[j] = (int16_t)v;
		top |= (u < 0 ? -u : u) | (v < 0 ? -v : v);
	}
	fft(m, fine ? 11 : 10, true);
	top = 1;
	for (unsigned i = 0; i < pts; i++) {
		int32_t a = m->re[i], b = m->im[i];

		e += (uint32_t)(a * a + b * b) / pts;
	}
	m->at_re = m->re[m->peak & (M - 1u)];
	m->at_im = m->im[m->peak & (M - 1u)];
	for (sh = 0; (e >> sh) > 256u; sh++)		// the mean to 128 .. 256
		;
	for (unsigned i = 0; i < pts; i++) {
		int32_t a = m->re[i], b = m->im[i];
		uint32_t v = (uint32_t)(a * a + b * b) >> sh;

		((uint16_t *)m->re)[i] = (uint16_t)(v > 0xFFFFu ? 0xFFFFu : v);
	}
	return e >> sh;
}

static uint32_t power(const lora_rx_t *m, unsigned i) { return ((const uint16_t *)m->re)[i & (M - 1u)]; }

// The strongest within r half samples of c, and where
static uint32_t near(const lora_rx_t *m, unsigned c, int r, uint16_t *where)
{
	uint32_t top = 0;

	for (int d = -r; d <= r; d++) {
		uint32_t v = power(m, c + (unsigned)d);

		if (v >= top) {
			top = v;
			*where = (uint16_t)((c + (unsigned)d) & (M - 1u));
		}
	}
	return top;
}

// A preamble may be here, its chirps from at on
static void align(lora_rx_t *m, uint32_t at)
{
	m->tries++;
	m->state = DOWN;
	m->blocks = 0;
	m->calm = 0;
	m->next = at;
	m->peak = 0;
	m->best = 0;
	m->run = 0;
	m->units = 5 * 64 * 64;
	m->sum_re = m->sum_im = 0;
	m->was_re = m->was_im = 0;
	memset(m->fine, 0, sizeof m->fine);
	m->lead[0] = 0;				// one of its chirps has been; nothing more has
	m->lead[1] = m->lead[2] = m->lead[3] = -3 * 64 * 64;
	memset(m->was, 0, sizeof m->was);
}

// A preamble repeats: its place is the same in every block, whatever that block's start is
static void search(lora_rx_t *m)
{
	uint32_t mean = correlate(m, m->next, 0, false), top = 0;
	unsigned at = 0;

	if (mean == 0)
		mean = 1;
	for (unsigned i = 0; i < N; i++) {
		uint32_t v = power(m, i) * 256u / mean;

		v = m->sum[i] - m->sum[i] / 4u + (v > 16000u ? 16000u : v) / 4u;	// in means x 256
		m->sum[i] = (uint16_t)v;
		if (v > top) {
			top = v;
			at = i;
		}
	}
	m->next += N;
	if (top < LORA_THR)
		return;
	align(m, m->next - N + at);
}

// Of a turn of 65536, to a 64th or better
static int16_t angle(int32_t x, int32_t y)
{
	uint32_t a = mag(x), b = mag(y);
	int32_t t;

	while ((a | b) >> 15) {
		a >>= 1;
		b >>= 1;
	}
	if (a == 0 && b == 0)
		return 0;
	t = a >= b ? (int32_t)(b * 8192u / a) : (int32_t)(a * 8192u / b);	// an eighth, with the bow put back:
	t += (t * (8192 - t) >> 13) * 2235 >> 13;			// 0.273 of x (1 - x)
	if (a < b)
		t = 16384 - t;
	if (x < 0)
		t = 32768 - t;
	return (int16_t)(uint16_t)(y < 0 ? -t : t);
}

static int shift(unsigned at) { return at >= M / 2u ? (int)at - (int)M : (int)at; }

// In step with the preamble: until the network's word, 8 and 16 chips on, and two down-chirps have come. On one branch
// a down-chirp looks like an up-chirp, only at its own place: as far to the other side as the sender's frequency is off
static void await_down(lora_rx_t *m)
{
	uint32_t mean = correlate(m, m->next, 0, true), top = 1, unit, both = 0;
	unsigned most = 0;
	int32_t here, all;
	uint16_t w, x = 0;

	for (unsigned i = 0; i < M; i++)
		if (power(m, i) > top) {
			top = power(m, i);
			most = i;
		}
	unit = top / (mean ? mean : 1u);
	unit = (unit > 64u ? 64u : unit) * 64u;			// a block's worth, shared out by the power at each place
	if (m->blocks == 0 && near(m, 0, 3, &w) * 2u > top)
		m->peak = w;
	// The turn from one chirp of the preamble to the next
	if (m->blocks > 0 && power(m, m->peak) * 3u > top) {
		int32_t a = m->at_re, b = m->at_im;

		while (mag(a) + mag(b) > 1023u) {
			a /= 2;
			b /= 2;
		}
		m->sum_re += a * m->was_re + b * m->was_im;
		m->sum_im += b * m->was_re - a * m->was_im;
		m->was_re = (int16_t)a;
		m->was_im = (int16_t)b;
	} else {
		m->was_re = m->was_im = 0;
	}
	for (unsigned i = 0; i < 2u * LORA_RX_OFF + 1u; i++) {
		uint32_t v = power(m, m->peak + M + i - LORA_RX_OFF) * unit / top;

		if (v + m->was[i] > both) {
			both = v + m->was[i];
			x = (uint16_t)((m->peak + M + i - LORA_RX_OFF) & (M - 1u));
		}
		m->was[i] = (uint16_t)v;
	}
	// Three blocks running with their strongest at one place, and not the preamble's: noise had been taken for one, and
	// this is a real one
	int from = shift((most - m->peak) & (M - 1u)), moved = shift((most - m->run_at) & (M - 1u));

	if (from >= -3 && from <= 3)
		m->run = 0;
	else
		m->run = m->run != 0 && moved >= -1 && moved <= 1 ? (uint8_t)(m->run + 1u) : 1u;
	m->run_at = (uint16_t)most;
	if (m->run == 3u) {
		align(m, m->next + N + (uint32_t)(int32_t)(shift(most) >> 1));
		return;
	}
	all = (int32_t)both + m->lead[3];
	m->lead[3] = m->lead[2];
	here = (int32_t)(power(m, m->peak) * unit / top);
	if (here * 2 > (int32_t)unit)
		for (unsigned i = 0; i < 3; i++)
			m->fine[i] += power(m, m->peak + M + i - 1u) * unit / top;
	m->lead[2] = m->lead[1] + (int32_t)(near(m, m->peak + M - 8u, 1, &w) * unit / top) - here;
	m->lead[1] = m->lead[0] + (int32_t)(near(m, m->peak + M - 4u, 1, &w) * unit / top) - here;
	m->lead[0] = here;
	// lead: a preamble's chirp, and the word's first, and its second, and that a block ago. One more of the preamble's
	// chirps doesn't pass for the word
	m->next += N;
	m->blocks++;
	if (m->best > 14 * 64 && all < m->best) {
		// The block before was the second down-chirp: the data begin a quarter symbol after it
		int up = shift(m->peak), dn = shift(m->best_at), start = up + dn;	// quarter samples from the blocks' start

		m->pkt.off_hz = (int16_t)((dn - up) * 61 / 2 - m->tuned_hz);	// 16 us at 3.81 MHz/s, both ways
		m->next = m->next - N + N / 4u + (uint32_t)(int32_t)(start >> 2);
		// To the chip, half a point: the preamble's own chirps together, a parabola through the three
		int32_t a = (int32_t)m->fine[0], b = (int32_t)m->fine[1], c = (int32_t)m->fine[2], e = 2 * b - a - c;
		int part = e <= 0 ? 0 : 4 * (c - a) > e ? 1 : 4 * (a - c) > e ? -1 : 0;

		m->peak = (uint16_t)((unsigned)(2 * up + part - 4 * (start >> 2)) & (2u * M - 1u));
		// The sender's chirps come from the oscillator of its carrier: as far off, in proportion. 1 / 65536 of a chip
		m->drift = 0;
		m->drift_by = -m->pkt.off_hz * 268 / (int32_t)m->mhz;
		m->turn = angle(m->sum_re, m->sum_im);
		m->state = DATA;
		m->cols = 8;
		m->late = m->beside = 0;
		m->col = 0;
		m->nib = 0;
		m->total = 5;
		return;
	}
	// Two fifths of what the last five blocks' strongest places have: a preamble going on gets one
	m->units = m->units - m->units / 5 + (int32_t)unit;
	if (all > m->best && all * 5 > m->units * 2) {
		m->best = all;
		m->best_at = x;
	}
	// Nothing at the preamble's place five times running (the word and the down-chirps are four): it was noise
	m->calm = here * 3 > (int32_t)unit ? 0u : (uint8_t)(m->calm + 1u);
	if (m->blocks > 14u || m->calm > 4u) {
		m->state = SEARCH;
		memset(m->sum, 0, sizeof m->sum);
	}
}

// What each of a symbol's bits is worth: the strongest place with it 1 less the strongest with it 0
static int32_t shift4(unsigned at) { return at >= M ? (int32_t)at - 2 * (int32_t)M : (int32_t)at; }

// The points before the block's start at which the value d crosses: a parity bit and a zero, then Gray's order undone.
// Sent as g + 1 chips, g a multiple of 4: it crosses that much earlier
static unsigned place(unsigned d)
{
	unsigned v = d ^ d >> 8, g;

	v ^= v >> 4;
	v ^= v >> 2;
	v ^= v >> 1;
	g = (d << 1 | (v & 1u)) << 1;
	g ^= g >> 8;
	g ^= g >> 4;
	g ^= g >> 2;
	g ^= g >> 1;
	return g / 4u;
}

// Three points running, the chirp at the middle one
static void lean(lora_rx_t *m, int32_t before, int32_t at, int32_t after)
{
	m->late += after - before;
	m->beside += at + (after > before ? after : before);
}

static void symbol(lora_rx_t *m)
{
	uint16_t one[LORA_RX_ROWS] = { 0 }, zero[LORA_RX_ROWS] = { 0 }, top = 0;
	unsigned most = N;

	m->drift += m->drift_by;
	(void)correlate(m, m->next, shift4(m->peak) - 1 + ((m->drift + 0x8000) >> 16), false);
	for (unsigned d = 0; d < 1u << LORA_RX_ROWS; d++) {
		uint16_t w = (uint16_t)power(m, (N - place(d)) & (N - 1u));

		if (m->cols == 5u) {
			m->word[m->col][d] = (uint8_t)root(w);
			continue;
		}
		if (w > top) {
			top = w;
			most = N - place(d);
		}
		for (unsigned j = 0; j < LORA_RX_ROWS; j++) {
			uint16_t *t = d >> (LORA_RX_ROWS - 1u - j) & 1u ? &one[j] : &zero[j];

			if (w > *t)
				*t = w;
		}
	}
	if (m->cols != 5u)		// the strongest is right nearly always
		lean(m, (int32_t)root(power(m, (most - 1u) & (N - 1u))), (int32_t)root(top), (int32_t)root(power(m, (most + 1u) & (N - 1u))));
	for (unsigned j = 0; j < LORA_RX_ROWS; j++)
		m->soft[m->col][j] = (int16_t)(((int32_t)one[j] - zero[j]) / 4);
}

static unsigned bit(unsigned v, unsigned i) { return v >> i & 1u; }

static unsigned code(unsigned n, unsigned cols)
{
	unsigned a = bit(n, 0), b = bit(n, 1), c = bit(n, 2), d = bit(n, 3), w = a << 3 | b << 2 | c << 1 | d;

	if (cols == 5u)
		return w << 1 | (a ^ b ^ c ^ d);
	return (w << 4 | (a ^ b ^ c) << 3 | (b ^ c ^ d) << 2 | (a ^ b ^ d) << 1 | (a ^ c ^ d)) >> (8u - cols);
}

static void finish(lora_rx_t *m)
{
	m->state = SEARCH;
	m->turn = 0;
	memset(m->sum, 0, sizeof m->sum);
	if (m->total > 5u) {
		m->pkt.crc_ok = m->got_crc == m->crc;
		m->packets += m->pkt.crc_ok;
		m->fn(&m->pkt, m->ctx);
	}
}

static void nibble(lora_rx_t *m, unsigned v)
{
	unsigned i = m->nib++;

	if (i < 5u) {
		m->head5[i] = (uint8_t)v;
		if (i == 4u) {
			unsigned a = m->head5[0], b = m->head5[1], c = m->head5[2], w3, len = a << 4 | b;

			w3 = (bit(a, 3) ^ bit(b, 3) ^ bit(b, 2) ^ bit(b, 1) ^ bit(c, 0)) << 3 |
			     (bit(a, 2) ^ bit(b, 3) ^ bit(b, 0) ^ bit(c, 3) ^ bit(c, 1)) << 2 |
			     (bit(a, 1) ^ bit(b, 2) ^ bit(b, 0) ^ bit(c, 2) ^ bit(c, 1) ^ bit(c, 0)) << 1 |
			     (bit(a, 0) ^ bit(b, 1) ^ bit(c, 3) ^ bit(c, 2) ^ bit(c, 1) ^ bit(c, 0));
			if (m->head5[3] != (bit(a, 3) ^ bit(a, 2) ^ bit(a, 1) ^ bit(a, 0)) || v != w3 || !(c & 1u) || len < 3u ||
			    c >> 1 < 1u || c >> 1 > 4u) {
				m->total = 5;
				finish(m);		// nothing of ours
				return;
			}
			m->heads++;
			m->pkt.len = (uint8_t)len;
			m->total = (uint16_t)(5u + 2u * len + 4u);
			m->white = 0xFF;
			m->crc = m->got_crc = 0;
		}
		return;
	}
	i -= 5u;
	unsigned len = m->pkt.len;

	if (i < 2u * len) {
		uint8_t *p = &m->pkt.p[i / 2u];

		if (!(i & 1u)) {
			*p = (uint8_t)v;
			return;
		}
		*p = (uint8_t)((*p | v << 4) ^ m->white);
		m->white = (uint8_t)(m->white << 1 | (bit(m->white, 7) ^ bit(m->white, 5) ^ bit(m->white, 4) ^ bit(m->white, 3)));
		if (i / 2u + 2u < len) {
			m->crc ^= (uint16_t)(*p << 8);
			for (unsigned b = 0; b < 8; b++)
				m->crc = (uint16_t)(m->crc << 1 ^ (m->crc & 0x8000u ? 0x1021u : 0u));
		} else {
			m->crc ^= i / 2u + 1u == len ? *p : (uint16_t)(*p << 8);
		}
	} else {
		m->got_crc |= (uint16_t)(v << 4u * (i - 2u * len));
	}
}

// At 4/5 the interleaver leaves the block's five values, each turned by its column, adding to nothing: any four say the
// fifth. So the block is decoded whole: the best sum with four of each value's likeliest and the fifth they ask for
#ifndef KEPT
#define KEPT	4u
#endif
static unsigned turned(unsigned d, unsigned i) { return (d << i | d >> (LORA_RX_ROWS - i)) & ((1u << LORA_RX_ROWS) - 1u); }

static void block5(const lora_rx_t *m, uint16_t v[5])
{
	uint16_t like[5][KEPT];
	unsigned top = 0;

	for (unsigned i = 0; i < 5u; i++) {
		const uint8_t *w = m->word[i];
		unsigned n = 0;

		for (unsigned d = 0; d < 1u << LORA_RX_ROWS; d++) {
			unsigned k = n;

			if (n == KEPT && w[d] <= w[like[i][n - 1u]])
				continue;
			if (n == KEPT)
				k--;
			else
				n++;
			for (; k > 0 && w[like[i][k - 1u]] < w[d]; k--)
				like[i][k] = like[i][k - 1u];
			like[i][k] = (uint16_t)d;
		}
	}
	for (unsigned x = 0; x < 5u; x++) {
		unsigned o[4], n = 0;

		for (unsigned i = 0; i < 5u; i++)
			if (i != x)
				o[n++] = i;
		for (unsigned a = 0; a < KEPT; a++)
			for (unsigned b = 0; b < KEPT; b++) {
				unsigned da = like[o[0]][a], db = like[o[1]][b], s2 = m->word[o[0]][da] + m->word[o[1]][db];
				unsigned x2 = turned(da, o[0]) ^ turned(db, o[1]);

				for (unsigned c = 0; c < KEPT; c++) {
					unsigned dc = like[o[2]][c], s3 = s2 + m->word[o[2]][dc], x3 = x2 ^ turned(dc, o[2]);

					for (unsigned e = 0; e < KEPT; e++) {
						unsigned de = like[o[3]][e], q = x3 ^ turned(de, o[3]);
						unsigned dx = turned(q, (LORA_RX_ROWS - x) % LORA_RX_ROWS);
						unsigned s = s3 + m->word[o[3]][de] + m->word[x][dx];

						if (s > top) {
							top = s;
							v[o[0]] = (uint16_t)turned(da, o[0]);
							v[o[1]] = (uint16_t)turned(db, o[1]);
							v[o[2]] = (uint16_t)turned(dc, o[2]);
							v[o[3]] = (uint16_t)turned(de, o[3]);
							v[x] = (uint16_t)q;
						}
					}
				}
			}
	}
}

// The row of word for the place h points before the block's start: symbol() the other way round
static unsigned row_of(unsigned h)
{
	unsigned g = (h & (N - 1u)) * 4u;

	return (g ^ g >> 1) >> 2 & ((1u << LORA_RX_ROWS) - 1u);
}

// The sender's clock against ours: its carrier tells it only when both of each radio's come from one crystal. What a
// block was read as says where its chirps were; the points on both sides of them say how far off that is
static void follow(lora_rx_t *m)
{
	int32_t by = m->late * 4 * 1024 / (m->beside + 1) * 64;		// of a chip, 4 a point

	by = by > 65536 ? 65536 : by < -65536 ? -65536 : by;
	m->drift += by / 2;
	m->drift_by += by / 32;
	m->late = m->beside = 0;
}

static void data(lora_rx_t *m)
{
	uint16_t v5[5] = { 0 };

	symbol(m);
	m->next += N;
	if (++m->col < m->cols)
		return;
	m->col = 0;
	if (m->cols == 5u) {
		block5(m, v5);
		for (unsigned i = 0; i < 5u; i++) {
			unsigned d = turned(v5[i], (LORA_RX_ROWS - i) % LORA_RX_ROWS), h = place(d);

			lean(m, m->word[i][row_of(h + 1u)], m->word[i][d], m->word[i][row_of(h - 1u)]);
		}
	}
	follow(m);
	for (unsigned r = 0; r < LORA_RX_ROWS && m->state == DATA; r++) {
		int32_t top = INT32_MIN;
		unsigned best = bit(v5[0], r) | bit(v5[1], r) << 1 | bit(v5[2], r) << 2 | bit(v5[3], r) << 3;

		for (unsigned n = 0; n < 16 && m->cols != 5u; n++) {
			unsigned w = code(n, m->cols);
			int32_t s = 0;

			for (unsigned i = 0; i < m->cols; i++) {	// the diagonal interleaver
				int32_t v = m->soft[i][(i + 2u * LORA_RX_ROWS - r - 1u) % LORA_RX_ROWS];

				s += bit(w, m->cols - 1u - i) ? v : -v;
			}
			if (s > top) {
				top = s;
				best = n;
			}
		}
		if (m->nib < 5u || m->nib < m->total)
			nibble(m, best);
	}
	if (m->state != DATA)
		return;
	m->cols = (uint8_t)(4u + (m->head5[2] >> 1));
	if (m->nib >= m->total)
		finish(m);
}

void lora_rx_feed(lora_rx_t *m, const int16_t *x, uint16_t n)
{
	for (uint16_t i = 0; i < n; i++) {
		int32_t a = m->in[0], b = m->in[1], c = m->in[2], d = x[i];

		m->in[0] = (int16_t)b;
		m->in[1] = (int16_t)c;
		m->in[2] = (int16_t)d;
		// 125 out of 128: a cubic through the four around it
		if (m->frac >= 125u) {
			m->frac = (uint8_t)(m->frac - 125u);
			continue;
		}
		int32_t f = m->frac * 131;	// Q14
		int32_t c1 = c - a / 3 - b / 2 - d / 6, c2 = (a + c) / 2 - b, c3 = (d - a) / 6 + (b - c) / 2, y;

		y = (c3 * f) >> 14;
		y = ((y + c2) * f) >> 14;
		y = (((y + c1) * f) >> 14) + b;
		m->ring[m->head & (LORA_RX_RING - 1u)] = (int16_t)(y > 32767 ? 32767 : y < -32768 ? -32768 : y);
		m->frac = (uint8_t)(m->frac + 3u);
		__sync_synchronize();		// the sample before its count, for the other task
		m->head++;
	}
}

bool lora_rx_work(lora_rx_t *m)
{
	uint32_t have = m->head - m->next;

	if ((int32_t)have < (int32_t)N)
		return false;
	__sync_synchronize();
	if (have > LORA_RX_RING - 64u) {		// written over: what was under way is lost
		m->lost++;
		m->next = m->head - N;
		m->state = SEARCH;
		m->turn = 0;
		memset(m->sum, 0, sizeof m->sum);
	}
	if (m->state == SEARCH)
		search(m);
	else if (m->state == DOWN)
		await_down(m);
	else
		data(m);
	return true;
}
