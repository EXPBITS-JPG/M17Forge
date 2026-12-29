// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
#include "tetrapol_voice.h"

#include <string.h>

#define EXC_MAX		(32767 * 16 * 4)
#define LOST_MAX	6u		// frames until silence

static const uint8_t lar_bits[10] = { 5, 5, 4, 4, 4, 3, 3, 3, 3, 3 };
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
	unsigned n = kind == 0 && len == 48u ? t->pulses[0] - 1u : t->pulses[kind];
	int32_t g = lag == 255u ? 0 : t->gain[gain];
	unsigned back = (lag + 61u) / 3u, part = lag % 3u;	// the lag in thirds of a sample
	if (g == 0)
		memset(e, 0, len * sizeof *e);
	for (unsigned i = 0; g && i < len; i++) {
		const int32_t *p = e + i - back;
		if (part == 0) {
			e[i] = p[0];
			continue;
		}
		int64_t s = 0;
		for (int k = 0; k < 32; k++)
			s += (int64_t)(part == 1 ? p[k - 16] : p[16 - k]) * t->third[k];
		e[i] = (int32_t)((s + 16384) >> 15);
	}
	int32_t a = (int32_t)t->pulse[pulse] * 16 >> fade;
	for (unsigned i = 0; g && i < len; i++)
		e[i] = clamp(((int64_t)e[i] * g + 2048) >> 12);
	unsigned at = signs >> (nph - t->phase_bits[kind]);
	at %= t->spacing[kind];
	for (unsigned i = 0; i < n && at < len; i++, at += t->spacing[kind])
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
	reader_t r = { v->last, t->order };
	int16_t lar[10];
	for (unsigned i = 0; i < 10; i++) {
		int32_t top = (1 << lar_bits[i]) - 1, u = (int32_t)take(&r, lar_bits[i]);
		lar[i] = (int16_t)(t->lar[i][0] + ((t->lar[i][1] - t->lar[i][0]) * u + top / 2) / top);
	}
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
