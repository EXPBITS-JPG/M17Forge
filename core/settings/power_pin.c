// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
#include "settings/power_pin.h"
#if CONFIG_POWER_PIN
#include <stddef.h>
#include <string.h>
#include "board.h"
#include "hal_time.h"
#include "settings/settings.h"
#include "storage/storage.h"
#include "support/sha256.h"

// Rounds of the hash: a few tens of ms on the radio, and as much more work for whoever tries every PIN on a copy
#define ROUNDS	256u

static volatile bool locked;

static void digest(const void *data, uint32_t len, uint32_t salt, uint8_t out[SHA256_LEN])
{
	sha256_t s;

	sha256_init(&s);
	sha256_update(&s, &salt, sizeof salt);
	sha256_update(&s, data, len);
	sha256_final(&s, out);
}

static void hash(const char *digits, uint32_t salt, uint8_t out[SETTINGS_PIN_HASH])
{
	uint8_t h[SHA256_LEN];

	digest(digits, (uint32_t)strlen(digits), salt, h);
	for (uint32_t i = 1; i < ROUNDS; i++)
		digest(h, sizeof h, salt, h);
	memcpy(out, h, SETTINGS_PIN_HASH);
}

// The seed is what the user's key presses gave (their times in microseconds); the chip's own number sets radios apart
static void random_bytes(uint64_t seed, uint32_t use, uint8_t out[SHA256_LEN])
{
	hal_chip_t c;
	struct { uint64_t seed; uint32_t now, uid[3]; } d;

	memset(&d, 0, sizeof d);
	memset(&c, 0, sizeof c);
	d.seed = seed;
	d.now = hal_micros();
	if (board.system != NULL && board.system->chip != NULL && board.system->chip(&c))
		memcpy(d.uid, c.uid, sizeof d.uid);
	digest(&d, sizeof d, use, out);
}

// Firmwares from the same base keep their settings in the same place with other fields after the common ones, and an update
// from one of them keeps the record: what is here is a PIN only if this firmware wrote it
#define CHECK_SEED	0x4D313746u	// "M17F"

static uint32_t check_of(const settings_t *st)
{
	return storage_crc32(CHECK_SEED, (const uint8_t *)st + offsetof(settings_t, pin_salt),
			     offsetof(settings_t, pin_check) - offsetof(settings_t, pin_salt));
}

bool power_pin_stored(void)
{
	const settings_t *st = settings_begin();
	bool on = st->pin_salt != 0 && st->pin_check == check_of(st);

	settings_end(hal_millis());
	return on;
}

bool power_pin_locked(void) { return locked; }
void power_pin_start(void) { locked = power_pin_stored(); }
void power_pin_unlock(void) { locked = false; }

uint8_t power_pin_check(const char *digits)
{
	uint8_t h[SETTINGS_PIN_HASH], pin[SETTINGS_PIN_HASH], code[SETTINGS_PIN_HASH];
	const settings_t *st = settings_begin();
	uint32_t salt = st->pin_check == check_of(st) ? st->pin_salt : 0;

	memcpy(pin, st->pin_hash, sizeof pin);
	memcpy(code, st->pin_code, sizeof code);
	settings_end(hal_millis());
	if (salt == 0)
		return POWER_PIN_WRONG;
	hash(digits, salt, h);
	if (strlen(digits) == POWER_PIN_CODE)
		return memcmp(h, code, sizeof h) == 0 ? POWER_PIN_RECOVERED : POWER_PIN_WRONG;
	return memcmp(h, pin, sizeof h) == 0 ? POWER_PIN_OK : POWER_PIN_WRONG;
}

void power_pin_store(const char *pin, const char *code, uint64_t seed)
{
	uint8_t r[SHA256_LEN], p[SETTINGS_PIN_HASH] = { 0 }, c[SETTINGS_PIN_HASH] = { 0 };
	uint32_t salt = 0;

	if (pin != NULL) {
		random_bytes(seed, 1, r);
		memcpy(&salt, r, sizeof salt);
		salt |= 1u;		// never 0, which means no PIN
		hash(pin, salt, p);
		hash(code, salt, c);
	}
	settings_t *st = settings_begin();
	st->pin_salt = salt;
	memcpy(st->pin_hash, p, sizeof p);
	memcpy(st->pin_code, c, sizeof c);
	st->pin_check = salt != 0 ? check_of(st) : 0;
	settings_end(hal_millis());
}

void power_pin_make_code(uint64_t seed, char code[POWER_PIN_CODE + 1u])
{
	uint8_t r[SHA256_LEN];
	uint32_t v;

	random_bytes(seed, 2, r);
	memcpy(&v, r, sizeof v);
	for (uint32_t i = 0; i < POWER_PIN_CODE; i++, v /= 10u)
		code[i] = (char)('0' + v % 10u);
	code[POWER_PIN_CODE] = '\0';
}
#endif
