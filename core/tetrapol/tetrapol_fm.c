// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
#include "tetrapol/tetrapol_fm.h"

#include <stddef.h>
#include <string.h>

#define WINDOW	48u	// bits: long enough for two equal bits of each kind
#define HOLD	80u	// loose: on the bits from here down,
#define LOSE	160u	// off them again from here up. Noise alone keeps it between the two

// Half a Hann window, Q8, from its middle to its end in 16 steps
static const uint16_t hann[17] = { 256, 254, 246, 234, 219, 199, 177, 153, 128, 103, 79, 57, 37, 22, 10, 2, 0 };

bool tetrapol_fm_open(tetrapol_fm_t *m, uint32_t rate_hz, uint16_t counts_per_khz, const int16_t *eq, uint8_t eq_n)
{
	memset(m, 0, sizeof *m);
	if (rate_hz < 24000u || rate_hz > 48000u || !counts_per_khz || (eq != NULL && (eq_n == 0 || eq_n > TETRAPOL_FM_EQ_MAX)))
		return false;
	m->step = (int32_t)((rate_hz << 14) / (TETRAPOL_BIT_RATE / 4u));	// Q16
	// Low-pass: a Hann window two bits long
	uint32_t half = (uint32_t)m->step, sum = 0;	// samples from the middle to the end, Q16
	int n = (int)(half >> 16) * 2 - 1;
	uint32_t w[TETRAPOL_FM_TAPS_MAX];
	for (int i = 0; i < n; i++) {
		uint32_t d = (uint32_t)(i < n / 2 ? n / 2 - i : i - n / 2);
		w[i] = hann[(d << 20) / half];
		sum += w[i];
	}
	// In one with the tap's inverse; the window is the same from either end, the inverse's newest sample comes last here
	static const int16_t flat[1] = { 16384 };
	if (eq == NULL) {
		eq = flat;
		eq_n = 1;
	}
	int32_t c[TETRAPOL_FM_TAPS_MAX] = { 0 };
	m->n_taps = (uint8_t)(n + eq_n - 1);
	for (int i = 0; i < n; i++)
		for (int k = 0; k < eq_n; k++)
			c[m->n_taps - 1 - i - k] += (int32_t)((w[i] << 14) / sum) * eq[k] / 16;
	for (int i = 0; i < m->n_taps; i++)
		m->tap[i] = (int16_t)(c[i] / 1024);
	m->next = m->step / 2;
	m->loose = 255;
	m->top = INT16_MIN;
	m->bot = INT16_MAX;
	m->span = 0x180 * counts_per_khz;	// about what the received deviation comes to
	return true;
}

int32_t tetrapol_fm_offset(const tetrapol_fm_t *m)
{
	return m->dc / 256;
}

bool tetrapol_fm_push(tetrapol_fm_t *m, int16_t x, int8_t *soft)
{
	m->in[m->pos] = m->in[m->pos + TETRAPOL_FM_TAPS_MAX] = x;
	m->pos = (uint8_t)((m->pos + 1u) & (TETRAPOL_FM_TAPS_MAX - 1u));
	const int16_t *p = &m->in[m->pos + TETRAPOL_FM_TAPS_MAX - m->n_taps];
	int32_t y = 0;
	for (int i = 0; i < m->n_taps; i++)
		y += p[i] * m->tap[i];
	y >>= 14;

	if (y > m->top) m->top = y;
	if (y < m->bot) m->bot = y;
	int32_t last = m->last;
	m->last = y;
	m->next -= 1 << 16;
	if (m->next > 0)
		return false;
	// The instant is -next before this sample
	int32_t v = y + (int32_t)(((int64_t)(y - last) * m->next) >> 16);
	m->next += m->step / 2;
	m->half = !m->half;
	if (m->half) {
		m->mid = v;
		return false;
	}
	// The middle of the highest and the lowest needs no clock. Until the clock is right the crossings can't say where the
	// middle is, and the two would hold each other wrong
	if (++m->win == WINDOW) {
		if (!m->held) {
			m->dc = (m->top + m->bot) * 128;
			m->span = (m->top - m->bot) * 128;
		}
		m->win = 0;
		m->top = INT16_MIN;
		m->bot = INT16_MAX;
	}
	int32_t dc = m->dc / 256, a = v - dc, span = m->span / 256;
	if (span < 1)
		span = 1;
	m->bits = (uint8_t)(m->bits << 1 | (a > 0));
	unsigned four = m->bits & 0xfu, two = four & 3u;
	// A bit alone between two others never gets its whole deviation, and pulls the crossings next to it: a frame repeated
	// for minutes (an idle channel) would move the clock and the middle. So only 0011 and 1100 are looked at, half way
	// between their middle bits. Sampled late the one is above the middle and the other below: their difference is the
	// clock's, their sum the middle's
	if (four == 3u || four == 0xcu) {
		int32_t e = m->cross - dc;
		if (e > span) e = span;
		if (e < -span) e = -span;
		m->loose = (uint8_t)(m->loose + ((e < 0 ? -e : e) * 255 / span - m->loose) / 8);
		m->held = m->loose < (m->held ? LOSE : HOLD);
		if (m->held)
			m->dc += e * 8;			// a 32nd
		m->next -= (four == 3u ? e : -e) * (m->step >> 8) / span * 8;
	}
	m->cross = m->mid;
	if (two == 3u || two == 0u) {
		int32_t d = (a > 0 ? a : -a) - span;	// slowly, and not to what noise throws far out
		m->span += (d > span ? span : d) * 4;
	}
	a = a * 16 / span;
	*soft = (int8_t)(a > TETRAPOL_SOFT_MAX ? TETRAPOL_SOFT_MAX : a < -TETRAPOL_SOFT_MAX ? -TETRAPOL_SOFT_MAX : a);
	return true;
}
