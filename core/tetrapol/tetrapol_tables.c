// SPDX-License-Identifier: GPL-3.0-or-later
// The image's room for the TETRAPOL codec's tables (tetrapol_voice.h): a header tools/tetrapol_tables.py looks for and erased
// bytes. In a file of its own, so no compiler reads the empty ones in their place
#include "tetrapol_voice.h"

static const union {
	struct {
		uint32_t magic, version, len, crc;
		uint8_t erased[sizeof(tetrapol_voice_tables_t) - 16];
	} empty;
	tetrapol_voice_tables_t t;
} room = { .empty = { TETRAPOL_TABLES_MAGIC, TETRAPOL_TABLES_VERSION, sizeof(tetrapol_voice_tables_t) - 16, 0xFFFFFFFFu,
		      { [0 ... sizeof(tetrapol_voice_tables_t) - 17] = 0xFF } } };

const tetrapol_voice_tables_t *tetrapol_tables_room(void)
{
	const tetrapol_voice_tables_t *t = &room.t;

	__asm__("" : "+r"(t));		// nothing about it is known from here on
	return t;
}
