// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// Tools > Marine DSC (docs/spec/dsc.md): the digital calls of marine channel 70, distress alerts among them.
// Receive only, and an app only (docs/spec/apps.md). Not a safety device: it keeps no watch and can miss a call.
#include <string.h>
#include "config.h"
#include "board.h"
#include "hal_time.h"
#include "apps/apps.h"
#include "dsc/dsc.h"
#include "radio/radio.h"
#include "ui/ui_nav.h"
#include "ui/ui_screens.h"
#include "ui/fmt.h"
#include "ui/gfx.h"
#include "ui/i18n.h"

#define CALLS	12u
#define ASK_MS	2000u

typedef struct {
	dsc_msg_t m;
	uint32_t ms;
} call_t;

static dsc_rx_t rx;
static call_t calls[CALLS];		// a ring: the receiver's task writes, the UI copies; seq is odd meanwhile
static volatile uint32_t seq, total;
static bool running;			// the radio task's
static uint32_t asked_ms;
static uint32_t picked;			// 0 the newest
static uint32_t shown;			// total when it was picked: a new call doesn't move the one being read
static bool detail;

static void barrier(void) { __sync_synchronize(); }

// The provider's task
static void on_call(const dsc_msg_t *m, void *ctx)
{
	call_t *c = &calls[total % CALLS];

	(void)ctx;
	seq++;
	barrier();
	c->m = *m;
	c->ms = hal_millis();
	total++;
	barrier();
	seq++;
}

static void on_samples(const int16_t *s, uint16_t n, bool gap, void *ctx)
{
	(void)ctx;
	(void)gap;
	dsc_feed(&rx, s, n);
}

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
	} else if (!running && bb != NULL && bb->rx_wide_start != NULL && bb->rx_wide_rate_hz == DSC_RATE_HZ) {
		dsc_init(&rx, on_call, NULL);
		running = bb->rx_wide_start(on_samples, NULL);
	}
	if (hz != DSC_HZ && now - asked_ms >= ASK_MS) {
		asked_ms = now;
		radio_req_app_rx(DSC_HZ);
	}
}

static bool listening(void) { return running; }

// --- The screen ---

static bool copy(uint32_t back, call_t *c)
{
	uint32_t q, n;

	do {
		q = seq;
		barrier();
		n = total;
		if (back < n && back < CALLS)
			*c = calls[(n - 1u - back) % CALLS];
		barrier();
	} while ((q & 1u) || q != seq);
	return back < n && back < CALLS;
}

static const char *category(const dsc_msg_t *m)
{
	switch (m->category) {
	case DSC_DISTRESS: return m->format == DSC_DISTRESS ? TR(DSC_BODY_DISTRESS, "DISTRESS") : TR(DSC_BODY_RELAY, "Distress relay");
	case DSC_URGENCY: return TR(DSC_BODY_URGENCY, "Urgency");
	case DSC_SAFETY: return m->tc1 == 118u ? TR(DSC_BODY_TEST, "Test") : TR(DSC_BODY_SAFETY, "Safety");
	default: return TR(DSC_BODY_ROUTINE, "Routine");
	}
}

static const char *nature(uint8_t n)
{
	switch (n) {
	case 100: return TR(DSC_BODY_FIRE, "Fire, explosion");
	case 101: return TR(DSC_BODY_FLOODING, "Flooding");
	case 102: return TR(DSC_BODY_COLLISION, "Collision");
	case 103: return TR(DSC_BODY_GROUNDING, "Grounding");
	case 104: return TR(DSC_BODY_CAPSIZING, "Capsizing");
	case 105: return TR(DSC_BODY_SINKING, "Sinking");
	case 106: return TR(DSC_BODY_ADRIFT, "Adrift");
	case 108: return TR(DSC_BODY_ABANDONING, "Abandoning ship");
	case 109: return TR(DSC_BODY_PIRACY, "Piracy");
	case 110: return TR(DSC_BODY_OVERBOARD, "Man overboard");
	case 112: return "EPIRB";
	default: return TR(DSC_BODY_UNDESIGNATED, "Distress, no detail");
	}
}

static uint16_t tint(const dsc_msg_t *m)
{
	return m->category == DSC_DISTRESS || m->category == DSC_URGENCY ? ui_col.tx : ui_col.fg;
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

static void put_to(sbuf_t *b, const dsc_msg_t *m)
{
	if (m->to)
		sb_u32(b, m->to, 9);
	else
		sb_str(b, m->format == DSC_AREA ? TR(DSC_BODY_AREA, "area") : TR(DSC_BODY_ALL, "all"));
}

static void draw_detail(const call_t *c, int y)
{
	char buf[40];
	sbuf_t b;

	y = line(y, category(&c->m), tint(&c->m)) + 2;
	sb_init(&b, buf, sizeof buf);
	sb_str(&b, "MMSI ");
	sb_u32(&b, c->m.from, 9);
	y = line(y, buf, ui_col.fg);
	if (c->m.format != DSC_DISTRESS) {
		sb_init(&b, buf, sizeof buf);
		sb_str(&b, "> ");
		put_to(&b, &c->m);
		y = line(y, buf, ui_col.fg);
	}
	if (c->m.nature)
		y = line(y, nature(c->m.nature), ui_col.tx);
	if (c->m.channel) {
		sb_init(&b, buf, sizeof buf);
		sb_str(&b, TR(DSC_BODY_CHANNEL, "Channel"));
		sb_chr(&b, ' ');
		sb_u32(&b, c->m.channel, 2);
		y = line(y, buf, ui_col.fg);
	}
	if (c->m.lat_e6 != DSC_NO_POS) {
		sb_init(&b, buf, sizeof buf);
		sb_coord(&b, c->m.lat_e6 * 10, 'N', 'S');
		y = line(y, buf, ui_col.dim);
		sb_init(&b, buf, sizeof buf);
		sb_coord(&b, c->m.lon_e6 * 10, 'E', 'W');
		y = line(y, buf, ui_col.dim);
	}
	sb_init(&b, buf, sizeof buf);
	sb_age(&b, hal_millis() - c->ms);
	(void)line(y, buf, ui_col.dim);
}

static void draw(void)
{
	const font_t *f = ui_layout.small;
	int end = ui_layout.hint_y, y, step = 2 * f->h + 2;
	char buf[40], age[12];
	uint32_t rows, first;
	call_t c;
	sbuf_t b;

	gfx_clear(ui_col.bg);
	y = ui_draw_top(ui_view(), &ui_st, TR(DSC_TITLE, "Marine DSC"), "") + 1;
	sb_init(&b, buf, sizeof buf);
	if (radio_app_hz() == 0) {
		sb_str(&b, TR(FMR_BODY_PAUSED, "Paused"));
	} else {
		sb_str(&b, "156.525  ");
		sb_u32(&b, total, 1);
		sb_chr(&b, '/');
		sb_u32(&b, rx.synced, 1);
	}
	gfx_text(f, 0, y, buf, ui_col.dim);
	y += f->h + 2;
	if (picked != 0 || detail) {		// stay on the call being read
		picked += total - shown;
		if (picked >= CALLS)
			picked = CALLS - 1u;
	}
	shown = total;
	if (total == 0) {
		ui_draw_wrapped(f, TR(DSC_BODY_WAITING, "Waiting for calls on channel 70. Not a safety watch"), y, end, ui_col.fg);
	} else if (detail && copy(picked, &c)) {
		draw_detail(&c, y);
	} else {
		rows = (uint32_t)((end - y) / step);
		rows = rows ? rows : 1u;
		first = picked / rows * rows;
		for (uint32_t k = first; k < first + rows && copy(k, &c); k++, y += step) {
			sb_init(&b, age, sizeof age);
			sb_age(&b, hal_millis() - c.ms);
			gfx_text(f, 0, y, category(&c.m), k == picked ? ui_col.rx : tint(&c.m));
			gfx_text(f, gfx_width() - gfx_text_width(f, age), y, age, ui_col.dim);
			sb_init(&b, buf, sizeof buf);
			sb_u32(&b, c.m.from, 9);
			sb_chr(&b, '>');
			put_to(&b, &c.m);
			gfx_text(f, f->w, y + f->h, buf, ui_col.dim);
		}
	}
	ui_draw_bottom(&ui_st, detail ? TR(DSC_HINT_LIST, "OK list") : TR(DSC_HINT, "OK details"));
	ui_draw_banner(&ui_st);
}

static bool key(const input_event_t *ev)
{
	uint32_t n = total < CALLS ? total : CALLS;
	int dir = ev->action == ACT_ENC_STEP ? ev->value : ev->gesture != GESTURE_PRESS ? 0 :
		  ev->action == ACT_NAV_DOWN ? 1 : ev->action == ACT_NAV_UP ? -1 : 0;

	if (dir != 0) {
		if (n)
			picked = dir > 0 ? (picked + 1u) % n : (picked + n - 1u) % n;
		return true;
	}
	if (ev->gesture != GESTURE_PRESS || ev->action != ACT_SELECT)
		return false;
	detail = !detail && n != 0;
	return true;
}

const app_ops_t app_ops __attribute__((section(".app_ops"), used)) = {
	.draw = draw, .key = key, .redraw_ms = 500, .service = service, .release = release, .listening = listening,
};
