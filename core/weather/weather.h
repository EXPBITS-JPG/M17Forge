// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// 433 MHz weather sensors (docs/spec/weather.md): on-off keyed carriers, heard as tones in the receiver's raw output
// (hal_baseband_t.rx_wide_tap). A row of narrow filters covers its band, each with its own pulse detector and decoders.
// The sensors' formats are those rtl_433 documents (https://github.com/merbanan/rtl_433, GPL-2.0-or-later).
#ifndef WEATHER_H
#define WEATHER_H

#include <stdbool.h>
#include <stdint.h>

#define WX_RATE_HZ	32000u
#define WX_FILTERS	6u		// 2, 4 .. 12 kHz
#define WX_TAPS		16u
#define WX_NONE		INT16_MIN

typedef enum {
	WX_NEXUS, WX_VOCOO, WX_TS808, WX_RUBICSON, WX_PROLOGUE, WX_INFACTORY, WX_KEDSUM, WX_AURIOL, WX_GTWT02, WX_ALECTO,
	WX_TX141, WX_TX141W, WX_BRESSER, WX_GTWT03, WX_WH2, WX_WH1080, WX_OREGON,
	WX_KINDS
} wx_kind_t;

// One reading. What the sensor doesn't send is WX_NONE
typedef struct {
	uint8_t kind;			// wx_kind_t
	uint8_t channel;		// 1.., 0: it has none
	bool battery_low;
	uint32_t id;			// changes with the battery on most
	int16_t temp_dc;		// 0.1 degC
	int16_t humidity;		// %
	int16_t wind_dms, gust_dms;	// 0.1 m/s
	int16_t dir_deg;
	int32_t rain_dmm;		// 0.1 mm since the sensor started, -1 none
	int16_t hpa;
	uint8_t filter;			// the one that heard it
} wx_report_t;

typedef void (*wx_report_fn_t)(const wx_report_t *r, void *ctx);

// Rows of bits told apart by pulse or gap widths, and the row before, to compare
typedef struct {
	uint8_t row[12], last[12];
	uint8_t n, last_n, same;	// same: rows equal to the one before, in a run
} wx_bits_t;

typedef struct {
	uint8_t nib[24];
	uint8_t bits, flip, state;
	uint8_t value;
	bool v3;
} wx_oregon_t;

typedef struct {
	uint32_t lo, hi;		// the noise and the carrier, x256
	uint16_t prev;
	bool on;
	uint32_t run_us, held_us;	// this run, and the one before while a glitch could still join them
	bool held;
	uint32_t pulse_us;
	uint8_t lead;
	wx_bits_t ppm1, ppm2, pwm1, pwm2;
	wx_oregon_t os2, os3;
} wx_filter_t;

typedef struct {
	wx_report_fn_t fn;
	void *ctx;
	int16_t hist[WX_TAPS + 4];
	uint8_t phase;
	uint32_t pulses;		// since the start: something is keyed
	wx_filter_t f[WX_FILTERS];
} wx_rx_t;

void wx_init(wx_rx_t *w, wx_report_fn_t fn, void *ctx);
// Samples at WX_RATE_HZ, any scale. gap: they don't follow the last ones
void wx_feed(wx_rx_t *w, const int16_t *s, uint16_t n, bool gap);
// A run of carrier (on) or silence, for a filter's decoders: wx_feed's own, and the tests'
void wx_run(wx_rx_t *w, uint8_t filter, bool on, uint32_t us);
const char *wx_name(uint8_t kind);
// The tone a filter is centered on
static inline uint16_t wx_filter_hz(uint8_t filter) { return (uint16_t)(2000u * (filter + 1u)); }

#endif
