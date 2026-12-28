// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// Tools > 406 beacons (docs/spec/beacon406.md): the distress beacons of ships, aircraft and people, heard direct. Receive
// only, and an app only (docs/spec/apps.md).
#include <string.h>
#include "config.h"
#include "board.h"
#include "hal_time.h"
#include "apps/apps.h"
#include "aprs/aprs_fmt.h"
#include "beacon406/beacon406.h"
#include "position/position.h"
#include "radio/radio.h"
#include "ui/ui_nav.h"
#include "ui/ui_screens.h"
#include "ui/fmt.h"
#include "ui/gfx.h"
#include "ui/i18n.h"

#define BEACONS		8u
#define ASK_MS		2000u

typedef struct {
	b406_msg_t m;			// its last message
	uint32_t ms;
	uint16_t heard;
} beacon_t;

static b406_rx_t rx;
static beacon_t beacon[BEACONS];	// the receiver's task writes, the UI copies: seq is odd meanwhile
static volatile uint32_t seq;
static volatile uint8_t nbeacon;
static uint32_t asked_ms;
static bool running;			// the radio task's
static char picked[16];			// its identity: the list moves under it
static bool detail;
static uint8_t order[BEACONS], at;

static void barrier(void) { __sync_synchronize(); }

// The provider's task
static void on_beacon(const b406_msg_t *m, void *ctx)
{
	uint32_t now = hal_millis();
	unsigned i, old = 0;

	(void)ctx;
	for (i = 0; i < nbeacon && strcmp(beacon[i].m.hex_id, m->hex_id) != 0; i++)
		if (now - beacon[i].ms > now - beacon[old].ms)
			old = i;
	seq++;
	barrier();
	if (i == nbeacon) {
		if (nbeacon < BEACONS)
			nbeacon = (uint8_t)(nbeacon + 1u);
		else
			i = old;
		beacon[i].heard = 0;
	}
	beacon[i].m = *m;
	beacon[i].ms = now;
	beacon[i].heard++;
	barrier();
	seq++;
}

static void on_samples(const int16_t *s, uint16_t n, bool gap, void *ctx)
{
	(void)ctx;
	(void)gap;
	b406_feed(&rx, s, n);
}

// --- The radio task ---

static void release(void)
{
	if (!running)
		return;
	board.baseband->rx_stop();
	running = false;
}

static void service(bool fm_rx)
{
	const hal_baseband_t *bb = board.baseband;
	uint32_t now = hal_millis(), hz = radio_app_hz();

	if (hz == 0 || !fm_rx) {
		release();
	} else if (!running && bb != NULL && bb->rx_wide_start != NULL && bb->rx_wide_rate_hz == B406_RATE_HZ) {
		b406_init(&rx, on_beacon, NULL);
		running = bb->rx_wide_start(on_samples, NULL);
	}
	if (hz != B406_HZ && now - asked_ms >= ASK_MS) {
		asked_ms = now;
		radio_req_app_rx(B406_HZ);
	}
}

static bool listening(void) { return running; }

// --- The screen ---

static void copy(unsigned i, beacon_t *c)
{
	uint32_t q;

	do {
		q = seq;
		barrier();
		*c = beacon[i];
		barrier();
	} while ((q & 1u) || q != seq);
}

// Last heard first
static uint8_t sort(uint32_t now)
{
	uint8_t n = nbeacon;
	uint32_t age[BEACONS];
	beacon_t c;

	at = 0;
	for (unsigned i = 0; i < n; i++) {
		unsigned k;

		copy(i, &c);
		age[i] = now - c.ms;
		for (k = i; k > 0 && age[order[k - 1u]] > age[i]; k--)
			order[k] = order[k - 1u];
		order[k] = (uint8_t)i;
	}
	for (unsigned k = 0; k < n; k++) {
		copy(order[k], &c);
		if (strcmp(c.m.hex_id, picked) == 0)
			at = (uint8_t)k;
	}
	return n;
}

static const char *what(const b406_msg_t *m)
{
	return m->self_test ? TR(B406_BODY_SELF_TEST, "Self-test") : m->test ? TR(DSC_BODY_TEST, "Test") :
	       TR(DSC_BODY_DISTRESS, "DISTRESS");
}

static uint16_t tint(const b406_msg_t *m) { return m->self_test || m->test ? ui_col.fg : ui_col.tx; }

// "EPIRB 224": its kind and its country's number, as in an MMSI
static void put_kind(sbuf_t *b, const b406_msg_t *m)
{
	sb_str(b, m->type[0] ? m->type : "406");
	sb_chr(b, ' ');
	sb_u32(b, m->country, 3);
}

static void put_range(sbuf_t *b, const b406_msg_t *m)
{
	position_fix_t f;

	if (m->lat_e6 != B406_NO_POS && position_place(&f, hal_millis()) != POSITION_SRC_NONE)
		sb_range(b, aprs_distance_m(f.lat, f.lon, m->lat_e6 * 10, m->lon_e6 * 10),
			 aprs_bearing_deg(f.lat, f.lon, m->lat_e6 * 10, m->lon_e6 * 10));
}

static int line(int y, const char *s, uint16_t color)
{
	const font_t *f = ui_layout.small;
	char fit[40];

	if (s[0] == '\0')
		return y;
	gfx_text_fit(f, s, gfx_width(), fit, sizeof fit);
	gfx_text(f, 0, y, fit, color);
	return y + f->h;
}

static void draw_detail(const beacon_t *c, uint32_t now, int y, int end)
{
	char buf[40];
	sbuf_t b;

	y = line(y, what(&c->m), tint(&c->m)) + 2;
	sb_init(&b, buf, sizeof buf);
	put_kind(&b, &c->m);
	y = line(y, buf, ui_col.fg);
	y = line(y, c->m.id, ui_col.fg);
	y = line(y, c->m.hex_id, ui_col.fg);
	if (c->m.lat_e6 != B406_NO_POS) {
		sb_init(&b, buf, sizeof buf);
		sb_coord(&b, c->m.lat_e6 * 10, 'N', 'S');
		y = line(y, buf, ui_col.dim);
		sb_init(&b, buf, sizeof buf);
		sb_coord(&b, c->m.lon_e6 * 10, 'E', 'W');
		y = line(y, buf, ui_col.dim);
	}
	sb_init(&b, buf, sizeof buf);
	put_range(&b, &c->m);
	y = line(y, buf, ui_col.dim);
	sb_init(&b, buf, sizeof buf);
	sb_age(&b, now - c->ms);
	sb_str(&b, " x");
	sb_u32(&b, c->heard, 1);
	y = line(y, buf, ui_col.dim);
	if (!c->m.self_test && !c->m.test)
		ui_draw_wrapped(ui_layout.small, TR(B406_BODY_REAL, "Not a test: tell the rescue services"), y + 2, end, ui_col.tx);
}

static void draw_row(const beacon_t *c, bool sel, uint32_t now, int y)
{
	const font_t *f = ui_layout.small;
	char buf[40], age[12];
	sbuf_t b;

	sb_init(&b, age, sizeof age);
	sb_age(&b, now - c->ms);
	gfx_text(f, 0, y, what(&c->m), sel ? ui_col.rx : tint(&c->m));
	gfx_text(f, gfx_width() - gfx_text_width(f, age), y, age, ui_col.dim);
	sb_init(&b, buf, sizeof buf);
	put_kind(&b, &c->m);
	sb_chr(&b, ' ');
	put_range(&b, &c->m);
	gfx_text(f, f->w, y + f->h, buf, ui_col.dim);
}

static void draw(void)
{
	const font_t *f = ui_layout.small;
	int end = ui_layout.hint_y, y, step = 2 * f->h + 2;
	uint32_t now = hal_millis();
	uint8_t n = sort(now), rows;
	char buf[40];
	beacon_t c;
	sbuf_t b;

	gfx_clear(ui_col.bg);
	y = ui_draw_top(ui_view(), &ui_st, TR(B406_TITLE, "406 beacons"), "") + 1;
	sb_init(&b, buf, sizeof buf);
	if (radio_app_hz() == 0) {
		sb_str(&b, TR(FMR_BODY_PAUSED, "Paused"));
	} else {			// messages read, of the bursts that looked like one
		sb_str(&b, "406.031  ");
		sb_u32(&b, rx.good, 1);
		sb_chr(&b, '/');
		sb_u32(&b, rx.synced, 1);
	}
	gfx_text(f, 0, y, buf, ui_col.dim);
	y += f->h + 2;
	if (n == 0) {
		ui_draw_wrapped(f, TR(B406_BODY_WAITING, "Waiting for beacons: each sends every 50 s. Not a safety watch"), y, end,
				ui_col.fg);
	} else if (detail) {
		copy(order[at], &c);
		draw_detail(&c, now, y, end);
	} else {
		rows = (uint8_t)((end - y) / step);
		rows = rows ? rows : 1u;
		for (unsigned k = at / rows * rows, e = k + rows; k < n && k < e; k++, y += step) {
			copy(order[k], &c);
			draw_row(&c, k == at, now, y);
		}
	}
	ui_draw_bottom(&ui_st, detail ? TR(DSC_HINT_LIST, "OK list") : TR(DSC_HINT, "OK details"));
	ui_draw_banner(&ui_st);
}

static bool key(const input_event_t *ev)
{
	uint8_t n = nbeacon;
	int dir = ev->action == ACT_ENC_STEP ? ev->value : ev->gesture != GESTURE_PRESS ? 0 :
		  ev->action == ACT_NAV_DOWN ? 1 : ev->action == ACT_NAV_UP ? -1 : 0;
	bool select = ev->gesture == GESTURE_PRESS && ev->action == ACT_SELECT;
	beacon_t c;

	if (dir == 0 && !select)
		return false;
	if (n == 0)
		return true;
	n = sort(hal_millis());
	if (dir != 0)
		at = (uint8_t)(dir > 0 ? (at + 1u) % n : (at + n - 1u) % n);
	else
		detail = !detail;
	copy(order[at], &c);
	memcpy(picked, c.m.hex_id, sizeof picked);
	return true;
}

const app_ops_t app_ops __attribute__((section(".app_ops"), used)) = {
	.draw = draw, .key = key, .redraw_ms = 500, .service = service, .release = release, .listening = listening,
};
