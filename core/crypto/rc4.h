// SPDX-License-Identifier: MIT
// Copyright (c) 2026 M17Forge contributors
// RC4: a run of keystream from a fresh key schedule. The caller lends the 256-byte state, which holds key material
// afterwards.
#ifndef RFOUNDRY_RC4_H
#define RFOUNDRY_RC4_H

#include <stdint.h>

// len keystream bytes for key (n bytes, at least 1), the first skip bytes dropped
void rc4Keystream(uint8_t s[256], const uint8_t *key, unsigned n, unsigned skip, uint8_t *out, unsigned len);

#endif
