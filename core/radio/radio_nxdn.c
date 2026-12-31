// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// NXDN conventional on a channel, the radio core's side (radio_nxdn.h)
#include "config.h"
#if CONFIG_NXDN	// the whole file
#include <stddef.h>
#include <string.h>
#include "board.h"
#include "radio/radio_nxdn.h"
#include "radio/radio_bands.h"
#include "radio/radio_nxdn_mem.h"
#include "codeplug/codeplug_modes.h"
#include "codeplug/codeplug_tag.h"
#include "dmr/ambe/ambeVoice.h"
#include "dmr/call/dmr_call.h"
#include "radio/radio_air_mem.h"
#if CONFIG_NXDN_AES_TX
#include "radio/radio_aes.h"
#include "radio/radio.h"
#endif
#if CONFIG_NXDN_TRUNK_C
#include "hal_time.h"
#include "board.h"
#endif

// The 72-bit voice frame NXDN carries is the one the DMR side's voice path takes and gives (nxdn.md 5): the
// standard's second FEC test frame (7.2.1) is the DMR side's AMBE+2 silence frame
_Static_assert(NXDN_EHR_BYTES == DMR_AMBE_FRAME_BYTES, "one voice frame size");

#if !CONFIG_P25 || !defined(HAL_VOCODER_LEND_BYTES)
// The air modes' memory (radio_air_mem.h; one air mode at a time): no copy of our own. Not where P25 runs in the
// vocoder's memory: the block P25 keeps for the others then is sized for M17, D-STAR and YSF only (radio_p25.c)
#define NXDN_MEM_SHARED	1
#else
#define NXDN_MEM_SHARED	0
static radio_nxdn_mem_t own_mem;
#endif

static const radio_nxdn_settings_t defaults = {
	.rate9600 = true, .rx_ran = NXDN_RAN_ANY, .tx_ran = 1, .rx_gid = 0, .unit_id = 1, .unit_call = false,
	.tx_dst = 1, .emergency = false,
};
static radio_nxdn_settings_t set;
static nxdn_engine_t *eng;		// while running
#if CONFIG_NXDN_SCRAMBLER || CONFIG_NXDN_AES
static nxdn_keys_t *keys;		// ... and its channel's keys
#endif
static radio_nxdn_stats_t stats;
static nxdn_call_stats_t call_base;	// the call layer's counters already counted (they restart with the engine)
static air_session_stats_t air_base;
static uint32_t rx_calls_base, tx_calls_base, filler_base, rejects_base;
#if CONFIG_NXDN_TRUNK_C
#define NXDN_FOLLOW_WAIT_MS 2000u	// for a site's SITE_INFO (one every 1.04 s on air), and for a call's next frame
#define NXDN_FOLLOW_ID_MS   5000u	// ... for a control channel whose RAN is right and whose SITE_INFO isn't read yet
#define NXDN_FOLLOW_LOST_MS 6000u	// the site followed, without one good frame of its control channel

static struct {
	nxdn_trunk_system_t system_cfg;
	nxdn_trunk_control_t control;
	uint32_t traffic_hz, seen, sites_at_tune, until, control_sites;
	uint32_t follows, returns;
	uint32_t good, tuned;	// the control channel's good frames taken in, when it was tuned
	uint16_t channel, group;
	uint16_t groups[CODEPLUG_LIST_LEN + 1];
	uint8_t system, group_count;
	int control_entry;
	uint32_t adjs;		// the neighbor announcements already taken
	uint8_t near_next;	// past the stored control channels: the next learned one to try
	bool all_groups, privates, locked;
} follow;

// The sites the network announces next to its own (ADJ_SITE_INFO), kept until the radio is off or another system is
// received. One the codeplug doesn't have is hunted too, after the stored ones, where the channel plan (or the
// table) of the site that announced it gives its control channel's frequency
static struct {
	uint32_t prefix;	// the system's, as nxdn_trunk_system_t
	uint8_t system, count;
	struct {
		uint16_t site, channel;	// its Site Code, its control channel's number
		uint8_t group;		// the codeplug site whose table and plan give the frequency
		bool rate9600;
	} site[RADIO_NXDN_NEAR_MAX];
} near;

static bool rx_frequency(uint32_t hz)
{
	return hz && board_in_band(hz, false) && !radio_listen_band(hz);
}

static bool next_control(uint8_t system, const nxdn_trunk_system_t *cfg, int *at, nxdn_trunk_control_t *control)
{
	while (nxdn_trunk_control(system, cfg, at, control))
		if (rx_frequency(control->hz) && (radio_nxdn_fit(control->rate9600) & AIR_FIT_RX))
			return true;
	return false;
}

static void near_learn(const nxdn_rcch_view_t *rcch)
{
	const uint32_t site_mask = follow.system_cfg.site_max + 1u;

	if (follow.adjs == rcch->adjs)
		return;
	follow.adjs = rcch->adjs;
	for (uint8_t i = 0; i < NXDN_RCCH_ADJ; i++) {
		uint32_t location = rcch->adj[i].location, site = location & site_mask;
		uint8_t k = 0;

		if ((location & ~site_mask) != follow.system_cfg.system_prefix || site == 0 || site == site_mask)
			continue;	// an empty place, or another system's
		while (k < near.count && near.site[k].site != site)
			k++;
		if (k == RADIO_NXDN_NEAR_MAX)
			continue;
		if (k == near.count)
			near.count++;
		near.site[k].site = (uint16_t)site;
		near.site[k].channel = rcch->adj[i].channel;
		near.site[k].group = follow.control.group;
		near.site[k].rate9600 = follow.control.rate9600;
	}
}

static bool stored_site(uint32_t location)
{
	nxdn_trunk_control_t c;
	int at = -1;

	while (next_control(follow.system, &follow.system_cfg, &at, &c))
		if (c.location == location)
			return true;
	return false;
}

// The next control channel to try: the stored ones in their order, then the learned ones, and around
static bool hunt_next(void)
{
	if (follow.near_next == 0 &&
	    next_control(follow.system, &follow.system_cfg, &follow.control_entry, &follow.control))
		return true;
	while (follow.near_next < near.count) {
		uint8_t k = follow.near_next++;
		uint32_t location = near.prefix | near.site[k].site;
		uint32_t hz = nxdn_trunk_downlink(follow.system, near.site[k].group, near.site[k].channel);

		if (rx_frequency(hz) && !stored_site(location)) {
			follow.control = (nxdn_trunk_control_t){ .hz = hz, .location = location, .group = near.site[k].group,
				.ran = (uint8_t)(near.site[k].site & NXDN_CP_RAN_MAX), .rate9600 = near.site[k].rate9600 };
			return true;
		}
	}
	follow.near_next = 0;
	follow.control_entry = -1;
	return next_control(follow.system, &follow.system_cfg, &follow.control_entry, &follow.control);
}
#endif

void radio_nxdn_init(void)
{
	set = defaults;
	eng = NULL;
}

void radio_nxdn_settings(radio_nxdn_settings_t *out)
{
	*out = set;
}

void radio_nxdn_set_settings(const radio_nxdn_settings_t *s)
{
	set = *s;
	if (set.rx_ran > RADIO_NXDN_RAN_MAX)
		set.rx_ran = NXDN_RAN_ANY;
	if (set.tx_ran > RADIO_NXDN_RAN_MAX)
		set.tx_ran = 1;
	if (set.unit_id == 0 || set.unit_id > RADIO_NXDN_UNIT_MAX)
		set.unit_id = defaults.unit_id;
}

uint32_t radio_nxdn_fit(bool rate9600)
{
	return board.air != NULL ? nxdn_engine_fit(board.air, rate9600) : 0;
}

// What the board gives the engine's configuration: dPMR, or NXDN at its rate
static uint32_t cfg_fit(const nxdn_engine_cfg_t *c)
{
#if CONFIG_DPMR
	if (c->dpmr)
		return board.air != NULL ? nxdn_engine_fit_dpmr(board.air) : 0;
#endif
	return radio_nxdn_fit(c->rate9600);
}

#if CONFIG_DPMR
// dPMR Mode 1 (docs/spec/dpmr.md 3): our ID and the one called as dial strings of DMR IDs, the channel code from the
// frequency (clause 6.1.5.1: none is programmed); no own ID that maps: receive only
static void dpmr_params(const channel_t *ch, uint32_t called, nxdn_engine_cfg_t *c)
{
	c->dpmr = true;
	c->rate9600 = false;
	c->dpmr_tx.calling = nxdn_dpmr_own_id(ch);
	c->dpmr_tx.called = called;
	c->dpmr_tx.all_call = called == DPMR_ID_ALL;
	c->dpmr_tx.emergency = c->emergency;
	c->dpmr_tx.cc = dpmr_cc_from_hz(ch->tx_hz, ch->tx_hz % 6250u != 0u);
}
#endif

bool radio_nxdn_fits(void)
{
	return ((radio_nxdn_fit(false) | radio_nxdn_fit(true)) & (AIR_FIT_RX | AIR_FIT_TX)) != 0;
}

#if CONFIG_NXDN_TRUNK_C
bool radio_nxdn_trunk_fits(void)
{
	return ((radio_nxdn_fit(false) | radio_nxdn_fit(true)) & AIR_FIT_RX) != 0;
}
#endif

bool radio_nxdn_take(channel_t *ch)
{
#if CONFIG_NXDN_TRUNK_C
	if (ch->kind == CODEPLUG_KIND_NXDN_TRUNK_C) {
		nxdn_trunk_system_t cfg;
		nxdn_trunk_control_t control;
		int at = -1;

		if (!radio_nxdn_trunk_fits() || !nxdn_trunk_system(ch, &cfg) ||
		    !next_control(ch->system, &cfg, &at, &control))
			return false;
		ch->rx_hz = control.hz;
		ch->rx_only = true;
	} else
#endif
	if (ch->kind != CODEPLUG_KIND_NXDN || !radio_nxdn_fits() || radio_listen_band(ch->rx_hz))
		return false;
	ch->mode = RADIO_MODE_NXDN;
	ch->bw = RADIO_BW_12K5;
	return true;
}

bool radio_nxdn_receives(const channel_t *ch, uint16_t number)
{
	uint32_t slow = radio_nxdn_fit(false) & AIR_FIT_RX, fast = radio_nxdn_fit(true) & AIR_FIT_RX;
	nxdn_conv_cfg_t cc;

#if CONFIG_NXDN_TRUNK_C
	if (ch->kind == CODEPLUG_KIND_NXDN_TRUNK_C)
		return false;
#endif
	if (slow == fast)
		return slow != 0;	// the rate doesn't matter: no channel record to read
	return (number != 0 && nxdn_conv_load(number, ch, &cc) ? cc.conv.rate9600 : set.rate9600) ? fast != 0 : slow != 0;
}

// The engine's configuration for channel ch at number (0: the VFO): the one place NXDN parameters come from. A live
// stored NXDN channel's tag and record give them (docs/spec/nxdn-codeplug.md 2), else the settings
static void params(const channel_t *ch, uint16_t number, nxdn_engine_cfg_t *c)
{
	nxdn_conv_cfg_t cc;

	memset(c, 0, sizeof(*c));
	c->silence = dmr_ambe_silence;
#if CONFIG_NXDN_SCRAMBLER || CONFIG_NXDN_AES
	c->system = CODEPLUG_SYSTEM_NONE;
#endif
	if (number != 0 && nxdn_conv_load(number, ch, &cc)) {
		// Selective: the channel's group, all and unit calls to us; a channel that calls a unit or all keeps the
		// last two
		c->rate9600 = cc.conv.rate9600;
		c->rx_ran = cc.conv.rx_ran;
		c->tx_ran = cc.conv.tx_ran;
		if (cc.conv.squelch == NXDN_SQUELCH_SELECTIVE)
			c->rx_gid = cc.target_unit ? (uint16_t)NXDN_ID_ALL : cc.target;
		c->unit_id = cc.unit_id;
		c->tx_call_type = cc.target_unit ? NXDN_CALL_INDIVIDUAL : NXDN_CALL_GROUP;
		c->tx_dst = cc.target;
		c->tx_cipher = cc.tx_cipher;
		c->tx_key_id = cc.tx_key_id;
		if (ch->system != CODEPLUG_SYSTEM_NONE || c->tx_cipher != NXDN_CIPHER_NONE) {
			uint16_t own_id;
#if CONFIG_NXDN_SCRAMBLER || CONFIG_NXDN_AES
			c->system = ch->system;
#endif
			c->tx_inhibit = !nxdn_system_load(ch->system, &own_id);
			if (own_id && (ch->dmr_id == 0 || ch->dmr_id > NXDN_CP_UNIT_MAX))
				c->unit_id = own_id;
		}
#if CONFIG_DPMR
		if (cc.conv.dpmr)
			dpmr_params(ch, nxdn_dpmr_called(ch), c);
#endif
		return;
	}
	c->rate9600 = set.rate9600;
	c->rx_ran = set.rx_ran;
	c->tx_ran = set.tx_ran;
	c->rx_gid = set.rx_gid;
	c->unit_id = set.unit_id;
	c->tx_call_type = set.unit_call ? NXDN_CALL_INDIVIDUAL : NXDN_CALL_GROUP;
	c->tx_dst = set.tx_dst;
	c->emergency = set.emergency;
#if CONFIG_DPMR
	if (set.dpmr)
		dpmr_params(ch, DPMR_ID_ALL, c);
#endif
}

// ── Voice: the DMR side's voice path (ambeVoice.h), its sink on receive and its source on transmit. The hooks run in
// the provider's task, which is the only one feeding that path while NXDN runs (the DMR stack is stopped); the
// audio stream is started and stopped by the radio task (begin, end) ──
static void v_start(const nxdn_call_t *c, void *ctx)
{
	const dmr_voice_sink_t *s = ambeVoiceSink();

	(void)c;
	(void)ctx;
	s->begin(NULL, s->ctx);
}

static void v_voice(const uint8_t ehr[NXDN_EHR_BYTES], void *ctx)
{
	const dmr_voice_sink_t *s = ambeVoiceSink();

	(void)ctx;
	s->frame(ehr, s->ctx);
}

static void v_end(void *ctx)
{
	const dmr_voice_sink_t *s = ambeVoiceSink();

	(void)ctx;
	s->end(s->ctx);
}

static bool v_tx(uint8_t ehr[NXDN_EHR_BYTES], void *ctx)
{
	const dmr_voice_source_t *s = ambeVoiceSource();

	(void)ctx;
	return s->next(ehr, s->ctx);
}

#if CONFIG_NXDN_SCRAMBLER
static uint16_t v_key(uint8_t system, uint8_t cipher, uint8_t id, void *ctx)
{
	(void)ctx;
	(void)system;
	return cipher == NXDN_CIPHER_SCRAMBLE ? nxdn_keys_scramble(keys, id) : 0;
}
#endif

#if CONFIG_NXDN_AES
static bool v_aes_key(uint8_t system, uint8_t id, uint8_t key[AES256_KEY_BYTES], void *ctx)
{
	(void)ctx;
	(void)system;
	return nxdn_keys_aes(keys, id, key);
}
#endif

#if CONFIG_NXDN_AES_TX
// The key an AES channel transmits with, into the engine (its schedule starts with the key itself)
static void tx_key_load(void)
{
	uint8_t key[AES256_KEY_BYTES];
	bool have = eng->cfg.tx_cipher == NXDN_CIPHER_AES && nxdn_system_aes_key(eng->cfg.system, eng->cfg.tx_key_id, key);

	nxdn_engine_tx_key(eng, have ? key : NULL);
	nxdn_aes_wipe(key, sizeof key);
}

const uint8_t *radio_nxdn_tx_key(void)
{
	return eng != NULL && eng->cfg.tx_cipher == NXDN_CIPHER_AES && eng->tx_have_key ? eng->tx_aes_key.rk : NULL;
}

uint8_t radio_nxdn_tx_deny(void)
{
	if (eng == NULL || eng->cfg.tx_cipher != NXDN_CIPHER_AES)
		return TXDENY_NONE;
#if CONFIG_DPMR && !CONFIG_DPMR_AES
	if (eng->cfg.dpmr)
		return TXDENY_AES_KEY;		// this build can't encrypt dPMR
#endif
	return radio_nxdn_tx_key() == NULL ? TXDENY_AES_KEY : radio_aes_mi_ready() ? TXDENY_NONE : TXDENY_AES_WAIT;
}
#endif

static const nxdn_engine_hooks_t voice_hooks = {
	.rx_start = v_start, .rx_voice = v_voice, .rx_end = v_end, .tx_voice = v_tx,
#if CONFIG_NXDN_SCRAMBLER
	.traffic_key = v_key,
#endif
#if CONFIG_NXDN_AES
	.aes_key = v_aes_key,
#endif
};

// The encoder runs from the header on, so the first voice frames are ready when the engine asks
static void voice_tx(bool on)
{
	const dmr_voice_source_t *s = ambeVoiceSource();

	if (on)
		s->begin(s->ctx);
	else
		s->end(s->ctx);
}

static radio_nxdn_mem_t *mem_get(void)
{
#if NXDN_MEM_SHARED
	size_t len = 0;
	void *m = radio_air_idle_mem(&len);

	if (m == NULL || len < sizeof(radio_nxdn_mem_t) || ((uintptr_t)m & 7u) != 0)
		return NULL;
	return m;
#else
	return &own_mem;
#endif
}

// Selective squelch on a stored channel plays its RX group list's groups too (docs/spec/nxdn-codeplug.md 2.1)
static void groups_load(const channel_t *ch, uint16_t number, nxdn_engine_cfg_t *cfg)
{
	if (number == 0 || ch->kind != CODEPLUG_KIND_NXDN || cfg->rx_gid == 0)
		return;
	cfg->rx_groups = codeplug_channel_groups16(ch, &cfg->rx_ngroups);
}

bool radio_nxdn_begin(const channel_t *ch, uint16_t number)
{
	nxdn_engine_cfg_t cfg;

	radio_nxdn_end();
	stats.begins++;
	params(ch, number, &cfg);
#if CONFIG_NXDN_TRUNK_C
	memset(&follow, 0, sizeof follow);
	if (ch->kind == CODEPLUG_KIND_NXDN_TRUNK_C) {
		uint8_t b[1 + CODEPLUG_TAG_HEAD_MAX];
		int len = codeplug_tag_params(number, ch, b, 1);

		follow.system = ch->system;
		follow.control_entry = -1;
		if (len < 0 || !nxdn_trunk_system(ch, &follow.system_cfg) ||
		    !next_control(follow.system, &follow.system_cfg, &follow.control_entry, &follow.control)) {
			stats.begin_fails++;
			return false;
		}
		if (near.system != follow.system || near.prefix != follow.system_cfg.system_prefix) {
			memset(&near, 0, sizeof near);
			near.system = follow.system;
			near.prefix = follow.system_cfg.system_prefix;
		}
		follow.all_groups = len >= 1 && (b[0] & 1) != 0;
		follow.privates = len >= 1 && (b[0] & 2) != 0;
		follow.group_count = (uint8_t)nxdn_trunk_groups(ch, follow.groups);
		follow.tuned = hal_millis();
		follow.until = follow.tuned + NXDN_FOLLOW_WAIT_MS;
		cfg.trunk = cfg.tx_inhibit = true;
#if CONFIG_DPMR
		cfg.dpmr = false;	// the settings' dPMR is for the VFO
#endif
		cfg.rate9600 = follow.control.rate9600;
		cfg.unit_id = follow.system_cfg.unit_id;
		cfg.rx_gid = 0;	// the traffic receiver matches the destination in the grant
		cfg.tx_dst = follow.group_count ? follow.groups[0] : 0;
		cfg.tx_call_type = NXDN_CALL_GROUP;
		if (ch->rx_hz != follow.control.hz) {
			const subtone_t no_tone = { TONE_NONE, 0 };

			board.radio->rx(follow.control.hz, RADIO_BW_12K5, &no_tone);
		}
	}
#endif
	radio_nxdn_mem_t *m = mem_get();
	eng = m != NULL ? &m->eng : NULL;
	if (eng == NULL || board.air == NULL || cfg_fit(&cfg) == 0) {
		eng = NULL;
		stats.begin_fails++;
		return false;
	}
	groups_load(ch, number, &cfg);
#if CONFIG_NXDN_SCRAMBLER || CONFIG_NXDN_AES
	keys = &m->keys;
	nxdn_keys_load(keys, cfg.system, cfg.tx_key_id);
#endif
	ambeVoiceStart();	// before the engine: its first call may come at once
	if (!nxdn_engine_begin(eng, board.air, &cfg, &voice_hooks, NULL)) {
		ambeVoiceStop();
		eng = NULL;
		stats.begin_fails++;
		return false;
	}
#if CONFIG_NXDN_AES_TX
	tx_key_load();
#endif
	memset(&call_base, 0, sizeof(call_base));
	memset(&air_base, 0, sizeof(air_base));
	rx_calls_base = tx_calls_base = filler_base = rejects_base = 0;
	return true;
}

void radio_nxdn_end(void)
{
	if (eng == NULL)
		return;
	nxdn_engine_end(eng);	// the provider closed: no hook runs after this
#if CONFIG_NXDN_SCRAMBLER || CONFIG_NXDN_AES
	nxdn_aes_wipe(keys, sizeof *keys);
#endif
	ambeVoiceStop();
	eng = NULL;
}

bool radio_nxdn_running(void)
{
	return eng != NULL;
}

void radio_nxdn_retuned(void)
{
	if (eng != NULL)
		nxdn_engine_retuned(eng);
}

void radio_nxdn_apply(const channel_t *ch, uint16_t number)
{
	nxdn_engine_cfg_t cfg;

	if (eng == NULL || nxdn_engine_tx_state(eng) != AIR_TX_IDLE)
		return;
#if CONFIG_NXDN_TRUNK_C
	if (eng->cfg.trunk)
		return;
#endif
	params(ch, number, &cfg);
#if CONFIG_NXDN_SCRAMBLER || CONFIG_NXDN_AES
	// The keys are the session's: another system, or key to transmit with, is a new session
	if (cfg.system != eng->cfg.system || cfg.tx_cipher != eng->cfg.tx_cipher || cfg.tx_key_id != eng->cfg.tx_key_id) {
		radio_nxdn_begin(ch, number);
		return;
	}
#endif
	bool dpmr_changed = false;
#if CONFIG_DPMR
	dpmr_changed = cfg.dpmr != eng->cfg.dpmr;
	if (cfg.dpmr && !dpmr_changed) {
		eng->cfg.dpmr_tx = cfg.dpmr_tx;	// IDs and channel code: read when the next call begins
		eng->cfg.tx_inhibit = cfg.tx_inhibit;
		return;
	}
#endif
	if (cfg.rate9600 != eng->cfg.rate9600 || dpmr_changed) {
		radio_nxdn_begin(ch, number);	// the mode is the session's: a new rate is a new session
		return;
	}
	groups_load(ch, number, &cfg);
	nxdn_engine_set(eng, &cfg);
#if CONFIG_NXDN_AES_TX
	tx_key_load();
#endif
}

// The engine's counters into ours; they restart with each engine, so ours add what moved since the last look
static void count(const nxdn_engine_view_t *ev)
{
	const air_session_stats_t *a = &eng->session.stats;
#if CONFIG_DPMR
	// dPMR's call layer in the same memory: its frames and voice as NXDN's, a failed CCH as a failed SACCH
	nxdn_call_stats_t dc;
	if (eng->cfg.dpmr) {
		memset(&dc, 0, sizeof dc);
		dc.calls = eng->drx.stats.calls;
		dc.frames = eng->drx.stats.frames;
		dc.sacch_fail = eng->drx.stats.cch_fail;
		dc.voice = eng->drx.stats.voice;
	}
	const nxdn_call_stats_t *c = eng->cfg.dpmr ? &dc : &eng->rx.stats;
	uint32_t rejects = eng->cfg.dpmr ? 0u : eng->rx.rx.ran_rejects;
#else
	const nxdn_call_stats_t *c = &eng->rx.stats;
	uint32_t rejects = eng->rx.rx.ran_rejects;
#endif

	stats.rx_calls += ev->rx_calls - rx_calls_base;
	stats.tx_calls += ev->tx_calls - tx_calls_base;
	stats.tx_filler += ev->tx_filler - filler_base;
	rx_calls_base = ev->rx_calls;
	tx_calls_base = ev->tx_calls;
	filler_base = ev->tx_filler;
	stats.frames += c->frames - call_base.frames;
	stats.lich_fail += c->lich_fail - call_base.lich_fail;
	stats.sacch_fail += c->sacch_fail - call_base.sacch_fail;
	stats.facch_fail += c->facch_fail - call_base.facch_fail;
	stats.voice += c->voice - call_base.voice;
	stats.voice_held += c->voice_held - call_base.voice_held;
	stats.fec_bits += c->fec_bits - call_base.fec_bits;
	call_base = *c;
	stats.ran_rejects += rejects - rejects_base;
	rejects_base = rejects;
	stats.rx_chunks += a->rx_chunks - air_base.rx_chunks;
	stats.tx_underruns += a->tx_underruns - air_base.tx_underruns;
	stats.tx_syms += a->tx_syms - air_base.tx_syms;
	air_base = *a;
}

#if CONFIG_NXDN_TRUNK_C
static bool follow_tune(uint32_t hz, uint16_t dst, bool individual)
{
	static const subtone_t no_tone = { TONE_NONE, 0 };

	nxdn_engine_end(eng);
	board.radio->rx(hz, RADIO_BW_12K5, &no_tone);
	memset(&call_base, 0, sizeof call_base);
	memset(&air_base, 0, sizeof air_base);
	rejects_base = 0;
	return nxdn_engine_rcch_open(eng, board.air, follow.control.rate9600, follow.control.ran, dst, individual);
}

static void follow_control(const nxdn_rcch_view_t *rcch, uint32_t now, bool hunt)
{
	if (hunt) {
		follow.locked = false;
		if (!hunt_next()) {
			stats.begin_fails++;
			radio_nxdn_end();
			return;
		}
	}
	if (follow.traffic_hz)
		follow.returns++;
	follow.traffic_hz = 0;
	follow.channel = follow.group = 0;
	follow.sites_at_tune = follow.control_sites = rcch->sites;
	follow.seen = rcch->grants;
	follow.good = rcch->frames - rcch->crc_fail;
	follow.tuned = now;
	follow.until = now + (follow.locked ? NXDN_FOLLOW_LOST_MS : NXDN_FOLLOW_WAIT_MS);
	if (!follow_tune(follow.control.hz, 0, false)) {
		stats.begin_fails++;
		radio_nxdn_end();
	}
}

static bool wanted_grant(const nxdn_rcch_grant_t *grant)
{
	if (!grant->dst)
		return false;
	if (grant->call_type == NXDN_CALL_INDIVIDUAL)
		return grant->dst == follow.system_cfg.unit_id;
	if (grant->call_type != NXDN_CALL_GROUP && grant->call_type != NXDN_CALL_BROADCAST)
		return false;
	if (follow.all_groups || grant->dst == NXDN_ID_ALL)
		return true;
	for (uint8_t i = 0; i < follow.group_count; i++)
		if (follow.groups[i] == grant->dst)
			return true;
	return false;
}

static void follow_tick(const nxdn_engine_view_t *ev, uint32_t now)
{
	const nxdn_rcch_view_t *rcch = &ev->rcch;

	if (follow.traffic_hz) {
		if (ev->rx_active && ev->rx.have_vcall && ev->rx.vcall.dst == follow.group)
			follow.until = now + NXDN_FOLLOW_WAIT_MS;
		if (eng->rx.traffic_disc || (int32_t)(now - follow.until) >= 0)
			follow_control(rcch, now, false);
		return;
	}

	uint32_t pending = rcch->grants - follow.seen;
	follow.seen = rcch->grants;
	bool named = rcch->sites != follow.sites_at_tune;	// a SITE_INFO since the tune
	bool site_ok = named && rcch->location == follow.control.location && rcch->site_ran == follow.control.ran;
	uint32_t good = rcch->frames - rcch->crc_fail;
	bool heard = good != follow.good && rcch->ran == follow.control.ran;

	follow.good = good;
	if (named && !site_ok)
		follow.locked = false;	// another site on the frequency
	// The site followed is back from a call: its RAN is enough, its next SITE_INFO can be a second or more away
	if (follow.locked)
		site_ok = true;
	if (heard && follow.locked)
		follow.until = now + NXDN_FOLLOW_LOST_MS;
	else if (heard && !named && now - follow.tuned < NXDN_FOLLOW_ID_MS)
		follow.until = now + NXDN_FOLLOW_WAIT_MS;
	if (site_ok && rcch->sites != follow.control_sites) {
		follow.control_sites = rcch->sites;
		follow.until = now + NXDN_FOLLOW_LOST_MS;
	}
	if ((int32_t)(now - follow.until) >= 0) {
		follow_control(rcch, now, true);
		return;
	}
	if (!site_ok || follow.control.direct)
		return;
	follow.locked = true;
	near_learn(rcch);
	if (pending > NXDN_RCCH_GRANT_LOG)
		pending = NXDN_RCCH_GRANT_LOG;
	// The wanted calls, then (with the channel set to) the private calls between others: a group's goes first
	for (uint32_t n = 0; n < (follow.privates ? 2 * pending : pending); n++) {
		const nxdn_rcch_grant_t *grant = &rcch->grant[(rcch->grants - pending + n % pending) % NXDN_RCCH_GRANT_LOG];
		bool other = n >= pending;

		uint8_t voice_mode = follow.control.rate9600 ? NXDN_VOICE_9600_EHR : NXDN_VOICE_4800_EHR;
		if (grant->ran != rcch->site_ran || grant->voice_mode != voice_mode ||
		    !(other ? grant->dst && grant->call_type == NXDN_CALL_INDIVIDUAL : wanted_grant(grant)))
			continue;

		uint32_t hz = nxdn_trunk_downlink(follow.system, follow.control.group, grant->channel);
		if (!rx_frequency(hz))
			continue;
		follow.traffic_hz = hz;
		if (!follow_tune(hz, grant->dst, grant->call_type == NXDN_CALL_INDIVIDUAL)) {
			follow_control(rcch, now, false);
			return;
		}
		follow.channel = grant->channel;
		follow.group = grant->dst;
		follow.until = now + NXDN_FOLLOW_WAIT_MS;
		follow.follows++;
		return;
	}
}
#endif

// The engine's configuration as settings: what the screen, the view and the debug link show
static void cfg_settings(const nxdn_engine_cfg_t *c, radio_nxdn_settings_t *out)
{
	out->rate9600 = c->rate9600;
#if CONFIG_DPMR
	out->dpmr = c->dpmr;
#else
	out->dpmr = false;
#endif
	out->rx_ran = c->rx_ran;
	out->tx_ran = c->tx_ran;
	out->rx_gid = c->rx_gid;
	out->unit_id = c->unit_id;
	out->unit_call = c->tx_call_type == NXDN_CALL_INDIVIDUAL;
	out->tx_dst = c->tx_dst;
	out->emergency = c->emergency;
}

bool radio_nxdn_in_force(radio_nxdn_settings_t *out)
{
	nxdn_engine_t *e = eng;

	if (e == NULL)
		return false;
	cfg_settings(&e->cfg, out);
	return true;
}

// What the screen shows of the parameters: the RANs, the rate and what PTT calls. Those in force while the engine runs
// (a stored channel's own), else the settings
static void settings_view(radio_nxdn_view_t *n)
{
	radio_nxdn_settings_t s = set;

	if (eng != NULL)
		cfg_settings(&eng->cfg, &s);
	n->rx_ran = s.rx_ran;
	n->tx_ran = s.tx_ran;
	n->talk = s.tx_dst;
	n->fit = (uint16_t)radio_nxdn_fit(s.rate9600);
	if (s.unit_call)
		n->flags |= RADIO_NXDN_TALK_UNIT;
	if (s.rate9600)
		n->flags |= RADIO_NXDN_9600;
#if CONFIG_DPMR
	n->dpmr = s.dpmr;
	if (s.dpmr) {
		const dpmr_tx_cfg_t *t = eng != NULL && eng->cfg.dpmr ? &eng->cfg.dpmr_tx : NULL;

		if (board.air != NULL)
			n->fit = (uint16_t)nxdn_engine_fit_dpmr(board.air);
		n->dpmr_cc = t != NULL ? t->cc : 0;
		if (t == NULL || !dpmr_dial_from_id(t->called, n->dpmr_talk))
			memcpy(n->dpmr_talk, "*******", 8);
	}
#endif
}

bool radio_nxdn_poll(radio_nxdn_view_t *v)
{
	nxdn_engine_view_t ev;
	radio_nxdn_view_t n;

	if (eng == NULL) {
		n = *v;		// the last call heard stays
		n.flags = 0;
		n.tx = AIR_TX_IDLE;
	} else {
		nxdn_engine_view(eng, &ev);
		count(&ev);
#if CONFIG_NXDN_TRUNK_C
		if (eng->cfg.trunk) {
			follow_tick(&ev, hal_millis());
			if (eng)
				nxdn_engine_view(eng, &ev);
			else
				ev.rx_active = ev.rx_played = false;
		}
#endif
		memset(&n, 0, sizeof(n));
		n.flags = eng ? RADIO_NXDN_ON : 0;
		if (ev.rx_active) {
			n.flags |= RADIO_NXDN_RX;
			if (ev.rx_played)
				n.flags |= RADIO_NXDN_PLAYED;
		}
		if (ev.rx.iv || (ev.rx.have_vcall && ev.rx.vcall.cipher != NXDN_CIPHER_NONE))
			n.flags |= RADIO_NXDN_ENC;
		if (ev.rx.late)
			n.flags |= RADIO_NXDN_LATE;
		if (ev.rx.have_vcall && ev.rx.vcall.call_type == NXDN_CALL_INDIVIDUAL)
			n.flags |= RADIO_NXDN_UNIT;
#if CONFIG_NXDN_AES
		n.aes_wait = ev.rx_active && ev.rx.have_vcall && ev.rx.vcall.cipher == NXDN_CIPHER_AES && !ev.rx.aes_ready &&
			     (ev.rx.dpmr || eng->rx.aes_have_key);
#if CONFIG_DPMR_AES
		if (ev.rx.dpmr)
			n.aes_wait = ev.rx.iv ? ev.rx_active && eng->drx.aes_tries < DPMR_AES_TRIES : n.aes_wait && eng->drx.aes_have_key;
#endif
#endif
		n.tx = ev.tx;
		n.ran = ev.rx.ran;
		n.src = ev.rx.have_vcall ? ev.rx.vcall.src : 0;
		n.dst = ev.rx.have_vcall ? ev.rx.vcall.dst : 0;
		n.emergency = ev.rx_active && ev.rx.have_vcall && (ev.rx.vcall.cc_opt & NXDN_CC_EMERGENCY) != 0;
#if CONFIG_DPMR
		if (ev.rx.dpmr) {
			n.src = n.dst = 0;
			if (!ev.rx.dpmr_calling || !dpmr_dial_from_id(ev.rx.dpmr_calling, n.dpmr_src))
				n.dpmr_src[0] = 0;
			if (!ev.rx.dpmr_called || !dpmr_dial_from_id(ev.rx.dpmr_called, n.dpmr_dst))
				n.dpmr_dst[0] = 0;
		}
#endif
#if CONFIG_NXDN_TRUNK_C
		n.rcch = eng ? &eng->view.rcch : NULL;
#endif
	}
#if CONFIG_NXDN_TRUNK_C
	n.follow_location = follow.control.location;
	n.follow_control_hz = follow.control.hz;
	n.follow_hz = eng ? follow.traffic_hz : 0;
	n.follow_channel = follow.channel;
	n.follow_group = follow.group;
	n.follow_locked = eng != NULL && follow.locked;
	n.follow_unit = n.follow_hz != 0 && eng->rx.traffic_individual;
	n.follow_site = (uint16_t)(follow.control.location & (follow.system_cfg.site_max + 1u));
	n.near_count = eng != NULL && eng->cfg.trunk ? near.count : 0;
	for (uint8_t i = 0; i < n.near_count; i++)
		n.near_site[i] = near.site[i].site;
	n.follows = follow.follows;
	n.returns = follow.returns;
#endif
	settings_view(&n);
#if CONFIG_NXDN_AES_TX
	n.tx_enc = eng != NULL && eng->cfg.tx_cipher == NXDN_CIPHER_AES;
#endif
	bool changed = memcmp(&n, v, sizeof(n)) != 0;
	*v = n;
	return changed;
}

static bool nxdn_no_tx(void)
{
#if CONFIG_DPMR
	if (eng != NULL && eng->cfg.dpmr && eng->cfg.dpmr_tx.calling == 0)
		return true;	// no own ID that maps to a dPMR address
#endif
#if CONFIG_NXDN_TRUNK_C
	if (eng != NULL && eng->cfg.trunk)
		return true;
#endif
	return eng != NULL && (eng->session.fit & AIR_FIT_TX) == 0;
}

static bool nxdn_tx_prepare(void)
{
#if CONFIG_NXDN_AES_TX
	const uint8_t *key = radio_nxdn_tx_key();

#if CONFIG_DPMR_AES
	if (key != NULL && eng->cfg.dpmr && nxdn_engine_tx_state(eng) == AIR_TX_IDLE)
		eng->tx_seq = radio_aes_dpmr_over();
	else
#endif
	if (key != NULL && nxdn_engine_tx_state(eng) == AIR_TX_IDLE)
		eng->tx_seed = radio_aes_nxdn_seed(key);
#endif
	if (eng == NULL || !nxdn_engine_tx_prepare(eng))
		return false;
	voice_tx(true);
	return true;
}

static bool nxdn_tx_go(void)
{
	return eng != NULL && nxdn_engine_tx_go(eng);
}

static void nxdn_tx_stop(void)
{
	if (eng != NULL) {
		voice_tx(false);	// the engine fills the frame on air with silence
		nxdn_engine_tx_stop(eng);
	}
}

static void nxdn_tx_abort(void)
{
	if (eng != NULL) {
		voice_tx(false);
		nxdn_engine_tx_abort(eng);
	}
}

static uint8_t nxdn_tx_state(void)
{
	return eng != NULL ? (uint8_t)nxdn_engine_tx_state(eng) : (uint8_t)AIR_TX_IDLE;
}

static void nxdn_tx_clear(void)
{
	if (eng != NULL) {
		voice_tx(false);
		nxdn_engine_tx_clear(eng);
	}
}

const radio_air_ops_t radio_nxdn_air = {
	radio_nxdn_running, nxdn_no_tx, nxdn_tx_prepare, nxdn_tx_go, nxdn_tx_stop, nxdn_tx_abort, nxdn_tx_state,
	nxdn_tx_clear,
};

void radio_nxdn_stats(radio_nxdn_stats_t *out)
{
	*out = stats;
}

void radio_nxdn_reset_stats(void)
{
	memset(&stats, 0, sizeof(stats));
}

#endif	// CONFIG_NXDN
