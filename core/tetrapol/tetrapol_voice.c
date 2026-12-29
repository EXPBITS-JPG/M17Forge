// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// Copyright (c) 2015-2026 Dennis Sheirer (the levels of the log area ratios and the bits' ranking: from jmbe
// https://github.com/DSheirer/jmbe, docs/TETRAPOL.md, which worked them out: PAS 0001-7 omits both)
#include "tetrapol_voice.h"

#include <string.h>

#define EXC_MAX		(32767 * 16 * 4)
#define LOST_MAX	6u		// frames until silence

static const uint8_t lar_bits[10] = { 5, 5, 4, 4, 4, 3, 3, 3, 3, 3 };
// Which bit of the frame each parameter bit is, from its high bit: 10 log area ratios, then lag, gain, pulse gain, pulse
// spacing and pulses of 3 parts
static const uint8_t order[120] = {
	1, 0, 23, 22, 21, 2, 27, 26, 25, 24, 3, 30, 29, 28, 4, 31, 33, 32, 5, 36,
	35, 34, 39, 38, 37, 42, 41, 40, 45, 44, 43, 47, 46, 48, 51, 50, 49, 6, 58, 57,
	56, 55, 54, 53, 52, 7, 60, 59, 8, 63, 62, 61, 64, 10, 9, 74, 73, 72, 71, 70,
	69, 68, 67, 66, 65, 11, 79, 78, 77, 76, 75, 81, 80, 12, 83, 82, 13, 87, 86, 85,
	84, 15, 14, 95, 94, 93, 92, 91, 90, 89, 88, 96, 16, 103, 102, 101, 100, 99, 98, 97,
	17, 105, 104, 18, 109, 108, 107, 106, 20, 19, 111, 110, 119, 118, 117, 116, 115, 114, 113, 112,
};
// Q12
static const int16_t lar_level[10][32] = {
	{ -6010, -5607, -5203, -4800, -4611, -4422, -4232, -4043, -3789, -3534, -3280, -3025, -2837, -2650, -2462, -2275,
	  -1921, -1567, -1311, -1055, -799, -471, -153, 156, 466, 780, 1084, 1396, 1726, 2099, 2579, 3340 },
	{ -1589, -1177, -895, -640, -412, -192, 25, 240, 453, 667, 881, 1086, 1288, 1484, 1678, 1877,
	  2075, 2282, 2485, 2683, 2902, 3128, 3351, 3573, 3794, 4001, 4210, 4419, 4637, 4874, 5216, 5613 },
	{ -3333, -2597, -2182, -1835, -1532, -1244, -970, -702, -430, -150, 140, 440, 748, 1071, 1434, 1884 },
	{ -980, -506, -131, 207, 519, 802, 1056, 1304, 1550, 1798, 2053, 2327, 2630, 3040, 3497, 4058 },
	{ -2269, -1784, -1418, -1119, -857, -616, -387, -162, 60, 287, 521, 765, 1022, 1298, 1602, 1999 },
	{ -315, 296, 750, 1146, 1536, 1962, 2479, 3234 },
	{ -1424, -859, -451, -107, 232, 590, 997, 1520 },
	{ -907, -379, 52, 437, 805, 1165, 1577, 2163 },
	{ -1667, -1171, -799, -485, -194, 97, 423, 850 },
	{ -738, -263, 81, 377, 658, 942, 1251, 1658 },
};
static const uint8_t phase_bits[4] = { 3, 4, 4, 6 }, pulses[4] = { 7, 4, 3, 1 }, spacing[4] = { 8, 12, 15, 56 };
static const uint8_t part_len[3] = { 56, 48, 56 };
// 1 / (1.001 * 1.05^i), Q15: a coarse log area ratio can leave the filter on the edge of ringing
static const uint16_t widen[10] = { 31176, 29692, 28278, 26931, 25649, 24428, 23264, 22156, 21101, 20097 };

static int32_t clamp(int64_t x)
{
	return x > EXC_MAX ? EXC_MAX : x < -EXC_MAX ? -EXC_MAX : (int32_t)x;
}

void tetrapol_voice_open(tetrapol_voice_t *v, const tetrapol_voice_tables_t *t)
{
	memset(v, 0, sizeof *v);
	v->t = t;
	v->lost = LOST_MAX;		// nothing to go on with yet
}

bool tetrapol_tables_ok(const tetrapol_voice_tables_t *t)
{
	const uint8_t *p = (const uint8_t *)t->gain;
	uint32_t n = sizeof *t - 16u, c = ~0u;

	if (t->magic != TETRAPOL_TABLES_MAGIC || t->version != TETRAPOL_TABLES_VERSION || t->len != n)
		return false;
	while (n--) {
		c ^= *p++;
		for (int i = 0; i < 8; i++)
			c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
	}
	return ~c == t->crc;
}

typedef struct {
	const uint8_t *data, *order;
} reader_t;

static unsigned take(reader_t *r, unsigned n)
{
	unsigned x = 0;
	while (n--) {
		unsigned at = *r->order++;
		x = x << 1 | (r->data[at / 8u] >> (at & 7u) & 1u);
	}
	return x;
}

// Log area ratio (Q12) to reflection coefficient (Q15), in three straight pieces
static int32_t reflection(int32_t lar)
{
	int32_t a = lar < 0 ? -lar : lar, k;
	if (a < 2765)			// 0.675
		k = a * 8;
	else if (a < 5018)		// 1.225
		k = a * 4 + 11059;
	else
		k = a + 26112;
	if (k > 32767)
		k = 32767;
	return lar < 0 ? -k : k;
}

// The excitation of one part: the past at its pitch, and pulses evenly spaced
static void excite(const tetrapol_voice_tables_t *t, reader_t *r, int32_t *e, unsigned len, unsigned fade)
{
	unsigned lag = take(r, 8), gain = take(r, 3), pulse = take(r, 5), kind = take(r, 2);
	unsigned nph = len == 48u ? 9u : 10u, signs = take(r, nph);
	unsigned n = kind == 0 && len == 48u ? pulses[0] - 1u : pulses[kind];
	int32_t g = lag == 255u ? 0 : t->gain[gain];
	unsigned back = (lag + 61u) / 3u, part = lag % 3u;	// the lag in thirds of a sample
	if (fade && g > 3686)			// 0.9: a lost frame repeated with a gain above 1 would grow
		g = 3686;
	if (g == 0)
		memset(e, 0, len * sizeof *e);
	for (unsigned i = 0; g && i < len; i++) {
		const int32_t *p = e + i - back;
		if (part == 0) {
			e[i] = p[0];
			continue;
		}
		int64_t s = 0;
		for (int k = 0; k < 10; k++)
			s += (int64_t)(part == 1 ? p[4 - k] : p[k - 4]) * t->third[k];
		e[i] = (int32_t)((s + 4096) >> 13);
	}
	int32_t a = (int32_t)t->pulse[pulse] * 16 >> fade;
	for (unsigned i = 0; g && i < len; i++)
		e[i] = clamp(((int64_t)e[i] * g + 2048) >> 12);
	unsigned at = signs >> (nph - phase_bits[kind]);
	at %= spacing[kind];
	for (unsigned i = 0; i < n && at < len; i++, at += spacing[kind])
		e[at] = clamp((int64_t)e[at] + (signs >> (n - 1u - i) & 1u ? a : -a));
}

void tetrapol_voice_decode(tetrapol_voice_t *v, const uint8_t data[15], bool ok, int16_t pcm[TETRAPOL_PCM])
{
	const tetrapol_voice_tables_t *t = v->t;
	if (ok) {
		memcpy(v->last, data, sizeof v->last);
		v->lost = 0;
	} else if (v->lost < LOST_MAX) {
		v->lost++;
	}
	if (v->lost >= LOST_MAX) {
		memset(v->exc, 0, sizeof v->exc);
		memset(v->lat, 0, sizeof v->lat);
		v->dc = 0;
		memset(pcm, 0, TETRAPOL_PCM * sizeof *pcm);
		return;
	}
	reader_t r = { v->last, order };
	int16_t lar[10];
	for (unsigned i = 0; i < 10; i++)
		lar[i] = lar_level[i][take(&r, lar_bits[i])];
	memmove(v->exc, v->exc + TETRAPOL_PCM, TETRAPOL_PAST * sizeof *v->exc);
	unsigned at = 0;
	for (unsigned part = 0; part < 3; part++) {
		int32_t *e = v->exc + TETRAPOL_PAST + at, k[10];
		excite(t, &r, e, part_len[part], v->lost);
		// The filter slides from the last frame's to this one's: an eighth, a half, seven eighths
		int32_t w = part == 0 ? 1 : part == 1 ? 4 : 7;
		for (unsigned i = 0; i < 10; i++)
			k[i] = reflection((v->lar[i] * (8 - w) + lar[i] * w + 4) >> 3) * widen[i] >> 15;
		for (unsigned i = 0; i < part_len[part]; i++) {
			int32_t s = e[i];
			for (int j = 9; j >= 0; j--) {
				s = clamp(s - ((int64_t)k[j] * v->lat[j] >> 15));
				v->lat[j + 1] = clamp(v->lat[j] + ((int64_t)k[j] * s >> 15));
			}
			v->lat[0] = s;
			v->dc += (s * 16 - v->dc) >> 6;		// out with what is under 20 Hz
			int32_t x = (s - (v->dc >> 4) + 8) >> 4;
			pcm[at + i] = (int16_t)(x > 32767 ? 32767 : x < -32768 ? -32768 : x);
		}
		at += part_len[part];
	}
	memcpy(v->lar, lar, sizeof v->lar);
}
