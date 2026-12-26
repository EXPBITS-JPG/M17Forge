// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// The power-on PIN's screen (CONFIG_POWER_PIN, docs/spec/power-pin.md): asked before the radio starts (ui.c's gate),
// and set, changed or turned off from Settings > Key lock
#include "config.h"
#if CONFIG_POWER_PIN
#include <string.h>
#include "ui_nav.h"
#include "ui_pin.h"
#include "ui_svc.h"
#include "ui_screens.h"
#include "fmt.h"
#include "gfx.h"
#include "hal_time.h"
#include "i18n.h"
#include "settings/power_pin.h"

// ASK, ERASE and ERASING at power-on; the rest from the settings
enum { P_ASK, P_ERASE, P_ERASING, P_WARN, P_OLD, P_NEW, P_AGAIN, P_CODE };
enum { N_NONE, N_WRONG, N_WAIT, N_SHORT, N_DIFFERENT, N_FAILED };

#define FREE_TRIES	3u	// wrong ones before each costs WAIT_MS
#define WAIT_MS		30000u

static uint8_t step, note, wrong;
static char typed[POWER_PIN_CODE + 1u], first[POWER_PIN_MAX + 1u], code[POWER_PIN_CODE + 1u];
static uint64_t seed;		// the times of the key presses, for the salt and the recovery code
static uint32_t wrong_ms;
static bool recovered;		// opened with the recovery code: a new PIN is asked once the radio is up

static void go(uint8_t s)
{
	step = s;
	note = N_NONE;
	typed[0] = '\0';
}

static bool waiting(void) { return wrong >= FREE_TRIES && hal_millis() - wrong_ms < WAIT_MS; }

static bool passed(void)
{
	uint8_t r = power_pin_check(typed);

	typed[0] = '\0';
	if (r == POWER_PIN_WRONG) {
		if (wrong < FREE_TRIES)
			wrong++;
		wrong_ms = hal_millis();
		note = wrong >= FREE_TRIES ? N_WAIT : N_WRONG;
		return false;
	}
	wrong = 0;
	recovered = r == POWER_PIN_RECOVERED;
	return true;
}

static void ok(void)
{
	uint8_t n = (uint8_t)strlen(typed);

	switch (step) {
	case P_ASK:
		if (n != 0 && passed())
			power_pin_unlock();
		break;
	case P_WARN: go(P_NEW); break;
	case P_OLD:
		if (n != 0 && passed())
			go(P_NEW);
		break;
	case P_NEW:
		if (n == 0 && power_pin_stored()) {
			power_pin_store(NULL, NULL, 0);
			ui_pop();
			ui_toast(TR(PIN_TOAST_OFF, "PIN off"));
		} else if (n < POWER_PIN_MIN) {
			note = N_SHORT;
		} else {
			memcpy(first, typed, sizeof first);
			go(P_AGAIN);
		}
		break;
	case P_AGAIN:
		if (strcmp(first, typed) != 0) {
			go(P_NEW);
			note = N_DIFFERENT;
			break;
		}
		power_pin_make_code(seed, code);
		go(P_CODE);
		break;
	case P_CODE:	// only now: no PIN without its code having been on the screen
		power_pin_store(first, code, seed);
		memset(first, 0, sizeof first);
		memset(code, 0, sizeof code);
		ui_pop();
		ui_toast(TR(PIN_TOAST_ON, "PIN on: asked at power-on"));
		break;
	default: break;
	}
}

bool ui_pin_key(const input_event_t *ev)
{
	bool press = ev->gesture == GESTURE_PRESS, hold = ev->gesture == GESTURE_LONG;
	uint32_t n = (uint32_t)strlen(typed);

	seed = (seed << 7 | seed >> 57) ^ hal_micros() ^ ((uint64_t)ev->action << 32);
	if (step == P_ERASING)
		return true;
	if (step == P_ERASE) {
		if (hold && ev->action == ACT_SELECT) {
			go(P_ERASING);
			if (!ui_svc_codeplug_erase())
				note = N_FAILED;
		} else if (press && ev->action == ACT_BACK) {
			go(P_ASK);
		}
		return true;
	}
	if (step == P_ASK && hold && ev->action == ACT_BACK) {
		go(P_ERASE);
		return true;
	}
	if (press && ev->action == ACT_BACK) {
		if (n != 0)
			typed[n - 1u] = '\0';
		else if (step != P_ASK)
			ui_pop();
		return true;
	}
	if (hold && ev->action == ACT_BACK)
		return false;		// the settings: Home, nothing kept
	if ((step == P_ASK || step == P_OLD) && waiting())
		return true;
	if (press && ev->action == ACT_SELECT) {
		note = N_NONE;
		ok();
	} else if (press && ev->action >= ACT_DIGIT_0 && ev->action <= ACT_DIGIT_9 && step != P_WARN && step != P_CODE) {
		note = N_NONE;
		if (n < (step == P_NEW || step == P_AGAIN ? POWER_PIN_MAX : POWER_PIN_CODE)) {
			typed[n] = (char)('0' + (ev->action - ACT_DIGIT_0));
			typed[n + 1u] = '\0';
		}
	}
	return true;
}

static const char *body(void)
{
	switch (note) {
	case N_WRONG: return TR(PIN_WRONG, "Wrong. Try again");
	case N_WAIT: return TR(PIN_WAIT, "Wrong. Wait 30 s and try again");
	case N_SHORT: return TR(PIN_SHORT, "4 to 6 digits");
	case N_DIFFERENT: return TR(PIN_DIFFERENT, "Not the same. New PIN:");
	case N_FAILED: return TR(PIN_ERASE_FAILED, "Couldn't erase. Turn the radio off and on");
	default: break;
	}
	switch (step) {
	case P_ASK: return TR(PIN_ASK, "PIN or recovery code:");
	case P_ERASE: return TR(PIN_ERASE_ASK, "Erase channels, contacts, keys and settings to get in? Can't be undone.");
	case P_ERASING: return TR(PIN_ERASING, "Erasing. Don't turn the radio off");
	case P_WARN: return TR(PIN_WARNING, "WARNING: lose the PIN and its recovery code and only erasing the whole codeplug gets you in.");
	case P_OLD: return TR(PIN_OLD, "PIN in use:");
	case P_NEW: return power_pin_stored() ? TR(PIN_NEW_OR_OFF, "New PIN (empty: no PIN):") : TR(PIN_NEW, "New PIN, 4 to 6 digits:");
	case P_AGAIN: return TR(PIN_AGAIN, "The same PIN again:");
	default: return TR(PIN_CODE, "Recovery code. Write it down, it won't be shown again:");
	}
}

static const char *hint(void)
{
	switch (step) {
	case P_ASK: return TR(PIN_HINT_ASK, "OK  Hold Back: forgot it");
	case P_ERASE: return TR(PIN_HINT_ERASE, "Hold OK: erase  Back: no");
	case P_ERASING: return "";
	case P_CODE: return TR(PIN_HINT_CODE, "OK: written down");
	default: return TR(PIN_HINT, "OK next  Back");
	}
}

void ui_pin_draw(void)
{
	const ui_layout_t *L = &ui_layout;
	char field[POWER_PIN_CODE + 2u];
	uint32_t n = (uint32_t)strlen(typed);

	gfx_clear(ui_col.bg);
	int y = ui_draw_top(ui_view(), &ui_st, TR(PIN_TITLE, "Power-on PIN"), NULL) + 1;
	int end = L->hint_y;
	if (step != P_ERASE && step != P_ERASING && step != P_WARN) {
		end -= L->medium->h + 1;
		if (step == P_CODE) {
			memcpy(field, code, 4);
			field[4] = ' ';
			memcpy(field + 5, code + 4, 5);
		} else {
			memset(field, '*', n);
			field[n] = '_';
			field[n + 1u] = '\0';
		}
		gfx_text(L->medium, (gfx_width() - gfx_text_width(L->medium, field)) / 2, end, field, ui_col.fg);
	}
	(void)ui_draw_wrapped(L->small, body(), y, end, step == P_WARN || step == P_ERASE || note != N_NONE ? ui_col.warn : ui_col.fg);
	ui_draw_hint(hint(), false);
}

void ui_pin_start(void)
{
	go(P_ASK);
	wrong = 0;
	recovered = false;
	ui_st.no_battery = true;	// nothing measures it yet
}

bool ui_pin_poll(void)
{
	if (step == P_ERASING && note == N_NONE && ui_svc_codeplug_erase_failed())
		note = N_FAILED;
	else if (note == N_WAIT && !waiting())
		note = N_NONE;
	else
		return false;
	return true;
}

void ui_pin_opened(void)
{
	if (recovered)
		ui_push(SCR_PIN, 0);
}

static void pin_enter(void)
{
	go(recovered ? P_NEW : power_pin_stored() ? P_OLD : P_WARN);
	recovered = false;
}

const ui_scr_def_t ui_pin_screen = { .name = "pin", .draw = ui_pin_draw, .key = ui_pin_key, .enter = pin_enter };
#endif
