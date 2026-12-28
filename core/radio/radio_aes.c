// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
#include "config.h"
#if CONFIG_DMR_AES
#include <string.h>
#include "board.h"
#include "codeplug/codeplug_records.h"
#include "dmr/dmrAes.h"
#include "dmr/dmrData.h"
#include "dmr/dmrPrivacy.h"
#include "radio/radio.h"
#include "radio/radio_aes.h"
#if CONFIG_P25_AES_TX
#include "radio/radio_p25.h"
#endif
#if CONFIG_NXDN_AES_TX
#include "radio/radio_nxdn.h"
#endif
#include "settings/settings.h"

static dmrAesState_t channel_keys;
static uint16_t channel_key_ref;
static uint8_t channel_key_system;
static bool channel_tx_allowed;
static dmrAesSeq_t aes_seq;		// the radio's MI sequence, every key

// A system's keys for received calls (docs/spec/dmr-voice.md 5.1, 5.3): the PI header names the key, looked up among the
// system's when a call first needs it and kept in RX_SLOT. A lookup walks the codeplug, so a key the system lacks is
// remembered too, not looked for at every burst
#define TX_SLOT		0	// a conventional channel's own key, the only one our overs use
#define RX_SLOT		1

static struct {
	uint8_t system;
	bool missing;		// it has no key miss_alg / miss_id
	uint8_t miss_alg, miss_id;
} rx_keys;

static bool rx_key(uint8_t alg, uint8_t id)
{
	uint8_t key[DMR_AES_KEY_BYTES];
	int want = alg == DMR_AES_ALG_AES256 ? DMR_AES_KEY_BYTES : CONFIG_DMR_ARC4 && alg == DMR_AES_ALG_ARC4 ? DMR_ARC4_KEY_BYTES : 0;

	if (dmrAesFindKey(&channel_keys, alg, id) >= 0)
		return true;
	if (want == 0 || (rx_keys.missing && rx_keys.miss_alg == alg && rx_keys.miss_id == id))
		return false;
	bool ok = codeplug_traffic_key(rx_keys.system, alg, id, key, sizeof key) == want &&
		  dmrAesSetKey(&channel_keys, RX_SLOT, alg, id, key);

	dmrAesWipe(key, sizeof key);
	rx_keys.missing = !ok;
	rx_keys.miss_alg = alg;
	rx_keys.miss_id = id;
	return ok;
}

// A conventional channel: received calls with any key of its system, our overs with the channel's own only
static bool channel_hook(uint8_t ambe27[27], const struct dmr_crypt_pos *pos, bool tx, void *ctx)
{
	if (!tx && !rx_key(pos->alg, pos->key_id))
		return false;
	return dmrAesCallHook(ambe27, pos, tx, ctx);
}

#if CONFIG_DMR_TRUNK_KEYS
static bool trunk_played;	// a call on the trunked channel tuned now was decrypted

static bool trunk_hook(uint8_t ambe27[27], const struct dmr_crypt_pos *pos, bool tx, void *ctx)
{
	if (tx || !rx_key(pos->alg, pos->key_id) || !dmrAesCallHook(ambe27, pos, false, ctx))
		return false;
	trunk_played = true;
	return true;
}

void radio_aes_trunk_tuned(void)
{
	trunk_played = false;
}

bool radio_aes_trunk_played(void)
{
	return trunk_played;
}
#endif

void radio_aes_start(uint32_t saved)
{
	dmrAesSeqStart(&aes_seq, saved);	// TX waits for the next reservation
}

uint8_t radio_aes_tx_deny(const channel_t *ch)
{
	if (!ch->aes_ref || channel_key_ref != ch->aes_ref || channel_key_system != ch->system || !channel_tx_allowed)
		return TXDENY_AES_KEY;
	return aes_seq.left == 0 ? TXDENY_AES_WAIT : TXDENY_NONE;
}

bool radio_aes_configure(const channel_t *ch, dmr_call_config_t *cfg)
{
	// The call stack refuses an over it can't encrypt, even if it gets past the radio task's TX check.
	cfg->tx_crypt_required = ch->kind == CODEPLUG_KIND_DMR_AES;
	if (!cfg->tx_crypt_required) {
		if (channel_key_ref != 0 || dmrAesHasKeys(&channel_keys)) {
			dmrAesClearKeys(&channel_keys);
			channel_key_ref = 0;
			channel_tx_allowed = false;
		}
#if CONFIG_DMR_TRUNK_KEYS
		if (ch->kind == CODEPLUG_KIND_DMR_TRUNK) {
			rx_keys.system = ch->system;
			rx_keys.missing = false;
			cfg->crypt = trunk_hook;
			cfg->crypt_ctx = &channel_keys;
		}
#endif
		return false;
	}

	codeplug_system_t sys;
	uint8_t block[CODEPLUG_SYS_HDR], key[DMR_AES_KEY_BYTES];
	const bool arc4 = CONFIG_DMR_ARC4 && ch->aes_ref >= CODEPLUG_AES_REF_ARC4;
	const uint8_t alg = arc4 ? DMR_AES_ALG_ARC4 : DMR_AES_ALG_AES256;
	uint8_t id = (uint8_t)(ch->aes_ref - 1);
	channel_tx_allowed = false;
	channel_key_ref = 0;
	channel_key_system = ch->system;
	dmrAesSetKey(&channel_keys, TX_SLOT, 0, 0, NULL);
	dmrAesSetKey(&channel_keys, RX_SLOT, 0, 0, NULL);
	rx_keys.system = ch->system;
	rx_keys.missing = false;
	if (ch->aes_ref && codeplug_system(ch->system, &sys, block, 0) >= 0 &&
	    sys.type == CODEPLUG_SYSTYPE_DMR_AES &&
	    codeplug_traffic_key(ch->system, alg, id, key, sizeof key) == (arc4 ? DMR_ARC4_KEY_BYTES : DMR_AES_KEY_BYTES)) {
		dmrAesSetKey(&channel_keys, TX_SLOT, alg, id, key);
		dmrAesSetTx(&channel_keys, TX_SLOT);
		channel_key_ref = ch->aes_ref;
		channel_tx_allowed = (sys.flags & CODEPLUG_SYS_TX) != 0;
	}
	dmrAesWipe(key, sizeof key);
	channel_keys.seq = &aes_seq;
	if (!dmrAesHasKeys(&channel_keys))
		return false;
	cfg->crypt = channel_hook;
	cfg->crypt_ctx = &channel_keys;
	if (!dmrAesTxKey(&channel_keys, &cfg->tx_crypt_alg, &cfg->tx_crypt_key_id))
		return false;
	cfg->crypt_mi = dmrAesNewMi;
	cfg->tx_fid = DMR_PRIVACY_FID;
	cfg->tx_svc |= DMR_PRIVACY_SERVICE_OPTION;
	return true;
}

bool radio_aes_data_config(const channel_t *ch, dmrDataPrivacy_t *out)
{
	if (ch->kind != CODEPLUG_KIND_DMR_AES)
		return false;
	memset(out, 0, sizeof(*out));
	out->mode = DMR_DATA_PRIVACY_BLOCK;
	return true;
}

// The chip, its UID zeros where the board has none
static void chip_read(hal_chip_t *chip)
{
	memset(chip, 0, sizeof(*chip));
	if (board.system == NULL || board.system->chip == NULL || !board.system->chip(chip))
		memset(chip->uid, 0, sizeof(chip->uid));
}

#if CONFIG_P25_AES_TX || CONFIG_NXDN_AES_TX
bool radio_aes_mi_ready(void)
{
	return aes_seq.next != 0 && aes_seq.left != 0;
}

static uint64_t mi_take(const uint8_t key[DMR_AES_KEY_BYTES], uint32_t use)
{
	hal_chip_t chip;
	uint32_t in[4];
	uint8_t b[AES256_BLOCK_BYTES];
	aes256_ctx_t aes;
	uint64_t mi = 0;

	dmrAesSeqSettle(&aes_seq);
	if (!radio_aes_mi_ready())
		return 0;
	// One superframe's position, as an over of one superframe takes it
	in[3] = aes_seq.tx_mi = aes_seq.next;
	aes_seq.tx_used = 1;
	dmrAesSeqSettle(&aes_seq);
	chip_read(&chip);
	_Static_assert(sizeof(chip.uid) == 12, "the UID and a position fill a block");
	memcpy(in, chip.uid, sizeof(chip.uid));
	in[0] ^= use;		// apart from any other use of the UID under this key
	memcpy(b, in, sizeof b);
	aes256Init(&aes, key);
	aes256Encrypt(&aes, b, b);
	for (int i = 0; i < 8; i++)
		mi = mi << 8 | b[i];
	dmrAesWipe(&aes, sizeof aes);
	return mi;
}
#endif

#if CONFIG_P25_AES_TX
uint64_t radio_aes_p25_mi(const uint8_t key[DMR_AES_KEY_BYTES])
{
	return mi_take(key, 0x50323541u);	// "P25A"
}
#endif

#if CONFIG_NXDN_AES_TX
uint64_t radio_aes_nxdn_seed(const uint8_t key[DMR_AES_KEY_BYTES])
{
	return mi_take(key, 0x4E584145u);	// "NXAE"
}
#endif

#if CONFIG_DPMR_AES
dmrAesSeq_t *radio_aes_dpmr_over(void)
{
	dmrAesSeqSettle(&aes_seq);
	if (!radio_aes_mi_ready())
		return NULL;
	aes_seq.tx_mi = aes_seq.next;
	aes_seq.tx_used = 0;
	return &aes_seq;
}
#endif

void radio_aes_poll(const channel_t *ch, uint32_t own_id, uint32_t now_ms)
{
	dmrAesSeqSettle(&aes_seq);
	uint32_t stored = SETTINGS_FIELD(aes_mi_res);

	if (aes_seq.pending != 0) {
		if (stored != aes_seq.pending) {
			dmrAesSeqDropPending(&aes_seq);		// overwritten by a restore: ask again
		} else if (settings_u32_is_saved(offsetof(settings_t, aes_mi_res), stored)) {
			dmrAesSeqReserved(&aes_seq, stored);
		}
		return;
	}
	// Repair a restored reservation even off AES channels, without rewinding or allocating positions.
	if (aes_seq.end != 0 && stored != aes_seq.end) {
		settings_t *st = settings_begin();
		st->aes_mi_res = aes_seq.end;
		settings_end(now_ms);
		return;
	}
	const uint8_t *key = channel_keys.keys[TX_SLOT].key;
	bool have = channel_key_ref != 0;
	if (ch->kind != CODEPLUG_KIND_DMR_AES) {
		key = NULL;
#if CONFIG_P25_AES_TX
		key = radio_p25_tx_key();
#endif
#if CONFIG_NXDN_AES_TX
		if (key == NULL)
			key = radio_nxdn_tx_key();
#endif
		have = key != NULL;
		if (!have)
			return;
	}
	if (aes_seq.next == 0) {
		if (!have)
			return;
		hal_chip_t chip;
		chip_read(&chip);
		aes_seq.next = dmrAesSeqSeed(key, chip.uid, own_id, now_ms);
	}
	uint32_t r = dmrAesSeqReserve(&aes_seq);
	if (r != 0) {
		settings_t *st = settings_begin();
		st->aes_mi_res = r;
		settings_end(now_ms);
	}
}
#endif
