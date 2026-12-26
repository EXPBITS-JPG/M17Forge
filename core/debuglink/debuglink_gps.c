// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// DL_CMD_GPS (docs/spec/debuglink.md 3.31): where the radio is and what the satellites send, given by a computer or a
// phone, so the board's GPS has its first position in less time (core/position/gps_aid.c)
#include "config.h"
#include "debuglink/debuglink.h"
#include "debuglink/debuglink_proto.h"

#if CONFIG_GPS_AID
#include "board.h"
#include "hal_time.h"
#include "position/gps_aid.h"
#include "position/position.h"

static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

static uint32_t get32(const uint8_t *p)
{
	return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static size_t info(uint8_t *out, size_t cap)
{
	position_gps_t g;
	bool heard = position_gps(&g, hal_millis());

	if (cap < 6u)
		return 0;
	out[0] = DL_ST_OK;
	out[1] = 2;
	out[2] = (uint8_t)((board_has_gps() ? DL_GPS_F_PRESENT : 0u) | (board_gps_running() ? DL_GPS_F_RUNNING : 0u) |
		(board.gps != NULL && board.gps->send != NULL ? DL_GPS_F_SEND : 0u) | (heard && g.fix ? DL_GPS_F_FIX : 0u));
	out[3] = heard ? g.in_view : 0;
	out[4] = heard ? g.sats : 0;
	out[5] = gps_aid_given();
	return 6;
}

size_t debuglink_cmd_gps(const uint8_t *req, uint16_t len, uint8_t *out, size_t cap)
{
	if (cap == 0)
		return 0;
	out[0] = DL_ST_BAD_ARG;
	if (len == 1 && req[0] == DL_GPS_OP_INFO)
		return info(out, cap);
	if (len == 21 && req[0] == DL_GPS_OP_PLACE) {
		if (position_last_set((int32_t)get32(req + 1), (int32_t)get32(req + 5), (int32_t)get32(req + 9),
				get32(req + 13), get32(req + 17)))
			out[0] = DL_ST_OK;
	} else if (len > 5 && req[0] == DL_GPS_OP_PUT) {
		if (gps_aid_put(get16(req + 1), get16(req + 3), req + 5, (uint16_t)(len - 5u)))
			out[0] = DL_ST_OK;
	} else if (len == 13 && req[0] == DL_GPS_OP_KEEP) {
		if (gps_aid_keep(get16(req + 1), get32(req + 3), get32(req + 7), (int16_t)get16(req + 11)))
			out[0] = DL_ST_OK;
	}
	return 1;
}
#endif
