// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// Tools > SSB and CW (docs/spec/ssb.md): single sideband voice in the speaker, Morse and RTTY also as text. Receive only, and
// an app only (docs/spec/apps.md).
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "config.h"
#include "board.h"
#include "hal_audio.h"
#include "hal_time.h"
#include "ssb/ssb.h"
#include "apps/apps.h"
#include "codeplug/codeplug_kv.h"
#include "radio/beep.h"
#include "radio/radio.h"
#include "storage/storage.h"
#include "ui/ui_nav.h"
#include "ui/ui_screens.h"
#include "ui/fmt.h"
#include "ui/gfx.h"
#include "ui/i18n.h"

#define ASK_MS		2000u
#define IF_HZ		6000u		// the dial's place in the samples after a retune, plus what is under 1 kHz
#define IF_LO		4500u		// it moves this far before the receiver is tuned again
#define IF_HI		8500u
#define RING		1024u		// 128 ms
#define PRIME		400u
#define TEXT		160u
#define LOW_HZ		10000000u	// digits: three of MHz, then the rest

static const uint16_t steps[] = { 10, 100, 1000, 5000 };
static const char *const mode_names[SSB_MODES] = { "USB", "LSB", "CW", "RTTY" };

static ssb_rx_t rx;
static volatile uint32_t dial;
static uint32_t base;			// what the receiver is tuned to
static volatile uint8_t mode;
static uint8_t inited;			// the mode rx was started with
static uint8_t step = 1;
static bool running, streaming;		// the radio task's
static uint32_t asked_ms;
static int16_t ring[RING];
static volatile uint32_t head, tail;	// the receiver's task writes, the audio task reads
static volatile uint32_t dry, full;
static bool primed;
static char text[TEXT];			// a ring of what was sent in Morse or RTTY
static volatile uint32_t ntext;
static volatile uint32_t busy_us, span_us;
static uint32_t since_us, work_us;
static uint32_t typed;
static uint8_t ntyped;

// Where people meet: the calling and activity frequencies of the bands
#define AT(hz, mode)	((uint32_t)(mode) << 30 | (hz) / 10u)
#define MEMS		16u
#define MEM_HZ(m)	(((m) & 0x3FFFFFFFu) * 10u)
#define MEM_MODE(m)	((uint8_t)((m) >> 30))
static const struct {
	uint32_t m;
	const char *name;
} usual[] = {
	{ AT(27555000u, SSB_USB), "CB DX" }, { AT(28060000u, SSB_CW), "10 m QRP" }, { AT(28085000u, SSB_RTTY), "10 m" }, { AT(28200000u, SSB_CW), "NCDXF" },
	{ AT(28360000u, SSB_USB), "10 m QRP" }, { AT(28500000u, SSB_USB), "10 m" }, { AT(50090000u, SSB_CW), "6 m" },
	{ AT(50110000u, SSB_USB), "6 m DX" }, { AT(50150000u, SSB_USB), "6 m" }, { AT(144050000u, SSB_CW), "2 m" },
	{ AT(144300000u, SSB_USB), "2 m" }, { AT(432050000u, SSB_CW), "70 cm" }, { AT(432200000u, SSB_USB), "70 cm" },
};
#define USUAL	(sizeof usual / sizeof usual[0])
static uint32_t mems[MEMS];
static uint8_t nmems;
static bool listed;			// the list is on the screen: "save", the user's, the usual ones
static uint8_t row;

static void barrier(void) { __sync_synchronize(); }

// --- The receiver's task ---

static void on_char(char c, void *ctx)
{
	(void)ctx;
	text[ntext % TEXT] = c;
	barrier();
	ntext++;
}

static void on_samples(const int16_t *s, uint16_t n, bool gap, void *ctx)
{
	uint32_t t = hal_micros();
	int16_t out[33];

	(void)gap;
	(void)ctx;
	if (inited != mode) {
		inited = mode;
		ssb_init(&rx, (ssb_mode_t)inited, dial - base, on_char, NULL);
	}
	ssb_tune(&rx, dial - base);
	while (n) {
		uint16_t k = n < 128u ? n : 128u, m = ssb_feed(&rx, s, k, out);
		uint32_t h = head;

		if (RING - (h - tail) >= m) {
			for (uint16_t i = 0; i < m; i++)
				ring[(h + i) % RING] = out[i];
			barrier();
			head = h + m;
		} else {
			full++;
		}
		s += k;
		n = (uint16_t)(n - k);
	}
	work_us += hal_micros() - t;
	if (t - since_us > 1000000u) {
		busy_us = work_us;
		span_us = t - since_us;
		work_us = 0;
		since_us = t;
	}
}

// --- The audio task ---

static void audio(const int16_t *mic, int16_t *spk, void *ctx)
{
	uint32_t t = tail, have = head - t;

	(void)mic;
	(void)ctx;
	barrier();
	if (!primed && have >= PRIME)
		primed = true;
	if (primed && have < AUDIO_BLOCK_SAMPLES) {
		primed = false;
		dry++;
	}
	if (primed) {
		for (unsigned i = 0; i < AUDIO_BLOCK_SAMPLES; i++)
			spk[i] = ring[(t + i) % RING];
		barrier();
		tail = t + AUDIO_BLOCK_SAMPLES;
	} else {
		memset(spk, 0, AUDIO_BLOCK_SAMPLES * sizeof spk[0]);
	}
#if CONFIG_BEEP
	(void)beep_mix(spk);
#endif
}

// --- The radio task ---

static void release(void)
{
	if (streaming) {
		board.audio->stop();
		if (board.audio->speaker_pcm != NULL)
			board.audio->speaker_pcm(false);
		streaming = false;
	}
	if (running) {
		board.baseband->rx_stop();
		(void)board.baseband->rx_wide_tap(HAL_WIDE_FM);
		running = false;
	}
}

static void service(bool fm_rx)
{
	const hal_baseband_t *bb = board.baseband;
	uint32_t now = hal_millis(), hz = radio_app_hz(), at = dial, off = at - base;

	if (at == 0)
		return;
	if (hz == 0 || !fm_rx) {
		release();
	} else if (!running && bb != NULL && bb->rx_wide_tap != NULL && bb->rx_wide_start != NULL &&
		   bb->rx_wide_rate_hz == SSB_RATE_HZ) {
		inited = SSB_MODES;
		head = tail = 0;
		primed = false;
		(void)bb->rx_wide_tap(HAL_WIDE_IF);
		running = bb->rx_wide_start(on_samples, NULL);
		if (!running) {
			(void)bb->rx_wide_tap(HAL_WIDE_FM);
		} else if (board.audio != NULL && board.audio->start != NULL) {
			streaming = board.audio->start(audio, NULL);
			if (streaming && board.audio->speaker_pcm != NULL)
				board.audio->speaker_pcm(true);
		}
	}
	if (off < IF_LO || off > IF_HI || hz != base) {
		if (now - asked_ms < (hz != 0 ? 200u : ASK_MS))
			return;
		asked_ms = now;
		base = (at - IF_HZ) / 1000u * 1000u;
		radio_req_app_rx(base);
	}
}

static bool listening(void) { return running; }
static bool plays(void) { return streaming; }

// --- The memories: the UI task ---

static void store_job(void *ctx)
{
	(void)ctx;
	(void)(nmems ? codeplug_kv_set(CODEPLUG_KEY_SSB, mems, (uint16_t)(nmems * sizeof mems[0])) : codeplug_kv_remove(CODEPLUG_KEY_SSB));
}

static void load(void)
{
	int n = codeplug_kv_get(CODEPLUG_KEY_SSB, mems, sizeof mems);

	nmems = (uint8_t)(n > 0 && n <= (int)sizeof mems ? (unsigned)n / sizeof mems[0] : 0u);
}

static void store(void)
{
	bool ok = false;

	// Seen through to its end here: the job is code of the app's, which only this task takes away
	for (unsigned i = 0; i < 300u && storage_job_busy(); i++)
		vTaskDelay(pdMS_TO_TICKS(10));
	if (!codeplug_foreign())
		ok = storage_job_post(store_job, NULL);
	while (ok && storage_job_busy())
		vTaskDelay(pdMS_TO_TICKS(10));
	load();
	ui_toast(ok ? TR(TOAST_SAVED, "Saved") : TR(FMR_TOAST_NOT_SAVED, "Not saved"));
}

static uint8_t rows(void) { return (uint8_t)(1u + nmems + USUAL); }

static void list_draw(int y, int end)
{
	const font_t *f = ui_layout.small;
	uint8_t fit = (uint8_t)((end - y) / f->h), from = row >= fit ? (uint8_t)(row - fit + 1u) : 0;
	char buf[24];
	sbuf_t b;

	for (uint8_t i = from; i < rows() && i < from + fit; i++, y += f->h) {
		uint32_t m = i == 0 ? AT(dial, mode) : i <= nmems ? mems[i - 1u] : usual[i - 1u - nmems].m;
		const char *name = i == 0 ? TR(SSB_ROW_SAVE, "Save") : i <= nmems ? "" : usual[i - 1u - nmems].name;
		color_t c = i == row ? ui_col.rx : board_in_band(MEM_HZ(m), false) ? ui_col.fg : ui_col.dim;

		sb_init(&b, buf, sizeof buf);
		sb_u32(&b, MEM_HZ(m) / 1000000u, 3);
		sb_chr(&b, '.');
		sb_u32(&b, MEM_HZ(m) / 1000u % 1000u, 3);
		sb_chr(&b, '.');
		sb_u32(&b, MEM_HZ(m) % 1000u / 10u, 2);
		sb_chr(&b, ' ');
		sb_str(&b, mode_names[MEM_MODE(m)]);
		gfx_text(f, 0, y, buf, c);
		gfx_text(f, gfx_width() - gfx_text_width(f, name), y, name, i == row ? c : ui_col.dim);
	}
}

static bool list_key(const input_event_t *ev, int dir)
{
	if (dir != 0) {
		row = (uint8_t)((row + rows() + (dir < 0 ? 1u : (unsigned)rows() - 1u)) % rows());	// down is on
		return true;
	}
	if (ev->gesture != GESTURE_PRESS)
		return ev->action == ACT_SELECT;
	if (ev->action == ACT_CONTEXT && row >= 1u && row <= nmems) {
		for (uint8_t i = row; i < nmems; i++)
			mems[i - 1u] = mems[i];
		nmems--;
		store();
	} else if (ev->action == ACT_SELECT && row == 0) {
		if (nmems == MEMS) {
			ui_toast(TR(FMR_TOAST_FULL, "Memories full"));
			return true;
		}
		mems[nmems++] = AT(dial, mode);
		store();
	} else if (ev->action == ACT_SELECT) {
		uint32_t m = row <= nmems ? mems[row - 1u] : usual[row - 1u - nmems].m;

		if (!board_in_band(MEM_HZ(m), false) || MEM_MODE(m) >= SSB_MODES)
			return true;
		mode = MEM_MODE(m);
		dial = MEM_HZ(m);
		listed = false;
	} else if (ev->action == ACT_BACK) {
		listed = false;
	}
	return true;
}

// --- The screen ---

static void draw(void)
{
	const font_t *f = ui_layout.small;
	int end = ui_layout.hint_y, y;
	char buf[48];
	sbuf_t b;

	if (dial == 0) {			// from the channel or VFO the radio was on
		dial = ui_view()->ch.rx_hz;
		mode = dial < LOW_HZ ? SSB_LSB : SSB_USB;
	}
	gfx_clear(ui_col.bg);
	y = ui_draw_top(ui_view(), &ui_st, TR(SSB_TITLE, "SSB and CW"), "") + 2;
	sb_init(&b, buf, sizeof buf);
	if (ntyped) {
		for (uint8_t k = 0; k < 8u; k++) {
			uint32_t v = typed;

			for (uint8_t j = (uint8_t)(k + 1u); j < ntyped; j++)
				v /= 10u;
			if (k == 3u)
				sb_chr(&b, '.');
			sb_chr(&b, k < ntyped ? (char)('0' + v % 10u) : '_');
		}
	} else {
		sb_u32(&b, dial / 1000000u, 1);
		sb_chr(&b, '.');
		sb_u32(&b, dial / 1000u % 1000u, 3);
		sb_chr(&b, '.');
		sb_u32(&b, dial % 1000u / 10u, 2);
	}
	gfx_text(ui_layout.medium, 0, y, buf, ui_col.rx);
	gfx_text(ui_layout.medium, gfx_width() - gfx_text_width(ui_layout.medium, mode_names[mode]), y, mode_names[mode], ui_col.fg);
	y += ui_layout.medium->h + 2;
	sb_init(&b, buf, sizeof buf);
	if (radio_app_hz() == 0) {
		sb_str(&b, TR(FMR_BODY_PAUSED, "Paused"));
	} else {
		sb_i32(&b, ui_view()->rssi_dbm);
		sb_str(&b, " dBm  ");
		sb_u32(&b, steps[step], 1);
		sb_str(&b, " Hz  ");
		sb_u32(&b, span_us >= 100u ? busy_us / (span_us / 100u) : 0, 1);
		sb_chr(&b, '%');
	}
	gfx_text(f, 0, y, buf, ui_col.dim);
	y += f->h + 4;
	if (listed) {
		list_draw(y, end);
	} else if (mode == SSB_CW || mode == SSB_RTTY) {
		unsigned cols = (unsigned)(gfx_width() / f->w), rows = (unsigned)((end - y) / f->h) - 1u;
		uint32_t n = ntext, room = cols * rows, from;

		room = room < TEXT - cols ? room : TEXT - cols;
		from = n > room ? (n - room + cols - 1u) / cols * cols : 0;
		cols = cols < sizeof buf ? cols : (unsigned)sizeof buf - 1u;
		sb_init(&b, buf, sizeof buf);
		if (mode == SSB_RTTY && rx.mode == SSB_RTTY) {
			int off = rtty_off_hz(&rx.rtty);

			if (rtty_reading(&rx.rtty)) {
				sb_str(&b, off < 0 ? "45  " : "45  +");		// from the dial, to tune by
				sb_i32(&b, off);
				sb_str(&b, " Hz");
			}
		} else if (rx.mode == SSB_CW && cw_wpm(&rx.cw) != 0) {
			sb_u32(&b, cw_wpm(&rx.cw), 1);
			sb_str(&b, " WPM");
		}
		gfx_text(f, 0, y, buf, ui_col.dim);
		y += f->h;
		for (; from < n && y + f->h <= end; from += cols, y += f->h) {
			unsigned k = 0;

			for (; k < cols && from + k < n; k++)
				buf[k] = text[(from + k) % TEXT];
			buf[k] = '\0';
			gfx_text(f, 0, y, buf, ui_col.fg);
		}
	}
	ui_draw_bottom(&ui_st, listed ? TR(SSB_HINT_MEMS, "OK choose  # delete") : TR(SSB_HINT, "OK step  # mode"));
	ui_draw_banner(&ui_st);
}

static bool key(const input_event_t *ev)
{
	bool press = ev->gesture == GESTURE_PRESS;
	int dir = ev->action == ACT_ENC_STEP ? ev->value : !press && ev->gesture != GESTURE_REPEAT ? 0 :
		  ev->action == ACT_NAV_UP ? 1 : ev->action == ACT_NAV_DOWN ? -1 : 0;

	if (listed)
		return list_key(ev, dir);
	if (ev->action == ACT_SELECT && ev->gesture == GESTURE_LONG) {
		load();
		listed = true;
		row = 0;
		ntyped = 0;
		return true;
	}
	if (dir != 0) {
		uint32_t s = steps[step], hz = dial + (uint32_t)dir * s;

		dial = hz / s * s;
		ntyped = 0;
		return true;
	}
	if (!press)
		return false;
	if (ev->action >= ACT_DIGIT_0 && ev->action <= ACT_DIGIT_9) {	// 027555 is 27.555, 14430 is 144.3
		if (ntyped == 0)
			typed = 0;
		typed = typed * 10u + (uint32_t)(ev->action - ACT_DIGIT_0);
		if (++ntyped < 8u)
			return true;
	} else if (ev->action == ACT_BACK && ntyped) {
		ntyped--;
		typed /= 10u;
		return true;
	} else if (ev->action != ACT_SELECT) {
		if (ev->action != ACT_CONTEXT)
			return false;
		mode = (uint8_t)((mode + 1u) % SSB_MODES);
		return true;
	}
	if (ntyped) {
		for (; ntyped < 9u; ntyped++)
			typed *= 10u;
		ntyped = 0;
		if (board_in_band(typed, false))
			dial = typed;
		return true;
	}
	step = (uint8_t)((step + 1u) % (sizeof steps / sizeof steps[0]));
	return true;
}

const app_ops_t app_ops __attribute__((section(".app_ops"), used)) = {
	.draw = draw, .key = key, .redraw_ms = 300, .service = service, .release = release, .listening = listening, .streaming = plays,
};
