// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// D-STAR reflectors (CONFIG_DSTAR_COMMANDS), from Quick tile 3 in D-STAR: link the repeater or hotspot, unlink it, ask what it is
// linked to, echo. A command is the next transmission's URCALL (dstar_command.h): it goes out with PTT, once.
#include "config.h"
#if CONFIG_DSTAR_COMMANDS
#include <string.h>
#include "ui_nav.h"
#include "ui_svc.h"
#include "ui_screens.h"
#include "fmt.h"
#include "i18n.h"
#include "codeplug/codeplug_kv.h"
#include "dstar/dstar_command.h"
#include "storage/storage.h"

enum { D_LINK, D_KIND, D_NUMBER, D_MODULE, D_UNLINK, D_INFO, D_ECHO, D_CQ, D_ROWS };

static uint16_t number = 1;
static uint8_t kind, module, ndigits;	// digits typed in the Number row
static bool typing;
static uint8_t letter_key;		// the key whose letters the Module row is going through, 0 none
static uint32_t stored;			// the reflector kept in the codeplug (DSTAR_CMD_LINK_TO), 0 none
static uint8_t job_rec[4];

static void store_job(void *ctx)
{
	(void)ctx;
	(void)codeplug_kv_set(CODEPLUG_KEY_REFLECTOR, job_rec, sizeof job_rec);
}

static uint32_t link_word(void) { return DSTAR_CMD_LINK_TO(kind, number, module); }

static void dstar_enter(void)
{
	uint8_t b[4], ur[8];
	uint32_t c;

	typing = false;
	kind = module = 0;
	number = 1;
	if (codeplug_kv_get(CODEPLUG_KEY_REFLECTOR, b, sizeof b) != (int)sizeof b)
		return;
	c = (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16;
	if ((c & 7u) == DSTAR_CMD_LINK && dstar_command_ur(c, ur)) {
		stored = c;
		kind = (uint8_t)(c >> 3 & 31u);
		number = (uint16_t)(c >> 8 & 1023u);
		module = (uint8_t)(c >> 18);
	}
}

static uint16_t dstar_count(void) { return D_ROWS; }

static void dstar_item(uint16_t i, ui_item_t *it)
{
	static const tr_id_t labels[] = {
		TRN(DSTAR_ROW_LINK, "Link"), TRN(DSTAR_ROW_KIND, "Network"), TRN(DSTAR_ROW_NUMBER, "Number"),
		TRN(DSTAR_ROW_MODULE, "Module"), TRN(DSTAR_ROW_UNLINK, "Unlink"), TRN(DSTAR_ROW_INFO, "Ask the link"),
		TRN(DSTAR_ROW_ECHO, "Echo test"), TRN(DSTAR_ROW_CQ, "Call CQ again"),
	};
	sbuf_t b;

	str_copy(it->label, sizeof it->label, tr(labels[i]));
	sb_init(&b, it->value, sizeof it->value);
	if (i == D_LINK || i == D_KIND)
		sb_str(&b, dstar_reflector(kind));
	if (i == D_LINK || (i == D_NUMBER && !typing))
		sb_u32(&b, number, 3);
	if (i == D_NUMBER && typing) {
		if (ndigits)
			sb_u32(&b, number, ndigits);
		sb_chr(&b, '_');
		it->flags |= UI_ITEM_EDIT;
	}
	if (i == D_LINK)
		sb_chr(&b, ' ');
	if (i == D_LINK || i == D_MODULE)
		sb_chr(&b, (char)('A' + module));
}

static void dstar_send(uint32_t command)
{
	if (!ui_svc_dstar_command(command, ui_view()->ch.rx_hz)) {
		ui_toast(TR(OOK_WHY_BUSY, "Busy saving: try again"));
		return;
	}
	ui_go_home();
	if (command != DSTAR_CMD_NONE)
		ui_toast(TR(DSTAR_TOAST_PTT, "Press PTT to send it"));
	if ((command & 7u) == DSTAR_CMD_LINK && command != stored && !codeplug_foreign() && !storage_job_busy()) {
		for (uint8_t i = 0; i < sizeof job_rec; i++)
			job_rec[i] = (uint8_t)(command >> (8u * i));
		if (storage_job_post(store_job, NULL))
			stored = command;
	}
}

static void dstar_select(uint16_t i, bool hold)
{
	if (hold)
		return;
	switch (i) {
	case D_LINK: dstar_send(link_word()); break;
	case D_KIND: kind = (uint8_t)((kind + 1u) % DSTAR_REFLECTORS); break;
	case D_NUMBER:
		typing = !typing;
		ndigits = 0;
		break;
	case D_MODULE: module = (uint8_t)((module + 1u) % 26u); break;
	case D_UNLINK: dstar_send(DSTAR_CMD_UNLINK); break;
	case D_INFO: dstar_send(DSTAR_CMD_INFO); break;
	case D_ECHO: dstar_send(DSTAR_CMD_ECHO); break;
	default: dstar_send(DSTAR_CMD_NONE); break;
	}
}

static bool dstar_key(const input_event_t *ev)
{
	uint16_t row = ui_frame()->focus;
	bool press = ev->gesture == GESTURE_PRESS, digit = ev->action >= ACT_DIGIT_0 && ev->action <= ACT_DIGIT_9;
	uint8_t d = digit ? (uint8_t)(ev->action - ACT_DIGIT_0) : 0;

	if (row == D_MODULE && digit) {
		// The key's letters in turn, as on a phone: 2 is A, B, C
		static const uint8_t first[11] = { 0, 0, 0, 3, 6, 9, 12, 15, 19, 22, 26 };

		if (press && d >= 2) {
			module = letter_key == d && module + 1u < first[d + 1u] ? (uint8_t)(module + 1u) : first[d];
			letter_key = d;
		}
		return true;
	}
	if (press)
		letter_key = 0;
	if (row != D_NUMBER)
		return false;
	if (digit) {
		if (press) {
			if (!typing || ndigits == 0 || ndigits >= 3u) {
				number = 0;
				ndigits = 0;
			}
			typing = true;
			number = (uint16_t)(number * 10u + d);
			ndigits++;
			if (ndigits == 3u)
				typing = false;
		}
		return true;
	}
	if (typing && ev->action == ACT_BACK) {
		if (press) {
			if (ndigits > 1u) {
				number /= 10u;
				ndigits--;
			} else {
				typing = false;
			}
		}
		return true;
	}
	if (press || ev->gesture == GESTURE_REPEAT || ev->action == ACT_ENC_STEP)
		typing = typing && ev->action == ACT_SELECT;	// another key keeps what was typed
	return false;
}

const ui_scr_def_t ui_dstar_screen = {
	.name = "dstar", .flags = SF_LIST | SF_FIELD, .prefix = TRN(DSTAR_TITLE, "Reflector"),
	.hint = TRN(DSTAR_HINT, "OK choose  Back"), .count = dstar_count, .item = dstar_item,
	.enter = dstar_enter, .select = dstar_select, .key = dstar_key,
};
#endif
