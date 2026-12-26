// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// Tools > FT8 (docs/spec/ft8.md): the messages of every 15 second slot. Receive only, and an app only
// (docs/spec/apps.md): the slot's sound fills the memory the codec's code leaves.
#pragma GCC optimize("Os")	// the receiver is core/ft8
#include <stddef.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "config.h"
#include "board.h"
#include "hal_time.h"
#include "ft8/ft8.h"
#include "apps/app_store.h"
#include "apps/apps.h"
#include "aprs/aprs_fmt.h"
#include "clock/calendar.h"
#include "clock/wallclock.h"
#include "position/position.h"
#include "radio/on_stack.h"
#include "radio/radio.h"
#include "storage/storage.h"
#include "ui/ui_nav.h"
#include "ui/ui_screens.h"
#include "ui/fmt.h"
#include "ui/gfx.h"
#include "ui/i18n.h"

#define ASK_MS		2000u
#define IF_HZ		6000u
#define KEEP		24u
#define SLOT_MS		15000u
#define READY_MS	(FT8_READY * 1000u / FT8_RATE_HZ)
#define STACK		1536u
#define NO_CLOCK	0xFFFFFFFFu

typedef struct {
	ft8_msg_t m;
	uint32_t ms;
} entry_t;

static const uint32_t dials[] = {
	28074000u, 50313000u, 50323000u, 144174000u, 432174000u, 18100000u, 21074000u, 24915000u,
};
#define DIALS	(sizeof dials / sizeof dials[0])

static ft8_t rx;
static uint64_t stack[STACK / 8u];
static entry_t kept[KEEP];		// a ring: the worker writes, the UI copies; seq is odd meanwhile
static volatile uint32_t seq, total;
static volatile uint8_t band;
static volatile uint32_t phase = NO_CLOCK;	// a slot begins at this hal_millis, modulo 15 s
static volatile int32_t late;		// our clock's error by what is heard, ms
static volatile uint32_t slots, work_ms;
static volatile uint8_t last_n;
static volatile uint32_t busy_us, span_us;
static uint32_t since_us, work_us;
static bool running;			// the radio task's
static TaskHandle_t worker;
static volatile bool stop, stopped;
static uint32_t asked_ms, clock_ms;
static uint32_t top;			// messages back, the list's first
static int16_t dts[8];
static uint8_t ndts;

static void barrier(void) { __sync_synchronize(); }
static void log_add(const ft8_msg_t *m);

// --- The provider's task ---

static void on_samples(const int16_t *s, uint16_t n, bool gap, void *ctx)
{
	uint32_t t = hal_micros();

	(void)gap;
	(void)ctx;
	ft8_feed(&rx, s, n);
	work_us += hal_micros() - t;
	if (t - since_us > 1000000u) {
		busy_us = work_us;
		span_us = t - since_us;
		work_us = 0;
		since_us = t;
	}
}

// --- The worker: under everything but the screen ---

static void on_message(const ft8_msg_t *m, void *ctx)
{
	entry_t *e = &kept[total % KEEP];

	(void)ctx;
	seq++;
	barrier();
	e->m = *m;
	e->ms = hal_millis();
	total++;
	barrier();
	seq++;
	if (ndts < sizeof dts / sizeof dts[0])
		dts[ndts++] = m->dt_ms;
	last_n++;
	log_add(m);
}

// --- The log: every station once a band and day, in the apps' area (app_store.h) ---

#define LOG_N		(APP_LOG_SIZE / sizeof(app_log_t))
#define LOG_CHUNK	8u
#define NO_KM		0xFFFFu

static uint32_t log_at;			// the area; 0 none
static uint32_t log_next, log_seq;	// where the next goes, its number
static app_log_t chunk[LOG_CHUNK];		// the worker's
static volatile uint32_t clock_s, clock_at;	// the wall clock and its hal_millis, from the UI

static bool log_read(uint32_t i, app_log_t *r, uint32_t n)
{
	storage_lock();
	bool ok = board.flash->read(log_at + i * sizeof *r, r, n * sizeof *r);
	storage_unlock();
	return ok;
}

static bool log_ok(const app_log_t *r) { return r->seq != 0xFFFFFFFFu && r->check == storage_crc32(0, r, 24); }

static bool log_write(uint32_t at, const void *b, uint32_t n, bool erase)
{
	storage_lock();
	bool ok = (!erase || board.flash->erase(at)) && board.flash->write(at, b, n);
	storage_unlock();
	return ok;
}

static void log_open(void)
{
	const hal_flash_map_t *m = storage_map();

	log_next = log_seq = 0;
	log_at = storage_ready() && m != NULL && m->apps_size >= APP_STORE_AREA ? m->apps_addr + APP_LOG_AT : 0;
	for (uint32_t i = 0; log_at != 0 && i < LOG_N; i += LOG_CHUNK) {
		if (!log_read(i, chunk, LOG_CHUNK))
			log_at = 0;
		for (uint32_t k = 0; k < LOG_CHUNK; k++)
			if (log_ok(&chunk[k]) && chunk[k].seq >= log_seq) {
				log_seq = chunk[k].seq + 1u;
				log_next = (i + k + 1u) % LOG_N;
			}
	}
}

static void log_add(const ft8_msg_t *m)
{
	char call[12], grid[5];
	app_log_t r;

	if (log_at == 0 || !ft8_from(m->text, call, grid))
		return;
	memset(&r, 0xFF, sizeof r);
	memset(r.call, 0, sizeof r.call);
	memcpy(r.call, call, strlen(call));
	r.time = clock_s != 0 ? clock_s + (hal_millis() - clock_at) / 1000u : 0;
	r.hz = dials[band];
	r.snr = m->snr;
	if (grid[0])
		memcpy(r.grid, grid, 4);
	for (uint32_t i = 0; i < LOG_N && !stop; i += LOG_CHUNK) {
		if (!log_read(i, chunk, LOG_CHUNK))
			return;
		for (uint32_t k = 0; k < LOG_CHUNK; k++) {
			app_log_t *o = &chunk[k];

			if (o->hz != r.hz || memcmp(o->call, r.call, sizeof r.call) != 0 || o->time / 86400u != r.time / 86400u || !log_ok(o))
				continue;
			if (o->grid[0] == '\xFF' && grid[0])
				(void)log_write(log_at + (i + k) * sizeof r + offsetof(app_log_t, grid), grid, 4, false);
			return;
		}
	}
	r.seq = log_seq;
	r.check = storage_crc32(0, &r, 24);
	uint32_t at = log_at + log_next * sizeof r;

	if (log_write(at, &r, sizeof r, at % board.flash->erase_size == 0)) {
		log_seq++;
		log_next = (log_next + 1u) % LOG_N;
	}
}

static bool go_on(void)
{
	vTaskDelay(1);		// the idle task's turn: the hang watch (core/crash) wants to see it
	return !stop;
}

static void run(void *arg)
{
	uint32_t done = 0;

	(void)arg;
	log_open();
	while (!stop) {
		uint32_t p = phase, now = hal_millis();

		vTaskDelay(pdMS_TO_TICKS(20));
		if (p == NO_CLOCK)
			continue;
		uint32_t into = (now - p - (uint32_t)late) % SLOT_MS, begun = now - into;

		// Its last symbols are in 100 ms before the next slot: read from there on
		if (into < READY_MS || (done != 0 && begun - done < SLOT_MS / 2u))
			continue;
		done = begun;
		ndts = 0;
		last_n = 0;
		ft8_decode(&rx, rx.n - into * (FT8_RATE_HZ / 100u) / 10u, on_message, NULL, go_on);
		work_ms = hal_millis() - now;
		slots++;
		if (ndts >= 2u) {		// the middle one of the first eight; half of it a slot
			for (unsigned i = 1; i < ndts; i++)
				for (unsigned k = i; k > 0 && dts[k] < dts[k - 1u]; k--) {
					int16_t t = dts[k];

					dts[k] = dts[k - 1u];
					dts[k - 1u] = t;
				}
			late += (dts[ndts / 2u] - 200) / 2;	// most begin a little late
		}
	}
}

static void task(void *arg)
{
	on_stack(run, arg, stack + STACK / 8u);
	stopped = true;
	for (;;)			// deleted from outside: this code goes away with the app
		vTaskDelay(pdMS_TO_TICKS(1000));
}

// --- The radio task ---

static void release(void)
{
	if (!running)
		return;
	board.baseband->rx_stop();
	(void)board.baseband->rx_wide_tap(HAL_WIDE_FM);
	stop = true;
	while (worker != NULL && !stopped)
		vTaskDelay(pdMS_TO_TICKS(2));
	if (worker != NULL)
		vTaskDelete(worker);
	worker = NULL;
	running = false;
}

static void service(bool fm_rx)
{
	const hal_baseband_t *bb = board.baseband;
	uint32_t now = hal_millis(), hz = radio_app_hz(), want = dials[band] - IF_HZ;

	if (hz == 0 || !fm_rx) {
		release();
	} else if (!running && hz == want && bb != NULL && bb->rx_wide_tap != NULL && bb->rx_wide_start != NULL &&
		   bb->rx_wide_rate_hz == FT8_IN_HZ) {
		ft8_init(&rx, IF_HZ);
		stop = stopped = false;
		if (xTaskCreate(task, "ft8", 128, NULL, tskIDLE_PRIORITY + 1, &worker) != pdPASS)
			worker = NULL;
		(void)bb->rx_wide_tap(HAL_WIDE_IF);
		running = bb->rx_wide_start(on_samples, NULL);
		if (!running) {
			running = true;		// for release to undo it all
			release();
		}
	}
	if (hz != want && now - asked_ms >= (hz != 0 ? 200u : ASK_MS)) {
		asked_ms = now;
		radio_req_app_rx(want);
	}
}

static bool listening(void) { return running; }

// --- The screen ---

// The clock's seconds change at a hal_millis we find by asking for later and later times
static void find_phase(uint32_t now)
{
	uint32_t c;

	if (wallclock_now(now, &c)) {
		clock_at = now;
		clock_s = c;
	}
	uint32_t s, t;

#if CONFIG_SATELLITE_TLE
	static uint32_t utc, seen_ms, set_ms;
	static bool gps;
	uint32_t day;

	// The GPS's seconds as they change, seen within a redraw: at the start and every 10 minutes
	if (position_utc_fields(&day, &t, now) && t != utc) {
		if (now - seen_ms < 700u && (!gps || now - set_ms > 600000u)) {
			gps = true;
			set_ms = now;
			phase = now - t % 100u % 15u * 1000u - 2u * SLOT_MS;
		}
		utc = t;
	}
	seen_ms = now;
	if (gps)
		return;
#endif
	if (!wallclock_now(now, &s)) {
		phase = NO_CLOCK;
		return;
	}
	if (phase != NO_CLOCK && now - clock_ms < 20000u)
		return;
	clock_ms = now;
	for (uint32_t k = 10; k <= 1010u; k += 10u)
		if (wallclock_now(now + k, &t) && t != s) {
			phase = now + k - t % 15u * 1000u - 2u * SLOT_MS;	// behind us, whatever late says
			return;
		}
}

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

// Kilometers to a locator; NO_KM: it or our place is not known
static uint16_t far(const char *g, const position_fix_t *here)
{
	if (here == NULL || g[0] < 'A' || g[0] > 'R')
		return NO_KM;
	return (uint16_t)(aprs_distance_m(here->lat, here->lon, ((g[1] - 'A') * 10 + (g[3] - '0') - 90) * 10000000 + 5000000,
					  ((g[0] - 'A') * 20 + (g[2] - '0') * 2 + 1 - 180) * 10000000) / 1000u);
}

// The log on the screen: the newest first, or the farthest
#define TOPS		48u
static bool viewing, farthest;
static uint16_t cursor, ntops;
static struct { uint16_t i, km; } tops[TOPS];
static app_log_t shown[LOG_CHUNK];		// the UI's

static uint32_t log_count(void) { return log_at == 0 ? 0 : log_seq < LOG_N ? log_seq : LOG_N - 128u + log_next % 128u; }

static void log_sort(const position_fix_t *here)
{
	ntops = 0;
	for (uint32_t i = 0; i < LOG_N && log_at != 0; i += LOG_CHUNK) {
		if (!log_read(i, shown, LOG_CHUNK))
			return;
		for (uint32_t k = 0; k < LOG_CHUNK; k++) {
			uint16_t km = log_ok(&shown[k]) ? far(shown[k].grid, here) : NO_KM;
			unsigned p;

			if (km == NO_KM || (ntops == TOPS && km <= tops[TOPS - 1u].km))
				continue;
			if (ntops < TOPS)
				ntops++;
			for (p = ntops - 1u; p > 0 && tops[p - 1u].km < km; p--)
				tops[p] = tops[p - 1u];
			tops[p].i = (uint16_t)(i + k);
			tops[p].km = km;
		}
	}
}

static uint32_t log_rows(void) { return farthest ? ntops : log_count(); }

static void log_draw(int y, int end, const position_fix_t *here)
{
	const font_t *f = ui_layout.small;
	unsigned fit = (unsigned)((end - y) / f->h) - 2u, from = cursor >= fit ? cursor - fit + 1u : 0;
	char buf[40];
	sbuf_t b;

	if (log_rows() == 0)
		ui_draw_wrapped(f, TR(FT8_BODY_EMPTY, "Nothing yet"), y, end, ui_col.fg);
	for (unsigned i = from; i < log_rows() && i < from + fit; i++) {
		app_log_t *r = &shown[0];
		int ry = y + (int)(2u + i - from) * f->h;
		uint16_t km;

		if (!log_read(farthest ? tops[i].i : (log_next + LOG_N - 1u - i) % LOG_N, r, 1) || !log_ok(r))
			continue;
		km = far(r->grid, here);
		sb_init(&b, buf, sizeof buf);
		for (unsigned k = 0; k < sizeof r->call && r->call[k]; k++)
			sb_chr(&b, r->call[k]);
		gfx_text(f, 0, ry, buf, i == cursor ? ui_col.rx : ui_col.fg);
		sb_init(&b, buf, sizeof buf);
		sb_u32(&b, r->hz / 1000000u, 1);
		sb_str(&b, " M");
		gfx_text(f, 12 * f->w, ry, buf, ui_col.dim);
		sb_init(&b, buf, sizeof buf);
		if (km != NO_KM) {
			sb_u32(&b, km, 1);
			sb_str(&b, " km");
		}
		gfx_text(f, gfx_width() - gfx_text_width(f, buf), ry, buf, i == cursor ? ui_col.rx : ui_col.fg);
		if (i != cursor)
			continue;
		cal_date_t d;

		sb_init(&b, buf, sizeof buf);
		if (r->time != 0) {
			cal_date(r->time, &d);
			sb_u32(&b, d.year, 4);
			sb_chr(&b, '-');
			sb_u32(&b, d.month, 2);
			sb_chr(&b, '-');
			sb_u32(&b, d.day, 2);
			sb_chr(&b, ' ');
			ui_sb_hm(&b, d.hour, d.min);
		}
		gfx_text(f, 0, y, buf, ui_col.dim);
		sb_init(&b, buf, sizeof buf);
		sb_freq(&b, r->hz);
		sb_chr(&b, ' ');
		sb_i32(&b, r->snr);
		sb_str(&b, " dB ");
		for (unsigned k = 0; k < 4u && r->grid[0] != '\xFF'; k++)
			sb_chr(&b, r->grid[k]);
		gfx_text(f, 0, y + f->h, buf, ui_col.dim);
	}
}

static void draw(void)
{
	const font_t *f = ui_layout.small;
	int end = ui_layout.hint_y, y;
	uint32_t now = hal_millis();
	position_fix_t here;
	bool have;
	char buf[48], fit[48];
	entry_t e;
	sbuf_t b;

	find_phase(now);
	have = position_place(&here, now) != POSITION_SRC_NONE;
	gfx_clear(ui_col.bg);
	y = ui_draw_top(ui_view(), &ui_st, "FT8", "") + 1;
	if (viewing) {
		log_draw(y, end, have ? &here : NULL);
		ui_draw_bottom(&ui_st, farthest ? TR(FT8_HINT_FAR, "# newest  Back") : TR(FT8_HINT_NEW, "# farthest  Back"));
		ui_draw_banner(&ui_st);
		return;
	}
	sb_init(&b, buf, sizeof buf);
	sb_freq(&b, dials[band]);
	sb_chr(&b, ' ');
	if (radio_app_hz() == 0) {
		sb_str(&b, TR(FMR_BODY_PAUSED, "Paused"));
	} else if (phase != NO_CLOCK) {
		sb_u32(&b, (now - phase - (uint32_t)late) % SLOT_MS / 1000u, 2);
		sb_str(&b, "s ");
		sb_u32(&b, last_n, 1);
		sb_chr(&b, '/');
		sb_u32(&b, total, 1);
		sb_chr(&b, ' ');
		sb_u32(&b, span_us >= 100u ? busy_us / (span_us / 100u) : 0, 1);
		sb_str(&b, "% ");
		sb_u32(&b, work_ms, 1);
	}
	gfx_text(f, 0, y, buf, ui_col.dim);
	y += f->h + 2;
	if (phase == NO_CLOCK) {
		ui_draw_wrapped(f, TR(FT8_BODY_CLOCK, "Set the clock first, to the second: Tools > Clock"), y, end, ui_col.fg);
	} else if (total == 0) {
		ui_draw_wrapped(f, TR(FT8_BODY_WAITING, "Waiting for messages: every 15 seconds"), y, end, ui_col.fg);
	}
	for (uint32_t k = top; y + f->h <= end && copy(k, &e); k++, y += f->h) {
		int w = 0;
		char call[12], grid[5] = "";

		(void)ft8_from(e.m.text, call, grid);
		uint16_t km = grid[0] ? far(grid, have ? &here : NULL) : NO_KM;

		if (km != NO_KM) {
			sb_init(&b, fit, sizeof fit);
			sb_u32(&b, km, 1);
			w = gfx_text_width(f, fit);
			gfx_text(f, gfx_width() - w, y, fit, ui_col.dim);
			w += f->w / 2;
		}
		sb_init(&b, buf, sizeof buf);
		sb_i32(&b, e.m.snr);
		sb_chr(&b, ' ');
		sb_str(&b, e.m.text);
		buf[(gfx_width() - w) / f->w < (int)sizeof buf - 1 ? (unsigned)((gfx_width() - w) / f->w) : sizeof buf - 1u] = '\0';	// all one width
		gfx_text(f, 0, y, buf, strncmp(e.m.text, "CQ ", 3) == 0 ? ui_col.rx : ui_col.fg);
	}
	ui_draw_bottom(&ui_st, TR(FT8_HINT, "OK frequency  # log"));
	ui_draw_banner(&ui_st);
}

static bool key(const input_event_t *ev)
{
	int dir = ev->action == ACT_ENC_STEP ? ev->value : ev->gesture != GESTURE_PRESS ? 0 :
		  ev->action == ACT_NAV_DOWN ? 1 : ev->action == ACT_NAV_UP ? -1 : 0;

	if (viewing) {
		if (dir > 0 && cursor + 1u < log_rows())
			cursor++;
		else if (dir < 0 && cursor > 0)
			cursor--;
		if (ev->gesture != GESTURE_PRESS || (ev->action != ACT_CONTEXT && ev->action != ACT_BACK))
			return true;
		cursor = 0;
		farthest = ev->action == ACT_CONTEXT && !farthest;
		viewing = ev->action == ACT_CONTEXT;
		if (farthest) {
			position_fix_t here;

			log_sort(position_place(&here, hal_millis()) != POSITION_SRC_NONE ? &here : NULL);
		}
		return true;
	}
	if (ev->action == ACT_CONTEXT && ev->gesture == GESTURE_PRESS) {
		viewing = true;
		return true;
	}
	if (dir > 0 && top + 1u < (total < KEEP ? total : KEEP))
		top++;
	else if (dir < 0 && top > 0)
		top--;
	if (dir != 0)
		return true;
	if (ev->action != ACT_SELECT || ev->gesture != GESTURE_PRESS)
		return false;
	for (unsigned i = 0; i < DIALS; i++) {		// the next this radio receives
		band = (uint8_t)((band + 1u) % DIALS);
		if (board_in_band(dials[band], false))
			break;
	}
	return true;
}

const app_ops_t app_ops __attribute__((section(".app_ops"), used)) = {
	.draw = draw, .key = key, .redraw_ms = 500, .service = service, .release = release, .listening = listening,
};
