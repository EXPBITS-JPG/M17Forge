// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// Message layouts after tetrapol-kit, by its authors (GPL-2.0, no version named)
//
// TETRAPOL downlink messages (PAS 0001-3-2, 0001-3-3): blocks of 64 bits in, joined into HDLC frames and those into
// messages; the cell, its neighbors and the calls out. Nothing ciphered is opened: a call's key reference only says
// whether it can be heard.
#ifndef TETRAPOL_DL_H
#define TETRAPOL_DL_H

#include "tetrapol_frame.h"

#define TETRAPOL_NB_MAX		15u
#define TETRAPOL_BLOCKS_MAX	8u	// of a message, its parity block apart
#define TETRAPOL_MSG_MAX	192u	// bytes of a message sent in segments
#define TETRAPOL_FRAME_UNKNOWN	0xffu

enum {	// PAS 0001-3-2 4.4, the ones used here
	TETRAPOL_D_BACK_CCH = 0x0b,
	TETRAPOL_D_RELEASE = 0x0c,
	TETRAPOL_D_GROUP_ACTIVATION = 0x55,
	TETRAPOL_D_ECH_ACTIVATION = 0x56,
	TETRAPOL_D_GROUP_END = 0x57,
	TETRAPOL_D_GROUP_IDLE = 0x58,
	TETRAPOL_D_SYSTEM_INFO = 0x90,
	TETRAPOL_D_GROUP_LIST = 0x92,
	TETRAPOL_D_NEIGHBOURING_CELL = 0x94,
};

typedef struct {
	uint8_t mode;			// 0 normal, else cut off from its network
	uint8_t country, network, version;
	uint8_t bs, rsw;		// the cell's identity: base station and radio switch
	uint8_t bn;			// base network
	uint8_t access;			// the level wanted to use the cell: -92 dBm and 4 dB a step
} tetrapol_cell_t;

typedef struct {
	uint16_t channel;		// its control channel's number
	uint8_t access;			// as tetrapol_cell_t
} tetrapol_nb_t;

typedef struct {			// a group call sent to a channel
	uint16_t group, channel;
	uint8_t scr;			// the channel's downlink scrambling
	uint8_t key_type, key_index;	// key_index 0: in clear
} tetrapol_call_t;

typedef struct {
	const uint8_t *data;		// the message, data[0] its code (TETRAPOL_D_*); valid until the next block
	uint16_t len;			// bytes
	tetrapol_call_t call;		// of a TETRAPOL_D_GROUP_ACTIVATION
} tetrapol_msg_t;

// Who speaks on a call's channel, as its own signaling tells
enum { TETRAPOL_TURN_UNKNOWN, TETRAPOL_TURN_FREE, TETRAPOL_TURN_CLEAR, TETRAPOL_TURN_CIPHERED };

typedef struct {
	bool cell_ok;			// cell is known
	tetrapol_cell_t cell;
	uint8_t nb_n;
	tetrapol_nb_t nb[TETRAPOL_NB_MAX];
	uint8_t frame;			// this block's place in the control channel's 200 frames, or _UNKNOWN
	uint8_t turn;			// TETRAPOL_TURN_*
	uint32_t frames_ok, frames_bad;	// HDLC frames whole, and not (fill frames are among them)

	// Private from here on
	bool traffic;
	uint8_t n, bad;			// blocks held of a message; which is lost, 0xff none
	uint8_t last;			// the last one's fn, 0xff lost
	uint8_t blk[TETRAPOL_BLOCKS_MAX + 1][8];
	bool seg_on;
	uint8_t seg_ref, seg_next;
	uint16_t seg_len;
	uint8_t msg[TETRAPOL_MSG_MAX];
} tetrapol_dl_t;

// traffic: a call's channel, whose frames have no fixed places
void tetrapol_dl_open(tetrapol_dl_t *d, bool traffic);
// Every frame tetrapol_frame_push gives, the wrong ones too. True: a message is in m
bool tetrapol_dl_push(tetrapol_dl_t *d, const tetrapol_block_t *b, tetrapol_msg_t *m);

#endif
