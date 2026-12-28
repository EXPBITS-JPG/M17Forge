// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// LoRa packets (core/lora/lora_tx.c): the symbols of a packet gr-lora_sdr decodes with its CRC valid, the sweep's shape
#include <stdio.h>
#include <string.h>
#include "lora/lora_tx.h"

static int failures, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } while (0)

int main(void)
{
	static const char msg[] = "<\xff\x01" "N0CALL>APZM17:>M17Forge";
	static const uint16_t want[] = {
		3289, 117, 897, 1585, 3549, 3077, 1141, 1369, 3097, 3721, 2077, 3377, 1933, 49, 1721, 2885, 921,
		1077, 2541, 3057, 2397, 845, 493, 2345, 2437, 3253, 737, 513, 4061, 1833, 1873, 525, 3273, 1, 4093,
		1, 1021, 1
	};
	const uint16_t n_want = sizeof(want) / sizeof(want[0]);
	uint16_t s[LORA_SYMS_MAX];
	uint8_t p[LORA_LEN_MAX] = { 0 };
	uint16_t n = lora_symbols((const uint8_t *)msg, (uint8_t)strlen(msg), s);

	CHECK(n == n_want && memcmp(s, want, sizeof(want)) == 0, "symbols, %u of them", n);
	CHECK(lora_symbols(p, 1, s) == 0 && lora_symbols(p, LORA_LEN_MAX + 1u, s) == 0, "a length out of range");
	for (uint8_t len = 2; len <= LORA_LEN_MAX; len++) {
		n = lora_symbols(p, len, s);
		CHECK(n == LORA_SYMS(len) && n <= LORA_SYMS_MAX, "%u bytes: %u symbols", len, n);
	}

	n = lora_symbols((const uint8_t *)msg, (uint8_t)strlen(msg), s);
	uint32_t air = lora_air_us(n);
	CHECK(air == 401408u + n * LORA_SYM_US, "time on air %u", (unsigned)air);
	// The preamble rises across the band, the sync word starts 8 and 16 bins up, then the down-chirps
	CHECK(lora_offset_hz(s, n, 0) == -62500, "start");
	CHECK(lora_offset_hz(s, n, LORA_SYM_US / 2) == 0, "middle");
	CHECK(lora_offset_hz(s, n, LORA_SYM_US - 1) > 62400, "end");
	CHECK(lora_offset_hz(s, n, 8 * LORA_SYM_US) == -62500 + 244, "sync 1");
	CHECK(lora_offset_hz(s, n, 9 * LORA_SYM_US) == -62500 + 488, "sync 2");
	CHECK(lora_offset_hz(s, n, 10 * LORA_SYM_US) == 62500, "down-chirp");
	for (uint32_t t = 0; t < air; t += 97) {
		int32_t f = lora_offset_hz(s, n, t);
		CHECK(f >= -62500 && f <= 62500, "%d Hz at %u us", (int)f, (unsigned)t);
	}
	for (uint16_t i = 0; i < n; i++) {
		int32_t f = lora_offset_hz(s, n, 401408u + i * LORA_SYM_US);
		CHECK(f == (int32_t)(s[i] * 15625u / 512u) - 62500, "symbol %u starts at %d Hz", i, (int)f);
	}
	printf("%d checks, %d failures\n", checks, failures);
	return failures != 0;
}
