// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// Tools > Ships AIS (docs/spec/data9600.md): the ships around, from their AIS transmissions on the two marine channels.
// Receive only, and an app only (docs/spec/apps.md). The list goes nearest first once both positions are known.
#include <string.h>
#include "config.h"
#include "board.h"
#include "hal_time.h"
#include "ais/ais.h"
#include "apps/apps.h"
#include "aprs/aprs_fmt.h"
#include "data9600/fsk9600.h"
#include "position/position.h"
#include "qr/qr.h"
#include "radio/radio.h"
#include "ui/ui_nav.h"
#include "ui/ui_screens.h"
#include "ui/fmt.h"
#include "ui/gfx.h"
#include "ui/i18n.h"

#define SHIPS		40u
#define DWELL_MS	31000u		// ships use both channels in turn
#define ASK_MS		2000u

typedef struct {
	ais_msg_t m;			// all it has said, joined
	uint32_t ms;			// last heard
	uint16_t heard;
} ship_t;

static fsk9600_t rx;
static ship_t ship[SHIPS];		// the receiver's task writes, the UI copies: seq is odd meanwhile
static volatile uint32_t seq;
static volatile uint8_t nship;
static volatile uint32_t frames, busy_us, span_us;
static uint32_t since_us, work_us;
static bool running;			// the radio task's
static uint8_t chan;			// 0 A, 1 B
static uint8_t fixed = 2;		// 2: both in turn
static uint32_t chan_ms, asked_ms;
static uint8_t at;			// the ship picked, in the order shown
static bool detail, code;		// code: its place as a QR code, for a phone's map
static uint8_t order[SHIPS];
static uint32_t dist[SHIPS];		// meters, UINT32_MAX unknown
static uint16_t bear[SHIPS];
static uint32_t picked;			// its MMSI: the list moves under it

static void barrier(void) { __sync_synchronize(); }

// The provider's task
static void on_frame(const uint8_t *f, size_t n, void *ctx)
{
	uint32_t now = hal_millis();
	unsigned i, old = 0;
	ais_msg_t m;

	(void)ctx;
	if (!ais_parse(f, n, &m))
		return;
	frames++;
	for (i = 0; i < nship && ship[i].m.mmsi != m.mmsi; i++)
		if (now - ship[i].ms > now - ship[old].ms)
			old = i;
	seq++;
	barrier();
	if (i == nship) {
		if (nship < SHIPS)
			nship = (uint8_t)(nship + 1u);
		else
			i = old;
		memset(&ship[i], 0, sizeof ship[i]);
		ship[i].m.speed_x10 = AIS_SPEED_NONE;
		ship[i].m.course_x10 = AIS_COURSE_NONE;
	}
	ais_msg_t *s = &ship[i].m;
	s->mmsi = m.mmsi;
	s->type = m.type;
	s->have |= m.have;
	if (m.have & AIS_HAVE_POS) {
		s->lat_e6 = m.lat_e6;
		s->lon_e6 = m.lon_e6;
	}
	if (m.have & AIS_HAVE_MOTION) {
		s->speed_x10 = m.speed_x10;
		s->course_x10 = m.course_x10;
	}
	if (m.have & AIS_HAVE_NAME)
		memcpy(s->name, m.name, sizeof s->name);
	if (m.have & AIS_HAVE_CALL)
		memcpy(s->call, m.call, sizeof s->call);
	if (m.have & AIS_HAVE_DEST)
		memcpy(s->dest, m.dest, sizeof s->dest);
	if (m.have & AIS_HAVE_TYPE)
		s->ship_type = m.ship_type;
	ship[i].ms = now;
	ship[i].heard++;
	barrier();
	seq++;
}

static void on_samples(const int16_t *s, uint16_t n, bool gap, void *ctx)
{
	uint32_t t = hal_micros();

	(void)ctx;
	(void)gap;
	fsk9600_rx(&rx, s, n);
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
	if (!running)
		return;
	board.baseband->rx_stop();
	running = false;
}

static void service(bool fm_rx)
{
	static const uint32_t freq[2] = { AIS_CH_A_HZ, AIS_CH_B_HZ };
	const hal_baseband_t *bb = board.baseband;
	uint32_t now = hal_millis(), hz = radio_app_hz();

	if (hz == 0 || !fm_rx)
		release();
	else if (!running && bb != NULL && bb->rx_wide_start != NULL &&
		 fsk9600_init(&rx, FSK9600_AIS, bb->rx_wide_rate_hz, on_frame, NULL))
		running = bb->rx_wide_start(on_samples, NULL);
	if (fixed < 2u)
		chan = fixed;
	else if (hz != 0 && now - chan_ms >= DWELL_MS)
		chan ^= 1u;
	if (hz != freq[chan] && now - asked_ms >= (hz != 0 ? 200u : ASK_MS)) {
		asked_ms = chan_ms = now;
		radio_req_app_rx(freq[chan]);
	}
}

static bool listening(void) { return running; }

// --- The screen ---

static void copy(unsigned i, ship_t *s)
{
	uint32_t q;

	do {
		q = seq;
		barrier();
		*s = ship[i];
		barrier();
	} while ((q & 1u) || q != seq);
}

// Nearest first, then the ones without a distance, last heard first
static uint8_t sort(uint32_t now)
{
	position_fix_t f;
	bool here = position_place(&f, now) != POSITION_SRC_NONE;
	uint8_t n = nship;

	for (unsigned i = 0; i < n; i++) {
		ship_t s;
		unsigned k;

		copy(i, &s);
		dist[i] = UINT32_MAX;
		if (here && (s.m.have & AIS_HAVE_POS)) {
			dist[i] = aprs_distance_m(f.lat, f.lon, s.m.lat_e6 * 10, s.m.lon_e6 * 10);
			bear[i] = aprs_bearing_deg(f.lat, f.lon, s.m.lat_e6 * 10, s.m.lon_e6 * 10);
		}
		for (k = i; k > 0; k--) {
			unsigned o = order[k - 1u];

			if (dist[o] < dist[i] || (dist[o] == dist[i] && now - ship[o].ms <= now - s.ms))
				break;
			order[k] = (uint8_t)o;
		}
		order[k] = (uint8_t)i;
	}
	for (unsigned k = 0; k < n; k++)
		if (ship[order[k]].m.mmsi == picked)
			at = (uint8_t)k;
	if (at >= n)
		at = n ? (uint8_t)(n - 1u) : 0;
	return n;
}

static void put_name(sbuf_t *b, const ship_t *s)
{
	if (s->m.name[0])
		sb_str(b, s->m.name);
	else
		sb_u32(b, s->m.mmsi, 9);
}

static void put_motion(sbuf_t *b, const ship_t *s)
{
	if (s->m.speed_x10 != AIS_SPEED_NONE && (s->m.have & AIS_HAVE_MOTION)) {
		sb_u32(b, s->m.speed_x10 / 10u, 1);
		sb_chr(b, '.');
		sb_u32(b, s->m.speed_x10 % 10u, 1);
		sb_str(b, "kn ");
		if (s->m.course_x10 < AIS_COURSE_NONE && s->m.speed_x10 >= 5u) {
			sb_u32(b, s->m.course_x10 / 10u, 3);
			sb_chr(b, ' ');
		}
	}
}

static void put_age(char out[8], uint32_t sec)
{
	sbuf_t b;

	sb_init(&b, out, 8);
	sb_u32(&b, sec < 100u ? sec : sec / 60u, 1);
	sb_chr(&b, sec < 100u ? 's' : 'm');
}

static void draw_row(unsigned i, bool sel, uint32_t now, int y)
{
	const font_t *f = ui_layout.small;
	char buf[40], age[8], fit[40];
	ship_t s;
	sbuf_t b;

	copy(i, &s);
	put_age(age, (now - s.ms) / 1000u);
	int aw = gfx_text_width(f, age);

	sb_init(&b, buf, sizeof buf);
	put_name(&b, &s);
	gfx_text_fit(f, buf, gfx_width() - aw - f->w, fit, sizeof fit);
	gfx_text(f, 0, y, fit, sel ? ui_col.rx : ui_col.fg);
	gfx_text(f, gfx_width() - aw, y, age, ui_col.dim);
	sb_init(&b, buf, sizeof buf);
	put_motion(&b, &s);
	if (dist[i] != UINT32_MAX)
		sb_range(&b, dist[i], bear[i]);
	gfx_text(f, f->w, y + f->h, buf, ui_col.dim);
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

static void draw_detail(unsigned i, uint32_t now, int y)
{
	char buf[40], age[8];
	ship_t s;
	sbuf_t b;

	copy(i, &s);
	sb_init(&b, buf, sizeof buf);
	put_name(&b, &s);
	y = line(y, buf, ui_col.rx) + 2;
	sb_init(&b, buf, sizeof buf);
	sb_str(&b, "MMSI ");
	sb_u32(&b, s.m.mmsi, 9);
	y = line(y, buf, ui_col.fg);
	y = line(y, s.m.call, ui_col.fg);
	sb_init(&b, buf, sizeof buf);
	if (s.m.dest[0]) {
		sb_str(&b, "> ");
		sb_str(&b, s.m.dest);
	}
	y = line(y, buf, ui_col.fg);
	sb_init(&b, buf, sizeof buf);
	put_motion(&b, &s);
	y = line(y, buf, ui_col.fg);
	if (s.m.have & AIS_HAVE_POS) {
		sb_init(&b, buf, sizeof buf);
		sb_coord(&b, s.m.lat_e6 * 10, 'N', 'S');
		y = line(y, buf, ui_col.dim);
		sb_init(&b, buf, sizeof buf);
		sb_coord(&b, s.m.lon_e6 * 10, 'E', 'W');
		y = line(y, buf, ui_col.dim);
	}
	sb_init(&b, buf, sizeof buf);
	if (dist[i] != UINT32_MAX) {
		sb_range(&b, dist[i], bear[i]);
		sb_str(&b, "  ");
	}
	put_age(age, (now - s.ms) / 1000u);
	sb_str(&b, age);
	sb_str(&b, " x");
	sb_u32(&b, s.heard, 1);
	(void)line(y, buf, ui_col.dim);
}

// Five decimals: a meter
static void put_deg(sbuf_t *b, int32_t e6)
{
	uint32_t v = ((uint32_t)(e6 < 0 ? -e6 : e6) + 5u) / 10u;

	if (e6 < 0)
		sb_chr(b, '-');
	sb_u32(b, v / 100000u, 1);
	sb_chr(b, '.');
	sb_u32(b, v % 100000u, 5);
}

// False: no position, or no room on this screen
static bool draw_code(unsigned i, int y, int end)
{
	static qr_t q;
	char link[QR_TEXT + 1u];
	ship_t s;
	sbuf_t b;
	int room = end - y < gfx_width() ? end - y : gfx_width(), px = room / (int)(QR_SIDE + 8u), x;

	copy(i, &s);
	if (!(s.m.have & AIS_HAVE_POS) || px < 1)
		return false;
	sb_init(&b, link, sizeof link);
	sb_str(&b, "https://maps.google.com/?q=");
	put_deg(&b, s.m.lat_e6);
	sb_chr(&b, ',');
	put_deg(&b, s.m.lon_e6);
	if (!qr_make(&q, link))
		return false;
	room = px * (int)(QR_SIDE + 8u);
	x = (gfx_width() - room) / 2;
	y += (end - y - room) / 2;
	gfx_fill(x, y, room, room, 0xFFFFu);		// dark on light, whatever the theme: phones want it so
	x += 4 * px;
	y += 4 * px;
	for (unsigned r = 0; r < QR_SIDE; r++)
		for (unsigned c = 0, n; c < QR_SIDE; c += n) {
			for (n = 1; c + n < QR_SIDE && qr_dark(&q, c + n, r) == qr_dark(&q, c, r); n++) { }
			if (qr_dark(&q, c, r))
				gfx_fill(x + (int)c * px, y + (int)r * px, (int)n * px, px, 0);
		}
	return true;
}

static void draw(void)
{
	const font_t *f = ui_layout.small;
	int end = ui_layout.hint_y, y;
	uint32_t now = hal_millis();
	uint8_t n = sort(now), rows;
	char buf[40];
	sbuf_t b;

	gfx_clear(ui_col.bg);
	y = ui_draw_top(ui_view(), &ui_st, TR(AIS_TITLE, "Ships AIS"), "") + 1;
	sb_init(&b, buf, sizeof buf);
	sb_str(&b, chan ? "162.025 B " : "161.975 A ");
	if (radio_app_hz() == 0) {
		sb_str(&b, TR(FMR_BODY_PAUSED, "Paused"));
	} else {
		sb_u32(&b, n, 1);
		sb_chr(&b, '/');
		sb_u32(&b, frames, 1);
		sb_chr(&b, ' ');
		sb_u32(&b, span_us >= 100u ? busy_us / (span_us / 100u) : 0, 1);
		sb_chr(&b, '%');
	}
	gfx_text(f, 0, y, buf, ui_col.dim);
	y += f->h + 2;
	if (n == 0) {
		ui_draw_wrapped(f, TR(AIS_BODY_WAITING, "Waiting for ships: near the sea, with a clear view of it"), y, end, ui_col.fg);
	} else if (detail && code && draw_code(order[at], y, end)) {
		// drawn
	} else if (detail) {
		draw_detail(order[at], now, y);
	} else {
		rows = (uint8_t)((end - y) / (2 * f->h + 2));
		if (rows == 0)
			rows = 1;
		for (unsigned k = at / rows * rows, e = k + rows; k < n && k < e; k++, y += 2 * f->h + 2)
			draw_row(order[k], k == at, now, y);
	}
	ui_draw_bottom(&ui_st, detail ? TR(AIS_HINT_DETAIL, "OK list  # map code") : TR(AIS_HINT, "OK details  # channel"));
	ui_draw_banner(&ui_st);
}

static bool key(const input_event_t *ev)
{
	uint8_t n = nship;
	int dir = ev->action == ACT_ENC_STEP ? ev->value : ev->gesture != GESTURE_PRESS ? 0 :
		  ev->action == ACT_NAV_DOWN ? 1 : ev->action == ACT_NAV_UP ? -1 : 0;

	if (dir != 0) {
		if (n) {
			at = (uint8_t)(dir > 0 ? (at + 1u) % n : (at + n - 1u) % n);
			picked = ship[order[at]].m.mmsi;
		}
		return true;
	}
	if (ev->gesture != GESTURE_PRESS)
		return false;
	if (ev->action == ACT_SELECT) {
		detail = !detail && n != 0;
		code = false;
		if (detail)
			picked = ship[order[at]].m.mmsi;
		return true;
	}
	if (ev->action == ACT_CONTEXT) {
		if (detail)
			code = !code;
		else
			fixed = (uint8_t)((fixed + 1u) % 3u);
		return true;
	}
	return false;
}

const app_ops_t app_ops __attribute__((section(".app_ops"), used)) = {
	.draw = draw, .key = key, .redraw_ms = 500, .service = service, .release = release, .listening = listening,
};
