// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// Tools > DMR monitor (core/dmr/call/dmr_mon.c): what each kind of burst tells, and what is kept after the signal ends
#include <stdio.h>
#include <string.h>
#include "dmr/call/dmr_mon.h"
#include "dmr/call/dmr_lc.h"
#include "dmr/call/dmr_call.h"

static int checks, failures;
#define CHECK(c) do { checks++; if (!(c)) { failures++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

const uint8_t dmr_ambe_silence[DMR_AMBE_FRAME_BYTES] = { 0xB9, 0xE8, 0x81, 0x52, 0x61, 0x73, 0x00, 0x2A, 0x6B };
static uint32_t now = 5000;
static dmr_mon_view_t v;

static dmr_burst_t burst(uint8_t kind, uint8_t sync, int8_t ts)
{
	dmr_burst_t b;

	memset(&b, 0, sizeof b);
	b.kind = kind;
	b.sync = sync;
	b.cc = 7;
	b.ts = ts;
	b.crc_ok = true;
	b.rssi_dbm = -91;
	b.len = 12;
	return b;
}

static void put(const dmr_burst_t *b)
{
	now += 60;
	dmr_mon_burst(b, now);
	dmr_mon_get(&v);
}

static void lc_header(uint8_t kind, uint8_t sync, uint8_t flco, uint8_t fid, uint8_t svc, uint32_t dst, uint32_t src)
{
	dmr_burst_t b = burst(kind, sync, 2);
	dmr_lc_t l = { .flco = flco, .fid = fid, .svc = svc, .dst = dst, .src = src };
	uint8_t lc[DMR_LC_BYTES];

	dmr_lc_pack(&l, lc);
	dmr_lc_encode_full(lc, kind == DMR_BURST_VOICE_LC_HEADER ? DMR_RS_MASK_VOICE_HEADER : DMR_RS_MASK_TERMINATOR, b.payload);
	put(&b);
}

static void voices(uint8_t sync, uint8_t flip, bool pi)
{
	for (uint8_t i = 0; i < 6; i++) {
		dmr_burst_t b = burst(DMR_BURST_VOICE, i == 0 ? sync : DMR_SYNC_NONE, 2);

		b.voice_index = i;
		b.len = DMR_VOICE_BYTES;
		b.pi = pi && i != 0;
		b.cc = i == 0 ? 0 : 7;		// voice A carries none
		for (uint8_t f = 0; f < 3; f++)
			memcpy(&b.payload[f * DMR_AMBE_FRAME_BYTES], dmr_ambe_silence, DMR_AMBE_FRAME_BYTES);
		if (i < flip)
			b.payload[0] ^= 0x80;	// C0's first bit: one error
		put(&b);
	}
}

static void pi_header(uint8_t alg, uint8_t key, bool good)
{
	dmr_burst_t b = burst(DMR_BURST_PI_HEADER, DMR_SYNC_BS, 2);

	b.payload[0] = alg;
	b.payload[1] = 0x10;
	b.payload[2] = key;
	dmr_crc16_append(b.payload, DMR_CRC_MASK_PI);
	b.payload[5] ^= good ? 0 : 1;
	put(&b);
}

int main(void)
{
	dmr_burst_t b;

	dmr_mon_get(&v);
	CHECK(v.burst_ms == 0 && v.call_ms == 0 && v.cc == 0xFF && v.err_permille == 0xFFFF);

	// A clear group call through a repeater
	lc_header(DMR_BURST_VOICE_LC_HEADER, DMR_SYNC_BS, 0, 0, 0, 214, 2140001);
	CHECK(v.mode == DMR_MON_REPEATER && v.ts == 2 && v.cc == 7 && v.rssi_dbm == -91);
	CHECK(v.group && v.dst == 214 && v.src == 2140001 && v.enc == DMR_MON_CLEAR && !v.emergency && !v.data);
	voices(DMR_SYNC_BS, 0, false);
	CHECK(v.kind == DMR_BURST_VOICE && v.voice_index == 5 && v.cc == 7 && v.mode == DMR_MON_REPEATER);
	CHECK(v.err_permille == 0);
	voices(DMR_SYNC_BS, 6, false);
	CHECK(v.err_permille == 7);	// 6 of 846 bits
	// Idle bursts after it keep the call
	uint32_t at = v.call_ms;
	b = burst(DMR_BURST_IDLE, DMR_SYNC_BS, 2);
	put(&b);
	CHECK(v.kind == DMR_BURST_VOICE && v.call_ms == at && v.src == 2140001);	// nor do they take its place
	now += DMR_MON_GAP_MS - 200;
	b.kind = DMR_BURST_CSBK;	// no gap: the same signal goes on
	put(&b);
	now += 200;
	b.kind = DMR_BURST_IDLE;
	put(&b);
	CHECK(v.kind == DMR_BURST_IDLE && v.call_ms == at && v.src == 2140001);

	// A call on the other slot waits until this one is over
	lc_header(DMR_BURST_VOICE_LC_HEADER, DMR_SYNC_BS, 0, 0, 0, 214, 2140001);
	b = burst(DMR_BURST_VOICE_LC_HEADER, DMR_SYNC_BS, 1);
	dmr_lc_encode_full((const uint8_t[9]){ 0, 0, 0, 0, 0, 9, 0, 0, 8 }, DMR_RS_MASK_VOICE_HEADER, b.payload);
	put(&b);
	CHECK(v.dst == 214 && v.src == 2140001 && v.ts == 2);
	// A damaged burst's privacy bit and color code say nothing
	b = burst(DMR_BURST_VOICE, DMR_SYNC_NONE, 2);
	b.voice_index = 3;
	b.pi = true;
	b.cc = 3;
	b.crc_ok = false;
	put(&b);
	CHECK(v.enc == DMR_MON_CLEAR && v.cc == 7);

	// Basic: private from its start, no PI header. A new caller drops the errors measured
	lc_header(DMR_BURST_VOICE_LC_HEADER, DMR_SYNC_BS, 3, 0x10, DMR_SVC_PRIVACY | DMR_SVC_EMERGENCY, 2140002, 2140003);
	CHECK(!v.group && v.enc == DMR_MON_NO_KEY_ID && v.emergency && v.err_permille == 0xFFFF);
	// AES-256 and its key ID; a damaged PI header says nothing; the call's next LCs keep it
	pi_header(0x25, 9, false);
	CHECK(v.enc == DMR_MON_NO_KEY_ID);
	pi_header(0x25, 9, true);
	CHECK(v.enc == DMR_MON_PI && v.alg == 0x25 && v.key == 9);
	lc_header(DMR_BURST_TERMINATOR_LC, DMR_SYNC_BS, 3, 0x10, DMR_SVC_PRIVACY, 2140002, 2140003);
	CHECK(v.enc == DMR_MON_PI && v.key == 9);
	// The next call has none of it
	lc_header(DMR_BURST_VOICE_LC_HEADER, DMR_SYNC_BS, 0, 0, 0, 214, 2140001);
	CHECK(v.enc == DMR_MON_CLEAR && v.alg == 0 && v.key == 0);

	// Another signal after a gap: direct mode, no slot, its start missed and private
	now += DMR_MON_GAP_MS;
	voices(DMR_SYNC_MS, 0, true);
	CHECK(v.mode == DMR_MON_DIRECT && v.ts == 0 && v.src == 0 && v.enc == DMR_MON_UNKNOWN && v.cc == 7);
	b = burst(DMR_BURST_VOICE, DMR_SYNC_NONE, 0);
	b.voice_index = 5;
	b.lc_valid = true;
	dmr_lc_pack(&(dmr_lc_t){ .flco = 0, .svc = DMR_SVC_PRIVACY, .dst = 99, .src = 5 }, b.lc);
	put(&b);
	CHECK(v.src == 5 && v.dst == 99 && v.group && v.enc == DMR_MON_UNKNOWN);
	// Two slot direct mode
	voices(DMR_SYNC_TS2, 0, false);
	CHECK(v.mode == DMR_MON_DIRECT_TS && v.ts == 2);

	// Capacity Plus: its own voice header, and its control blocks
	now += DMR_MON_GAP_MS;
	lc_header(DMR_BURST_VOICE_LC_HEADER, DMR_SYNC_BS, 4, 0x10, 0, 100, 0x050007);
	CHECK(v.mode == DMR_MON_CAPPLUS && v.group && v.dst == 100 && v.src == 7);
	now += DMR_MON_GAP_MS;
	b = burst(DMR_BURST_CSBK, DMR_SYNC_BS, 1);
	b.payload[0] = 0x80 | 62;
	b.payload[1] = 0x10;
	put(&b);
	CHECK(v.mode == DMR_MON_CAPPLUS && v.call_ms == 0);
	// Tier III; not from a control block that fails its check
	now += DMR_MON_GAP_MS;
	b.payload[0] = 0x80 | 25;
	b.payload[1] = 0;
	b.crc_ok = false;
	put(&b);
	CHECK(v.mode == DMR_MON_REPEATER);
	b.crc_ok = true;
	put(&b);
	CHECK(v.mode == DMR_MON_TIER3 && v.ts == 1);

	// A data header's addresses; a proprietary one has none
	b = burst(DMR_BURST_DATA_HEADER, DMR_SYNC_BS, 1);
	memcpy(b.payload, (const uint8_t[]){ 0x82, 0, 0, 0, 214, 0, 0, 77 }, 8);
	put(&b);
	CHECK(v.data && v.group && v.dst == 214 && v.src == 77);
	b.payload[0] = 0x0F;
	b.payload[4] = 1;
	put(&b);
	CHECK(v.dst == 214 && v.kind == DMR_BURST_DATA_HEADER);

	dmr_mon_reset();
	dmr_mon_get(&v);
	CHECK(v.burst_ms == 0 && v.src == 0 && v.cc == 0xFF);

	printf("# %s dmrMonTest: %d checks, %d failures\n", failures ? "FAILED" : "PASSED", checks, failures);
	return failures != 0;
}
