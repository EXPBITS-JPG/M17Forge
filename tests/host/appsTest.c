// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// The tools kept in the data flash (docs/spec/apps.md): the header's checks, and each one's receiver on signals made
// here from the formats' documents: ACARS, marine DSC and the 433 MHz weather sensors. AIS is in data9600Test.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "acars/acars.h"
#include "apps/app_image.h"
#include "dsc/dsc.h"
#include "qr/qr.h"
#include "weather/weather.h"

#define RATE	32000
#define ROOM	(RATE * 3)

static int checks, failures;
#define CHECK(c) do { checks++; if (!(c)) { failures++; printf("line %d: %s\n", __LINE__, #c); } } while (0)

static double wave[ROOM];
static int16_t out[ROOM];

static double noise(void)
{
	double s = 0;

	for (int i = 0; i < 12; i++) s += rand() / (double)RAND_MAX;
	return s - 6;
}

// --- The header ---

static void headerTest(void)
{
	app_header_t h = { .magic = APP_MAGIC, .version = APP_VERSION, .id = APP_ID_AIS, .load = 0x1000, .len = 5000,
			   .mem = 9000, .ops = 0x1100, .name = "AIS" };

	CHECK(app_header_ok(&h, 8192) && app_fits(&h, 0x1000, 9000) && app_step(&h) == 8192);
	CHECK(!app_header_ok(&h, 5000));			// past the area's end
	CHECK(!app_fits(&h, 0x1000, 8999) && !app_fits(&h, 0x2000, 9000));
	h.ops = 0x1000 + 5000;
	CHECK(!app_fits(&h, 0x1000, 9000));			// its entry outside what is stored
	h.len = 4096 - sizeof h;
	CHECK(app_step(&h) == 4096);
	h.mem = 100;
	CHECK(!app_header_ok(&h, 8192));
	h.mem = 9000;
	h.version++;
	CHECK(!app_header_ok(&h, 8192));
}

// --- ACARS ---

static acars_msg_t am;
static unsigned an;
static void on_acars(const acars_msg_t *m, void *ctx) { (void)ctx; am = *m; an++; }

static uint8_t odd(uint8_t c)
{
	unsigned n = 0;

	for (int i = 0; i < 7; i++) n += c >> i & 1;
	return n & 1 ? c : c | 0x80;
}

static size_t acars_make(uint8_t *f, const char *body, bool end)	// mode to the text; returns the characters
{
	size_t n = 0;
	uint16_t c = 0;

	for (; *body; body++) f[n++] = odd((uint8_t)*body);
	f[n++] = odd(end ? 3 : 0x17);
	for (size_t i = 0; i < n; i++) {
		c ^= f[i];
		for (int k = 0; k < 8; k++) c = c & 1 ? c >> 1 ^ 0x8408 : c >> 1;
	}
	f[n++] = (uint8_t)c;
	f[n++] = (uint8_t)(c >> 8);
	return n;
}

// 1200 Hz where a bit differs from the one before, 2400 Hz where not, on a carrier with noise
static unsigned acars_send(const uint8_t *f, size_t n, double depth, double snr_db)
{
	static const uint8_t lead[5] = { 0x2B, 0x2A, 0x16, 0x16, 0x01 };
	static acars_rx_t d;
	double turns = 0, sigma = sqrt(pow(10, -snr_db / 10) * RATE / 12000 / 2);
	unsigned was = 1, len = 700, got = an, bits = 0;

	for (unsigned i = 0; i < 700; i++) wave[i] = 0;
	for (size_t i = 0; i < 16 + 5 + n + 1; i++) {
		uint8_t c = i < 16 ? 0xFF : i < 21 ? odd(lead[i - 16]) : i < 21 + n ? f[i - 21] : 0x7F;
		for (int b = 0; b < 8; b++, bits++) {
			unsigned v = c >> b & 1;
			double tone = v == was ? 1 : 0.5;	// turns a bit
			for (; (len - 700) * 2400.0 / RATE < bits + 1; len++)
				wave[len] = depth * sin(2 * M_PI * (turns + tone * ((len - 700) * 2400.0 / RATE - bits)));
			turns += tone;
			was = v;
		}
	}
	for (unsigned i = 0; i < 900; i++) wave[len++] = 0;
	for (unsigned i = 0; i < len; i++)
		out[i] = (int16_t)(3000 * (hypot(1 + wave[i] + sigma * noise(), sigma * noise()) - 0.5));
	acars_init(&d, on_acars, NULL);
	for (unsigned i = 0; i < len; i += 97) acars_feed(&d, out + i, (uint16_t)(len - i < 97 ? len - i : 97));
	return an - got;
}

static void acarsTest(void)
{
	uint8_t f[260];
	size_t n = acars_make(f, "2.EC-ABC\025H13\002M01AXX0123FPN/TEST 12,34", true);

	CHECK(acars_send(f, n, 0.8, 40) == 1);
	CHECK(!strcmp(am.reg, "EC-ABC") && !strcmp(am.flight, "XX0123") && !strcmp(am.label, "H1"));
	CHECK(!strcmp(am.text, "FPN/TEST 12,34") && am.block == '3' && !am.more && am.fixed == 0);
	unsigned ok = 0;
	for (int i = 0; i < 20; i++) ok += acars_send(f, n, 0.8, 14);
	CHECK(ok >= 19);
	f[20] ^= 4;					// repaired by its parity
	CHECK(acars_send(f, n, 0.8, 40) == 1 && am.fixed == 1 && !strcmp(am.text, "FPN/TEST 12,34"));
	f[20] ^= 2;					// two bits in one: the parity can't tell
	CHECK(acars_send(f, n, 0.8, 40) == 0);
	n = acars_make(f, "2.N12345\025_\177A\002HELLO", false);	// from the ground
	CHECK(acars_send(f, n, 0.5, 40) == 1);
	CHECK(!strcmp(am.reg, "N12345") && !strcmp(am.label, "_d") && am.flight[0] == 0 && am.more &&
	      !strcmp(am.text, "HELLO"));
	CHECK(acars_send(f, 6, 0.8, 40) == 0);		// cut short
}

// --- DSC ---

static dsc_msg_t dm;
static unsigned dn;
static void on_dsc(const dsc_msg_t *m, void *ctx) { (void)ctx; dm = *m; dn++; }

static unsigned dsc_send(const uint8_t *info, unsigned n, double snr_db, bool up)
{
	static dsc_rx_t d;
	uint8_t s[48], seq[128], x = 0;
	unsigned k = 0, m = 0, len = 900, got = dn;
	double phase = 0, t = 0, sigma = snr_db > 90 ? 0 : sqrt(pow(10, -snr_db / 10) * RATE / 2 / 3000 / 2);

	s[m++] = info[0];
	for (unsigned i = 0; i < n; i++) { s[m++] = info[i]; x ^= info[i]; }
	s[m++] = x;
	s[m++] = info[n - 1];
	s[m++] = info[n - 1];
	for (unsigned i = 0; i < 6 + m; i++) {
		seq[k++] = i < 6 ? 125 : s[i - 6];
		seq[k++] = i < 8 ? (uint8_t)(111 - i) : s[i - 8];
	}
	for (unsigned i = 0; i < 900; i++) wave[i] = 0;
	for (unsigned i = 0; i < 20 + k * 10; i++) {
		unsigned b, j = i - 20, v;
		if (i < 20) {
			b = ~i & 1;
		} else {
			v = seq[j / 10];
			unsigned z = 0;
			for (int q = 0; q < 7; q++) z += !(v >> q & 1);
			b = j % 10 < 7 ? v >> (j % 10) & 1 : z >> (9 - j % 10) & 1;
		}
		for (t += RATE / 1200.0; t >= 1; t--) wave[len++] = sin(phase += 2 * M_PI * (b ? 1300 : 2100) / RATE);
	}
	for (unsigned i = 0; i < 900; i++) wave[len++] = 0;
	for (unsigned i = 0; i < len; i++)
		out[i] = (int16_t)((up ? 3000 : -3000) * (wave[i] + sigma * noise()) + 400);
	dsc_init(&d, on_dsc, NULL);
	dsc_feed(&d, out, (uint16_t)(len > 65535 ? 65535 : len));
	return dn - got;
}

static void dscTest(void)
{
	// Man overboard, 48 11 N 2 14 E at 12:34, from 224123456
	static const uint8_t distress[] = { 112, 22, 41, 23, 45, 60, 110, 4, 81, 10, 2, 14, 12, 34, 100, 127 };
	// A coast station from a ship, the reply on channel 72
	static const uint8_t call[] = { 120, 0, 22, 41, 2, 30, 100, 22, 41, 23, 45, 60, 100, 126, 90, 0, 72, 126, 126, 126, 117 };
	static const uint8_t all[] = { 116, 108, 0, 22, 41, 2, 60, 100, 126, 90, 0, 16, 126, 126, 126, 127 };
	uint8_t s[24] = { 0 };
	unsigned ok = 0;

	CHECK(dsc_send(distress, sizeof distress, 99, true) == 1);
	CHECK(dm.format == DSC_DISTRESS && dm.from == 224123456 && dm.nature == 110);
	CHECK(dm.lat_e6 / 1000 == 48183 && dm.lon_e6 / 1000 == 2233);
	CHECK(dsc_send(call, sizeof call, 99, false) == 1);
	CHECK(dm.format == DSC_INDIVIDUAL && dm.to == 2241023 && dm.from == 224123456 && dm.channel == 72 && dm.eos == 117);
	CHECK(dsc_send(all, sizeof all, 99, true) == 1);
	CHECK(dm.category == DSC_SAFETY && dm.from == 2241026 && dm.channel == 16 && dm.lat_e6 == DSC_NO_POS);
	for (int i = 0; i < 20; i++) ok += dsc_send(distress, sizeof distress, 12, true);
	CHECK(ok >= 18);
	memcpy(s, distress, sizeof distress);
	for (unsigned n = 0; n < sizeof s; n++) CHECK(!dsc_parse(s, n, &dm));		// no check symbol
}

// --- Weather ---

static wx_report_t wm;
static unsigned wn;
static void on_wx(const wx_report_t *r, void *ctx) { (void)ctx; wm = *r; wn++; }

static unsigned wlen;
static void key(double us, double amp)
{
	for (unsigned i = (unsigned)(us * RATE / 1e6 + 0.5); i && wlen < ROOM; i--, wlen++)
		out[wlen] = (int16_t)(amp * sin(2 * M_PI * 6000 * wlen / RATE) + 150 * noise());
}

static unsigned wx_heard(void)
{
	static wx_rx_t w;
	unsigned got = wn;

	wx_init(&w, on_wx, NULL);
	for (unsigned i = 0; i < wlen; i += 256) wx_feed(&w, out + i, (uint16_t)(wlen - i < 256 ? wlen - i : 256), false);
	return wn - got;
}

static void weatherTest(void)
{
	static const uint8_t wh2[6] = { 0xFF, 0x45, 0x98, 0x02, 0x53, 0xA2 };	// as in rtl_433_tests' misol/01
	static const uint8_t nexus[5] = { 0x5A, 0x90, 0xB2, 0xF3, 0xB0 };	// 17.8 degC 59 % on channel 2

	wlen = 0;
	key(60000, 0);
	for (int i = 0; i < 48; i++) {
		key(wh2[i / 8] >> (7 - i % 8) & 1 ? 536 : 1512, 9000);
		key(988, 0);
	}
	key(60000, 0);
	CHECK(wx_heard() >= 1 && wm.kind == WX_WH2 && wm.temp_dc == -2 && wm.humidity == 83);
	wlen = 0;
	key(60000, 0);
	for (int r = 0; r < 8; r++) {
		for (int i = 0; i < 36; i++) {
			key(500, 9000);
			key(nexus[i / 8] >> (7 - i % 8) & 1 ? 2000 : 1000, 0);
		}
		key(500, 9000);
		key(4000, 0);
	}
	key(60000, 0);
	CHECK(wx_heard() >= 1 && wm.kind == WX_NEXUS && wm.temp_dc == 178 && wm.humidity == 59 && wm.channel == 2);
}

// Nothing from noise
static void noiseTest(void)
{
	static acars_rx_t a;
	static dsc_rx_t d;
	static wx_rx_t w;
	unsigned a0 = an, d0 = dn, w0 = wn;

	acars_init(&a, on_acars, NULL);
	dsc_init(&d, on_dsc, NULL);
	wx_init(&w, on_wx, NULL);
	for (int i = 0; i < 20 * RATE / 256; i++) {
		for (int k = 0; k < 256; k++) out[k] = (int16_t)(5000 * noise());
		acars_feed(&a, out, 256);
		dsc_feed(&d, out, 256);
		wx_feed(&w, out, 256, false);
	}
	CHECK(an == a0 && dn == d0 && wn == w0);
}

// The code of this link: qrencode puts the same data in its own, under another mask
static void qrTest(void)
{
	static const uint32_t want[QR_SIDE] = {
		0x1FCF847F, 0x105E8241, 0x1748495D, 0x1740125D, 0x174FF25D, 0x105DDC41, 0x1FD5557F, 0x0006A900,
		0x0476F1F7, 0x12F47A3C, 0x1CB35C6E, 0x08F7F706, 0x1AFA6CEF, 0x12666C98, 0x1B6566DC, 0x0ADEAB84,
		0x1AF677D6, 0x16745E86, 0x19B05C49, 0x0ADEF4A6, 0x01FE6F61, 0x1D1E4900, 0x1B59477F, 0x13122F41,
		0x01F6715D, 0x1D947C5D, 0x139D7F5D, 0x085B3741, 0x18BFDD7F,
	};
	char s[QR_TEXT + 2u];
	qr_t q;

	CHECK(qr_make(&q, "https://maps.google.com/?q=48.21049,2.12982") && !memcmp(q.row, want, sizeof want));
	memset(s, 'x', sizeof s);
	s[QR_TEXT + 1u] = 0;
	CHECK(!qr_make(&q, s));
	s[QR_TEXT] = 0;
	CHECK(qr_make(&q, s));
}

int main(void)
{
	srand(1);
	headerTest();
	qrTest();
	acarsTest();
	dscTest();
	weatherTest();
	noiseTest();
	printf("appsTest: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
