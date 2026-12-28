// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// LoRa packets (spreading factor 12, 125 kHz, explicit header) from a receiver only about 22 kHz wide: one mixer branch
// at 32 kHz. Each chirp crosses the narrow window for 6 of its 33 ms, and where it does tells the symbol
#ifndef LORA_RX_H
#define LORA_RX_H

#include <stdbool.h>
#include <stdint.h>

#define LORA_RX_HZ	32000u
#define LORA_RX_N	1024u		// samples a symbol, at 31250 a second: 32 us each
#define LORA_RX_FFT	2048u		// the correlation, two points a sample
#define LORA_RX_RING	4096u
#ifndef LORA_RX_BINS
#define LORA_RX_BINS	432u		// the window's half: 13.2 kHz, a multiple of LORA_RX_BAND
#endif
#define LORA_RX_BAND	16u		// bins that share a gain
#define LORA_RX_OFF	224u		// half samples a down-chirp's place may differ: 6.8 kHz off
#define LORA_RX_ROWS	10u		// bits a symbol
#define LORA_RX_LEN	255u

typedef struct {
	uint8_t p[LORA_RX_LEN];		// without the CRC
	uint8_t len;
	bool crc_ok;
	int16_t off_hz;			// the sender's frequency less ours
} lora_rx_packet_t;

typedef void (*lora_rx_fn)(const lora_rx_packet_t *p, void *ctx);

typedef struct {
	lora_rx_fn fn;
	void *ctx;
	int16_t sine[LORA_RX_FFT / 4u + 1u];
	int16_t in[3];			// the resampler's
	uint8_t frac;			// 125ths
	int16_t ring[LORA_RX_RING];
	volatile uint32_t head;		// samples written, the feeder's
	uint32_t next;			// where the block due begins
	int16_t re[LORA_RX_FFT], im[LORA_RX_FFT];
	uint32_t hush[LORA_RX_BINS / LORA_RX_BAND];	// the noise's power in each band, averaged while nothing comes
	uint16_t gain[LORA_RX_BINS / LORA_RX_BAND + 1u];	// what makes them equal, 1 / 64
	uint8_t state, calm, blocks, cols, col;
	uint16_t sum[LORA_RX_N];	// the preamble's search: the correlation's power, fading
	uint16_t peak;			// where the up-chirp sits in an aligned block: half samples, then chips
	uint16_t was[2u * LORA_RX_OFF + 1u];
	uint32_t mhz;
	int16_t tuned_hz;
	int32_t drift, drift_by;	// the chirps' place as the packet goes on, and a symbol's worth: 65536ths of a chip
	int16_t at_re, at_im, was_re, was_im;
	int32_t sum_re, sum_im;
	int32_t turn;			// of the carrier, a symbol: 65536ths, the whole ones left out
	int32_t lead[4], best, units;
	uint32_t fine[3];		// around the place, the preamble's chirps added
	uint16_t best_at, run_at;	// run: blocks one after another with their strongest at run_at
	uint8_t run;
	int32_t late, beside;		// a block's: how its chirps lean to the point after them, and out of how much
	int16_t soft[8][LORA_RX_ROWS];
	uint8_t word[5][1u << LORA_RX_ROWS];	// at coding rate 4/5, each value's amplitude in the block's symbols
	uint16_t nib, total;		// nibbles read, and to read
	uint8_t head5[5], white;
	uint16_t crc, got_crc;
	lora_rx_packet_t pkt;
	uint32_t tries, heads, packets, lost;
} lora_rx_t;

// mhz: the channel. tuned_hz: how far under it the radio is tuned
void lora_rx_open(lora_rx_t *m, uint32_t mhz, int16_t tuned_hz, lora_rx_fn fn, void *ctx);
// The feeder's task: samples at LORA_RX_HZ. Light
void lora_rx_feed(lora_rx_t *m, const int16_t *x, uint16_t n);
// Another task, or the same: one symbol's worth, false when there is none yet. Within 90 ms of its samples; fn is
// called from here
bool lora_rx_work(lora_rx_t *m);

#endif
