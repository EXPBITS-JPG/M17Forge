// SPDX-License-Identifier: MIT
// Copyright (c) 2026 M17Forge contributors
#include "crypto/rc4.h"

void rc4Keystream(uint8_t s[256], const uint8_t *key, unsigned n, unsigned skip, uint8_t *out, unsigned len)
{
	uint8_t j = 0;

	for (unsigned i = 0; i < 256; i++)
		s[i] = (uint8_t)i;
	// The key schedule, then the stream: both step i and j and swap
	for (unsigned k = 0; k < 256 + skip + len; k++) {
		uint8_t i = (uint8_t)k;

		if (k < 256) {
			j = (uint8_t)(j + key[k % n]);
		} else {
			if (k == 256)
				j = 0;
			i++;
		}
		uint8_t x = s[i];

		j = (uint8_t)(j + x);
		s[i] = s[j];
		s[j] = x;
		if (k >= 256 + skip)
			*out++ = s[(uint8_t)(s[i] + x)];
	}
}
