// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// The GPS's orbits and last position (core/position/gps_aid.c, position.c): kept, chosen by the time, given to the
// module, and never reported as where the radio is
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "board.h"
#include "clock/wallclock.h"
#include "position/gps_aid.h"
#include "position/position.h"
#include "storage/storage.h"

static int checks, failures;
#define CHECK(c) do { checks++; if (!(c)) { failures++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

#define AT	0x1000u
#define SIZE	0xF000u
static uint8_t flash[AT + SIZE + 0x1000u];
static uint8_t out[8192];
static uint32_t nout, now = 1000, clock_s;
static bool running = true;

static bool f_read(uint32_t a, void *b, uint32_t n) { memcpy(b, flash + a, n); return a + n <= sizeof flash; }
static bool f_write(uint32_t a, const void *b, uint32_t n)
{
	for (uint32_t i = 0; i < n; i++) {
		CHECK(flash[a + i] == 0xFF);		// erased before
		flash[a + i] = ((const uint8_t *)b)[i];
	}
	return true;
}
static bool f_erase(uint32_t a) { CHECK(a % 4096u == 0 && a >= AT && a < AT + SIZE); memset(flash + a, 0xFF, 4096); return true; }
static bool g_present(void) { return true; }
static bool g_running(void) { return running; }
static bool g_send(const uint8_t *b, uint32_t n) { memcpy(out + nout, b, n); nout += n; return true; }

static const hal_flash_map_t map = { .aid_addr = AT, .aid_size = SIZE };
static const hal_flash_t fl = { .size = sizeof flash, .erase_size = 4096, .read = f_read, .write = f_write, .erase = f_erase,
				.map = &map };
static const hal_gps_t gps = { .present = g_present, .running = g_running, .send = g_send };
const board_t board = { .caps = CAP_GPS, .gps = &gps, .flash = &fl };

uint32_t hal_millis(void) { return now; }
bool storage_ready(void) { return true; }
const hal_flash_map_t *storage_map(void) { return &map; }
void storage_lock(void) {}
void storage_unlock(void) {}
uint32_t storage_crc32(uint32_t crc, const void *b, uint32_t n)
{
	const uint8_t *p = b;
	crc = ~crc;
	while (n--) {
		crc ^= *p++;
		for (int i = 0; i < 8; i++)
			crc = crc >> 1 ^ (0xEDB88320u & -(crc & 1u));
	}
	return ~crc;
}
bool storage_job_post(storage_job_fn fn, void *ctx) { fn(ctx); return true; }
bool wallclock_now(uint32_t ms, uint32_t *s) { (void)ms; *s = clock_s; return clock_s != 0; }
static uint8_t blob[64];
static uint16_t blob_n;
static int saves;
bool settings_blob_save(uint16_t p, uint16_t n, settings_blob_fill_fn f, void *c) { (void)p; f(blob, n, c); blob_n = n; saves++; return true; }
bool settings_blob_load(uint16_t p, settings_blob_parse_fn f, void *c) { (void)p; if (blob_n != 0) f(blob, blob_n, c); return blob_n != 0; }
static settings_t st;
settings_t *settings_begin(void) { return &st; }
void settings_end(uint32_t ms) { (void)ms; }
void settings_read(settings_t *s) { *s = st; }

#define UTC	1798302605u	// 2026-12-26 16:30:05
#define GPS	(UTC - 315964800u + 18u)

static void nmea(const char *body, uint32_t ms)
{
	char s[128];
	unsigned x = 0;
	for (const char *q = body; *q; q++)
		x ^= (unsigned char)*q;
	snprintf(s, sizeof s, "$%s*%02X", body, x);
	position_nmea(s, strlen(s), true, ms);
}

static void test_last(void)
{
	position_fix_t f;
	int32_t la, lo;
	uint32_t e;
	bool d;
	CHECK(position_place(&f, now) == POSITION_SRC_NONE);
	nmea("GNGGA,163005.000,4813.0200,N,00210.5540,E,1,06,1.5,12.0,M,50.0,M,,", 2000);
	nmea("GNRMC,163005.000,A,4813.0200,N,00210.5540,E,0.0,0.0,261226,,,A", 2000);
	CHECK(position_place(&f, 2100) == POSITION_SRC_GPS);
	CHECK(position_last_due(2100));
	position_last_save();
	position_last_save();
	CHECK(saves == 1);
	nmea("GNRMC,163105.000,A,4813.0210,N,00210.5540,E,0.0,0.0,261226,,,A", 62000);
	CHECK(!position_last_due(900000));			// a few meters
	nmea("GNRMC,164500.000,A,4814.0200,N,00210.5540,E,0.0,0.0,261226,,,A", 900000);
	CHECK(position_last_due(900000));
	CHECK(!position_last_due(900001));
	nmea("GNRMC,,V,,,,,,,,,,N", 901000);
	// Lost: it is shown, never reported
	now = 1000000;
	CHECK(position_place(&f, now) == POSITION_SRC_LAST && f.lat == 482336666);
	CHECK(position_fix(&f, now) == POSITION_SRC_NONE);
	CHECK(position_report(&f, &e, now) == POSITION_SRC_NONE);
	CHECK(!position_now(&la, &lo, &e, &d, now));
	CHECK(!position_last_set(910000000, 0, 0, 0, 0));
}

static void set(uint8_t *b, uint8_t sv, int32_t off)
{
	uint32_t toe = (uint32_t)((int32_t)GPS + off) / 16u * 16u;
	memset(b, 0, GPS_AID_SET);
	b[48] = (uint8_t)(toe % 604800u / 16u);
	b[49] = (uint8_t)(toe % 604800u / 16u >> 8);
	b[50] = (uint8_t)(toe / 604800u);
	b[51] = (uint8_t)(toe / 604800u >> 8);
	b[68] = sv;
}

static uint16_t load(const uint8_t *b, uint16_t total)
{
	for (uint16_t at = 0; at < total; at = (uint16_t)(at + 56u))
		CHECK(gps_aid_put(total, at, b + at, total - at < 56 ? (uint16_t)(total - at) : 56));
	return total;
}

static void run(void)
{
	nout = 0;
	for (int i = 0; i < 100; i++) {
		now += 100;
		gps_aid_poll(now);
	}
}

// The messages sent, each checked: ids into cls, the satellites into sv
static int parse(uint8_t *cls, uint8_t *sv)
{
	int n = 0;
	for (uint32_t i = 0; i < nout; n++) {
		uint32_t len = out[i + 2], sum = 0, w;
		CHECK(out[i] == 0xBA && out[i + 1] == 0xCE && out[i + 3] == 0);
		for (uint32_t k = 2; k < 6 + len; k += 4) {
			memcpy(&w, out + i + k, 4);
			sum += w;
		}
		memcpy(&w, out + i + 6 + len, 4);
		CHECK(w == sum);
		cls[n] = out[i + 4];
		sv[n] = len == GPS_AID_SET ? out[i + 6 + 68] : 0;
		i += 10 + len;
	}
	return n;
}

static void test_aid(void)
{
	static uint8_t b[GPS_AID_SET * 400];
	uint8_t cls[80], sv[80];
	uint32_t s, ms;
	double x;
	set(b, 5, 0);
	set(b + 72, 5, 7200);
	set(b + 144, 7, 9000);
	set(b + 216, 9, -7200);
	uint16_t n = load(b, 288);
	CHECK(!gps_aid_put(288, 100, b, 56));		// out of order
	CHECK(!gps_aid_put(100, 0, b, 56) && !gps_aid_put(61200, 0, b, 56));
	n = load(b, 288);
	uint32_t crc = storage_crc32(0, b, n);
	CHECK(!gps_aid_keep(n, crc + 1, UTC, 60));
	CHECK(gps_aid_clock(&s, &ms) && s == UTC + 3600u && !gps_aid_clock(&s, &ms));
	CHECK(gps_aid_keep(n, crc, UTC, 60));
	clock_s = UTC + 3600u;
	run();
	CHECK(parse(cls, sv) == 4 && cls[0] == 0x0B && cls[1] == 8 && sv[1] == 5 && sv[2] == 9 && cls[3] == 0x0B);
	CHECK(out[6 + 55] == 0x23);
	memcpy(&x, out + 6, 8);
	CHECK(x > 48.2336 && x < 48.2337);
	memcpy(&x, out + 6 + 24, 8);
	CHECK(x >= GPS % 604800u && x <= GPS % 604800u + 4u && out[6 + 52] == 2450 % 256 && out[6 + 53] == 2450 / 256);
	CHECK(out[66 + 6 + 48] == b[48]);			// the nearest of satellite 5's two
	CHECK(gps_aid_given() == 2);
	run();
	CHECK(nout == 0);				// once
	// Off and on again, an hour and a half later: again, the ones that hold then
	running = false;
	run();
	CHECK(gps_aid_given() == 0xFF);
	running = true;
	clock_s += 5400u;
	run();
	CHECK(parse(cls, sv) == 4 && sv[1] == 5 && sv[2] == 7 && out[66 + 6 + 48] == b[72 + 48]);
	// Without a clock, or with one that can't be right: the place alone
	for (int i = 0; i < 3; i++) {
		running = false;
		run();
		running = true;
		clock_s = i == 0 ? 0 : i == 1 ? UTC - 86400u : UTC + 3 * 86400u;
		run();
		CHECK(parse(cls, sv) == 1 && cls[0] == 0x0B && out[6 + 55] == 0x21);
		CHECK(gps_aid_given() == 0);
	}
	// Damaged in the flash: not given
	running = false;
	run();
	running = true;
	clock_s = UTC + 3600u;
	flash[AT + 256 + 80] ^= 1;
	run();
	CHECK(parse(cls, sv) == 1);
	// A day's worth over several sectors
	for (int i = 0; i < 384; i++)
		set(b + 72 * i, (uint8_t)(i % 32 + 1), i / 32 * 7200);
	n = load(b, 384 * 72);
	CHECK(gps_aid_keep(n, storage_crc32(0, b, n), UTC, -300));
	clock_s = UTC - 18000u + 20u * 3600u;
	run();
	CHECK(parse(cls, sv) == 34 && gps_aid_given() == 32 && !memcmp(out + 66 + 6 + 48, b + 72 * 320 + 48, 4));
	CHECK(gps_aid_keep(0, 0, UTC, 0));		// only the time
	CHECK(!gps_aid_keep(0, 0, 5, 0));
}

int main(void)
{
	position_init();
	memset(flash, 0, sizeof flash);
	test_last();
	test_aid();
	printf("gpsAidTest: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
