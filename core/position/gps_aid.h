// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// Help for the board GPS's first position (CONFIG_GPS_AID, docs/spec/gps-aid.md): the satellites' orbits from a
// computer or a phone, kept in the data flash, and given to the module with the time and the last position each time it
// is powered, for as long as they hold
#ifndef GPS_AID_H
#define GPS_AID_H

#include <stdbool.h>
#include <stdint.h>

#define GPS_AID_SET	72u	// one satellite's orbit for some 4 hours: a CASIC MSG-GPSEPH payload

// A new set of orbits, in pieces in order from offset 0 (which drops the ones kept); then their CRC-32, with the time
// it is (UTC, seconds since 1970) and how far ahead of it local time is, in minutes. Total: a multiple of GPS_AID_SET,
// or 0 (only the time). The debug link's task
bool gps_aid_put(uint16_t total, uint16_t at, const uint8_t *b, uint16_t n);
bool gps_aid_keep(uint16_t total, uint32_t crc, uint32_t utc_s, int16_t ahead_min);
// The local time that came with them, once, for the clock: the time and the hal_millis() it was
bool gps_aid_clock(uint32_t *local_s, uint32_t *ms);
// The UI's task, now and then: gives the module what there is when it has just been powered
void gps_aid_poll(uint32_t now_ms);
// Satellites whose orbit the module was given since it was powered; 0xFF not done yet
uint8_t gps_aid_given(void);

// --- For the host tests ---
// The time in the message to the module, and which of the orbits holds at it (its distance in seconds)
#define GPS_AID_HOLDS_S	8100u
uint32_t gps_aid_away(const uint8_t set[GPS_AID_SET], uint32_t gps_s);

#endif
