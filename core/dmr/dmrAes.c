// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
/*
 * DMR voice encryption with AES-256 (docs/spec/dmr-voice.md 5.1). The AES core (crypto/aes256.c) is written from
 * FIPS-197; the DMRA keystream layout was worked out on the bench from on-air captures (no other implementation's
 * source was used). ARC4's key layout, skip and LFSR taps follow donttellmeimcute's RadioFoundry fork (GPL-3.0), checked
 * with a keystream DSD-FME gave for a public recording (tests/host/dmrAesTest.c).
 */

#include <string.h>
#include "config.h"
#include "crypto/rc4.h"
#include "dmr/dmrAes.h"
#include "dmr/dmrPrivacy.h"
#include "dmr/ambe/ambeFec.h"
#include "dmr/call/dmr_call.h"

// --- The DMRA scheme ---

#define TAPS_AES	0x80200003u
#define TAPS_ARC4	0x8000000Au

static uint32_t mi_next(uint32_t w, uint32_t taps)
{
	for (int i = 0; i < 32; i++) {
		uint32_t t = w & taps;

		t ^= t >> 16;
		t ^= t >> 8;
		t ^= t >> 4;
		t ^= t >> 2;
		t ^= t >> 1;
		w = (w << 1) | (t & 1u);
	}
	return w;
}

uint32_t dmrAesMiNext(uint32_t w)
{
	return mi_next(w, TAPS_AES);
}

static void put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static void iv_words(uint32_t mi, uint32_t sf, uint32_t taps, uint8_t iv[16])
{
	uint32_t w = mi;

	for (uint32_t n = 0; n < sf; n++)
		w = mi_next(w, taps);
	for (int k = 0; k < 4; k++) {
		put32(&iv[4 * k], w);
		w = mi_next(w, taps);
	}
}

void dmrAesIv(uint32_t mi, uint32_t sf, uint8_t iv[16])
{
	iv_words(mi, sf, TAPS_AES, iv);
}

// A burst's ARC4 keystream: RC4 keyed with the key and the superframe's word (iv's first), DMR_ARC4_SKIP_BYTES dropped
#define DMR_ARC4_SKIP_BYTES	256u

#if CONFIG_DMR_ARC4
static void arc4_keystream(uint8_t s[256], const uint8_t key[DMR_ARC4_KEY_BYTES], const uint8_t *iv, uint8_t voice_index,
			   uint8_t ks[DMR_AES_BURST_KS_BYTES])
{
	uint8_t k[DMR_ARC4_KEY_BYTES + 4];

	memcpy(k, key, DMR_ARC4_KEY_BYTES);
	memcpy(&k[DMR_ARC4_KEY_BYTES], iv, 4);
	rc4Keystream(s, k, sizeof k, DMR_ARC4_SKIP_BYTES + (unsigned)voice_index * DMR_AES_BURST_KS_BYTES, ks,
		     DMR_AES_BURST_KS_BYTES);
}
#endif

void dmrAesBurstKeystream(const aes256_ctx_t *ctx, const uint8_t iv[16], uint8_t voice_index,
			  uint8_t ks[DMR_AES_BURST_KS_BYTES])
{
	uint8_t block[16];
	unsigned from = DMR_AES_SF_SKIP_BYTES + (unsigned)(voice_index % 6) * DMR_AES_BURST_KS_BYTES;
	unsigned to = from + DMR_AES_BURST_KS_BYTES;

	memcpy(block, iv, 16);
	for (unsigned base = 0; base < to; base += 16) {
		aes256Encrypt(ctx, block, block);	// OFB: each block is the encryption of the one before
		for (unsigned i = 0; i < 16; i++)
			if (base + i >= from && base + i < to)
				ks[base + i - from] = block[i];
	}
}

void dmrAesApplyBurst(const uint8_t ks[DMR_AES_BURST_KS_BYTES], uint8_t ambe27[27], bool correctErrors)
{
	for (int f = 0; f < DMR_PRIVACY_AMBE_BURST_FRAMES; f++) {
		uint8_t *frame = &ambe27[f * DMR_PRIVACY_AMBE_FRAME_BYTES];
		const uint8_t *k = &ks[f * DMR_AES_FRAME_KS_BYTES];
		uint8_t bits[DMR_PRIVACY_AMBE_FRAME_BITS];
		uint8_t err[DMR_PRIVACY_AMBE_FRAME_BYTES];

		if (!correctErrors)
			dmrPrivacyAmbeExtract(frame, bits);
		else if (!dmrPrivacyRxOpen(frame, bits, err))
			continue;	// C0 failed: left as received, concealed downstream
		for (int i = 0; i < DMR_PRIVACY_AMBE_FRAME_BITS; i++)
			bits[i] ^= (uint8_t)((k[i >> 3] >> (7 - (i & 7))) & 1u);
		if (correctErrors)
			dmrPrivacyRxClose(bits, err, frame);
		else
			dmrPrivacyAmbeEncode(bits, frame);
	}
}

// The late-entry MI's 4-bit CRC: polynomial 0x13, inverted
static uint8_t late_crc(uint32_t mi)
{
	uint8_t crc = 0;

	for (int bit = 31; bit >= 0; bit--) {
		unsigned feedback = ((mi >> bit) ^ (crc >> 3)) & 1u;
		crc = (uint8_t)(((crc << 1) & 15) ^ (feedback ? 3 : 0));
	}
	return crc ^ 15;
}

// Late-entry words measured on air differ from the AMBE Golay encoder in parity bits 9 and 0, for half of the data words
#define LATE_TWIST	0x201u

static uint32_t late_twist(uint16_t data)
{
	unsigned parity = data & 0xdc;

	parity ^= parity >> 4;
	parity ^= parity >> 2;
	parity ^= parity >> 1;
	return (parity & 1u) * LATE_TWIST;
}

void dmrAesLateCollect(const uint8_t voice[27], uint8_t voice_index, uint32_t word[3])
{
	for (int f = 0; f < 3; f++) {
		const uint8_t *frame = &voice[f * DMR_PRIVACY_AMBE_FRAME_BYTES];
		uint32_t nibble = ((frame[8] & 1u) << 3) | ((frame[8] & 0x10u) >> 2) | ((frame[7] & 1u) << 1) |
				  ((frame[7] & 0x10u) >> 4);

		word[f] = (voice_index == 0 ? 0 : word[f] << 4) | nibble;
	}
}

bool dmrAesLateMi(const uint32_t word[3], uint32_t *mi)
{
	uint16_t data[3] = { 0 };
	int errors = 0;

	for (int f = 0; f < 3; f++) {
		int best = -1;

		for (uint32_t twist = 0; twist <= LATE_TWIST; twist += LATE_TWIST) {
			uint16_t d;
			int e = ambeGolay24Decode((word[f] & 0xffffffu) ^ twist, &d);

			if (e >= 0 && late_twist(d) == twist && (best < 0 || e < best)) {
				best = e;
				data[f] = d;
			}
		}
		if (best < 0)
			return false;
		errors += best;
	}
	uint32_t w = ((uint32_t)data[0] << 20) | ((uint32_t)data[1] << 8) | (data[2] >> 4);

	if (errors > DMR_AES_LATE_ERRORS || w == 0 || (data[2] & 15) != late_crc(w))
		return false;
	*mi = w;
	return true;
}

// Advertise the next superframe's MI (the second word of this IV). The three frame positions
// carry one extended Golay word each, a nibble per burst from A (most significant) to F.
static void txLateEntry(uint8_t *voice, const uint8_t *iv, uint8_t voice_index)
{
	uint32_t mi = ((uint32_t)iv[4] << 24) | ((uint32_t)iv[5] << 16) | ((uint32_t)iv[6] << 8) | iv[7];
	uint16_t data[3] = { (uint16_t)(mi >> 20), (uint16_t)((mi >> 8) & 0xfff),
			     (uint16_t)(((mi & 0xff) << 4) | late_crc(mi)) };
	for (int f = 0; f < 3; f++) {
		uint32_t word = ambeGolay24Encode(data[f]) ^ late_twist(data[f]);
		unsigned nibble = word >> (4 * (5 - voice_index));
		uint8_t *frame = &voice[f * DMR_PRIVACY_AMBE_FRAME_BYTES];

		// Nibble MSB first in on-air bits 71, 67, 63, 59 (zero based).
		frame[8] = (uint8_t)((frame[8] & 0xee) | ((nibble >> 3) & 1) | ((nibble & 4) << 2));
		frame[7] = (uint8_t)((frame[7] & 0xee) | ((nibble >> 1) & 1) | ((nibble & 1) << 4));
	}
}

// --- Keys and the call stack's hook ---

void dmrAesStateInit(dmrAesState_t *st)
{
	memset(st, 0, sizeof(*st));
	st->aes_slot = -1;
	st->tx_slot = -1;
}

bool dmrAesSetTx(dmrAesState_t *st, int8_t slot)
{
	if (slot < 0) {
		st->tx_slot = -1;
		return true;
	}
	if (slot >= DMR_AES_KEY_SLOTS || st->keys[slot].alg == 0) {
		st->tx_slot = -1;
		return false;
	}
	st->tx_slot = slot;
	return true;
}

bool dmrAesTxKey(const dmrAesState_t *st, uint8_t *alg, uint8_t *key_id)
{
	if (st->tx_slot < 0 || st->keys[st->tx_slot].alg == 0)
		return false;
	*alg = st->keys[st->tx_slot].alg;
	*key_id = st->keys[st->tx_slot].key_id;
	return true;
}

static void use_key(dmrAesState_t *st, int8_t slot)
{
	if (st->aes_slot != slot) {
		aes256Init(&st->aes, st->keys[slot].key);
		st->aes_slot = slot;
	}
}

void dmrAesWipe(void *p, unsigned n)
{
	volatile uint8_t *v = (volatile uint8_t *)p;

	while (n--)
		*v++ = 0;
}

void dmrAesSeqInit(dmrAesSeq_t *q)
{
	memset(q, 0, sizeof(*q));
}

void dmrAesSeqStart(dmrAesSeq_t *q, uint32_t saved)
{
	dmrAesSeqInit(q);
	q->next = saved;	// left stays 0: the positions from here on are reserved by the next save, not this one
	q->end = saved;
}

uint32_t dmrAesSeqAdvance(uint32_t w, uint32_t n)
{
	while (n--)
		w = dmrAesMiNext(w);
	return w;
}

void dmrAesSeqSettle(dmrAesSeq_t *q)
{
	if (q->tx_mi == 0)
		return;
	uint32_t used = q->tx_used < q->left ? q->tx_used : q->left;

	if (used != 0)
		q->next = dmrAesSeqAdvance(q->tx_mi, used);
	q->left -= used;
	q->pending_used += used;
	q->tx_mi = 0;
	q->tx_used = 0;
}

uint32_t dmrAesSeqSeed(const uint8_t key[DMR_AES_KEY_BYTES], const uint32_t uid[3], uint32_t own_id, uint32_t now_ms)
{
	aes256_ctx_t aes;
	uint8_t b[16] = { 0 };

	// CBC-MAC over two fixed-length blocks: the chip's UID with a tag, then the own ID and the uptime
	for (int k = 0; k < 3; k++)
		put32(&b[4 * k], uid != NULL ? uid[k] : 0);
	memcpy(&b[12], "MIS1", 4);
	aes256Init(&aes, key);
	aes256Encrypt(&aes, b, b);
	uint8_t c[16] = { 0 };

	put32(&c[0], own_id);
	put32(&c[4], now_ms);
	for (int k = 0; k < 16; k++)
		b[k] ^= c[k];
	aes256Encrypt(&aes, b, b);
	dmrAesWipe(&aes, sizeof(aes));
	uint32_t w = ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | b[3];

	return w != 0 ? w : 1;	// the LFSR's zero state never leaves zero
}

uint32_t dmrAesSeqReserve(dmrAesSeq_t *q)
{
	if (q->next == 0 || q->tx_mi != 0 || q->pending != 0 || q->left >= DMR_AES_SEQ_LOW)
		return 0;
	q->pending = dmrAesSeqAdvance(q->next, DMR_AES_SEQ_RESERVE);
	q->pending_used = 0;
	return q->pending;
}

void dmrAesSeqReserved(dmrAesSeq_t *q, uint32_t saved)
{
	if (q->pending == 0 || saved != q->pending)
		return;
	// The reservation ends DMR_AES_SEQ_RESERVE past where next was when it was made
	q->left = q->pending_used < DMR_AES_SEQ_RESERVE ? DMR_AES_SEQ_RESERVE - q->pending_used : 0;
	q->end = saved;
	q->pending = 0;
}

void dmrAesSeqDropPending(dmrAesSeq_t *q)
{
	q->pending = 0;
}

uint32_t dmrAesNewMi(uint32_t now_ms, void *ctx)
{
	dmrAesState_t *st = (dmrAesState_t *)ctx;
	dmrAesSeq_t *q = st != NULL ? st->seq : NULL;

	(void)now_ms;
	if (q == NULL || st->tx_slot < 0 || st->keys[st->tx_slot].alg == 0)
		return 0;
	dmrAesSeqSettle(q);
	if (q->next == 0 || q->left == 0)
		return 0;
	q->tx_mi = q->next;
	q->tx_used = 0;
	return q->tx_mi;
}

void dmrAesClearKeys(dmrAesState_t *st)
{
	dmrAesSeq_t *q = st->seq;

	dmrAesWipe(st, sizeof(*st));
	dmrAesStateInit(st);
	st->seq = q;
}

bool dmrAesSetKey(dmrAesState_t *st, uint8_t slot, uint8_t alg, uint8_t key_id, const uint8_t key[DMR_AES_KEY_BYTES])
{
	if (slot >= DMR_AES_KEY_SLOTS || (alg != 0 && alg != DMR_AES_ALG_AES256 && !(CONFIG_DMR_ARC4 && alg == DMR_AES_ALG_ARC4)) || (alg != 0 && key == NULL))
		return false;

	dmrAesKey_t *k = &st->keys[slot];

	dmrAesWipe(k, sizeof(*k));
	if (alg != 0) {
		k->alg = alg;
		k->key_id = key_id;
		memcpy(k->key, key, CONFIG_DMR_ARC4 && alg == DMR_AES_ALG_ARC4 ? DMR_ARC4_KEY_BYTES : DMR_AES_KEY_BYTES);
	}
	st->iv_valid = false;	// its words go by the algorithm
	st->aes_slot = -1;
	dmrAesWipe(st->rc4, sizeof(st->rc4));	// and the expanded key: the same memory
	if (st->tx_slot == (int8_t)slot && k->alg == 0)
		st->tx_slot = -1;
	return true;
}

bool dmrAesHasKeys(const dmrAesState_t *st)
{
	for (int i = 0; i < DMR_AES_KEY_SLOTS; i++)
		if (st->keys[i].alg != 0)
			return true;
	return false;
}

int8_t dmrAesFindKey(const dmrAesState_t *st, uint8_t alg, uint8_t key_id)
{
	for (int i = 0; i < DMR_AES_KEY_SLOTS; i++)
		if (st->keys[i].alg != 0 && st->keys[i].alg == alg && st->keys[i].key_id == key_id)
			return (int8_t)i;
	return -1;
}

bool dmrAesCallHook(uint8_t ambe27[27], const struct dmr_crypt_pos *pos, bool tx, void *ctx)
{
	dmrAesState_t *st = (dmrAesState_t *)ctx;

	if (st == NULL || pos == NULL || pos->voice_index >= 6 || pos->superframe >= DMR_AES_SF_MAX)
		return false;

	int8_t slot = dmrAesFindKey(st, pos->alg, pos->key_id);

	if (slot < 0)
		return false;
	if (tx) {
		// Only the over's own MI, and only positions inside the saved reservation (dmrAesSeq_t)
		dmrAesSeq_t *q = st->seq;

		if (q == NULL || q->tx_mi == 0 || pos->mi != q->tx_mi || pos->superframe >= q->left)
			return false;
		if (pos->superframe + 1u > q->tx_used)
			q->tx_used = pos->superframe + 1u;	// used from its first burst: a cut-short one counts
	}
	const bool arc4 = CONFIG_DMR_ARC4 && pos->alg == DMR_AES_ALG_ARC4;
	const uint32_t taps = arc4 ? TAPS_ARC4 : TAPS_AES;

	if (!st->iv_valid || st->iv_mi != pos->mi || st->iv_sf != pos->superframe) {
		// The next superframe's IV is this one's shifted by a word: only the LFSR steps since are run
		if (st->iv_valid && st->iv_mi == pos->mi && pos->superframe == st->iv_sf + 1) {
			uint32_t w = ((uint32_t)st->iv[12] << 24) | ((uint32_t)st->iv[13] << 16) | ((uint32_t)st->iv[14] << 8) |
				     st->iv[15];

			memmove(st->iv, &st->iv[4], 12);
			put32(&st->iv[12], mi_next(w, taps));
		} else {
			iv_words(pos->mi, pos->superframe, taps, st->iv);
		}
		st->iv_mi = pos->mi;
		st->iv_sf = pos->superframe;
		st->iv_valid = true;
	}

	uint8_t ks[DMR_AES_BURST_KS_BYTES];

#if CONFIG_DMR_ARC4
	if (arc4) {
		st->aes_slot = -1;	// its state takes the expanded key's place
		arc4_keystream(st->rc4, st->keys[slot].key, st->iv, pos->voice_index, ks);
	} else
#endif
	{
		use_key(st, slot);
		dmrAesBurstKeystream(&st->aes, st->iv, pos->voice_index, ks);
	}
	dmrAesApplyBurst(ks, ambe27, !tx);
	if (tx)
		txLateEntry(ambe27, st->iv, pos->voice_index);
	return true;
}
