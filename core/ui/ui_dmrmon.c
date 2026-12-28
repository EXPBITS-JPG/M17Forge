// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// Tools > DMR monitor (CONFIG_DMR_MONITOR): what the DMR signal being received says about itself (dmr/call/dmr_mon.h), a
// row each. The last call stays until another one comes. OK on the last row turns Digital Monitor on or off
#include "config.h"
#if CONFIG_DMR_MONITOR
#include <string.h>
#include "ui_nav.h"
#include "ui_svc.h"
#include "fmt.h"
#include "i18n.h"
#include "dmr/call/dmr_mon.h"
#include "dmr/dmrAes.h"

enum { R_CALL, R_TO, R_FROM, R_NAME, R_CRYPT, R_MODE, R_SLOT, R_BURST, R_SIGNAL, R_ERRORS, R_EMERGENCY, R_WIDE, R_COUNT };

static const char *burst_name(const dmr_mon_view_t *m)
{
	switch (m->kind) {
	case DMR_BURST_PI_HEADER: return TR(DMRMON_BURST_PI, "PI header");
	case DMR_BURST_VOICE_LC_HEADER: return TR(DMRMON_BURST_LC, "Voice header");
	case DMR_BURST_TERMINATOR_LC: return TR(DMRMON_BURST_END, "Terminator");
	case DMR_BURST_CSBK: return "CSBK";
	case DMR_BURST_MBC_HEADER:
	case DMR_BURST_MBC_CONT: return "MBC";
	case DMR_BURST_DATA_HEADER: return TR(DMRMON_BURST_DATA, "Data header");
	case DMR_BURST_RATE_12_DATA: return TR(DMRMON_BURST_12, "Data 1/2");
	case DMR_BURST_RATE_34_DATA: return TR(DMRMON_BURST_34, "Data 3/4");
	case DMR_BURST_RATE_1_DATA: return TR(DMRMON_BURST_1, "Data 1");
	case DMR_BURST_IDLE: return TR(DMRMON_BURST_IDLE, "Idle");
	default: return "?";
	}
}

static void crypt_text(sbuf_t *b, const dmr_mon_view_t *m)
{
	switch (m->enc) {
	case DMR_MON_CLEAR: sb_str(b, TR(DMRMON_CLEAR, "None")); return;
	case DMR_MON_NO_KEY_ID: sb_str(b, TR(DMRMON_BASIC, "Basic")); return;
	case DMR_MON_UNKNOWN: sb_str(b, TR(DMRMON_UNKNOWN, "Yes, not named")); return;
	default: break;
	}
	switch (m->alg) {
	case DMR_AES_ALG_ARC4: sb_str(b, "ARC4"); break;
	case 0x22: sb_str(b, "DES"); break;
	case 0x24: sb_str(b, "AES-128"); break;
	case DMR_AES_ALG_AES256: sb_str(b, "AES-256"); break;
	default:
		sb_str(b, "0x");
		sb_hex(b, m->alg, 2);
		break;
	}
	sb_str(b, TR(DMRMON_KEY, " key "));
	sb_u32(b, m->key, 1);
}

static uint16_t mon_count(void) { return R_COUNT; }

static void mon_item(uint16_t i, ui_item_t *it)
{
	static const tr_id_t names[R_COUNT] = { TRN(DMRMON_CALL, "Heard"), TRN(DMRMON_TO, "To"), TRN(DMRMON_FROM, "From"),
		TRN(DMRMON_NAME, "Name"), TRN(DMRMON_CRYPT, "Privacy"), TRN(DMRMON_MODE, "Mode"), TRN(DMRMON_SLOT, "Slot, color"),
		TRN(DMRMON_BURST, "Burst"), TRN(DMRMON_SIGNAL, "Signal"), TRN(DMRMON_ERRORS, "Bit errors"),
		TRN(DMRMON_EMERGENCY, "Emergency"), TRN(DMRMON_WIDE, "Digital monitor") };
	const radio_dmr_view_t *d = &ui_view()->dmr;
	dmr_mon_view_t m;
	sbuf_t b;

	if (i >= R_COUNT)
		return;
	str_copy(it->label, sizeof it->label, tr(names[i]));
	sb_init(&b, it->value, sizeof it->value);
	if (i == R_WIDE) {
		sb_str(&b, d->hear_all_latch ? TR(VALUE_ON, "On") : TR(VALUE_OFF, "Off"));
		if (!d->active)
			it->flags |= UI_ITEM_DIM;
		return;
	}
	if (!ui_svc_dmr_mon(&m) || m.burst_ms == 0 || (i <= R_CRYPT && m.call_ms == 0)) {
		sb_chr(&b, '-');
		return;
	}
	bool now = ui_st.now_ms - m.burst_ms < DMR_MON_GAP_MS || (int32_t)(ui_st.now_ms - m.burst_ms) < 0;
	bool calls = now && (ui_st.now_ms - m.call_ms < DMR_MON_GAP_MS || (int32_t)(ui_st.now_ms - m.call_ms) < 0);

	switch (i) {
	case R_CALL:
		if (calls)
			sb_str(&b, m.data ? TR(DMRMON_DATA, "Data") : TR(DMRMON_VOICE, "Voice"));
		else
			ui_sb_age(it->value, sizeof it->value, ui_st.now_ms - m.call_ms);
		break;
	case R_TO:
	case R_FROM: {
		uint32_t id = i == R_TO ? m.dst : m.src;

		if (id == 0) {
			sb_chr(&b, '-');
			break;
		}
		if (i == R_TO)
			sb_str(&b, m.group ? "TG " : TR(DMRMON_PRIVATE, "Private "));
		sb_u32(&b, id, 1);
		break;
	}
	case R_NAME: {
		// The call stack's: the talker alias or the contact, when the call it has is this one
		const char *name = d->state == RDMR_RX || d->state == RDMR_RX_OTHER ? (d->call.src != m.src ? "" : d->alias[0] ? d->alias :
			d->call.src_name) : d->last_ms != 0 && d->last.src == m.src ? d->last.src_name : "";

		sb_str(&b, name[0] && m.src != 0 ? name : "-");
		break;
	}
	case R_CRYPT: crypt_text(&b, &m); break;
	case R_MODE: {
		static const tr_id_t modes[] = { TRN(DMRMON_DIRECT, "Direct"), TRN(DMRMON_DIRECT_TS, "Direct, 2 slots"),
			TRN(DMRMON_REPEATER, "Repeater"), TRX(DMRMON_TIER3, "Tier III"), TRX(DMRMON_CAPPLUS, "Capacity Plus") };

		sb_str(&b, tr(modes[m.mode]));
		break;
	}
	case R_SLOT:
		if (m.ts != 0) {
			sb_str(&b, "TS");
			sb_u32(&b, m.ts, 1);
			sb_chr(&b, ' ');
		}
		sb_str(&b, "CC");
		if (m.cc == 0xFF)
			sb_chr(&b, '?');
		else
			sb_u32(&b, m.cc, 1);
		break;
	case R_BURST:
		if (!now) {
			sb_chr(&b, '-');
		} else if (m.kind == DMR_BURST_VOICE) {
			sb_str(&b, TR(DMRMON_VOICE, "Voice"));
			sb_chr(&b, ' ');
			sb_chr(&b, (char)('A' + m.voice_index % 6u));
		} else {
			sb_str(&b, burst_name(&m));
		}
		break;
	case R_SIGNAL: {
		// The modem's level of the burst, or the receiver's where the modem gives none; the last one stays with the call
		static int16_t level;
		static uint32_t level_ms;

		if (now) {
			level = m.rssi_dbm != 0 ? m.rssi_dbm : ui_view()->rssi_dbm;
			level_ms = m.burst_ms;
		}
		if (level == 0 || level_ms != m.burst_ms) {
			sb_chr(&b, '-');
		} else {
			sb_i32(&b, level);
			sb_str(&b, " dBm");
		}
		break;
	}
	case R_ERRORS:
		if (m.err_permille == 0xFFFF) {
			sb_chr(&b, '-');
		} else {
			sb_u32(&b, m.err_permille / 10u, 1);
			sb_chr(&b, '.');
			sb_u32(&b, m.err_permille % 10u, 1);
			sb_str(&b, " %");
		}
		break;
	case R_EMERGENCY: sb_str(&b, m.emergency ? TR(DMRMON_YES, "Yes") : "-"); break;
	default: break;
	}
}

static void mon_select(uint16_t i, bool hold)
{
	(void)hold;
	if (i == R_WIDE)
		ui_svc_hear_all(!ui_view()->dmr.hear_all_latch);
}

const ui_scr_def_t ui_dmrmon_screen = {
	.name = "dmr-monitor", .flags = SF_LIST | SF_FIELD, .prefix = TRN(DMRMON_TITLE, "DMR monitor"),
	.hint = TRN(HINT_BACK, "Back"),
	.count = mon_count, .item = mon_item, .select = mon_select,
};
#endif
