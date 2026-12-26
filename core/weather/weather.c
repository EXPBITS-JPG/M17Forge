// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// 433 MHz weather sensors (weather.h). The rows' layouts and checks follow rtl_433's decoders of the same names,
// Copyright (C) their authors, GPL-2.0-or-later: nexus.c, rubicson.c, prologue.c, infactory.c, kedsum.c, auriol_ahfl.c,
// gt_wt_02.c, gt_wt_03.c, alecto.c, lacrosse_tx141x.c, bresser_3ch.c, fineoffset.c, fineoffset_wh1080.c and
// oregon_scientific.c.
#include <string.h>
#include "weather/weather.h"

#define STEP		4u			// samples per envelope point
#define POINT_US	(1000000u / (WX_RATE_HZ / STEP))
#define GLITCH_US	110u
#define SILENCE_US	12000u			// longer than any gap in a message

// cos(2 pi n / 16) x 1024: every filter's tone is a whole number of steps of it
static const int16_t cos16[16] = { 1024, 946, 724, 392, 0, -392, -724, -946, -1024, -946, -724, -392, 0, 392, 724, 946 };
// Hann over WX_TAPS
static const uint8_t win[WX_TAPS] = { 2, 19, 50, 90, 135, 180, 217, 243, 243, 217, 180, 135, 90, 50, 19, 2 };

static const char *const names[WX_KINDS] = {
	"Nexus", "Vocoo", "TS-808", "Rubicson", "Prologue", "inFactory", "Kedsum", "Auriol", "GT-WT-02", "Alecto",
	"TX141", "TX141W", "Bresser", "GT-WT-03", "WH2", "WH1080", "Oregon",
};

const char *wx_name(uint8_t kind) { return kind < WX_KINDS ? names[kind] : ""; }

// --- Checks ---

static uint8_t crc8(const uint8_t *b, unsigned n, uint8_t poly, uint8_t c)
{
	while (n--) {
		c ^= *b++;
		for (int i = 0; i < 8; i++)
			c = (uint8_t)(c & 0x80u ? c << 1 ^ poly : c << 1);
	}
	return c;
}

static uint8_t crc4(const uint8_t *b, unsigned n, uint8_t poly)
{
	unsigned c = 0;

	poly = (uint8_t)(poly << 4);
	while (n--) {
		c ^= *b++;
		for (int i = 0; i < 8; i++)
			c = (c & 0x80u ? c << 1 ^ poly : c << 1) & 0xFFu;
	}
	return (uint8_t)(c >> 4);
}

static uint8_t digest_reflect(const uint8_t *b, int n, uint8_t gen, uint8_t key)
{
	uint8_t s = 0;

	while (n--)
		for (int i = 0; i < 8; i++) {
			if (b[n] >> i & 1)
				s ^= key;
			key = (uint8_t)(key & 0x80u ? key << 1 ^ gen : key << 1);
		}
	return s;
}

static uint8_t chk_rollbyte(const uint8_t *b, unsigned n, uint16_t gen)
{
	unsigned s = 0;

	for (unsigned k = 0; k < n; k++)
		for (int i = 0; i < 8; i++)
			if (b[k] & 0x80u >> i)
				s ^= gen >> i;
	return (uint8_t)s;
}

static uint8_t rev8(uint8_t v)
{
	v = (uint8_t)(v >> 4 | v << 4);
	v = (uint8_t)((v & 0xCCu) >> 2 | (v & 0x33u) << 2);
	return (uint8_t)((v & 0xAAu) >> 1 | (v & 0x55u) << 1);
}

static unsigned nibsum(const uint8_t *b, unsigned n)
{
	unsigned s = 0;

	for (unsigned i = 0; i < n; i++)
		s += (b[i] >> 4) + (b[i] & 15u);
	return s;
}

static int16_t s12(unsigned v) { return (int16_t)((v & 0x800u) ? (int)v - 4096 : (int)v); }

static int16_t from_f(int df) { return (int16_t)((df - 320) * 5 / 9); }	// 0.1 degF to 0.1 degC

// len bytes from bit at
static void bits_at(const uint8_t *row, unsigned at, uint8_t *out, unsigned len)
{
	for (unsigned i = 0; i < len; i++, at += 8)
		out[i] = (uint8_t)(row[at / 8] << at % 8 | (at % 8 ? row[at / 8 + 1] >> (8 - at % 8) : 0));
}

static wx_report_t blank(uint8_t kind)
{
	return (wx_report_t){ .kind = kind, .temp_dc = WX_NONE, .humidity = WX_NONE, .wind_dms = WX_NONE, .gust_dms = WX_NONE,
			      .dir_deg = WX_NONE, .rain_dmm = -1, .hpa = WX_NONE };
}

static void say(wx_rx_t *w, uint8_t filter, wx_report_t *r)
{
	if (r->temp_dc != WX_NONE && (r->temp_dc < -500 || r->temp_dc > 800))
		return;
	if (r->humidity != WX_NONE && (r->humidity < 0 || r->humidity > 100))
		return;
	r->filter = filter;
	w->fn(r, w->ctx);
}

// --- Rows ---

// Gaps of 1 and 2 ms: 36 bits, id 8, battery, test, channel 2, temperature 12, a constant, then humidity or a CRC
static bool ppm1_row(wx_rx_t *w, uint8_t f, const uint8_t *b, unsigned n, unsigned same)
{
	uint8_t t[5];
	wx_report_t r;

	if (n < 36u || n > 40u || (b[1] & 0x30u) == 0x30u)
		return false;
	r = blank(WX_NEXUS);
	r.id = b[0];
	r.channel = (uint8_t)((b[1] >> 4 & 3u) + 1u);
	r.battery_low = !(b[1] & 0x80u);
	r.temp_dc = s12((b[1] & 15u) << 8 | b[2]);
	r.humidity = (int16_t)((b[3] & 15u) << 4 | b[4] >> 4);
	if ((b[3] & 0xF0u) == 0x50u && same >= 2u) {
		if (n == 40u && (b[4] & 15u) == 0x0Au) {
			r.kind = WX_VOCOO;
		} else if (n == 36u && r.humidity == 0) {
			r.kind = WX_TS808;
			r.humidity = WX_NONE;
		} else {
			return false;
		}
	} else if ((b[3] & 0xF0u) == 0xF0u && n <= 38u) {
		memcpy(t, b, 3);
		t[3] = b[3] & 0xF0u;
		t[4] = (uint8_t)r.humidity;
		if (crc8(t, 5, 0x31, 0x6C) == 0) {
			if (same < 1u)
				return false;
			r.kind = WX_RUBICSON;
			r.humidity = WX_NONE;
		} else if (same < 2u || n > 37u || (b[0] == 0xFFu && b[2] == 0xFFu)) {
			return false;		// no check but the constant: three equal rows
		} else if (r.humidity == 0) {
			r.humidity = WX_NONE;
		}
	} else {
		return false;
	}
	say(w, f, &r);
	return true;
}

// Gaps of 2 and 4 ms
static bool ppm2_row(wx_rx_t *w, uint8_t f, const uint8_t *b, unsigned n, unsigned same)
{
	uint8_t t[6];
	wx_report_t r;

	if ((b[0] | b[1] | b[2] | b[3]) == 0)
		return false;
	if (n >= 40u && n <= 42u && (b[4] & 3u)) {
		memcpy(t, b, 5);
		t[1] = (uint8_t)((t[1] & 15u) | (t[4] & 15u) << 4);
		if ((crc4(t, 4, 0x3) ^ b[4] >> 4) == b[1] >> 4 && (b[4] >> 4) <= 9u) {
			r = blank(WX_INFACTORY);
			r.id = b[0];
			r.channel = b[4] & 3u;
			r.battery_low = (b[1] & 4u) != 0;
			r.temp_dc = from_f((int)(b[2] << 4 | b[3] >> 4) - 900);
			r.humidity = (int16_t)((b[3] & 15u) * 10u + (b[4] >> 4));
			if (r.humidity >= 10 && (same >= 1u || w->f[f].lead >= 3u)) {
				say(w, f, &r);
				return true;
			}
		}
	}
	if (n == 42u) {
		if ((b[4] & 0xF0u) == 0x40u && !(b[3] & 1u) &&
		    ((nibsum(b, 4) + (b[4] >> 4)) & 0x3Fu) == ((b[4] & 15u) << 2 | b[5] >> 6) && same >= 1u) {
			r = blank(WX_AURIOL);
			r.id = b[0];
			r.battery_low = !(b[1] & 0x80u);
			r.channel = (uint8_t)((b[1] >> 4 & 3u) + 1u);
			r.temp_dc = s12((b[1] & 15u) << 8 | b[2]);
			r.humidity = b[3] >> 1;
			say(w, f, &r);
			return true;
		}
		bits_at(b, 2, t, 5);
		if ((crc4(t, 4, 0x3) ^ t[4] >> 4) == (t[4] & 15u) && same >= 2u) {
			r = blank(WX_KEDSUM);
			r.id = t[0];
			r.battery_low = (t[1] >> 6) < 2u;
			r.channel = (uint8_t)((t[1] >> 4 & 3u) + 1u);
			r.temp_dc = from_f((int)((t[2] & 15u) << 8 | (t[2] & 0xF0u) | (t[1] & 15u)) - 900);
			r.humidity = (int16_t)((t[3] & 15u) << 4 | t[3] >> 4);
			say(w, f, &r);
			return true;
		}
	}
	if (n == 37u && ((nibsum(b, 3) + (b[3] >> 4) + (b[3] & 14u)) & 0x3Fu) == ((b[3] & 1u) << 5 | b[4] >> 3) &&
	    (b[1] & 0x30u) != 0x30u && same >= 1u) {
		r = blank(WX_GTWT02);
		r.id = b[0];
		r.battery_low = (b[1] & 0x80u) != 0;
		r.channel = (uint8_t)((b[1] >> 4 & 3u) + 1u);
		r.temp_dc = s12((b[1] & 15u) << 8 | b[2]);
		r.humidity = b[3] >> 1;
		r.humidity = r.humidity == 10 ? 0 : r.humidity == 110 ? 100 : r.humidity;
		say(w, f, &r);
		return true;
	}
	if (n == 36u && (b[1] & 0x60u) != 0x60u && b[0] && b[1]) {	// Alecto: nibbles low bit first
		uint8_t v[5];
		unsigned s = 0;

		for (unsigned i = 0; i < 5; i++)
			v[i] = rev8(b[i]);
		for (unsigned i = 0; i < 4; i++)
			s += (v[i] & 15u) + (v[i] >> 4);
		if (((0xFu - s) & 15u) == (v[4] & 15u) && same >= 1u && (v[3] & 15u) <= 9u) {
			r = blank(WX_ALECTO);
			r.id = v[0];
			r.battery_low = (b[1] & 0x80u) != 0;
			r.temp_dc = s12((unsigned)v[2] << 4 | v[1] >> 4);
			r.humidity = (int16_t)((v[3] >> 4) * 10u + (v[3] & 15u));
			say(w, f, &r);
			return true;
		}
	}
	if ((n == 36u || n == 37u) && ((b[0] & 0xF0u) == 0x90u || (b[0] & 0xF0u) == 0x50u) && same >= 3u) {
		r = blank(WX_PROLOGUE);
		r.id = (b[0] & 15u) << 4 | b[1] >> 4;
		r.battery_low = !(b[1] & 8u);
		r.channel = (uint8_t)((b[1] & 3u) + 1u);
		r.temp_dc = s12((unsigned)b[2] << 4 | b[3] >> 4);
		r.humidity = (int16_t)((b[3] & 15u) << 4 | b[4] >> 4);
		if (r.humidity == 0xCC)
			r.humidity = WX_NONE;
		say(w, f, &r);
		return true;
	}
	return false;
}

static uint8_t auriol_sum(const uint8_t *b)
{
	uint8_t x = b[0] ^ b[1] ^ b[2] ^ b[3];

	return crc8(&x, 1, 0x31, 0x53);
}

// Pulses of 0.2 and 0.4 ms (LaCrosse), 0.25 and 0.5 (Bresser), 0.25 and 0.6 (GT-WT-03): the long one is a 1
static bool pwm1_row(wx_rx_t *w, uint8_t f, const uint8_t *b, unsigned n, unsigned same)
{
	wx_report_t r;

	if (n == 41u && !(chk_rollbyte(b, 4, 0x3100) ^ b[4] ^ 0x2D) && b[0] && (b[2] & 0x30u) != 0x30u) {
		r = blank(WX_GTWT03);
		r.id = b[0];
		r.battery_low = (b[2] & 0x80u) != 0;
		r.channel = (uint8_t)((b[2] >> 4 & 3u) + 1u);
		r.temp_dc = s12((b[2] & 15u) << 8 | b[3]);
		r.humidity = b[1] == 10 ? 0 : b[1] == 110 ? 100 : b[1];
	} else if ((n == 40u || n == 41u) && b[0] && b[3] && digest_reflect(b, 4, 0x31, 0xF4) == b[4]) {
		r = blank(WX_TX141);
		r.id = b[0];
		r.battery_low = (b[1] & 0x80u) != 0;
		r.channel = (uint8_t)((b[1] >> 4 & 3u) + 1u);
		r.temp_dc = (int16_t)((int)((b[1] & 15u) << 8 | b[2]) - 500);
		r.humidity = b[3];
	} else if (n == 40u && b[0] && b[1] && (b[2] & 0x30u) != 0x30u && auriol_sum(b) == b[4]) {
		r = blank(WX_AURIOL);			// HG02832
		r.id = b[0];
		r.battery_low = (b[2] & 0x80u) != 0;
		r.channel = (uint8_t)((b[2] >> 4 & 3u) + 1u);
		r.temp_dc = s12((b[2] & 15u) << 8 | b[3]);
		r.humidity = b[1];
	} else if (n == 37u && same >= 4u && b[0] && (b[1] & 0x30u) != 0x30u) {	// TX141-Bv2: no check, 12 rows
		r = blank(WX_TX141);
		r.id = b[0];
		r.battery_low = !(b[1] & 0x80u);
		r.channel = (uint8_t)((b[1] >> 4 & 3u) + 1u);
		r.temp_dc = (int16_t)((int)((b[1] & 15u) << 8 | b[2]) - 500);
	} else if (n >= 40u && n <= 42u && same >= 1u && (b[1] & 0x30u) &&
		   (uint8_t)(b[0] + b[1] + b[2] + b[3]) == b[4] && b[0]) {
		r = blank(WX_BRESSER);
		r.id = b[0];
		r.battery_low = (b[1] & 0x80u) != 0;
		r.channel = b[1] >> 4 & 3u;
		r.temp_dc = from_f((int)((b[1] & 15u) << 8 | b[2]) - 900);
		r.humidity = b[3];
	} else if (n >= 64u && n <= 66u && b[0] >> 3 == 1u && crc8(b, 8, 0x31, 0) == 0) {
		unsigned a = (unsigned)b[4] << 4 | b[5] >> 4, c = (b[5] & 15u) << 8 | b[6];

		r = blank(WX_TX141W);
		r.id = (b[0] & 7u) << 16 | (uint32_t)b[1] << 8 | b[2];
		r.battery_low = (b[3] & 0x80u) != 0;
		r.channel = (uint8_t)((b[3] >> 4 & 3u) + 1u);
		if ((b[3] & 15u) == 1u) {
			r.temp_dc = (int16_t)((int)a - 500);
			r.humidity = (int16_t)c;
		} else if ((b[3] & 15u) == 2u) {
			r.wind_dms = (int16_t)(a * 10u / 36u);
			r.dir_deg = (int16_t)c;
		} else {
			return false;
		}
	} else {
		return false;
	}
	say(w, f, &r);
	return true;
}

// Pulses of 0.5 ms (1) and 1.5 ms (0), Fine Offset's; a run of ones, then the message
static bool pwm2_row(wx_rx_t *w, uint8_t f, const uint8_t *b, unsigned n)
{
	uint8_t t[11];
	unsigned pre = 0;
	wx_report_t r;

	while (pre < 12u && b[pre / 8] & 0x80u >> pre % 8)
		pre++;
	if ((n == 48u && pre == 8u) || (n == 49u && pre == 9u) || ((n == 47u || n == 55u) && pre == 7u)) {
		bits_at(b, pre, t, 6);
		if (crc8(t, 4, 0x31, 0) != t[4] || t[0] >> 4 != 4u)
			return false;
		unsigned v = (t[1] & 15u) << 8 | t[2];

		r = blank(WX_WH2);
		r.id = (t[0] & 15u) << 4 | t[1] >> 4;
		if (n == 47u || (n == 55u && t[3] == 0xFFu))
			r.temp_dc = (int16_t)((int)(v & (n == 55u ? 0x7FFu : 0xFFFu)) - 400);
		else
			r.temp_dc = (int16_t)(v & 0x800u ? -(int)(v & 0x7FFu) : (int)v);
		r.humidity = t[3] == 0xFFu ? WX_NONE : t[3];
	} else if (n >= 87u && n <= 96u && pre >= 7u) {
		static const uint16_t dir[16] = { 0, 23, 45, 68, 90, 113, 135, 158, 180, 203, 225, 248, 270, 293, 315, 338 };

		bits_at(b, n == 87u ? 7u : 8u, t, 10);
		if (crc8(t, 10, 0x31, 0) != 0 || t[0] >> 4 != 0x0Au)
			return false;
		r = blank(WX_WH1080);
		r.id = (t[0] & 15u) << 4 | t[1] >> 4;
		r.temp_dc = (int16_t)((int)((t[1] & 3u) << 8 | t[2]) - 400);
		r.humidity = t[3];
		r.wind_dms = (int16_t)(t[4] * 34u / 10u);
		r.gust_dms = (int16_t)(t[5] * 34u / 10u);
		r.rain_dmm = (int32_t)(((t[6] & 15u) << 8 | t[7]) * 3u);
		r.battery_low = t[8] >> 4 == 1u;
		r.dir_deg = (int16_t)dir[t[8] & 15u];
	} else {
		return false;
	}
	say(w, f, &r);
	return true;
}

// --- Oregon Scientific v2.1 and v3 ---
// Manchester at 1024 bit/s; v2.1 sends every bit twice, inverted first. nib[0] is the sync nibble, 0xA

static bool os_sum(const uint8_t *nib, unsigned at)	// at: the checksum's nibble, the sync not counted
{
	unsigned s = 0;

	for (unsigned i = 1; i <= at; i++)
		s += nib[i];
	return (s & 0xFFu) == (nib[at + 1] | (unsigned)nib[at + 2] << 4);
}

static bool os_message(wx_rx_t *w, uint8_t f, const wx_oregon_t *o)
{
	const uint8_t *m = o->nib + 1;		// message nibbles, as the documents count them
	unsigned have = o->bits / 4u, id = (unsigned)m[0] << 12 | m[1] << 8 | m[2] << 4 | m[3], len;
	bool temp = false, hum = false, baro = false, wind = false;
	wx_report_t r = blank(WX_OREGON);

	if (o->nib[0] != 0x0Au)
		return false;
	if (id == 0x1D20u || id == 0x1D30u || id == 0xCC23u || (id & 0x0FFFu) == 0x0CC3u || (id & 0xF0FFu) == 0xF024u ||
	    id == 0xF8B4u)
		temp = hum = true, len = 15;
	else if (id == 0xEC40u || id == 0xC844u || id == 0xCC43u || id == 0x0CD3u)
		temp = true, len = 12;
	else if (id == 0x5D60u || id == 0x5D50u || id == 0x5D53u)
		temp = hum = baro = true, len = 19;
	else if (id == 0x1984u || id == 0x1994u)
		wind = true, len = 17;
	else if (id == 0x2914u)
		len = 18;
	else
		return false;
	if (have < len + 3u || !os_sum(o->nib, len))
		return false;
	r.channel = m[4];
	if (!o->v3 && m[4] == 4u)
		r.channel = 3;			// v2.1's switch: 1, 2, 4
	r.id = (uint32_t)m[6] << 4 | m[5];
	r.battery_low = (m[7] & 4u) != 0;
	if (temp) {
		if (m[8] > 9u || m[9] > 9u || m[10] > 9u)
			return false;
		r.temp_dc = (int16_t)(m[8] + 10 * m[9] + 100 * m[10]);
		if (m[11] & 8u)
			r.temp_dc = (int16_t)-r.temp_dc;
	}
	if (hum)
		r.humidity = (int16_t)(m[12] + 10 * m[13]);
	if (baro)
		r.hpa = (int16_t)((m[15] | m[16] << 4) + (id == 0x5D60u ? 856 : 795));
	if (wind) {
		r.dir_deg = (int16_t)(m[8] * 225 / 10);
		r.gust_dms = (int16_t)(m[11] + 10 * m[12] + 100 * m[13]);
		r.wind_dms = (int16_t)(m[14] + 10 * m[15] + 100 * m[16]);
	}
	if (id == 0x2914u)			// in 0.001 inch
		r.rain_dmm = (int32_t)((m[12] + 10u * m[13] + 100u * m[14] + 1000u * m[15] + 10000u * m[16] + 100000u * m[17]) *
				       254u / 1000u);
	say(w, f, &r);
	return true;
}

static void os_reset(wx_oregon_t *o) { o->bits = o->flip = o->state = o->value = 0; }

static void os_bit(wx_rx_t *w, uint8_t f, wx_oregon_t *o, unsigned v)
{
	unsigned at = o->v3 ? o->bits : o->bits / 2u;	// v2.1 counts both of a pair; the first is the inverted one

	if (o->v3 || !(o->bits & 1u)) {
		if (at / 4u >= sizeof o->nib) {
			os_reset(o);
			return;
		}
		if (at % 4u == 0)
			o->nib[at / 4u] = 0;
		o->nib[at / 4u] |= (uint8_t)(v << at % 4u);
	}
	o->bits++;
	if (at % 4u == 3u && (o->v3 || !(o->bits & 1u)) && at / 4u >= 14u) {
		wx_oregon_t m = *o;

		m.bits = (uint8_t)(at + 1u);
		if (os_message(w, f, &m))
			os_reset(o);
	}
}

// v2.1's preamble is all long runs, v3's all short: the first of the other kind starts the message
static void os_run(wx_rx_t *w, uint8_t f, wx_oregon_t *o, bool on, uint32_t us)
{
	bool is_long = us >= (on ? 620u : 760u);		// received pulses are shorter than their gaps

	if (us < 200u || us > 1300u) {
		os_reset(o);
		return;
	}
	switch (o->state) {
	case 0:
		if (is_long != o->v3) {
			o->flip += o->flip < 250u;
		} else if (o->flip >= (o->v3 ? 28u : 18u)) {
			o->bits = 0;
			if (o->v3) {
				o->value = 0;
				o->state = 1;
				os_bit(w, f, o, 0);
			} else {
				o->value = 0;
				o->state = 2;
			}
		} else {
			o->flip = 0;
		}
		return;
	case 1:						// between bits
		if (!is_long) {
			o->state = 2;
			return;
		}
		o->value ^= 1u;
		os_bit(w, f, o, o->value);
		return;
	default:					// half a bit in
		if (is_long) {
			os_reset(o);
			return;
		}
		o->state = 1;
		os_bit(w, f, o, o->value);
	}
}

// --- Runs to rows ---

static void add(wx_bits_t *b, bool one)
{
	if (b->n >= 8u * sizeof b->row) {
		b->n = 0;		// not a message: too long
		return;
	}
	if (b->n % 8u == 0)
		b->row[b->n / 8u] = 0;
	b->row[b->n / 8u] |= (uint8_t)(one ? 0x80u >> b->n % 8u : 0);
	b->n++;
}

// A row is over: how many before it, in a run, were the same
static bool row(wx_bits_t *b)
{
	unsigned bytes = (b->n + 7u) / 8u;

	if (b->n < 32u) {
		b->n = 0;
		return false;
	}
	b->same = b->n == b->last_n && memcmp(b->row, b->last, bytes) == 0 ? (uint8_t)(b->same + (b->same < 9u)) : 0;
	memcpy(b->last, b->row, bytes);
	memset(b->row + bytes, 0, sizeof b->row - bytes);
	b->last_n = b->n;
	return true;
}

static void done(wx_bits_t *b, bool used)
{
	b->n = 0;
	if (used)
		b->last_n = b->same = 0;	// the rest of the burst says the same
}

static void ppm(wx_rx_t *w, uint8_t f, wx_bits_t *b, uint32_t pulse, uint32_t gap, unsigned k)
{
	if (k == 1u && b->n == 36u && gap >= 350u && gap < 600u && pulse < 1000u) {
		add(b, false);			// Solight closes its row with a short one
	} else if (pulse < 250u || pulse > 1000u || gap < 600u * k) {
		b->n = 0;
	} else if (gap < 1480u * k) {
		add(b, false);
	} else if (gap < 2650u * k) {
		add(b, true);
	} else if (row(b)) {
		done(b, k == 1u ? ppm1_row(w, f, b->row, b->n, b->same) : ppm2_row(w, f, b->row, b->n, b->same));
	}
}

static void forget(wx_filter_t *c)
{
	wx_bits_t *b[4] = { &c->ppm1, &c->ppm2, &c->pwm1, &c->pwm2 };

	for (unsigned i = 0; i < 4; i++)
		b[i]->n = b[i]->last_n = b[i]->same = 0;
	os_reset(&c->os2);
	os_reset(&c->os3);
}

void wx_run(wx_rx_t *w, uint8_t f, bool on, uint32_t us)
{
	wx_filter_t *c = &w->f[f];

	os_run(w, f, &c->os2, on, us);
	os_run(w, f, &c->os3, on, us);
	if (on) {
		c->pulse_us = us;
		w->pulses++;
		return;
	}
	uint32_t p = c->pulse_us;

	// inFactory's message comes once, after four pulses and gaps of 1 ms: its check is short, so they count too
	if (p >= 850u && p < 1200u && us >= 800u && us < 1200u)
		c->lead += c->lead < 9u;
	else if (p < 400u || p > 800u || us < 1300u)
		c->lead = 0;
	if (us >= SILENCE_US) {			// the end of a transmission: what is left of its last row
		ppm(w, f, &c->ppm1, p, 4000u, 1);
		ppm(w, f, &c->ppm2, p, 9000u, 2);
	} else {
		ppm(w, f, &c->ppm1, p, us, 1);
		ppm(w, f, &c->ppm2, p, us, 2);
	}
	// Pulse widths. A sync pulse, 0.75 to 0.9 ms, comes between the rows, or a long gap ends one
	if (p >= 120u && p < 700u)
		add(&c->pwm1, p >= 330u);
	if (p >= 700u || us > 700u) {
		if (row(&c->pwm1))
			done(&c->pwm1, pwm1_row(w, f, c->pwm1.row, c->pwm1.n, c->pwm1.same));
	}
	if (p >= 250u && p < 2000u) {
		add(&c->pwm2, p < 1000u);
		if (us > 1350u && row(&c->pwm2))
			done(&c->pwm2, pwm2_row(w, f, c->pwm2.row, c->pwm2.n));
		else if (us > 1350u || us < 600u)
			c->pwm2.n = 0;
	} else {
		c->pwm2.n = 0;
	}
	if (us >= SILENCE_US)
		forget(c);
	c->pulse_us = 0;
}

// --- Envelope to runs ---

// A run ended: one too short is part of its neighbours
static void run_end(wx_rx_t *w, uint8_t f, bool on, uint32_t us)
{
	wx_filter_t *c = &w->f[f];

	if (us < GLITCH_US && c->held) {
		c->held_us += us;
		c->held = false;		// the next run goes on with the held one
		return;
	}
	if (c->held_us && !c->held) {
		c->held_us += us;		// the run after the glitch, the same level as before it
		c->held = true;
		return;
	}
	if (c->held)
		wx_run(w, f, !on, c->held_us);
	c->held_us = us;
	c->held = true;
}

static void envelope(wx_rx_t *w, uint8_t f, uint16_t e)
{
	wx_filter_t *c = &w->f[f];
	uint32_t x = (uint32_t)e << 8, lo = c->lo, hi = c->hi, th;

	// The carrier: up at once on something strong, slowly down; never under twice the noise
	if (x > hi)
		hi += (x - hi) >> 2;
	else if (c->on)
		hi -= (hi - x) >> 6;
	else
		hi -= hi >> 11;
	if (hi < 2u * lo + 256u)
		hi = 2u * lo + 256u;
	th = lo + ((hi - lo) >> 1);
	th = c->on ? th - ((hi - lo) >> 4) : th + ((hi - lo) >> 4);
	if (!c->on || c->run_us > 20000u)
		lo = x > lo ? lo + ((x - lo) >> 7) : lo - ((lo - x) >> 5);
	c->lo = lo;
	c->hi = hi;

	bool on = x > th;
	if (on != c->on) {
		uint32_t p = (uint32_t)c->prev << 8, d = on ? x - p : p - x, q = on ? th - p : p - th, part = POINT_US / 2u;

		if ((on ? x > p && th >= p : p > x && p >= th) && d >= 256u)	// where between the two points it crossed
			part = (q >> 8) * POINT_US / (d >> 8);
		if (part > POINT_US)
			part = POINT_US;
		run_end(w, f, c->on, c->run_us + part);
		c->on = on;
		c->run_us = POINT_US - part;
	} else {
		c->run_us += POINT_US;
		if (!on && c->run_us >= SILENCE_US && c->run_us < SILENCE_US + POINT_US) {
			// Nothing more is coming: the messages end now, not at the next pulse
			if (c->held) {
				wx_run(w, f, true, c->held_us);
				wx_run(w, f, false, SILENCE_US);
			}
			c->held = false;
			c->held_us = 0;
			forget(c);
		} else if (!on && c->run_us > 1000000u) {
			c->run_us = 2u * SILENCE_US;
		}
	}
	c->prev = e;
}

void wx_init(wx_rx_t *w, wx_report_fn_t fn, void *ctx)
{
	memset(w, 0, sizeof *w);
	w->fn = fn;
	w->ctx = ctx;
	for (unsigned i = 0; i < WX_FILTERS; i++)
		w->f[i].os3.v3 = true;
}

void wx_feed(wx_rx_t *w, const int16_t *s, uint16_t n, bool gap)
{
	if (gap)
		w->phase = 0;
	for (uint16_t i = 0; i < n; i++) {
		w->hist[w->phase++] = s[i];
		if (w->phase < WX_TAPS)
			continue;
		for (uint8_t f = 0; f < WX_FILTERS; f++) {
			int32_t re = 0, im = 0;

			for (unsigned k = 0, a = 0; k < WX_TAPS; k++, a += f + 1u) {
				int32_t v = (w->hist[k] >> 4) * win[k];		// 12 bits x 8

				re += (v >> 6) * cos16[a & 15u];
				im += (v >> 6) * cos16[(a + 12u) & 15u];
			}
			re >>= 13;
			im >>= 13;
			uint32_t x = (uint32_t)(re < 0 ? -re : re), y = (uint32_t)(im < 0 ? -im : im);
			uint32_t mag = x > y ? x + y * 3u / 8u : y + x * 3u / 8u;

			envelope(w, f, (uint16_t)(mag > 65535u ? 65535u : mag));
		}
		memmove(w->hist, w->hist + STEP, (WX_TAPS - STEP) * sizeof w->hist[0]);
		w->phase = WX_TAPS - STEP;
	}
}
