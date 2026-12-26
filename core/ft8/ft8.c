// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// FT8 receive (ft8.h)
#include <string.h>
#include "ft8/ft8.h"
#include "ft8/ft8_ldpc.h"

#define DECIM		(FT8_IN_HZ / FT8_RATE_HZ)
#define MIDDLE_HZ	1500u
#define EARLY		(FT8_RATE_HZ * 3u / 10u)	// the search begins this long before the slot
#define STARTS		(FT8_ROWS - 158u)		// half symbols a message may begin at
#define CANDS		20u		// a strip's
#define MIN_SCORE	9
#define ROUNDS		25u
#define ZOOM_DIV	100		// the taps add up to 2700: 7 of each axis at all of them fit 16 bits
#define RATIO_DB	27		// a tone's 6.25 Hz to 2500, and the mean of a noise's dB
#define NTOKENS		2063592u
#define MAX22		4194304u

static const uint8_t costas[7] = { 3, 1, 4, 0, 6, 5, 2 };
static const uint8_t gray[8] = { 0, 1, 3, 2, 5, 6, 4, 7 };

// sin, a quarter of a turn in 256, Q15
static int16_t quarter[257];

static int32_t sine(uint32_t turn1024)
{
	uint32_t i = turn1024 & 1023u;

	return i <= 256u ? quarter[i] : i <= 512u ? quarter[512u - i] : i <= 768u ? -quarter[i - 512u] : -quarter[1024u - i];
}

static int32_t cosine(uint32_t turn1024) { return sine(turn1024 + 256u); }

static void tables(void)
{
	// By the angle's sum, a step at a time from both ends of each half
	float s = 0, c = 1;
	const float ds = 0.00613588465f, dc = 0.99998117528f;

	for (unsigned i = 0; i <= 128u; i++) {
		quarter[i] = (int16_t)(s * 32767.0f + 0.5f);
		quarter[256u - i] = (int16_t)(c * 32767.0f + 0.5f);
		float t = s * dc + c * ds;

		c = c * dc - s * ds;
		s = t;
	}
}

// --- Taking the sound in ---

void ft8_tune(ft8_t *f, uint32_t if_hz) { f->step = (uint32_t)(((uint64_t)(if_hz + MIDDLE_HZ) << 32) / FT8_IN_HZ); }

void ft8_init(ft8_t *f, uint32_t if_hz)
{
	float v[FT8_TAPS / 2u], sum = 0;

	memset(f, 0, sizeof *f);
	tables();
	for (unsigned i = 0; i < FT8_TAPS / 2u; i++) {	// a low pass of 1500 Hz, Hamming's window
		uint32_t t = (2u * i + 1u) * 1500u * 512u / FT8_IN_HZ, w = (2u * i + 1u) * 512u / FT8_TAPS;

		v[i] = (float)sine(t) / ((float)i + 0.5f) * (0.54f + 0.46f * (float)cosine(w) / 32767.0f);
		sum += 2.0f * v[i];
	}
	for (unsigned i = 0; i < FT8_TAPS / 2u; i++) {
		float q = v[i] / sum * 32768.0f;

		f->fir[i] = (int16_t)(q < 0 ? q - 0.5f : q + 0.5f);
	}
	ft8_tune(f, if_hz);
}

// Three bits, a step of 0.6 of the mean size: strong signals beside weak ones ask for more than quiet noise does
static uint8_t bits3(int32_t v, uint32_t size)
{
	int32_t q = v >= 0 ? v * 420 / (int32_t)(size + 1u) : -(-v * 420 / (int32_t)(size + 1u)) - 1;
	return (uint8_t)((q > 3 ? 3 : q < -4 ? -4 : q) + 4);
}

void ft8_keep(ft8_t *f, int32_t re, int32_t im)
{
	uint32_t a = (uint32_t)((re < 0 ? -re : re) + (im < 0 ? -im : im)) * 128u;

	f->size += a > f->size ? (a - f->size) >> 11 : -((f->size - a) >> 11);		// 0.6 s
	if (f->n < 1024u && f->size < a / 4u)
		f->size = a / 4u;
	f->pack[f->npack] = (uint8_t)(bits3(re, f->size) << 3 | bits3(im, f->size));
	if (++f->npack < 4u)
		return;
	f->npack = 0;
	uint8_t *p = f->ring + f->n % FT8_RING / 4u * 3u;

	p[0] = (uint8_t)(f->pack[0] << 2 | f->pack[1] >> 4);
	p[1] = (uint8_t)(f->pack[1] << 4 | f->pack[2] >> 2);
	p[2] = (uint8_t)(f->pack[2] << 6 | f->pack[3]);
	__sync_synchronize();
	f->n += 4u;
}

static int32_t filter(const int16_t *lo, const int16_t *fir)
{
	const int16_t *hi = lo + FT8_TAPS / 2u;
	int32_t a = 0;

	lo = hi - 1;
	for (unsigned k = FT8_TAPS / 2u; k; k--)
		a += (*lo-- + *hi++) * *fir++;
	return a >> 14;
}

void ft8_feed(ft8_t *f, const int16_t *s, uint16_t n)
{
	for (uint16_t i = 0; i < n; i++) {
		unsigned p = f->at;
		uint32_t t = (f->ph + (1u << 21)) >> 22;

		f->hist[0][p] = f->hist[0][p + FT8_TAPS] = (int16_t)(s[i] * cosine(t) >> 15);
		f->hist[1][p] = f->hist[1][p + FT8_TAPS] = (int16_t)(-(s[i] * sine(t)) >> 15);
		f->ph += f->step;
		f->at = (uint8_t)(++p == FT8_TAPS ? 0 : p);
		if (++f->phase == DECIM) {
			f->phase = 0;
			ft8_keep(f, filter(f->hist[0] + f->at, f->fir), filter(f->hist[1] + f->at, f->fir));
		}
	}
}

// --- The spectra ---

// Radix 4, a quarter at each of the 4 stages. The answers' places come out with their base 4 digits turned around
static void fft(int16_t *re, int16_t *im)
{
	for (unsigned s = FT8_FFT / 4u, step = 4; s; s /= 4u, step *= 4u)
		for (unsigned k = 0; k < s; k++) {
			int32_t c1 = cosine(k * step), s1 = sine(k * step), c2 = cosine(2u * k * step), s2 = sine(2u * k * step);
			int32_t c3 = cosine(3u * k * step), s3 = sine(3u * k * step);

			for (unsigned i = k; i < FT8_FFT; i += 4u * s) {
				int16_t *r = re + i, *m = im + i;
				int32_t ar = r[0] + r[2u * s], br = r[0] - r[2u * s], cr = r[s] + r[3u * s], dr = r[s] - r[3u * s];
				int32_t ai = m[0] + m[2u * s], bi = m[0] - m[2u * s], ci = m[s] + m[3u * s], di = m[s] - m[3u * s];
				int32_t x, y;

				r[0] = (int16_t)((ar + cr + 2) >> 2);
				m[0] = (int16_t)((ai + ci + 2) >> 2);
				x = (br + di + 2) >> 2;
				y = (bi - dr + 2) >> 2;
				r[s] = (int16_t)((x * c1 + y * s1) >> 15);
				m[s] = (int16_t)((y * c1 - x * s1) >> 15);
				x = (ar - cr + 2) >> 2;
				y = (ai - ci + 2) >> 2;
				r[2u * s] = (int16_t)((x * c2 + y * s2) >> 15);
				m[2u * s] = (int16_t)((y * c2 - x * s2) >> 15);
				x = (br - di + 2) >> 2;
				y = (bi + dr + 2) >> 2;
				r[3u * s] = (int16_t)((x * c3 + y * s3) >> 15);
				m[3u * s] = (int16_t)((y * c3 - x * s3) >> 15);
			}
		}
}

static unsigned turned(unsigned i) { return (i & 3u) << 6 | (i & 12u) << 2 | (i >> 2 & 12u) | i >> 6; }

static uint8_t half_db(uint32_t p)	// 0 is the least there is
{
	static const uint8_t frac[17] = { 0, 1, 1, 1, 2, 2, 3, 3, 4, 4, 4, 5, 5, 5, 5, 6, 6 };	// 6.02 log2(1 + i / 16)
	unsigned l = 0;

	if (p == 0)
		return 0;
	l = 31u - (unsigned)__builtin_clz(p);
	unsigned m = l >= 4u ? p >> (l - 4u) & 15u : p << (4u - l) & 15u;

	return (uint8_t)(6u * l + frac[m]);
}

// n pairs from at on, 6 bits each, both a multiple of 4. 0xFF: outside what is kept
static void unpack_pairs(const ft8_t *f, uint8_t *out, uint32_t at, unsigned n)
{
	for (; n; n -= 4u, at += 4u, out += 4) {
		if ((int32_t)at < 0 || at >= f->n || f->n - at > FT8_RING - 64u) {	// or about to be written over
			memset(out, 0xFF, 4);
			continue;
		}
		const uint8_t *p = f->ring + at % FT8_RING / 4u * 3u;

		out[0] = p[0] >> 2;
		out[1] = (uint8_t)((p[0] & 3u) << 4 | p[1] >> 4);
		out[2] = (uint8_t)((p[1] & 15u) << 2 | p[2] >> 6);
		out[3] = p[2] & 63u;
	}
}

// The filter of the strip whose middle is the bin c of 1024: a low pass of 400 Hz moved there, 180 Hz to each side whole
// and over 620 away. A quarter of its answers fold the strip in place, each bin into itself modulo 256
static void strip_filter(ft8_t *f, unsigned c)
{
	for (unsigned k = 0; k < FT8_ZOOM; k++) {
		int32_t d = 2 * (int32_t)k - (int32_t)FT8_ZOOM + 1;	// half taps from the middle
		// sin(pi d / 8) / d by Hamming's window
		int32_t h = sine((uint32_t)(d * 64)) * 4 / d * (17695 + (int32_t)(15073 * cosine((uint32_t)(d * 512 / (int32_t)FT8_ZOOM)) >> 15)) >> 15;
		int32_t re = (h * cosine(c * k) >> 15) / ZOOM_DIV, im = (h * sine(c * k) >> 15) / ZOOM_DIV;

		for (int32_t v = 0; v < 8; v++) {
			int32_t x = 2 * v - 7;

			f->part[k][0][v] = x * re * 65536 + x * im;
			f->part[k][1][v] = -x * im * 65536 + x * re;
		}
	}
}

// The strip's sizes from tone lo (0 is 200 Hz), every half symbol
static bool spectra(ft8_t *f, uint32_t start, unsigned lo, bool (*yield)(void))
{
	uint8_t in[FT8_SYMBOL / 2u + FT8_ZOOM];
	uint32_t at = start - EARLY - FT8_SYMBOL / 2u + FT8_ZOOM / 2u;	// twice a symbol, with it in the middle
	unsigned w = 0;

	at &= ~3u;
	strip_filter(f, 2u * lo + FT8_STRIP - 416u);
	unpack_pairs(f, in + FT8_SYMBOL / 2u, at - FT8_ZOOM, FT8_ZOOM);
	for (unsigned part = 0; part < FT8_ROWS + 3u; part++, at += FT8_SYMBOL / 2u) {
		memmove(in, in + FT8_SYMBOL / 2u, FT8_ZOOM);
		unpack_pairs(f, in + FT8_ZOOM, at, FT8_SYMBOL / 2u);
		for (unsigned i = 0; i < FT8_SYMBOL / 8u; i++) {
			const uint8_t *p = in + FT8_ZOOM + 4u * i;
			int32_t sum = 0;

			if (p[0] != 0xFF && p[1 - (int)FT8_ZOOM] != 0xFF)
				for (unsigned k = 0; k < FT8_ZOOM; k++, p--)
					sum += f->part[k][0][*p >> 3] + f->part[k][1][*p & 7u];
			f->zoom[w] = sum;
			w = (w + 1u) % FT8_FFT;
		}
		if (part < 3u)
			continue;
		unsigned row = part - 3u;

		for (unsigned i = 0; i < FT8_FFT; i++) {
			int32_t v = f->zoom[(w + i) % FT8_FFT], im = (int16_t)v, re = (v - im) >> 16;
			int32_t win = 16384 - (cosine(4u * i) >> 1);

			f->re[i] = (int16_t)(re * win >> 15);
			f->im[i] = (int16_t)(im * win >> 15);
		}
		fft(f->re, f->im);
		for (unsigned k = 0; k < 2u * FT8_STRIP; k++) {
			unsigned b = turned((2u * lo + k - 416u) & (FT8_FFT - 1u));

			f->mag[row][k & 1u][k >> 1] = half_db((uint32_t)(f->re[b] * f->re[b]) + (uint32_t)(f->im[b] * f->im[b]));
		}
		if (yield != NULL && row % 8u == 7u && !yield())
			return false;
	}
	return true;
}

// --- A message ---

static int score(ft8_t *f, unsigned row, unsigned sub, unsigned tone)
{
	int s = 0, n = 0;

	for (unsigned m = 0; m < 3u; m++)
		for (unsigned k = 0; k < 7u; k++) {
			const uint8_t *p = f->mag[row + 2u * (36u * m + k)][sub] + tone + costas[k];
			int v = p[0];

			if (costas[k] > 0) {
				s += v - p[-1];
				n++;
			}
			s += v - p[1];
			n++;
			if (k > 0) {
				s += v - p[-(int)(4u * FT8_STRIP)];
				n++;
			}
			if (k < 6u) {
				s += v - p[4u * FT8_STRIP];
				n++;
			}
		}
	return s / n;
}

static int max4(int a, int b, int c, int d)
{
	a = a > b ? a : b;
	c = c > d ? c : d;
	return a > c ? a : c;
}

static const uint8_t *symbol(ft8_t *f, unsigned row, unsigned sub, unsigned tone, unsigned sym)
{
	return f->mag[row + 2u * sym][sub] + tone;
}

static void likelihoods(ft8_t *f, unsigned row, unsigned sub, unsigned tone)
{
	int32_t sum = 0, sq = 0;

	for (unsigned k = 0; k < 58u; k++) {
		const uint8_t *p = symbol(f, row, sub, tone, k < 29u ? k + 7u : k + 14u);
		int v[8];

		for (unsigned i = 0; i < 8u; i++)
			v[i] = p[gray[i]];
		f->post[3u * k] = (int16_t)(max4(v[4], v[5], v[6], v[7]) - max4(v[0], v[1], v[2], v[3]));
		f->post[3u * k + 1u] = (int16_t)(max4(v[2], v[3], v[6], v[7]) - max4(v[0], v[1], v[4], v[5]));
		f->post[3u * k + 2u] = (int16_t)(max4(v[1], v[3], v[5], v[7]) - max4(v[0], v[2], v[4], v[6]));
	}
	for (unsigned i = 0; i < 174u; i++) {
		sum += f->post[i];
		sq += f->post[i] * f->post[i];
	}
	// The spread to 40: of 8 to the unit, some 5
	uint32_t var = (uint32_t)(sq - sum * sum / 174) / 174u + 1u, k = 0;

	while ((k + 1u) * (k + 1u) * var <= 40u * 40u * 256u)
		k++;
	for (unsigned i = 0; i < 174u; i++) {
		int32_t v = f->post[i] * (int32_t)k / 16;

		f->llr[i] = (int8_t)(v > 120 ? 120 : v < -120 ? -120 : v);
	}
}

// Min-sum, a check at a time over the running totals. True when every check holds
static bool correct(ft8_t *f)
{
	memset(f->msg, 0, sizeof f->msg);
	for (unsigned i = 0; i < 174u; i++)
		f->post[i] = f->llr[i];
	for (unsigned round = 0; round < ROUNDS; round++) {
		unsigned bad = 0;

		for (unsigned c = 0; c < 83u; c++) {
			const uint8_t *bit = ft8_checks[c];
			unsigned n = bit[6] ? 7u : 6u, least = 0, odd = 0, parity = 0;
			int m1 = 255, m2 = 255, in[7];

			for (unsigned k = 0; k < n; k++) {
				int t = f->post[bit[k] - 1u], v = t - f->msg[c][k], a = v < 0 ? -v : v;

				parity ^= t > 0;
				odd ^= v > 0;
				in[k] = v;
				if (a < m1) {
					m2 = m1;
					m1 = a;
					least = k;
				} else if (a < m2) {
					m2 = a;
				}
			}
			bad += parity;
			m1 = m1 * 13 / 16;
			m2 = m2 * 13 / 16;
			for (unsigned k = 0; k < n; k++) {
				int a = k == least ? m2 : m1, t;

				a = a > 120 ? 120 : a;
				a = (odd != 0) != (in[k] > 0) ? a : -a;	// the others' parity
				f->msg[c][k] = (int8_t)a;
				t = in[k] + a;
				f->post[bit[k] - 1u] = (int16_t)t;
			}
		}
		if (bad == 0)
			return true;
		if (round == 9u && bad > 24u)
			return false;
	}
	return false;
}

static bool unpack(ft8_t *f, uint8_t p[12])
{
	uint16_t crc = 0;

	memset(p, 0, 12);
	for (unsigned i = 0; i < 91u; i++)
		if (f->post[i] > 0)
			p[i / 8u] |= (uint8_t)(0x80u >> (i % 8u));
	uint16_t want = (uint16_t)((p[9] & 7u) << 11 | p[10] << 3 | p[11] >> 5);

	p[9] &= 0xF8u;
	p[10] = p[11] = 0;
	for (unsigned i = 0; i < 82u; i++) {
		if (i % 8u == 0)
			crc ^= (uint16_t)(p[i / 8u] << 6);
		crc = (uint16_t)(crc & 0x2000u ? (uint32_t)crc << 1 ^ 0x2757u : (uint32_t)crc << 1);
	}
	return (crc & 0x3FFFu) == want;
}

// The strip's noise: the mean of a tone's half dB, of the quietest but five
static void noise(ft8_t *f)
{
	uint8_t low[6];

	memset(low, 255, sizeof low);
	for (unsigned t = 0; t < FT8_STRIP; t++) {
		uint32_t sum = 0;

		for (unsigned row = 0; row < FT8_ROWS; row++)
			sum += f->mag[row][0][t];
		uint8_t v = (uint8_t)(sum / FT8_ROWS);

		for (unsigned i = 0; i < sizeof low; i++)
			if (v < low[i]) {
				uint8_t w = low[i];

				low[i] = v;
				v = w;
			}
	}
	f->noise = low[5];
}

static int ratio(ft8_t *f, unsigned row, unsigned sub, unsigned tone)	// dB in 2500 Hz
{
	int32_t top = 0;

	for (unsigned k = 0; k < 79u; k++) {
		const uint8_t *p = symbol(f, row, sub, tone, k);
		int m = 0;

		for (unsigned i = 0; i < 8u; i++)
			m = p[i] > m ? p[i] : m;
		top += m;
	}
	return top / 158 - f->noise / 2 - RATIO_DB;
}

void ft8_decode(ft8_t *f, uint32_t start, ft8_fn_t fn, void *ctx, bool (*yield)(void))
{
	f->nseen = 0;
	f->tried = f->failed = 0;
	for (unsigned lo = 0; lo + 8u < 416u; lo += FT8_STRIP - 8u) {
		struct { int8_t score; uint8_t row, sub, tone; } c[CANDS];
		unsigned n = 0;

		if (!spectra(f, start, lo, yield))
			return;
		noise(f);
		for (unsigned row = 0; row < STARTS; row++)
			for (unsigned sub = 0; sub < 2u; sub++)
				for (unsigned tone = 0; tone < FT8_STRIP - 8u; tone++) {
					int s = score(f, row, sub, tone);
					unsigned i;

					if (s < MIN_SCORE || (n == CANDS && s <= c[n - 1u].score))
						continue;
					if (n < CANDS)
						n++;
					for (i = n - 1u; i > 0 && c[i - 1u].score < s; i--)
						c[i] = c[i - 1u];
					c[i].score = (int8_t)(s > 127 ? 127 : s);
					c[i].row = (uint8_t)row;
					c[i].sub = (uint8_t)sub;
					c[i].tone = (uint8_t)tone;
				}
		for (unsigned i = 0; i < n; i++) {
			uint8_t p[12];
			uint32_t h = 2166136261u;
			ft8_msg_t m;
			unsigned k;

			if (yield != NULL && !yield())
				return;
			likelihoods(f, c[i].row, c[i].sub, c[i].tone);
			f->tried++;
			if (!correct(f) || !unpack(f, p)) {
				f->failed++;
				continue;
			}
			for (k = 0; k < 10u; k++)
				h = (h ^ p[k]) * 16777619u;
			for (k = 0; k < f->nseen && f->seen[k] != h; k++)
				;
			if (k < f->nseen || !ft8_text(f, p, m.text))
				continue;
			if (f->nseen < sizeof f->seen / sizeof f->seen[0])
				f->seen[f->nseen++] = h;
			else
				f->seen[h % (sizeof f->seen / sizeof f->seen[0])] = h;
			m.snr = (int8_t)ratio(f, c[i].row, c[i].sub, c[i].tone);
			m.dt_ms = (int16_t)(c[i].row * 80 - 800);
			m.hz = (uint16_t)(200u + (2u * (lo + c[i].tone) + c[i].sub) * 25u / 8u);
			fn(&m, ctx);
		}
	}
}

#ifndef __clang__
#pragma GCC optimize("Os")	// the rest is not what takes the time
#endif

// --- The text: the packing of WSJT-X, as ft8_lib documents it ---

static const char full[] = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ/";	// 38; letters of 37 and 36 are its parts

static uint32_t field(const uint8_t *p, unsigned at, unsigned n)
{
	uint32_t v = 0;

	for (; n; n--, at++)
		v = v << 1 | (p[at / 8u] >> (7u - at % 8u) & 1u);
	return v;
}

static char *add(char *o, const char *s)
{
	while (*s)
		*o++ = *s++;
	*o = '\0';
	return o;
}

static char *add_trimmed(char *o, const char *s, unsigned n)
{
	while (n && *s == ' ') {
		s++;
		n--;
	}
	while (n && s[n - 1u] == ' ')
		n--;
	memcpy(o, s, n);
	o[n] = '\0';
	return o + n;
}

static void remember(ft8_t *f, const char *call)
{
	uint64_t v = 0;
	unsigned len = (unsigned)strlen(call);

	if (len < 3u || len > 11u)
		return;
	for (unsigned i = 0; i < 11u; i++)
		v = v * 38u + (i < len ? (uint32_t)(strchr(full, call[i]) - full) : 0u);
	uint32_t h = (uint32_t)(v * 47055833459ull >> 42);

	for (unsigned i = 0; i < FT8_CALLS; i++)
		if (f->calls[i].hash == h && f->calls[i].call[0])
			return;
	f->calls[f->ncalls].hash = h;
	strcpy(f->calls[f->ncalls].call, call);
	f->ncalls = (uint8_t)((f->ncalls + 1u) % FT8_CALLS);
}

static char *known(ft8_t *f, char *o, uint32_t h, unsigned bits)
{
	const char *call = "...";

	for (unsigned i = 0; i < FT8_CALLS; i++)
		if (f->calls[i].call[0] && f->calls[i].hash >> (22u - bits) == h)
			call = f->calls[i].call;
	return add(add(add(o, "<"), call), ">");
}

static char *number(char *o, int v, unsigned digits, bool sign)
{
	if (sign)
		*o++ = v < 0 ? '-' : '+';
	v = v < 0 ? -v : v;
	for (unsigned d = digits == 3u ? 100u : 10u; d; d /= 10u)
		*o++ = (char)('0' + (unsigned)v / d % 10u);
	*o = '\0';
	return o;
}

static char *call28(ft8_t *f, char *o, uint32_t v, bool suffix, unsigned kind)
{
	char c[7], *from = o;

	if (v < 3u)
		return add(o, v == 0 ? "DE" : v == 1u ? "QRZ" : "CQ");
	if (v <= 1002u)
		return number(add(o, "CQ "), (int)v - 3, 3, false);
	if (v < NTOKENS) {
		if (v > 532443u)
			return NULL;
		v -= 1003u;
		for (unsigned i = 4; i-- > 0; v /= 27u)
			c[i] = v % 27u ? (char)('A' + v % 27u - 1u) : ' ';
		return add_trimmed(add(o, "CQ "), c, 4);
	}
	v -= NTOKENS;
	if (v < MAX22)
		return known(f, o, v, 22);
	v -= MAX22;
	for (unsigned i = 6; i-- > 3u; v /= 27u)
		c[i] = v % 27u ? (char)('A' + v % 27u - 1u) : ' ';
	c[2] = (char)('0' + v % 10u);
	v /= 10u;
	c[1] = full[1u + v % 36u];
	v /= 36u;
	if (v > 36u)
		return NULL;
	c[0] = full[v];
	if (memcmp(c, "3D0", 3) == 0 && c[3] != ' ')
		o = add_trimmed(add(o, "3DA0"), c + 3, 3);
	else if (c[0] == 'Q' && c[1] >= 'A')
		o = add_trimmed(add(o, "3X"), c + 1, 5);
	else
		o = add_trimmed(o, c, 6);
	if (o - from < 3)
		return NULL;
	if (suffix)
		o = add(o, kind == 1u ? "/R" : "/P");
	remember(f, from);
	return o;
}

bool ft8_text(ft8_t *f, const uint8_t p[10], char out[37])
{
	unsigned kind = field(p, 74, 3);
	char *o = out;

	if (kind == 1u || kind == 2u) {
		uint32_t g = field(p, 59, 15);
		bool r = field(p, 58, 1);

		o = call28(f, o, field(p, 0, 28), field(p, 28, 1), kind);
		if (o == NULL)
			return false;
		*o++ = ' ';
		o = call28(f, o, field(p, 29, 28), field(p, 57, 1), kind);
		if (o == NULL)
			return false;
		if (g <= 32400u) {
			o = add(o, r ? " R " : " ");
			*o++ = (char)('A' + g / 1800u);
			*o++ = (char)('A' + g / 100u % 18u);
			(void)number(o, (int)(g % 100u), 2, false);
			return true;
		}
		g -= 32400u;
		if (g == 1u)
			return true;
		*o++ = ' ';
		*o = '\0';
		if (g < 5u)
			(void)add(o, g == 2u ? "RRR" : g == 3u ? "RR73" : "73");
		else
			(void)number(r ? add(o, "R") : o, (int)g - 35, 2, true);
		return true;
	}
	if (kind == 4u) {
		uint64_t v = (uint64_t)field(p, 12, 26) << 32 | field(p, 38, 32);
		char c[12];
		bool flip = field(p, 70, 1);

		for (unsigned i = 11; i-- > 0; v /= 38u)
			c[i] = full[v % 38u];
		char call[12];
		static const char *const ends[4] = { "", " RRR", " RR73", " 73" };

		(void)add_trimmed(call, c, 11);
		remember(f, call);
		if (field(p, 73, 1)) {
			(void)add(add(o, "CQ "), call);
			return true;
		}
		o = flip ? add(o, call) : known(f, o, field(p, 0, 12), 12);
		*o++ = ' ';
		o = flip ? known(f, o, field(p, 0, 12), 12) : add(o, call);
		(void)add(o, ends[field(p, 71, 2)]);
		return true;
	}
	if (kind == 0 && field(p, 71, 3) == 0) {		// free text: 71 bits in base 42
		static const char set[] = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ+-./?";
		uint8_t b[9];
		char c[13];

		for (unsigned i = 0; i < 9u; i++)
			b[i] = (uint8_t)(i ? field(p, 8u * i - 1u, 8) : field(p, 0, 7));
		for (unsigned i = 13; i-- > 0;) {
			unsigned rem = 0;

			for (unsigned k = 0; k < 9u; k++) {
				rem = rem << 8 | b[k];
				b[k] = (uint8_t)(rem / 42u);
				rem %= 42u;
			}
			c[i] = set[rem];
		}
		return add_trimmed(o, c, 13) != o;
	}
	return false;
}

static bool is_grid(const char *g, unsigned n)
{
	return n == 4u && g[0] >= 'A' && g[0] <= 'R' && g[1] >= 'A' && g[1] <= 'R' && g[2] >= '0' && g[2] <= '9' &&
	       g[3] >= '0' && g[3] <= '9' && memcmp(g, "RR73", 4) != 0;
}

bool ft8_from(const char *text, char call[12], char grid[5])
{
	const char *w[5];
	unsigned len[5], n = 0, c, digits = 0, letters = 0;

	for (const char *p = text; *p && n < 5u; n++) {
		w[n] = p;
		while (*p && *p != ' ')
			p++;
		len[n] = (unsigned)(p - w[n]);
		while (*p == ' ')
			p++;
	}
	grid[0] = '\0';
	if (n < 2u)
		return false;
	bool has = is_grid(w[n - 1u], len[n - 1u]);

	if (len[0] == 2u && memcmp(w[0], "CQ", 2) == 0) {	// CQ, perhaps a word, the call, perhaps the grid
		c = has ? n - 2u : n - 1u;
		if (c < 1u || c > 2u)
			return false;
	} else {				// to, from and what it says
		c = 1;
		if (n > 4u || (has && n < 3u))
			return false;
		// Free text has words here too: the first is a call, a hash or a short token, the third an answer
		if (n >= 3u && !has && w[2][0] != '+' && w[2][0] != '-' && w[2][0] != 'R' && memcmp(w[2], "73", 3) != 0)
			return false;
	}
	if (w[c][0] == '<') {
		w[c]++;
		len[c] -= 2u;
	}
	if (len[c] < 3u || len[c] > 11u)
		return false;
	for (unsigned i = 0; i < len[c]; i++) {
		char ch = w[c][i];

		digits += ch >= '0' && ch <= '9';
		letters += ch >= 'A' && ch <= 'Z';
		if (ch == '.' || ch == '+' || ch == '-' || ch == '?')
			return false;
	}
	if (digits == 0 || letters == 0)
		return false;
	memcpy(call, w[c], len[c]);
	call[len[c]] = '\0';
	if (has) {
		memcpy(grid, w[n - 1u], 4);
		grid[4] = '\0';
	}
	return true;
}
