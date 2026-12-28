// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
#include "config.h"
#if CONFIG_DMR_MONITOR
#include <string.h>
#include "dmr/call/dmr_mon.h"
#include "dmr/call/dmr_lc.h"
#include "dmr/ambe/ambeFec.h"

#define FID_MOTOROLA		0x10u
#define CSBKO_C_ALOHA		25u	// Tier III control channel (TS 102 361-4)
#define CSBKO_C_BCAST		40u
#define CSBKO_CAP_NEIGHBORS	59u	// Capacity Plus, sent with FID 0x10
#define CSBKO_CAP_STATUS	62u
#define CODE_BITS		(3u * (24u + 23u))	// a burst's bits under a Golay code: C0 and C1 of three frames
#define FAILED_BITS		4u	// a C0 past correction had at least these

static dmr_mon_view_t m = { .cc = 0xFF, .err_permille = 0xFFFF };
static uint32_t seq;		// odd while m changes
static uint16_t errs;
static uint8_t bursts;
static int8_t call_ts;		// the slot the call shown is on, 0 not known
// The voice code words are only decoded while somebody looks: bursts left since the last dmr_mon_get
#define WATCH_BURSTS		50u
static volatile uint8_t watch;

static void start(void) { __atomic_store_n(&seq, seq + 1u, __ATOMIC_RELAXED); __atomic_thread_fence(__ATOMIC_SEQ_CST); }
static void done(void) { __atomic_thread_fence(__ATOMIC_SEQ_CST); __atomic_store_n(&seq, seq + 1u, __ATOMIC_RELAXED); }

void dmr_mon_get(dmr_mon_view_t *out)
{
	uint32_t s;

	watch = WATCH_BURSTS;
	// A burst comes every 30 ms at most, and is taken in well under one: a few tries always meet a quiet moment
	for (uint8_t i = 0; i < 4u; i++) {
		s = __atomic_load_n(&seq, __ATOMIC_ACQUIRE);
		*out = m;
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		if ((s & 1u) == 0 && s == __atomic_load_n(&seq, __ATOMIC_RELAXED))
			return;
	}
}

static void call_clear(void)
{
	m.data = m.group = m.emergency = false;
	m.enc = DMR_MON_CLEAR;
	m.alg = m.key = 0;
	m.src = m.dst = 0;
	m.err_permille = 0xFFFF;
	errs = bursts = 0;
}

void dmr_mon_reset(void)
{
	start();
	memset(&m, 0, sizeof m);
	m.cc = 0xFF;
	call_clear();
	done();
}

static void call_lc(const uint8_t raw[DMR_LC_BYTES], bool header)
{
	uint8_t lc[DMR_LC_BYTES];
	dmr_lc_t l;

	memcpy(lc, raw, sizeof lc);
	dmr_lc_plain(lc, header);
	if (!dmr_lc_is_voice(lc))
		return;
	dmr_lc_unpack(lc, &l);
	bool group = l.flco == DMR_FLCO_GROUP_VOICE;
	if (m.data || m.src != l.src || m.dst != l.dst || m.group != group) {
		uint8_t enc = m.enc, alg = m.alg, key = m.key;
		bool early = m.src == 0 && !m.data && enc == DMR_MON_PI;	// a PI header heard before any LC is this call's

		call_clear();
		if (early) {
			m.enc = enc;
			m.alg = alg;
			m.key = key;
		}
	}
	m.src = l.src;
	m.dst = l.dst;
	m.group = group;
	m.emergency = (l.svc & DMR_SVC_EMERGENCY) != 0;
	if (m.enc != DMR_MON_PI) {
		if ((l.svc & DMR_SVC_PRIVACY) == 0)
			m.enc = DMR_MON_CLEAR;
		else if (header)
			m.enc = DMR_MON_NO_KEY_ID;
		else if (m.enc == DMR_MON_CLEAR)
			m.enc = DMR_MON_UNKNOWN;
	}
}

static bool header_lc(const dmr_burst_t *b, uint8_t mask, uint8_t lc[DMR_LC_BYTES])
{
	if (b->len >= DMR_LC_FULL_BYTES)
		return dmr_lc_decode_full(b->payload, mask, lc) >= 0;
	if (!b->lc_valid || !b->crc_ok)
		return false;
	memcpy(lc, b->lc, DMR_LC_BYTES);
	return true;
}

static void voice(const dmr_burst_t *b)
{
	uint8_t frames[3][AMBE_FRAME_BYTES], bits[AMBE_PARAM_BITS];

	if (b->pi && b->crc_ok && b->voice_index % 6u != 0 && m.enc == DMR_MON_CLEAR)	// not a damaged EMB's bit
		m.enc = DMR_MON_UNKNOWN;
	if (b->lc_valid)
		call_lc(b->lc, false);
	if (b->len < DMR_VOICE_BYTES)
		return;
	if (watch == 0) {
		errs = bursts = 0;
		return;
	}
	watch--;
	ambeBurstSplit(b->payload, frames);
	for (uint8_t i = 0; i < 3u; i++) {
		ambe_fec_result_t r;

		(void)ambeFecDecode(frames[i], bits, &r);
		errs = (uint16_t)(errs + (r.c0_failed ? FAILED_BITS : r.c0_errors) + r.c1_errors);
	}
	if (++bursts == 6u) {
		m.err_permille = (uint16_t)((errs * 1000u + 3u * CODE_BITS) / (6u * CODE_BITS));
		errs = bursts = 0;
	}
}

// Which kind of system a control block belongs to, if it says
static void csbk(const dmr_burst_t *b)
{
	if (!b->crc_ok || b->len < 10u)
		return;
	uint8_t op = b->payload[0] & 0x3Fu, fid = b->payload[1];

	if (fid == 0 && b->sync == DMR_SYNC_BS && (op == CSBKO_C_ALOHA || op == CSBKO_C_BCAST))
		m.mode = DMR_MON_TIER3;
	else if (fid == FID_MOTOROLA && (op == CSBKO_CAP_NEIGHBORS || op == CSBKO_CAP_STATUS))
		m.mode = DMR_MON_CAPPLUS;
}

void dmr_mon_burst(const dmr_burst_t *b, uint32_t now)
{
	uint8_t lc[DMR_LC_BYTES];

	start();
	if (m.burst_ms == 0 || now - m.burst_ms >= DMR_MON_GAP_MS) {
		memset(&m, 0, sizeof m);
		m.cc = 0xFF;
		call_clear();
	}
	bool calls = m.call_ms != 0 && now - m.call_ms < DMR_MON_GAP_MS;

	m.burst_ms = now | 1u;		// 0 is none
	// A repeater sends both slots: the other one's bursts, or idles where the slot isn't known, don't take a call's place
	if (calls && ((b->ts > 0 && call_ts != 0 && b->ts != call_ts) || b->kind == DMR_BURST_IDLE)) {
		if (b->kind == DMR_BURST_CSBK)
			csbk(b);
		done();
		return;
	}
	m.kind = b->kind;
	m.voice_index = b->voice_index;
	if (b->rssi_dbm != 0)
		m.rssi_dbm = b->rssi_dbm;
	// Voice A has the sync in the color code's place
	if (b->crc_ok && (b->kind != DMR_BURST_VOICE || b->voice_index % 6u != 0))
		m.cc = b->cc;
	// Voice B to F have no sync of their own: they keep what the last one said
	if (b->sync == DMR_SYNC_BS) {
		if (m.mode < DMR_MON_REPEATER)
			m.mode = DMR_MON_REPEATER;
	} else if (b->sync == DMR_SYNC_TS1 || b->sync == DMR_SYNC_TS2) {
		m.mode = DMR_MON_DIRECT_TS;
		m.ts = b->sync == DMR_SYNC_TS1 ? 1 : 2;
	}
	if (m.mode >= DMR_MON_REPEATER && b->ts > 0)
		m.ts = (uint8_t)b->ts;

	switch (b->kind) {
	case DMR_BURST_VOICE:
		voice(b);
		m.call_ms = m.burst_ms;
		break;
	case DMR_BURST_VOICE_LC_HEADER:
	case DMR_BURST_TERMINATOR_LC:
		if (!header_lc(b, b->kind == DMR_BURST_VOICE_LC_HEADER ? DMR_RS_MASK_VOICE_HEADER : DMR_RS_MASK_TERMINATOR, lc))
			break;
		if (lc[1] == FID_MOTOROLA && ((lc[0] & 0x3Fu) == 4u || (lc[0] & 0x3Fu) == 7u))
			m.mode = DMR_MON_CAPPLUS;	// its own forms of a call's LC (dmr_lc_plain)
		call_lc(lc, b->kind == DMR_BURST_VOICE_LC_HEADER);
		m.call_ms = m.burst_ms;
		break;
	case DMR_BURST_PI_HEADER:
		if (b->len < 12u || dmr_crc_ccitt(b->payload, 10) !=
				    (uint16_t)(((b->payload[10] << 8) | b->payload[11]) ^ DMR_CRC_MASK_PI))
			break;
		m.enc = DMR_MON_PI;
		m.alg = b->payload[0];
		m.key = b->payload[2];
		break;
	case DMR_BURST_CSBK:
		csbk(b);
		break;
	case DMR_BURST_DATA_HEADER:
		// Its addresses, but for a proprietary header (format 15), which has none
		if (!b->crc_ok || b->len < 10u || (b->payload[0] & 0x0Fu) == 0x0Fu)
			break;
		call_clear();
		m.data = true;
		m.group = (b->payload[0] & 0x80u) != 0;
		m.dst = (uint32_t)b->payload[2] << 16 | (uint32_t)b->payload[3] << 8 | b->payload[4];
		m.src = (uint32_t)b->payload[5] << 16 | (uint32_t)b->payload[6] << 8 | b->payload[7];
		m.call_ms = m.burst_ms;
		break;
	default:
		break;
	}
	if (m.call_ms == m.burst_ms)
		call_ts = b->ts;
	done();
}
#endif
