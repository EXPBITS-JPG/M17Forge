// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// What the DMR signal being received says about itself (CONFIG_DMR_MONITOR, Tools > DMR monitor, docs/spec/dmr-voice.md):
// fed with every burst the modem reports, before the call stack's filters, and kept after the signal ends. It only reads
// what is sent in the clear.
#ifndef RFOUNDRY_DMR_MON_H
#define RFOUNDRY_DMR_MON_H

#include <stdbool.h>
#include <stdint.h>
#include "hal_dmr_modem.h"

#define DMR_MON_GAP_MS		1000u	// no burst this long: what comes next is another signal

typedef enum { DMR_MON_DIRECT, DMR_MON_DIRECT_TS, DMR_MON_REPEATER, DMR_MON_TIER3, DMR_MON_CAPPLUS } dmr_mon_mode_t;
// A call's encryption. NO_KEY_ID: marked private from its start with no PI header (Basic Privacy names no key on
// air); UNKNOWN: marked private and its start not heard, so a PI header may have been missed
typedef enum { DMR_MON_CLEAR, DMR_MON_NO_KEY_ID, DMR_MON_UNKNOWN, DMR_MON_PI } dmr_mon_enc_t;

typedef struct {
	uint32_t burst_ms;	// the last burst, 0: none yet
	uint32_t call_ms;	// the last one of the call or data below, 0: none yet
	uint8_t kind;		// dmr_burst_kind_t of the last burst
	uint8_t voice_index;
	uint8_t mode;		// dmr_mon_mode_t
	uint8_t ts;		// 1 or 2, 0 not known (plain direct mode has none)
	uint8_t cc;		// 0xFF not known yet
	int16_t rssi_dbm;	// 0 not known
	// The call, or the data header's addresses
	bool data;
	bool group;
	bool emergency;
	uint8_t enc;		// dmr_mon_enc_t
	uint8_t alg, key;	// DMR_MON_PI
	uint32_t src, dst;	// 0: not heard yet
	uint16_t err_permille;	// bits corrected of the voice code words in the last six bursts, 0xFFFF: not yet
} dmr_mon_view_t;

void dmr_mon_reset(void);				// another channel
void dmr_mon_burst(const dmr_burst_t *b, uint32_t now);	// the call stack's task
void dmr_mon_get(dmr_mon_view_t *out);			// any task

#endif
