// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// An app in the data flash (docs/spec/apps.md): its header and the checks on it. No hardware here, so the host tests
// run it. tools/apps.py writes the headers: keep the two in step.
//
// An app is code linked against one firmware image: it calls the image's functions by address and runs from the RAM
// window its header names. fw_crc, the CRC-32 of that image's .bin, is what ties the two: an app of another build is
// never run.
#ifndef APP_IMAGE_H
#define APP_IMAGE_H

#include <stdbool.h>
#include <stdint.h>

#define APP_MAGIC	0x4150374Du	// "M7PA" little-endian
#define APP_VERSION	1u
#define APP_ALIGN	4096u		// every app starts on an erase unit

enum { APP_ID_SSTV = 1, APP_ID_WEATHER = 2, APP_ID_AIS = 3, APP_ID_DSC = 4, APP_ID_ACARS = 5, APP_ID_SSB = 6, APP_ID_FT8 = 7,
       APP_ID_LORA = 8, APP_ID_BEACON406 = 9, APP_ID_TETRAPOL = 10 };		// app_header_t.id: which tool it is (a tool keeps its row and number)

typedef struct {
	uint32_t magic;
	uint16_t version, id;
	uint32_t fw_crc;		// the firmware image it was linked against
	uint32_t load, len, mem;	// where it runs; the bytes stored after the header; the RAM it takes, zeroed part included
	uint32_t ops;			// address of its app_ops_t
	uint32_t crc;			// CRC-32 of the stored bytes
	char name[16];			// zero filled
	uint32_t reserved[3];
	uint32_t head_crc;		// CRC-32 of the header's bytes before this
} app_header_t;
_Static_assert(sizeof(app_header_t) == 64, "app header layout");

// A header in one piece (its CRC is checked by the caller): sizes that fit the area left and each other
static inline bool app_header_ok(const app_header_t *h, uint32_t room)
{
	return h->magic == APP_MAGIC && h->version == APP_VERSION && h->len != 0u && (h->len & 3u) == 0u &&
	       room >= sizeof *h && h->len <= room - sizeof *h && h->mem >= h->len && h->name[15] == '\0';
}

// It can run in the window lo..lo+size
static inline bool app_fits(const app_header_t *h, uint32_t lo, uint32_t size)
{
	return h->load == lo && h->mem <= size && h->ops >= lo && (h->ops & 3u) == 0u && h->ops - lo < h->len;
}

// Where the next app starts, from this one's start
static inline uint32_t app_step(const app_header_t *h)
{
	return ((uint32_t)sizeof *h + h->len + APP_ALIGN - 1u) & ~(APP_ALIGN - 1u);
}

#endif
