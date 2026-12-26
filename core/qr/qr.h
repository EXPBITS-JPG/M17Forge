// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// A QR code of one size (ISO/IEC 18004 version 3, level L, bytes, mask 0): room for a map link. No RTOS, no board.
#ifndef QR_H
#define QR_H

#include <stdbool.h>
#include <stdint.h>

#define QR_SIDE	29u
#define QR_TEXT	53u

typedef struct {
	uint32_t row[QR_SIDE];		// bit x of row y: dark
} qr_t;

// False when the text is longer than QR_TEXT
bool qr_make(qr_t *q, const char *text);

static inline bool qr_dark(const qr_t *q, unsigned x, unsigned y) { return (q->row[y] >> x & 1u) != 0; }

#endif
