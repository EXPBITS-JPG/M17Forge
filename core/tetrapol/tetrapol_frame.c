// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// Frame layout, interleaving and scrambling after tetrapol-kit, by its authors (GPL-2.0, no version named)
#include "tetrapol/tetrapol_frame.h"

#include <string.h>

#define SYNC_BITS	7u		// the 8th has the previous frame's last bit in it
#define SYNC_WORD	0x53u		// 1010011
#define SPAN		(SYNC_BITS + TETRAPOL_CODED_BITS + 1u + SYNC_BITS)	// sync word to sync word, both in
#define MISS_MAX	12		// sync words, a quarter of a second
#define BAD_MAX		12
#define FIRST_BAD_MAX	5		// before the scrambling is known: a sync word found by chance is left sooner
#define FIRST_ERRS	6u	// corrected in the frames the scrambling is taken from
#define ERRS_MAX	14		// more corrected bits than this in a block: noise that happens to fit its CRC

const uint8_t tetrapol_il_voice[TETRAPOL_CODED_BITS] = {
	1, 77, 38, 114, 20, 96, 59, 135, 3, 79, 41, 117, 23, 99, 62, 138, 5, 81, 44,
	120, 26, 102, 65, 141, 8, 84, 47, 123, 29, 105, 68, 144, 11, 87, 50, 126, 32, 108,
	71, 147, 14, 90, 53, 129, 35, 111, 74, 150, 17, 93, 56, 132, 37, 113, 73, 4, 0,
	76, 40, 119, 19, 95, 58, 137, 151, 80, 42, 115, 24, 100, 60, 133, 12, 88, 48, 121,
	30, 106, 66, 139, 18, 91, 51, 124, 28, 104, 67, 146, 10, 89, 52, 131, 34, 110, 70,
	149, 13, 97, 57, 130, 36, 112, 75, 148, 6, 82, 39, 116, 16, 92, 55, 134, 2, 78,
	43, 122, 22, 98, 61, 140, 9, 85, 45, 118, 27, 103, 63, 136, 15, 83, 46, 125, 25,
	101, 64, 143, 7, 86, 49, 128, 31, 107, 69, 142, 21, 94, 54, 127, 33, 109, 72, 145,
};
const uint8_t tetrapol_il_data[TETRAPOL_CODED_BITS] = {
	1, 77, 38, 114, 20, 96, 59, 135, 3, 79, 41, 117, 23, 99, 62, 138, 5, 81, 44,
	120, 26, 102, 65, 141, 8, 84, 47, 123, 29, 105, 68, 144, 11, 87, 50, 126, 32, 108,
	71, 147, 14, 90, 53, 129, 35, 111, 74, 150, 17, 93, 56, 132, 37, 112, 76, 148, 2,
	88, 40, 115, 19, 97, 58, 133, 4, 75, 43, 118, 22, 100, 61, 136, 7, 85, 46, 121,
	25, 103, 64, 139, 10, 82, 49, 124, 28, 106, 67, 142, 13, 91, 52, 127, 31, 109, 73,
	145, 16, 94, 55, 130, 34, 113, 70, 151, 0, 80, 39, 116, 21, 95, 57, 134, 6, 78,
	42, 119, 24, 98, 60, 137, 9, 83, 45, 122, 27, 101, 63, 140, 12, 86, 48, 125, 30,
	104, 66, 143, 15, 89, 51, 128, 33, 107, 69, 146, 18, 92, 54, 131, 36, 110, 72, 149,
};

// s[k] = s[k - 1] ^ s[k - 7], from seven ones
static const uint8_t scramble[16] = {
	0x7f, 0x95, 0xb9, 0x4b, 0x63, 0x6f, 0x6d, 0x12, 0x87, 0x3e, 0x75, 0x16, 0x79, 0x14, 0x06, 0x01
};

uint8_t tetrapol_scramble(unsigned k)
{
	return tetrapol_bit(scramble, k % 127u);
}

uint8_t tetrapol_precode(unsigned j)
{
	return (j >= 7u && j <= 76u && j % 3u == 1u) || (j >= 83u && j <= 149u && j % 3u == 2u) ? 2 : 1;
}

// Whether scrambling turns bit j over, once the differential coding of the channel and the precoding are undone
static inline uint8_t flip(unsigned j, uint8_t scr)
{
	if (!scr)
		return 0;
	uint8_t s = tetrapol_scramble(j + scr);
	return j ? s ^ tetrapol_scramble(j - tetrapol_precode(j) + scr) : s;
}

// Coded bit j. The channel's differential coding and the precoding cancel for most bits; the others are two bits' sum
static inline int8_t coded(const int8_t *raw, unsigned j)
{
	int8_t a = raw[j];
	if (j && tetrapol_precode(j) == 2u) {
		int8_t b = raw[j - 1u], ma = a < 0 ? -a : a, mb = b < 0 ? -b : b, m = ma < mb ? ma : mb;
		return (a > 0) != (b > 0) ? m : (int8_t)-m;
	}
	return a;
}

// The rate 1/2 code, K = 3, its register closed on itself: bit i goes out as d(i) ^ d(i-1) ^ d(i-2) and d(i) ^ d(i-2).
// Viterbi's algorithm round the loop and a bit more, so what is kept has a lead-in and a tail. n: 26 or 50 bits
static uint8_t loop_decode(const int8_t *c, unsigned n, uint8_t *bit)
{
	enum { LEAD = 13, N_MAX = 50 };
	uint8_t from[N_MAX + 2 * LEAD];		// a state is d(i-1), d(i-2) in bits 0, 1; a bit each: the d(i-2) that led there
	int32_t m[4] = { 0 };
	const unsigned total = n + 2u * LEAD;
	for (unsigned t = 0; t < total; t++) {
		unsigned i = t % n;
		int32_t a = c[2u * i], b = c[2u * i + 1u], q[4];
		uint8_t w = 0;
		for (unsigned s = 0; s < 4u; s++) {		// s: d(i), d(i-1)
			unsigned d0 = s & 1u, d1 = s >> 1;
			int32_t x0 = m[d1] + ((d0 ^ d1) ? a : -a) + (d0 ? b : -b);		// d(i-2) = 0
			int32_t x1 = m[d1 | 2u] + ((d0 ^ d1) ? -a : a) + (d0 ? -b : b);
			q[s] = x0 >= x1 ? x0 : x1;
			w |= (uint8_t)((x1 > x0) << s);
		}
		memcpy(m, q, sizeof m);
		from[t] = w;
	}
	unsigned s = 0;
	for (unsigned k = 1; k < 4u; k++)
		if (m[k] > m[s])
			s = k;
	for (unsigned t = total; t-- > LEAD;) {
		if (t < LEAD + n)
			bit[t % n] = s & 1u;
		s = s >> 1 | ((from[t] >> s & 1u) << 1);
	}
	uint8_t errs = 0;
	for (unsigned i = 0; i < n; i++) {
		uint8_t d0 = bit[i], d1 = bit[(i + n - 1u) % n], d2 = bit[(i + n - 2u) % n];
		errs += (uint8_t)(((c[2u * i] > 0) != (d0 ^ d1 ^ d2)) + ((c[2u * i + 1u] > 0) != (d0 ^ d2)));
	}
	return errs;
}

// CRC over bits, x^5 + x^2 + 1 for data and x^3 + x + 1 for voice; the register's first bit in bit 0
static uint8_t crc(const uint8_t *bit, unsigned n, uint8_t poly)
{
	uint8_t r = 0;
	for (unsigned i = 0; i < n; i++) {
		uint8_t inv = bit[i] ^ (r & 1u);
		r = (uint8_t)(r >> 1 ^ (inv ? poly : 0));
	}
	return r;
}

void tetrapol_frame_decode(const int8_t raw[TETRAPOL_CODED_BITS], uint8_t scr, tetrapol_block_t *b)
{
	int8_t c[100];
	uint8_t bit[76];
	memset(b, 0, sizeof *b);
	// Both interleavers put the first 52 bits in the same places, so what they are is known before the rest is read
	for (unsigned i = 0; i < 52u; i++) {
		unsigned j = tetrapol_il_data[i];
		int8_t v = coded(raw, j);
		c[i] = flip(j, scr) ? (int8_t)-v : v;
	}
	b->errs = loop_decode(c, 26, bit);
	b->type = bit[0];
	const uint8_t *il = b->type == TETRAPOL_DATA ? tetrapol_il_data : tetrapol_il_voice;
	for (unsigned i = 0; i < 100u; i++) {
		unsigned j = il[i + 52u];
		int8_t v = coded(raw, j);
		c[i] = flip(j, scr) ? (int8_t)-v : v;
	}
	if (b->type == TETRAPOL_DATA) {
		b->errs += loop_decode(c, 50, bit + 26);
		uint8_t want = 0;
		for (unsigned i = 0; i < 5u; i++)
			want |= (uint8_t)(bit[69u + i] << i);
		b->ok = crc(bit, 69, 0x14) == want && !bit[74] && !bit[75] && b->errs <= ERRS_MAX;
		b->fn = (uint8_t)(bit[1] | bit[2] << 1);
		b->asb = (uint8_t)(bit[67] << 1 | bit[68]);
		for (unsigned i = 0; i < 64u; i++)
			b->data[i / 8u] |= (uint8_t)(bit[3u + i] << (i & 7u));
	} else {
		b->ok = crc(bit, 26, 0x6) == 0x2 && b->errs <= ERRS_MAX / 2;
		b->asb = (uint8_t)(bit[21] << 1 | bit[22]);
		for (unsigned i = 0; i < 20u; i++)
			b->data[i / 8u] |= (uint8_t)(bit[1u + i] << (i & 7u));
		for (unsigned i = 0; i < 100u; i++)
			b->data[(i + 20u) / 8u] |= (uint8_t)((c[i] > 0) << ((i + 20u) & 7u));
	}
}

// The scrambling constant that leaves the fewest broken checks in the first 52 bits
static uint8_t scr_guess(const int8_t *raw)
{
	uint8_t hard[52], best = 0, least = 0xff;
	for (unsigned i = 0; i < 52u; i++)
		hard[i] = coded(raw, tetrapol_il_data[i]) > 0;
	for (unsigned scr = 0; scr < 128u; scr++) {
		uint8_t c[52], n = 0;
		for (unsigned i = 0; i < 52u; i++)
			c[i] = hard[i] ^ flip(tetrapol_il_data[i], (uint8_t)scr);
		for (unsigned i = 0; i < 52u && n < least; i += 2u)
			n += c[(i + 2u) % 52u] ^ c[(i + 3u) % 52u] ^ c[(i + 5u) % 52u] ^ c[(i + 6u) % 52u] ^ c[(i + 7u) % 52u];
		if (n < least) {
			least = n;
			best = (uint8_t)scr;
		}
	}
	return best;
}

void tetrapol_frame_open(tetrapol_frame_t *f, uint8_t scr)
{
	memset(f, 0, sizeof *f);
	f->scr = scr;
	f->scr_given = scr != TETRAPOL_SCR_NONE;
	f->scr_try = TETRAPOL_SCR_NONE;
}

// Bits that differ from the sync word, i bits after the oldest one kept
static unsigned sync_errs(const tetrapol_frame_t *f, unsigned i)
{
	unsigned n = 0;
	for (unsigned k = 0; k < SYNC_BITS; k++)
		n += (f->in[(f->pos + i + k) % sizeof f->in] > 0) != ((SYNC_WORD >> (SYNC_BITS - 1u - k)) & 1u);
	return n;
}

bool tetrapol_frame_push(tetrapol_frame_t *f, int8_t soft, tetrapol_block_t *b)
{
	f->in[f->pos] = soft;
	f->pos = (uint8_t)((f->pos + 1u) % sizeof f->in);
	const unsigned at = sizeof f->in - SPAN;	// the sync word before the frame that just ended
	if (!f->sync) {
		if (sync_errs(f, at) + sync_errs(f, at + TETRAPOL_FRAME_BITS) > 0u)
			return false;
		f->sync = true;
		f->miss = 0;
		f->bad = 0;
	} else {
		if (--f->left)
			return false;
		f->miss = sync_errs(f, at + TETRAPOL_FRAME_BITS) > 1u ? (uint8_t)(f->miss + 1u) : 0;
		if (f->miss > MISS_MAX) {
			f->sync = false;
			return false;
		}
	}
	f->left = TETRAPOL_FRAME_BITS;
	int8_t raw[TETRAPOL_CODED_BITS];
	for (unsigned i = 0; i < TETRAPOL_CODED_BITS; i++)
		raw[i] = f->in[(f->pos + at + SYNC_BITS + i) % sizeof f->in];
	uint8_t scr = f->scr == TETRAPOL_SCR_NONE ? scr_guess(raw) : f->scr;
	tetrapol_frame_decode(raw, scr, b);
	if (b->ok) {
		if (f->scr != TETRAPOL_SCR_NONE)
			f->bad = 0;
	} else if (++f->bad > (f->scr == TETRAPOL_SCR_NONE ? FIRST_BAD_MAX : BAD_MAX)) {			// a sync word that was chance, or a new call's constant
		f->bad = 0;
		if (f->scr_given || f->scr == TETRAPOL_SCR_NONE)
			f->sync = false;
		else
			f->scr = TETRAPOL_SCR_NONE;
	}
	if (f->scr == TETRAPOL_SCR_NONE) {
		// A channel that repeats one frame repeats a sync word found by chance in it too, and what it reads there may
		// pass the short check every time, though never with few corrections
		if (!b->ok || b->errs > (b->type == TETRAPOL_DATA ? FIRST_ERRS : FIRST_ERRS / 3)) {
			if (b->ok && ++f->bad > FIRST_BAD_MAX) {
				f->bad = 0;
				f->sync = false;
			}
			return false;
		}
		f->scr_hits = scr == f->scr_try ? (uint8_t)(f->scr_hits + 1u) : 1;
		f->scr_try = scr;
		if (f->scr_hits < 2u)
			return false;
		f->scr = scr;
	}
	return true;
}
