// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// Tools > Aircraft ACARS (docs/spec/acars.md): the text messages airliners and the ground send each other in the air
// band. Receive only, and an app only (docs/spec/apps.md).
#include <string.h>
#include "config.h"
#include "board.h"
#include "hal_time.h"
#include "acars/acars.h"
#include "apps/apps.h"
#include "radio/radio.h"
#include "ui/ui_nav.h"
#include "ui/ui_screens.h"
#include "ui/fmt.h"
#include "ui/gfx.h"
#include "ui/i18n.h"

#define KEEP	16u
#define ASK_MS	2000u

typedef struct {
	acars_msg_t m;
	uint32_t ms;
	uint8_t chan;
} entry_t;

// Europe's channels, the busiest first, then North America's and the world's
static const uint32_t channels[] = { 131725000u, 131525000u, 131825000u, 131550000u, 131450000u, 130025000u, 136900000u };
#define CHANNELS	(sizeof channels / sizeof channels[0])

static acars_rx_t rx;
static entry_t kept[KEEP];		// a ring: the receiver's task writes, the UI copies; seq is odd meanwhile
static volatile uint32_t seq, total;
static volatile uint32_t busy_us, span_us;
static uint32_t since_us, work_us;
static bool running;			// the radio task's
static volatile uint8_t chan;
static uint32_t asked_ms;
static uint32_t picked, shown;		// 0 the newest; total when it was picked
static bool detail;
static uint8_t page;

static void barrier(void) { __sync_synchronize(); }

// The provider's task
static void on_message(const acars_msg_t *m, void *ctx)
{
	entry_t *e = &kept[total % KEEP];

	(void)ctx;
	seq++;
	barrier();
	e->m = *m;
	e->ms = hal_millis();
	e->chan = chan;
	total++;
	barrier();
	seq++;
}

static void on_samples(const int16_t *s, uint16_t n, bool gap, void *ctx)
{
	uint32_t t = hal_micros();

	(void)ctx;
	(void)gap;
	acars_feed(&rx, s, n);
	work_us += hal_micros() - t;
	if (t - since_us > 1000000u) {
		busy_us = work_us;
		span_us = t - since_us;
		work_us = 0;
		since_us = t;
	}
}

static void release(void)
{
	if (!running)
		return;
	board.baseband->rx_stop();
	(void)board.baseband->rx_wide_tap(HAL_WIDE_FM);
	running = false;
}

static void service(bool fm_rx)
{
	const hal_baseband_t *bb = board.baseband;
	uint32_t now = hal_millis(), hz = radio_app_hz(), want = channels[chan];

	if (hz == 0 || !fm_rx) {
		release();
	} else if (!running && bb != NULL && bb->rx_wide_tap != NULL && bb->rx_wide_start != NULL &&
		   bb->rx_wide_rate_hz == ACARS_RATE_HZ) {
		acars_init(&rx, on_message, NULL);
		(void)bb->rx_wide_tap(HAL_WIDE_AM);
		running = bb->rx_wide_start(on_samples, NULL);
		if (!running)
			(void)bb->rx_wide_tap(HAL_WIDE_FM);
	}
	if (hz != want && now - asked_ms >= (hz != 0 ? 200u : ASK_MS)) {
		asked_ms = now;
		radio_req_app_rx(want);
	}
}

static bool listening(void) { return running; }

// --- The screen ---

static bool copy(uint32_t back, entry_t *e)
{
	uint32_t q, n;

	do {
		q = seq;
		barrier();
		n = total;
		if (back < n && back < KEEP)
			*e = kept[(n - 1u - back) % KEEP];
		barrier();
	} while ((q & 1u) || q != seq);
	return back < n && back < KEEP;
}

static void draw_row(const entry_t *e, bool sel, int y)
{
	const font_t *f = ui_layout.small;
	char buf[48], fit[40], age[12];
	sbuf_t b;

	sb_init(&b, age, sizeof age);
	sb_age(&b, hal_millis() - e->ms);
	int aw = gfx_text_width(f, age);

	sb_init(&b, buf, sizeof buf);
	sb_str(&b, e->m.reg);
	sb_chr(&b, ' ');
	sb_str(&b, e->m.flight);
	gfx_text_fit(f, buf, gfx_width() - aw - f->w, fit, sizeof fit);
	gfx_text(f, 0, y, fit, sel ? ui_col.rx : ui_col.fg);
	gfx_text(f, gfx_width() - aw, y, age, ui_col.dim);
	sb_init(&b, buf, sizeof buf);
	sb_str(&b, e->m.label);
	sb_chr(&b, ' ');
	sb_str(&b, e->m.text);
	gfx_text_fit(f, buf, gfx_width() - f->w, fit, sizeof fit);
	gfx_text(f, f->w, y + f->h, fit, ui_col.dim);
}

// The text cut at the edge, not at words: its columns mean something
static void draw_detail(const entry_t *e, int y, int end)
{
	const font_t *f = ui_layout.small;
	unsigned cols = (unsigned)(gfx_width() / f->w), rows, len = (unsigned)strlen(e->m.text), at;
	char buf[48];
	sbuf_t b;

	sb_init(&b, buf, sizeof buf);
	sb_str(&b, e->m.reg);
	sb_chr(&b, ' ');
	sb_str(&b, e->m.flight);
	gfx_text(f, 0, y, buf, ui_col.rx);
	y += f->h;
	sb_init(&b, buf, sizeof buf);
	sb_str(&b, e->m.label);
	sb_chr(&b, ' ');
	sb_freq(&b, channels[e->chan]);
	sb_chr(&b, ' ');
	sb_age(&b, hal_millis() - e->ms);
	gfx_text(f, 0, y, buf, ui_col.dim);
	y += f->h + 2;
	if (cols >= sizeof buf)
		cols = sizeof buf - 1u;
	rows = (unsigned)((end - y) / f->h);
	if (rows == 0 || len == 0)
		return;
	if ((unsigned)page * rows * cols >= len)
		page = 0;
	at = (unsigned)page * rows * cols;
	for (; at < len && y + f->h <= end; at += cols, y += f->h) {
		unsigned n = len - at < cols ? len - at : cols;

		memcpy(buf, e->m.text + at, n);
		buf[n] = '\0';
		gfx_text(f, 0, y, buf, ui_col.fg);
	}
}

static void draw(void)
{
	const font_t *f = ui_layout.small;
	int end = ui_layout.hint_y, y, step = 2 * f->h + 2;
	uint32_t rows, first;
	char buf[40];
	entry_t e;
	sbuf_t b;

	gfx_clear(ui_col.bg);
	y = ui_draw_top(ui_view(), &ui_st, TR(ACARS_TITLE, "Aircraft ACARS"), "") + 1;
	sb_init(&b, buf, sizeof buf);
	sb_freq(&b, channels[chan]);
	sb_chr(&b, ' ');
	if (radio_app_hz() == 0) {
		sb_str(&b, TR(FMR_BODY_PAUSED, "Paused"));
	} else {
		sb_u32(&b, total, 1);
		sb_chr(&b, '/');
		sb_u32(&b, rx.synced, 1);
		sb_chr(&b, ' ');
		sb_u32(&b, span_us >= 100u ? busy_us / (span_us / 100u) : 0, 1);
		sb_chr(&b, '%');
	}
	gfx_text(f, 0, y, buf, ui_col.dim);
	y += f->h + 2;
	if (picked != 0 || detail) {		// stay on the message being read
		picked += total - shown;
		if (picked >= KEEP)
			picked = KEEP - 1u;
	}
	shown = total;
	if (total == 0) {
		ui_draw_wrapped(f, TR(ACARS_BODY_WAITING, "Waiting for messages. # changes the channel"), y, end, ui_col.fg);
	} else if (detail && copy(picked, &e)) {
		draw_detail(&e, y, end);
	} else {
		rows = (uint32_t)((end - y) / step);
		rows = rows ? rows : 1u;
		first = picked / rows * rows;
		for (uint32_t k = first; k < first + rows && copy(k, &e); k++, y += step)
			draw_row(&e, k == picked, y);
	}
	ui_draw_bottom(&ui_st, detail ? TR(ACARS_HINT_TEXT, "OK list  # more") : TR(ACARS_HINT, "OK text  # channel"));
	ui_draw_banner(&ui_st);
}

static bool key(const input_event_t *ev)
{
	uint32_t n = total < KEEP ? total : KEEP;
	int dir = ev->action == ACT_ENC_STEP ? ev->value : ev->gesture != GESTURE_PRESS ? 0 :
		  ev->action == ACT_NAV_DOWN ? 1 : ev->action == ACT_NAV_UP ? -1 : 0;

	if (dir != 0) {
		if (n)
			picked = dir > 0 ? (picked + 1u) % n : (picked + n - 1u) % n;
		page = 0;
		return true;
	}
	if (ev->gesture != GESTURE_PRESS)
		return false;
	if (ev->action == ACT_SELECT) {
		detail = !detail && n != 0;
		page = 0;
		return true;
	}
	if (ev->action == ACT_CONTEXT) {
		if (detail)
			page++;
		else
			chan = (uint8_t)((chan + 1u) % CHANNELS);
		return true;
	}
	return false;
}

const app_ops_t app_ops __attribute__((section(".app_ops"), used)) = {
	.draw = draw, .key = key, .redraw_ms = 500, .service = service, .release = release, .listening = listening,
};
