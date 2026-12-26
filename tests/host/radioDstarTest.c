// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// D-STAR's radio side (core/radio/radio_dstar.c) on a made-up engine: the gateway commands (dstar_command.h) go out as
// URCALL once, with the channel's route, and the channel's own URCALL comes back.
#include <stdio.h>
#include <string.h>

#include "board.h"
#include "radio/radio_dstar.h"
#include "radio/radio_callsign.h"
#include "radio/radio_bands.h"
#include "dstar/dstar_codeplug.h"
#include "dstar/dstar_command.h"

static int failures, checks;
#define CHECK(c) do { checks++; if (!(c)) { failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static const hal_air_t air;
const board_t board = { .air = &air };
static _Alignas(8) uint8_t memory[sizeof(radio_dstar_mem_t)];
void *radio_air_idle_mem(size_t *len) { *len = sizeof memory; return memory; }
void radio_callsign(char name[CODEPLUG_NAME_LEN + 1]) { strcpy(name, "N0CALL"); }
int codeplug_kv_get(uint16_t key, void *buf, uint16_t max) { (void)key; (void)buf; (void)max; return -1; }
uint32_t hal_millis(void) { return 1000; }
bool radio_am_tx_refused(uint32_t hz) { (void)hz; return false; }
bool radio_bcast_band(uint32_t hz) { (void)hz; return false; }

void dstarVoiceInit(const hal_audio_t *a) { (void)a; }
void dstarVoiceBegin(dstar_voice_mem_t *m) { (void)m; }
void dstarVoiceEnd(void) { }
void dstarVoicePoll(void) { }
bool dstarVoiceRx(void) { return false; }
bool dstarVoicePlaying(void) { return false; }
void dstarVoiceHeard(char s[9], char m[DSTAR_MESSAGE_CHARS + 1]) { (void)s; (void)m; }
void dstarVoiceTx(bool on) { (void)on; }
const dstar_engine_hooks_t *dstarVoiceHooks(void) { static const dstar_engine_hooks_t h; return &h; }

const air_mode_t dstar_air_mode;
static air_tx_state_t state;
static dstar_header_t sent;
static bool route, prime_ok = true;
uint32_t air_session_fit(const hal_air_t *a, const air_mode_t *m) { (void)a; (void)m; return AIR_FIT_RX | AIR_FIT_TX; }
air_tx_state_t air_session_tx_state(const air_session_t *s) { (void)s; return state; }
void air_session_retuned(air_session_t *s) { (void)s; }
void air_session_tx_preamble(air_session_t *s, uint8_t d, uint16_t ms) { (void)s; (void)d; (void)ms; }
bool air_session_tx_go(air_session_t *s) { (void)s; state = AIR_TX_ON; return true; }
void air_session_tx_abort(air_session_t *s) { (void)s; state = AIR_TX_DONE; }
void air_session_tx_clear(air_session_t *s) { (void)s; state = AIR_TX_IDLE; }
bool dstar_engine_open(dstar_engine_t *e, const hal_air_t *a, const dstar_engine_hooks_t *h, void *c)
{
	(void)e; (void)a; (void)h; (void)c;
	return true;
}
void dstar_engine_close(dstar_engine_t *e) { (void)e; }
void dstar_engine_stop(dstar_engine_t *e) { (void)e; state = AIR_TX_DONE; }
bool dstar_engine_prime(dstar_engine_t *e, const dstar_header_t *h) { (void)e; sent = *h; return prime_ok; }
bool dstar_channel_route(uint16_t number, const channel_t *ch, dstar_header_t *h)
{
	(void)number; (void)ch;
	memset(h, 0, sizeof *h);
	h->flags[0] = route ? DSTAR_FLAG_REPEATER : 0;
	memcpy(h->rpt1, route ? "N1RPT  C" : "DIRECT  ", 8);
	memcpy(h->rpt2, route ? "N1RPT  G" : "DIRECT  ", 8);
	memcpy(h->ur, route ? "N2FRIEND" : "CQCQCQ  ", 8);
	return true;
}

static radio_dstar_view_t v;
static void over(void)
{
	CHECK(radio_dstar_air.tx_prepare());
	CHECK(radio_dstar_air.tx_go());
	(void)radio_dstar_poll(&v);
	radio_dstar_air.tx_stop();
	radio_dstar_air.tx_clear();
}

int main(void)
{
	channel_t ch = { .kind = CODEPLUG_KIND_DSTAR };
	uint8_t ur[8] = "KEEPTHIS";

	CHECK(dstar_command_ur(DSTAR_CMD_LINK_TO(DSTAR_DCS, 7, 25), ur) && !memcmp(ur, "DCS007ZL", 8));
	CHECK(dstar_command_ur(DSTAR_CMD_LINK_TO(DSTAR_XLX, 999, 0), ur) && !memcmp(ur, "XLX999AL", 8));
	CHECK(!dstar_command_ur(DSTAR_CMD_LINK_TO(DSTAR_REF, 1000, 0), ur));
	CHECK(!dstar_command_ur(DSTAR_CMD_LINK_TO(DSTAR_REF, 1, 26), ur));
	CHECK(!dstar_command_ur(DSTAR_CMD_LINK_TO(4, 1, 0), ur) && !dstar_command_ur(0, ur) && !dstar_command_ur(5, ur));
	CHECK(!memcmp(ur, "XLX999AL", 8));

	for (int r = 0; r < 2; r++) {
		const char *own = r ? "N2FRIEND" : "CQCQCQ  ";
		route = r != 0;
		CHECK(radio_dstar_begin(&ch, 1));
		over();
		CHECK(!memcmp(sent.ur, own, 8));
		radio_dstar_command(DSTAR_CMD_LINK_TO(DSTAR_REF, 30, 2));
		(void)radio_dstar_poll(&v);
		CHECK(!strcmp(v.tx_ur, "REF030CL"));
		prime_ok = false;			// refused: it still waits
		CHECK(!radio_dstar_air.tx_prepare());
		radio_dstar_air.tx_abort();
		radio_dstar_air.tx_clear();
		prime_ok = true;
		over();
		CHECK(!memcmp(sent.ur, "REF030CL", 8) && (sent.flags[0] & DSTAR_FLAG_REPEATER));
		CHECK(!memcmp(sent.rpt1, r ? "N1RPT  C" : "N0CALL B", 8) && !memcmp(sent.rpt2, r ? "N1RPT  G" : "N0CALL G", 8));
		CHECK(!strcmp(v.tx_ur, "REF030CL"));	// shown while it is sent
		over();
		CHECK(!memcmp(sent.ur, own, 8));	// once
		radio_dstar_command(DSTAR_CMD_UNLINK);
		over();
		CHECK(!memcmp(sent.ur, "       U", 8));
		radio_dstar_command(DSTAR_CMD_ECHO);
		radio_dstar_command(DSTAR_CMD_NONE);	// taken back
		over();
		CHECK(!memcmp(sent.ur, own, 8));
		radio_dstar_command(DSTAR_CMD_INFO);
		CHECK(radio_dstar_begin(&ch, 1));	// another channel: gone
		over();
		CHECK(!memcmp(sent.ur, own, 8));
	}
	printf("radioDstarTest: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
