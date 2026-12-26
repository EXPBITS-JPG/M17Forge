// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// The power-on PIN's store and the codeplug erase behind it (docs/spec/power-pin.md), on a simulated flash
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "board.h"
#include "hal_time.h"
#include "settings/power_pin.h"
#include "settings/settings.h"
#include "storage/storage.h"
#include "sim/sim_flash.h"

static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); failures++; } } while (0)

static uint32_t now = 1000;
uint32_t hal_millis(void) { return now; }
uint32_t hal_micros(void) { return now * 1000u; }
void hal_delay_ms(uint32_t ms) { now += ms; }
void storage_lock(void) {}
void storage_unlock(void) {}
void storage_quick_lock(void) {}
void storage_quick_unlock(void) {}

#define FLASH_SIZE	0x400000u
static const hal_flash_map_t map = {
	.settings_addr = 0x11000u, .settings_size = 0x8000u, .journal_addr = 0x19000u,
	.openfw_eeprom = 0, .openfw_flash = 0x20000u, .openfw_end = 0x200000u,
	.native_addr = 0x200000u, .native_size = 0x100000u,
};
const board_t board = { .flash = &sim_flash };

static void boot(void)
{
	storage_init();
	settings_init();
	power_pin_start();
}

int main(void)
{
	char code[POWER_PIN_CODE + 1u], other[POWER_PIN_CODE + 1u];
	settings_t s;

	sim_flash_create(FLASH_SIZE, &map);
	boot();
	CHECK(!power_pin_locked() && !power_pin_stored());
	CHECK(power_pin_check("0000") == POWER_PIN_WRONG);	// no PIN: nothing matches

	power_pin_make_code(1, code);
	power_pin_make_code(2, other);
	CHECK(strlen(code) == POWER_PIN_CODE && strspn(code, "0123456789") == POWER_PIN_CODE && strcmp(code, other) != 0);
	power_pin_store("2580", code, 3);
	CHECK(!power_pin_locked());				// from the next power-on
	CHECK(settings_flush());
	boot();
	CHECK(power_pin_locked() && power_pin_stored());
	CHECK(power_pin_check("2580") == POWER_PIN_OK);
	CHECK(power_pin_check(code) == POWER_PIN_RECOVERED);
	CHECK(power_pin_check(other) == POWER_PIN_WRONG);
	CHECK(power_pin_check("2581") == POWER_PIN_WRONG && power_pin_check("258") == POWER_PIN_WRONG &&
	      power_pin_check("25800") == POWER_PIN_WRONG);
	settings_read(&s);
	CHECK(memcmp(s.pin_hash, "2580", 4) != 0 && memcmp(s.pin_code, code, 8) != 0);
	uint32_t salt = s.pin_salt;
	power_pin_store("2580", code, 4);
	settings_read(&s);
	CHECK(s.pin_salt != salt);

	// Another firmware's fields where the PIN goes, and a PIN of v26.12.28 (no check): neither locks the radio
	settings_t mine = s, *w;
	for (int k = 0; k < 2; k++) {
		w = settings_begin();
		if (k == 0)
			memcpy((uint8_t *)w + offsetof(settings_t, pin_salt), "CQ CQ CQ DE N0CALL PSE K", 24);
		else
			w->pin_check = 0;
		settings_end(now);
		CHECK(settings_flush());
		boot();
		CHECK(!power_pin_locked() && !power_pin_stored() && power_pin_check("2580") == POWER_PIN_WRONG);
		w = settings_begin();
		*w = mine;
		settings_end(now);
	}
	CHECK(settings_flush());
	boot();
	CHECK(power_pin_locked());

	// The erase: the codeplug's own range and nothing else, and a power cut in it leaves the PIN asked
	memset(sim_flash_data, 0x11, 0x10000);
	memset(sim_flash_data + 0x20000, 0x22, 0x1E0000);
	CHECK(settings_flush());
	sim_flash_cut_after(20);
	CHECK(!storage_openfw_erase());
	sim_flash_power_on();
	boot();
	CHECK(power_pin_locked() && power_pin_check("2580") == POWER_PIN_OK);
	CHECK(storage_openfw_erase());
	bool blank = true, kept = true;
	for (uint32_t a = 0; a < 0x10000u; a++)
		blank = blank && sim_flash_data[a] == 0xFF;
	for (uint32_t a = 0x20000u; a < 0x120000u; a++)
		blank = blank && sim_flash_data[a] == 0xFF;
	for (uint32_t a = 0x120000u; a < 0x200000u; a++)
		kept = kept && sim_flash_data[a] == 0x22;
	CHECK(blank && kept);
	boot();
	CHECK(power_pin_locked());
	power_pin_unlock();
	CHECK(!power_pin_locked());
	power_pin_store(NULL, NULL, 0);
	CHECK(settings_flush());
	boot();
	CHECK(!power_pin_locked() && !power_pin_stored());
	sim_flash_free();
	printf("powerPinTest: %d failures\n", failures);
	return failures != 0;
}
