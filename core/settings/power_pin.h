// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// The power-on PIN (CONFIG_POWER_PIN, docs/spec/power-pin.md): while it is asked the radio core, the keys and the host link
// wait. The settings keep salted hashes of the PIN and of the recovery code the radio made for it, never the digits
#ifndef POWER_PIN_H
#define POWER_PIN_H

#include <stdbool.h>
#include <stdint.h>
#include "config.h"

#define POWER_PIN_MIN	4u
#define POWER_PIN_MAX	6u
#define POWER_PIN_CODE	8u	// the recovery code's digits: longer than any PIN, so one field takes both

enum { POWER_PIN_WRONG, POWER_PIN_OK, POWER_PIN_RECOVERED };

#if CONFIG_POWER_PIN
void power_pin_start(void);		// after settings_init: locked when a PIN is stored
bool power_pin_locked(void);
void power_pin_unlock(void);
bool power_pin_stored(void);
uint8_t power_pin_check(const char *digits);	// POWER_PIN_*
// Keep pin and code (NUL ended digits), or no PIN at all (pin NULL). seed: anything hard to guess, the salt comes from it
void power_pin_store(const char *pin, const char *code, uint64_t seed);
void power_pin_make_code(uint64_t seed, char code[POWER_PIN_CODE + 1u]);
#else
static inline bool power_pin_locked(void) { return false; }
#endif

#endif
