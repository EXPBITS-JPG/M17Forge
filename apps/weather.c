// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// Tools > Weather 433 (docs/spec/weather.md): the readings of the weather sensors around, from the receiver's raw
// output (hal_baseband_t.rx_wide_tap). An app only (docs/spec/apps.md).
//
// The raw output hears 13 kHz to each side of its frequency, so the tool waits a minute on each of three, sensors
// sending once a minute at most, or stays on the one the user picks.
#include <string.h>
#include "config.h"
#include "board.h"
#include "hal_time.h"
#include "apps/apps.h"
#include "radio/radio.h"
#include "weather/weather.h"
#include "ui/ui_nav.h"
#include "ui/ui_screens.h"
#include "ui/fmt.h"
#include "ui/gfx.h"
#include "ui/i18n.h"

#define STATIONS	12u
#define DWELL_MS	62000u
#define ASK_MS		2000u		// a channel busy or a key-up: asked for again this often

static const uint32_t spots[] = { 433912500u, 433937500u, 433887500u };	// a carrier on one itself is not heard
#define SPOTS		(sizeof spots / sizeof spots[0])

typedef struct {
	wx_report_t r;
	uint32_t ms;
	uint16_t heard;
} station_t;

static wx_rx_t rx;
static station_t st[STATIONS];		// the receiver's task writes, the UI reads: seq is odd meanwhile
static volatile uint32_t seq;
static volatile uint8_t nst;
static bool running;			// the radio task's
static volatile uint32_t busy_us, span_us;	// the receiver's work, over about a second
static uint32_t since_us, work_us;
static uint8_t spot, fixed = SPOTS;	// SPOTS: around them all
static uint32_t spot_ms, asked_ms;
static uint8_t top;

static void barrier(void) { __sync_synchronize(); }

// The provider's task
static void on_report(const wx_report_t *r, void *ctx)
{
	uint32_t now = hal_millis();
	unsigned i, old = 0;

	(void)ctx;
	for (i = 0; i < nst; i++) {
		if (st[i].r.kind == r->kind && st[i].r.id == r->id && st[i].r.channel == r->channel &&
		    (st[i].r.wind_dms == WX_NONE) == (r->wind_dms == WX_NONE))
			break;
		if (now - st[i].ms > now - st[old].ms)
			old = i;
	}
	seq++;
	barrier();
	if (i == nst) {
		if (nst < STATIONS)
			nst = (uint8_t)(nst + 1u);
		else
			i = old;		// the one silent the longest
		st[i].heard = 0;
	} else if (now - st[i].ms < 3000u) {
		st[i].heard--;			// the same burst, another filter or repeat
	}
	st[i].r = *r;
	st[i].ms = now;
	st[i].heard++;
	barrier();
	seq++;
}

static void on_samples(const int16_t *s, uint16_t n, bool gap, void *ctx)
{
	uint32_t t = hal_micros();

	(void)ctx;
	wx_feed(&rx, s, n, gap);
	work_us += hal_micros() - t;
	if (t - since_us > 1000000u) {
		busy_us = work_us;
		span_us = t - since_us;
		work_us = 0;
		since_us = t;
	}
}

// --- The radio task ---

static void release(void)
{
	const hal_baseband_t *bb = board.baseband;

	if (!running)
		return;
	bb->rx_stop();
	(void)bb->rx_wide_tap(HAL_WIDE_FM);
	running = false;
}

static void service(bool fm_rx)
{
	const hal_baseband_t *bb = board.baseband;
	uint32_t now = hal_millis(), hz = radio_app_hz();

	if (hz == 0 || !fm_rx)
		release();
	else if (!running && bb != NULL && bb->rx_wide_tap != NULL && bb->rx_wide_start != NULL &&
		 bb->rx_wide_rate_hz == WX_RATE_HZ) {
		wx_init(&rx, on_report, NULL);
		(void)bb->rx_wide_tap(HAL_WIDE_IF);
		running = bb->rx_wide_start(on_samples, NULL);
		if (!running)
			(void)bb->rx_wide_tap(HAL_WIDE_FM);
	}
	if (fixed < SPOTS) {
		spot = fixed;
	} else if (hz != 0 && now - spot_ms >= DWELL_MS) {
		spot = (uint8_t)((spot + 1u) % SPOTS);
	}
	if (hz != spots[spot] && now - asked_ms >= (hz != 0 ? 200u : ASK_MS)) {
		asked_ms = now;
		spot_ms = now;
		radio_req_app_rx(spots[spot]);
	}
}

static bool listening(void) { return running; }

// --- The screen ---

static void tenths(sbuf_t *b, int v)
{
	if (v < 0) {
		sb_chr(b, '-');
		v = -v;
	}
	sb_u32(b, (uint32_t)v / 10u, 1);
	sb_chr(b, '.');
	sb_u32(b, (uint32_t)v % 10u, 1);
}

static void draw_station(const station_t *s, uint32_t now, int y)
{
	const font_t *f = ui_layout.small;
	const wx_report_t *r = &s->r;
	char buf[40], age[12];
	sbuf_t b;
	uint32_t sec = (now - s->ms) / 1000u;

	sb_init(&b, buf, sizeof buf);
	sb_str(&b, wx_name(r->kind));
	if (r->channel) {
		sb_str(&b, " ch");
		sb_u32(&b, r->channel, 1);
	}
	if (r->battery_low)
		sb_str(&b, " BAT");
	gfx_text(f, 0, y, buf, r->battery_low ? ui_col.warn : ui_col.dim);
	sb_init(&b, age, sizeof age);
	sb_u32(&b, sec < 100u ? sec : sec / 60u, 1);
	sb_chr(&b, sec < 100u ? 's' : 'm');
	gfx_text(f, gfx_width() - gfx_text_width(f, age), y, age, ui_col.dim);
	sb_init(&b, buf, sizeof buf);
	if (r->temp_dc != WX_NONE) {
		tenths(&b, r->temp_dc);
		sb_str(&b, "C ");
	}
	if (r->humidity != WX_NONE) {
		sb_u32(&b, (uint32_t)r->humidity, 1);
		sb_str(&b, "% ");
	}
	if (r->wind_dms != WX_NONE) {
		tenths(&b, r->wind_dms * 36 / 10);
		sb_str(&b, "km/h ");
	}
	if (r->rain_dmm >= 0) {
		tenths(&b, (int)r->rain_dmm);
		sb_str(&b, "mm ");
	}
	if (r->hpa != WX_NONE) {
		sb_u32(&b, (uint32_t)r->hpa, 1);
		sb_str(&b, "hPa");
	}
	gfx_text(f, f->w, y + f->h, buf, sec < 200u ? ui_col.fg : ui_col.dim);
}

static void draw(void)
{
	const font_t *f = ui_layout.small;
	int end = ui_layout.hint_y, y;
	uint32_t now = hal_millis(), hz = radio_app_hz();
	uint8_t n = nst;
	char buf[24];
	sbuf_t b;

	gfx_clear(ui_col.bg);
	y = ui_draw_top(ui_view(), &ui_st, TR(WX_TITLE, "Weather 433"), "") + 1;
	sb_init(&b, buf, sizeof buf);
	sb_freq(&b, spots[spot]);
	int x = gfx_text(f, 0, y, buf, ui_col.dim) + f->w;
	if (hz == 0) {
		gfx_text(f, x, y, TR(FMR_BODY_PAUSED, "Paused"), ui_col.warn);
	} else {
		sb_init(&b, buf, sizeof buf);
		if (fixed == SPOTS) {
			sb_str(&b, TR(VALUE_AUTO, "Auto"));
			sb_chr(&b, ' ');
		}
		sb_u32(&b, span_us >= 100u ? busy_us / (span_us / 100u) : 0, 1);
		sb_chr(&b, '%');
		gfx_text(f, x, y, buf, ui_col.dim);
	}
	y += f->h + 2;
	if (n == 0)
		ui_draw_wrapped(f, TR(WX_BODY_WAITING, "Waiting for sensors: most send once a minute"), y, end, ui_col.fg);
	if (top >= n)
		top = 0;
	for (unsigned i = top; i < n && y + 2 * f->h <= end; i++, y += 2 * f->h + 2) {
		station_t s;
		uint32_t q;

		do {
			q = seq;
			barrier();
			s = st[i];
			barrier();
		} while ((q & 1u) || q != seq);
		draw_station(&s, now, y);
	}
	ui_draw_bottom(&ui_st, TR(WX_HINT, "OK frequency"));
	ui_draw_banner(&ui_st);
}

static bool key(const input_event_t *ev)
{
	int dir = ev->action == ACT_ENC_STEP ? ev->value : ev->gesture != GESTURE_PRESS ? 0 :
		  ev->action == ACT_NAV_DOWN ? 1 : ev->action == ACT_NAV_UP ? -1 : 0;

	if (dir > 0 && top + 1u < nst)
		top++;
	else if (dir < 0 && top > 0)
		top--;
	if (dir != 0)
		return true;
	if (ev->action != ACT_SELECT || ev->gesture != GESTURE_PRESS)
		return false;
	fixed = (uint8_t)((fixed + 1u) % (SPOTS + 1u));
	return true;
}

const app_ops_t app_ops __attribute__((section(".app_ops"), used)) = {
	.draw = draw, .key = key, .redraw_ms = 500, .service = service, .release = release, .listening = listening,
};
