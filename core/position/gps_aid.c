// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// Help for the board GPS's first position (gps_aid.h). The writer is the debug link's task; the module is fed from
// storage jobs (housekeeping task), a few satellites each, so nothing waits for its 9600 baud
#include "config.h"
#if CONFIG_GPS_AID
#include <string.h>
#include "board.h"
#include "hal_time.h"
#include "clock/wallclock.h"
#include "position/gps_aid.h"
#include "position/position.h"
#include "storage/storage.h"

#define MAGIC		0x31415047u	// "GPA1"
#define SECTOR		4096u
#define SETS_AT		256u		// the header's page before them, written last
#define GPS_EPOCH	315964800u	// 1980-01-06 in Unix time
#define LEAP_S		18u		// GPS time ahead of UTC, since 2017
#define WEEK_S		604800u
#define SVID_MAX	32u
#define KEPT_S		(27u * 3600u)	// a clock further than this from the orbits' is wrong, or they are old
#define SETTLE_MS	1500u		// from power-up to the module listening
#define PER_JOB		2u

typedef struct {
	uint32_t magic, len, crc;
	uint32_t utc_s;
	int32_t ahead_min;
	uint32_t head_crc;
} head_t;

static struct {
	uint32_t local_s, ms;		// for the clock
	volatile bool clock;
} got;
static struct {
	bool on, done;
	volatile bool busy;		// a job is posted or running
	uint32_t since_ms;
	uint32_t local_s, local_ms;	// the clock when the job was posted, 0 not set
	uint8_t step, n, given;
	uint32_t gps_s, gps_ms;		// GPS time, 0 unknown
	uint16_t set[SVID_MAX];		// which one each satellite gets, + 1
} feed = { .given = 0xFFu };

static uint32_t get32(const uint8_t *p)
{
	return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put32(uint8_t *p, uint32_t v)
{
	for (unsigned i = 0; i < 4u; i++)
		p[i] = (uint8_t)(v >> (8u * i));
}

static const hal_flash_map_t *area(void)
{
	const hal_flash_map_t *m = storage_map();
	return storage_ready() && m != NULL && m->aid_size > SETS_AT ? m : NULL;
}

static bool rd(uint32_t at, void *b, uint32_t n)
{
	const hal_flash_map_t *m = area();
	storage_lock();
	bool ok = m != NULL && at + n <= m->aid_size && board.flash->read(m->aid_addr + at, b, n);
	storage_unlock();
	return ok;
}

static bool total_ok(const hal_flash_map_t *m, uint32_t total)
{
	return total % GPS_AID_SET == 0 && total <= m->aid_size - SETS_AT;
}

bool gps_aid_put(uint16_t total, uint16_t at, const uint8_t *b, uint16_t n)
{
	static uint16_t next;
	const hal_flash_map_t *m = area();

	if (m == NULL || !total_ok(m, total) || n == 0 || (uint32_t)at + n > total || (at != 0 && at != next))
		return false;
	bool ok = true;
	storage_lock();
	// The sectors these bytes reach first are erased before them; the first one takes the header with it
	uint32_t from = SETS_AT + at, end = from + n;
	for (uint32_t s = at == 0 ? 0 : (from + SECTOR - 1u) / SECTOR * SECTOR; ok && s < end; s += SECTOR)
		ok = board.flash->erase(m->aid_addr + s);
	ok = ok && board.flash->write(m->aid_addr + from, b, n);
	storage_unlock();
	next = ok ? (uint16_t)(at + n) : 0;
	return ok;
}

static bool sum_ok(uint32_t len, uint32_t crc)
{
	uint8_t b[GPS_AID_SET];
	uint32_t c = 0;
	for (uint32_t at = 0; at < len; at += sizeof b) {
		if (!rd(SETS_AT + at, b, sizeof b))
			return false;
		c = storage_crc32(c, b, sizeof b);
	}
	return c == crc;
}

bool gps_aid_keep(uint16_t total, uint32_t crc, uint32_t utc_s, int16_t ahead_min)
{
	const hal_flash_map_t *m = area();

	if (m == NULL || !total_ok(m, total) || utc_s < CLOCK_MIN || utc_s >= CLOCK_MAX - 86400u || ahead_min < -720 ||
	    ahead_min > 840)
		return false;
	got.local_s = utc_s + (uint32_t)((int32_t)ahead_min * 60);
	got.ms = hal_millis();
	got.clock = true;
	if (total != 0) {
		if (!sum_ok(total, crc))
			return false;
		head_t h = { MAGIC, total, crc, utc_s, ahead_min, 0 };
		h.head_crc = storage_crc32(0, &h, sizeof h - 4u);
		storage_lock();
		bool ok = board.flash->write(m->aid_addr, &h, sizeof h);
		storage_unlock();
		if (!ok)
			return false;
	}
	feed.since_ms = hal_millis();	// the module takes them now, and again when it is next powered
	feed.step = 0;
	feed.given = 0xFFu;
	feed.done = false;
	return true;
}

bool gps_aid_clock(uint32_t *local_s, uint32_t *ms)
{
	if (!got.clock)
		return false;
	*local_s = got.local_s;
	*ms = got.ms;
	got.clock = false;
	return true;
}

uint8_t gps_aid_given(void) { return feed.given; }

uint32_t gps_aid_away(const uint8_t set[GPS_AID_SET], uint32_t gps_s)
{
	uint32_t toe = (set[48] | (uint32_t)set[49] << 8) * 16u + (set[50] | (uint32_t)set[51] << 8) * WEEK_S;
	return toe > gps_s ? toe - gps_s : gps_s - toe;
}

static uint32_t gps_now(void) { return feed.gps_s + (hal_millis() - feed.gps_ms) / 1000u; }

// A CASIC message: BA CE, length, class, id, payload, the sum of the words from the length on
static bool send(uint8_t cls, uint8_t id, const uint8_t *p, uint8_t n)
{
	uint8_t f[6u + GPS_AID_SET + 4u] = { 0xBA, 0xCE, n, 0, cls, id };
	uint32_t sum = 0;
	memcpy(f + 6, p, n);
	for (unsigned i = 2; i < 6u + n; i += 4u)
		sum += get32(f + i);
	put32(f + 6 + n, sum);
	return board.gps->send(f, 10u + n);
}

// AID-INI: the last position (good to 5 km) and the time (to 2 s), whichever there is
static void send_start(void)
{
	uint8_t p[56] = { 0 };
	position_fix_t f;
	uint8_t flags = 0;
	if (position_place(&f, hal_millis()) != POSITION_SRC_NONE) {
		double d[3] = { f.lat / 1e7, f.lon / 1e7, f.alt_m == POSITION_ALT_NONE ? 0.0 : (double)f.alt_m };
		memcpy(p, d, sizeof d);
		flags = f.alt_m == POSITION_ALT_NONE ? 0x61u : 0x21u;	// valid, in degrees; no height
	}
	if (feed.gps_s != 0) {
		uint32_t s = gps_now();
		double tow = s % WEEK_S;
		memcpy(p + 24, &tow, sizeof tow);
		p[52] = (uint8_t)(s / WEEK_S);
		p[53] = (uint8_t)(s / WEEK_S >> 8);
		flags |= 2u;
	}
	const float acc[2] = { 25e6f, 3.6e17f };	// m2; (2 s of light)2
	memcpy(p + 36, acc, sizeof acc);
	p[55] = flags;
	if (flags != 0)
		(void)send(0x0B, 0x01, p, sizeof p);
}

// The time, when the clock and the orbits agree that it can be right, and which orbits hold at it
static void choose(void)
{
	head_t h;
	uint8_t b[GPS_AID_SET];
	uint16_t near_s[SVID_MAX];

	feed.gps_s = 0;
	feed.n = 0;
	memset(feed.set, 0, sizeof feed.set);
	memset(near_s, 0xFF, sizeof near_s);
	if (feed.local_s == 0 || !rd(0, &h, sizeof h) || h.magic != MAGIC || h.len > area()->aid_size - SETS_AT ||
	    storage_crc32(0, &h, sizeof h - 4u) != h.head_crc)
		return;
	uint32_t utc = feed.local_s - (uint32_t)(h.ahead_min * 60);
	if (utc + 600u < h.utc_s || utc - h.utc_s + 600u > KEPT_S || !sum_ok(h.len, h.crc))
		return;
	feed.gps_s = utc - GPS_EPOCH + LEAP_S;
	feed.gps_ms = feed.local_ms;
	uint32_t now = gps_now();
	for (uint32_t i = 0; i < h.len / GPS_AID_SET && rd(SETS_AT + i * GPS_AID_SET, b, sizeof b); i++) {
		uint8_t sv = (uint8_t)(b[68] - 1u);
		uint32_t d = gps_aid_away(b, now);
		if (sv < SVID_MAX && d <= GPS_AID_HOLDS_S && d < near_s[sv]) {
			near_s[sv] = (uint16_t)d;
			feed.set[sv] = (uint16_t)(i + 1u);
		}
	}
}

// Step 0: the time and the place; then the satellites, PER_JOB at a time; at the end the time again, fresh
static void job(void *ctx)
{
	uint8_t b[GPS_AID_SET];
	uint8_t step = feed.step;

	(void)ctx;
	if (step == 0) {
		choose();
		send_start();
		step = 1;
	} else {
		unsigned sent = 0;
		while (step <= SVID_MAX && sent < PER_JOB) {
			uint16_t i = feed.set[step++ - 1u];
			if (i != 0 && rd(SETS_AT + (i - 1u) * GPS_AID_SET, b, sizeof b) && send(0x08, 0x07, b, sizeof b)) {
				sent++;
				feed.n++;
			}
		}
		if (step > SVID_MAX) {
			if (feed.n != 0)
				send_start();
			feed.given = feed.n;
			feed.done = true;
		}
	}
	feed.step = feed.done ? 0 : step;
	feed.busy = false;
}

void gps_aid_poll(uint32_t now_ms)
{
	if (feed.busy)
		return;
	if (board.gps == NULL || board.gps->send == NULL || !board_has_gps() || !board_gps_running()) {
		feed.on = feed.done = false;
		feed.step = 0;
		feed.given = 0xFFu;
		return;
	}
	if (!feed.on) {
		feed.on = true;
		feed.since_ms = now_ms;
	}
	if (feed.done || (int32_t)(now_ms - feed.since_ms) < (int32_t)SETTLE_MS)
		return;
	if (feed.step == 0) {
		uint32_t s;
		feed.local_s = wallclock_now(now_ms, &s) ? s : 0;
		feed.local_ms = now_ms;
	}
	feed.busy = true;
	if (!storage_job_post(job, NULL))
		feed.busy = false;
}
#endif
