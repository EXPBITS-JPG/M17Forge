// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// The FM radio's station search and RDS (radio_fmr.h). The search steps the receiver over the 100 kHz points itself
// rather than with the chip's own seek, whose 50 kHz grid stops beside a station.
#include "config.h"
#if CONFIG_FM_RADIO
#include <string.h>
#include "board.h"
#include "hal_time.h"
#include "radio_fmr.h"

static struct {
	int8_t dir;		// 0: no search
	uint8_t steps;
	uint32_t from, at;
	uint8_t n, pilot, true_, rds;	// polls on this point, and those with a pilot, the receiver's station flag, RDS in step
	uint8_t level;		// this point's, at FMR_LEVEL_POLLS
	uint8_t last;		// the point before it, if a station was heard there: a weaker one is still that one
	uint32_t best;		// a station: the points after it are looked at too, while they get stronger
	uint8_t best_level;
} seek;

// Written by the radio task, copied by the UI's: odd while it changes
static volatile uint32_t seq;
static radio_fmr_view_t pub = { .pty = RDS_PTY_NONE };

static void open_(void) { seq++; __asm__ volatile("" ::: "memory"); }
static void close_(void) { __asm__ volatile("" ::: "memory"); seq++; }

void radio_fmr_tuned(void)
{
	rds_reset();
	open_();
	memset(&pub, 0, sizeof pub);
	pub.pty = RDS_PTY_NONE;
	pub.seeking = seek.dir != 0;
	close_();
}

void radio_fmr_seek(uint32_t from_khz, int dir)
{
	memset(&seek, 0, sizeof seek);
	seek.dir = (int8_t)dir;
	seek.from = seek.at = from_khz;
	pub.seeking = dir != 0;
}

bool radio_fmr_seeking(void) { return seek.dir != 0; }

static uint32_t go(uint32_t khz)
{
	seek.at = khz;
	seek.n = seek.pilot = seek.true_ = seek.rds = 0;
	return khz;
}

static uint32_t end(uint32_t khz)
{
	seek.dir = 0;
	pub.seeking = false;
	return khz == seek.at ? 0 : khz;
}

// The point listened to: 1 a station, 0 not one, -1 not known yet. The pilot alone comes for 200 ms on noise too
static int check(void)
{
	if (seek.n < FMR_LEVEL_POLLS)
		return seek.n >= FMR_LOOK_POLLS && seek.pilot + seek.true_ + seek.rds == 0 ? 0 : -1;
	if (seek.true_ >= FMR_LEVEL_POLLS - 2u && seek.n == FMR_LEVEL_POLLS)
		return 1;
	if (seek.n == FMR_LEVEL_POLLS && seek.pilot < 4u && seek.true_ < 4u && seek.rds < 4u)
		return 0;
	if (seek.n < FMR_CHECK_POLLS)
		return -1;
	return seek.pilot >= FMR_CHECK_POLLS * 3u / 4u || seek.true_ >= FMR_CHECK_POLLS * 3u / 4u ||
	       seek.rds >= FMR_CHECK_POLLS / 2u;
}

static uint32_t seek_poll(const bcast_status_t *st)
{
	uint32_t next = radio_fmr_next(seek.at, seek.dir);

	if (seek.steps == 0) {			// the start isn't the next station
		seek.steps = 1;
		seek.last = st->station || st->stereo ? st->rssi : 0;	// its other side is still that station
		return go(next);
	}
	if (st->tuning || st->khz != seek.at)
		return 0;
	seek.n++;
	seek.pilot += st->stereo;
	seek.true_ += st->station;
	seek.rds += st->rds;
	if (seek.n == FMR_LEVEL_POLLS)
		seek.level = st->rssi;
	if (seek.best != 0) {			// the point after a station: is it the stronger one?
		if (seek.n < FMR_LEVEL_POLLS)
			return 0;
		bool heard = seek.true_ >= FMR_LEVEL_POLLS - 2u || seek.pilot >= FMR_LEVEL_POLLS - 2u;
		if (seek.level < seek.best_level + (heard ? 1u : FMR_CLIMB))
			return end(seek.best);
	} else {
		int is = check();
		if (is < 0)
			return 0;
		if (is == 0 || seek.level <= seek.last) {
			seek.last = is ? seek.level : 0;
			if (++seek.steps > (FMR_HI_KHZ - FMR_LO_KHZ) / FMR_STEP_KHZ)	// once round
				return end(seek.from);
			return go(next);
		}
	}
	seek.best = seek.at;
	seek.best_level = seek.level;
	return go(next);
}

#if CONFIG_CLOCK
// The station's time, once two in a row are as far apart as they came: a bad group isn't believed
static void clock_heard(void)
{
	static uint32_t was_s, was_ms;
	uint32_t s = rds_clock(), ms = hal_millis();

	if (s == 0)
		return;
	uint32_t ds = s - was_s, dms = ms - was_ms;
	if (ds >= 30u && ds <= 600u && dms + 3000u >= ds * 1000u && dms <= ds * 1000u + 3000u) {
		open_();
		pub.clock_s = s;
		pub.clock_ms = ms;
		close_();
	}
	was_s = s;
	was_ms = ms;
}
#endif

uint32_t radio_fmr_poll(const bcast_status_t *st)
{
	rds_group_t g;

	pub.stereo = st->stereo && st->station;
	pub.rds = st->rds;
	if (seek.dir != 0)
		return seek_poll(st);
	bool news = board.bcast->rds != NULL && !st->tuning && board.bcast->rds(g.block, &g.err_a, &g.err_b) && rds_feed(&g);
#if CONFIG_CLOCK
	clock_heard();
#endif
	if (news) {
		open_();
		rds_name(pub.name);
		rds_text(pub.text);
		pub.pty = rds_pty();
		pub.pi = rds_pi();
		close_();
	}
	return 0;
}

void ui_svc_fmr_view(radio_fmr_view_t *v)
{
	uint32_t was;

	do {
		was = seq;
		__asm__ volatile("" ::: "memory");
		*v = pub;
		__asm__ volatile("" ::: "memory");
	} while ((was & 1u) || was != seq);
}
#endif
