// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2022 Tapparel Joachim @EPFL,TCL (github.com/tapparelj/gr-lora_sdr)
// Copyright (c) 2026 M17Forge contributors
// A LoRa packet as a list of chirps, for a transmitter that sweeps its own frequency. SF12, 125 kHz, coding rate 4/5,
// low data rate optimization, explicit header, CRC, sync word 0x12: what LoRa APRS uses. After gr-lora_sdr's
// transmitter. Pure
#ifndef LORA_TX_H
#define LORA_TX_H

#include <stdint.h>

#define LORA_SF		12u
#define LORA_BW		125000u
#define LORA_CHIPS	(1u << LORA_SF)		// a symbol's: 8 us each
#define LORA_SYM_US	32768u
#define LORA_LEN_MAX	120u
#define LORA_PREAMBLE	8u
#define LORA_SYMS(len)	(8u + ((2u * (len) + 9u - 10u + 9u) / 10u) * 5u)	// payload symbols, len 1 and up
#define LORA_SYMS_MAX	LORA_SYMS(LORA_LEN_MAX)

// The payload's symbols; their count, 0 for a length out of range (2 to LORA_LEN_MAX)
uint16_t lora_symbols(const uint8_t *p, uint8_t len, uint16_t out[LORA_SYMS_MAX]);
// The whole packet's time on air: preamble, sync word, 2 1/4 down-chirps, nsyms symbols
uint32_t lora_air_us(uint16_t nsyms);
// The carrier's offset from the channel's center, in Hz, t_us into the packet
int32_t lora_offset_hz(const uint16_t *syms, uint16_t nsyms, uint32_t t_us);

// The phase the packet is to have at t (1/16 us), cycles / 2^32
uint32_t lora_phase(const uint16_t *syms, uint16_t nsyms, uint32_t t16);

#endif
