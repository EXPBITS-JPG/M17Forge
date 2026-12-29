// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// TETRAPOL's receiver (core/tetrapol) against a made-up transmitter and network
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tetrapol/tetrapol_fm.h"
#include "tetrapol/tetrapol_frame.h"
#include "tetrapol/tetrapol_rx.h"
#include "tetrapol/tetrapol_voice.h"

static int checks, failures;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

#define FRAMES	400
static uint8_t air[FRAMES * 160 + 16], info[FRAMES][126];

static uint8_t crc(const uint8_t *b, int n, int len)	// PAS 0001-2: data 5 bits, voice 3
{
	uint8_t r[5] = { 0 };
	for (int i = 0; i < n; i++) {
		uint8_t inv = b[i] ^ r[0];
		for (int k = 0; k < len - 1; k++)
			r[k] = r[k + 1];
		r[len - 1] = inv;
		r[len == 5 ? 2 : 1] ^= inv;
	}
	uint8_t v = 0;
	for (int k = 0; k < len; k++)
		v |= (uint8_t)(r[k] << k);
	return v;
}

static void encode(const uint8_t *b, int n, uint8_t *c)
{
	for (int i = 0; i < n; i++) {
		c[2 * i] = b[i] ^ b[(i + n - 1) % n] ^ b[(i + n - 2) % n];
		c[2 * i + 1] = b[i] ^ b[(i + n - 2) % n];
	}
}

// A frame's 152 bits as sent, before the channel's own differential coding is applied to them
static void frame(uint8_t *out, uint8_t *b, bool data, uint8_t scr)
{
	uint8_t c[152], o[152], y[152];
	b[0] = data;
	if (data) {
		b[74] = b[75] = 0;
		uint8_t v = crc(b, 69, 5);
		for (int i = 0; i < 5; i++)
			b[69 + i] = v >> i & 1;
		encode(b, 26, c);
		encode(b + 26, 50, c + 52);
	} else {
		for (int v = 0; v < 8; v++) {		// the three check bits that leave the receiver's register at 0, 1, 0
			for (int i = 0; i < 3; i++)
				b[23 + i] = v >> i & 1;
			if (crc(b, 26, 3) == 2)
				break;
		}
		encode(b, 26, c);
		memcpy(c + 52, b + 26, 100);
	}
	for (int j = 0; j < 152; j++)
		o[(data ? tetrapol_il_data : tetrapol_il_voice)[j]] = c[j];
	for (int j = 0; j < 152; j++)
		y[j] = o[j] ^ (j ? y[j - tetrapol_precode((unsigned)j)] : 0);
	for (int j = 0; j < 152; j++)
		if (scr)
			y[j] ^= tetrapol_scramble((unsigned)j + scr);
	for (int j = 0; j < 152; j++)
		out[j] = y[j] ^ (j ? y[j - 1] : 0);
}

static double gauss(void)
{
	return sqrt(-2 * log((rand() + 1.0) / (RAND_MAX + 1.0))) * cos(2 * M_PI * rand() / RAND_MAX);
}

static const int16_t *path_eq;	// the samples go through a tap that turns them upside down with an echo, and this undoes it
typedef struct { int out, ok, wrong, first; uint8_t scr; int32_t off; } result_t;

// GMSK, BT 0.25, through a discriminator. noise: of the discriminator's samples, Hz; ppm: the sender's clock
static result_t run(int rate, int counts, double off_hz, double noise, double ppm, uint8_t scr)
{
	result_t r = { .first = -1 };
	tetrapol_fm_t m;
	tetrapol_frame_t f;
	tetrapol_block_t b;
	CHECK(tetrapol_fm_open(&m, (uint32_t)rate, (uint16_t)counts, path_eq, path_eq ? 8 : 0), "open");
	tetrapol_frame_open(&f, scr);
	double echo = 0;
	double spb = rate / 8000.0 * (1 + ppm / 1e6);
	for (long i = 0;; i++) {
		double t = i / spb;
		int k = (int)t;
		if (k >= FRAMES * 160)
			break;
		double dev = 0, s = 0.1325 / 0.25;	// the Gaussian's sigma in bits
		for (int q = k - 2; q <= k + 2; q++)
			if (q >= 0)
				dev += (air[q] ? 2000 : -2000) * 0.5 * (erf((t - q) / s / M_SQRT2) - erf((t - q - 1) / s / M_SQRT2));
		int8_t soft;
		double x = (dev + off_hz + noise * gauss()) * counts / 1000;
		if (path_eq) {
			double y = -(x + 0.6 * echo);
			echo = x;
			x = y;
		}
		if (!tetrapol_fm_push(&m, (int16_t)lrint(x), &soft) || !tetrapol_frame_push(&f, soft, &b))
			continue;
		int n = (int)((t - 4) / 160) - 1;	// this frame ended with the sync word after it
		r.out++;
		if (!b.ok || n < 0)
			continue;
		if (r.first < 0)
			r.first = n;
		r.ok++;
		bool same = b.type == info[n][0];
		int len = b.type == TETRAPOL_DATA ? 64 : 20;
		for (int j = 0; same && j < len; j++)
			same = tetrapol_bit(b.data, (unsigned)j) == info[n][(b.type == TETRAPOL_DATA ? 3 : 1) + j];
		for (int j = 0; same && b.type == TETRAPOL_VOICE && noise == 0 && j < 100; j++)
			same = tetrapol_bit(b.data, 20u + (unsigned)j) == info[n][26 + j];
		r.wrong += !same;
	}
	r.scr = f.scr;
	r.off = tetrapol_fm_offset(&m);
	return r;
}

// kind 0: data and voice; 1: one data frame repeated, as an idle channel sends
static void send(int kind, uint8_t scr)
{
	for (int n = 0; n < FRAMES; n++) {
		if (kind == 0 || n == 0)
			for (int j = 0; j < 126; j++)
				info[n][j] = rand() >> 8 & 1;
		else
			memcpy(info[n], info[0], 126);
		uint8_t *p = air + n * 160;
		p[0] = rand() >> 8 & 1;
		memcpy(p + 1, (const uint8_t[7]){ 1, 0, 1, 0, 0, 1, 1 }, 7);
		frame(p + 8, info[n], kind == 1 || n % 3 == 0, scr);
	}
}

// Messages: an HDLC frame in the blocks a network sends it in
#define CONTROL_HZ	392155000u
static tetrapol_rx_t rx;
static uint32_t tuned;
static int voices, tunes;
static void on_tune(void *ctx, uint32_t hz) { (void)ctx; tuned = hz; tunes++; }
static void on_voice(void *ctx, const uint8_t d[15], bool ok) { (void)ctx; (void)d; voices += ok; }

static unsigned blocks_of(tetrapol_block_t *b, uint8_t cmd, const uint8_t *unit, unsigned len)
{
	uint8_t f[72] = { 0xe0, 0xff, cmd };
	unsigned n = (3 + len + 2 + 7) / 8;
	memcpy(f + 3, unit, len);
	uint16_t r = 0xffff;
	for (unsigned i = 0; i < n * 8 - 2; i++)
		for (int k = 0; k < 8; k++)
			r = ((r ^ f[i] >> k) & 1) ? (uint16_t)(r >> 1 ^ 0x8408) : (uint16_t)(r >> 1);
	r = (uint16_t)~r;
	f[n * 8 - 2] = (uint8_t)r;
	f[n * 8 - 1] = (uint8_t)(r >> 8);
	unsigned sent = n > 2 ? n + 1 : n;
	memset(b, 0, sent * sizeof *b);
	for (unsigned i = 0; i < sent; i++) {
		b[i].type = TETRAPOL_DATA;
		b[i].ok = true;
		b[i].fn = n == 1 ? 0 : i == 0 || i == n ? 1 : (n > 2 && (i == 1 || i == n - 1)) ? 2 : 3;
		if (i < n)
			memcpy(b[i].data, f + 8 * i, 8);
		for (int k = 0; i < n && n > 2 && k < 8; k++)
			b[n].data[k] ^= f[8 * i + k];
	}
	return sent;
}

static unsigned msg_blocks(tetrapol_block_t *b, const uint8_t *msg, unsigned len)
{
	uint8_t u[64] = { 0x01, (uint8_t)len };
	if (len <= 2) {
		memcpy(u + 1, msg, len);
		return blocks_of(b, 3, u, 3);
	}
	memcpy(u + 2, msg, len);
	return blocks_of(b, 3, u, len + 2);
}

static void give(const tetrapol_block_t *b, unsigned n)
{
	for (unsigned i = 0; i < n; i++) {
		rx.ms += 20;
		tetrapol_rx_block(&rx, &b[i]);
		tetrapol_rx_tick(&rx);
	}
}
static void say(const uint8_t *msg, unsigned len)
{
	tetrapol_block_t b[10];
	give(b, msg_blocks(b, msg, len));
}
static void state(uint8_t cmd, uint8_t a, uint8_t c, unsigned len)
{
	tetrapol_block_t b[10];
	uint8_t u[11] = { a, c };
	give(b, blocks_of(b, cmd, u, len));
}
static void call(uint16_t group, uint16_t ch, uint8_t scr, uint8_t key)
{
	say((uint8_t[]){ 0x55, (uint8_t)(group >> 8), (uint8_t)group, 0, (uint8_t)(ch >> 8), (uint8_t)ch, scr, scr, key }, 9);
}
static void silence(unsigned ms)	// frames nobody can read
{
	tetrapol_block_t b = { .type = TETRAPOL_DATA };
	for (unsigned i = 0; i < ms / 20; i++)
		give(&b, 1);
}
static void talk(unsigned n)
{
	tetrapol_block_t b = { .type = TETRAPOL_VOICE, .ok = true };
	for (unsigned i = 0; i < n; i++)
		give(&b, 1);
}

static const uint8_t sysinfo[17] = { 0x90, 0x00, 0, 33, 0x25, 0, 94, 0x03, 0x20, 1, 90, 0, 0x03 };
static const uint8_t nbs[9] = { 0x94, 2, 0, 0x19, 0x32, 0x04, 0x28, 0x89, 0x05 };

static void messages(void)
{
	static tetrapol_dl_t d;
	tetrapol_block_t b[10];
	tetrapol_msg_t m;
	unsigned n = msg_blocks(b, sysinfo, sizeof sysinfo);
	CHECK(n == 4, "%u blocks", n);
	for (int lost = -1; lost < 4; lost++) {		// any one block but the first, whose loss hides the start
		tetrapol_dl_open(&d, false);
		int got = 0;
		for (unsigned i = 0; i < n; i++) {
			tetrapol_block_t x = b[i];
			if ((int)i == lost) {
				x.ok = false;
				memset(x.data, 0xa5, 8);
			}
			got += tetrapol_dl_push(&d, &x, &m);
		}
		CHECK(got == (lost != 0) && d.cell_ok == (lost != 0), "block %d lost: %d", lost, got);
		if (lost)
			CHECK(d.cell.country == 33 && d.cell.network == 2 && d.cell.version == 5 && d.cell.bn == 94 && d.cell.bs == 3
			      && d.cell.rsw == 2 && d.cell.access == 3 && d.frame == 3, "cell, frame %u", d.frame);
	}
	// Two lost, or a wrong bit, give nothing
	tetrapol_dl_open(&d, false);
	int got = 0;
	for (unsigned i = 0; i < n; i++) {
		tetrapol_block_t x = b[i];
		x.ok = i != 1 && i != 2;
		got += tetrapol_dl_push(&d, &x, &m);
	}
	b[2].data[3] ^= 1;
	for (unsigned i = 0; i < n; i++)
		got += tetrapol_dl_push(&d, &b[i], &m);
	CHECK(got == 0 && d.frames_bad == 1, "damaged: %d, %u", got, (unsigned)d.frames_bad);
	// A paging block or an access answer in the middle of a message is no part of it
	tetrapol_dl_open(&d, false);
	n = msg_blocks(b, sysinfo, sizeof sysinfo);
	for (unsigned i = 0; i < n; i++)
		(void)tetrapol_dl_push(&d, &b[i], &m);
	tetrapol_block_t other = { .type = TETRAPOL_DATA, .ok = true, .fn = 2 };
	for (unsigned i = 4; i < 13; i++)
		(void)tetrapol_dl_push(&d, &other, &m);
	n = msg_blocks(b, nbs, sizeof nbs);
	CHECK(n == 2, "%u blocks", n);
	got = tetrapol_dl_push(&d, &b[0], &m);
	got += tetrapol_dl_push(&d, &other, &m);
	got += tetrapol_dl_push(&d, &b[1], &m);
	CHECK(got == 1 && d.nb_n == 2 && d.nb[0].channel == 2354 && d.nb[1].channel == 2185 && d.nb[0].access == 4, "neighbors: %d", got);
	// In segments, with one repeated and one missing
	uint8_t big[40] = { 0x92 };
	for (unsigned i = 1; i < sizeof big; i++)
		big[i] = (uint8_t)i;
	for (int miss = 0; miss < 2; miss++) {
		got = 0;
		tetrapol_dl_open(&d, true);
		for (unsigned s = 0; s < 3; s++) {
			uint8_t u[20] = { s < 2 ? 0xc1 : 0x81, 0x85, (uint8_t)s };
			if (s < 2)
				memcpy(u + 3, big + 16 * s, 16);
			else
				u[3] = 8, memcpy(u + 4, big + 32, 8);
			n = blocks_of(b, 3, u, 19);
			for (unsigned i = 0; i < n && !(miss && s == 1); i++)
				if (tetrapol_dl_push(&d, &b[i], &m))
					got += m.len == 40 && !memcmp(m.data, big, 40) ? 1 : 100;
		}
		CHECK(got == !miss, "segments, missing %d: %d", miss, got);
	}
	// Noise that passes the blocks' short check doesn't get through nor out of bounds
	tetrapol_dl_open(&d, false);
	got = 0;
	for (int i = 0; i < 300000; i++) {
		other.fn = rand() >> 8 & 3;
		other.ok = rand() >> 8 & 7;
		for (int k = 0; k < 8; k++)
			other.data[k] = (uint8_t)(rand() >> 8);
		got += tetrapol_dl_push(&d, &other, &m);
	}
	CHECK(got <= 1, "noise: %d messages", got);
}

static void follow(void)
{
	CHECK(tetrapol_rx_init(&rx, 32000, 1000, NULL, 0, on_tune, on_voice, NULL), "init");
	tetrapol_rx_start(&rx, CONTROL_HZ);
	CHECK(tuned == CONTROL_HZ && rx.state == TETRAPOL_CONTROL, "start");
	call(0x123, 2416, 88, 0);
	CHECK(rx.state == TETRAPOL_CONTROL, "no call before the cell is known");
	say(sysinfo, sizeof sysinfo);
	say(nbs, sizeof nbs);
	call(0x222, 2338, 89, 0x3d);
	CHECK(rx.state == TETRAPOL_CONTROL && rx.seen[0].used && rx.seen[0].call.key_index == 13, "a ciphered call is listed, not followed");
	call(0x123, 2416, 88, 0);
	CHECK(rx.state == TETRAPOL_CALL && tuned == 392805000 && rx.fr.scr == 88 && rx.cell.nb_n == 2, "a call in clear is followed");
	voices = 0;
	say((uint8_t[]){ 0x58, 0 }, 2);
	CHECK(rx.state == TETRAPOL_CALL, "still idle just after the call was sent there");
	state(0xa3, 1, 0xf0, 11);
	talk(100);
	CHECK(voices == 100 && rx.playing, "%d voice frames", voices);
	state(0xc3, 0, 0, 3);
	silence(400);
	CHECK(!rx.playing && rx.state == TETRAPOL_CALL, "a pause between turns");
	state(0xa3, 1, 0xa0, 11);
	CHECK(rx.state == TETRAPOL_CONTROL && tuned == CONTROL_HZ, "a turn that turns out ciphered");
	talk(5);
	CHECK(voices == 100, "nothing of it is played");
	call(0x123, 2416, 88, 0);
	CHECK(rx.state == TETRAPOL_CONTROL, "not at once to the call just left");
	for (int i = 0; i < 100; i++)	// 8 s
		say(sysinfo, sizeof sysinfo);
	call(0x123, 2416, 88, 0);
	CHECK(rx.state == TETRAPOL_CONTROL, "nor while a ciphered one goes on");
	call(0x124, 2300, 70, 0);
	CHECK(rx.state == TETRAPOL_CALL && tuned == 391645000, "but to another one");
	talk(100);
	say((uint8_t[]){ 0x0b, 0 }, 2);
	CHECK(rx.state == TETRAPOL_CONTROL, "sent back to the control channel");
	call(0x124, 2300, 70, 0);
	CHECK(rx.state == TETRAPOL_CONTROL, "the call that ended, still announced");
	call(0x124, 2300, 71, 0);
	CHECK(rx.state == TETRAPOL_CALL && rx.fr.scr == 71, "the answer, a new call on the same channel, at once");
	silence(1100);
	say((uint8_t[]){ 0x58, 0 }, 2);
	CHECK(rx.state == TETRAPOL_CONTROL, "idle: it ended");
	for (int i = 0; i < 40; i++)
		say(nbs, sizeof nbs);
	for (int i = 0; i < 40; i++)
		say(sysinfo, sizeof sysinfo);
	call(0x124, 2300, 70, 0);
	CHECK(rx.state == TETRAPOL_CALL, "again after a while");
	silence(1700);
	CHECK(rx.state == TETRAPOL_CONTROL, "nothing there");
	say(sysinfo, sizeof sysinfo);
	call(0x125, 2301, 70, 0);
	for (int i = 0; i < 450; i++)
		state(0xc3, 0, 0, 3);
	CHECK(rx.state == TETRAPOL_CONTROL, "nobody speaks");
	uint16_t g = 0x321;
	tetrapol_rx_groups(&rx, &g, 1);
	say(sysinfo, sizeof sysinfo);
	call(0x126, 2302, 70, 0);
	CHECK(rx.state == TETRAPOL_CONTROL, "a group not wanted");
	call(0x321, 2303, 70, 0);
	CHECK(rx.state == TETRAPOL_CALL, "the one wanted");
	tetrapol_rx_groups(&rx, &(uint16_t){ 0x999 }, 1);
	CHECK(rx.state == TETRAPOL_CONTROL, "no longer wanted");
	say(sysinfo, sizeof sysinfo);
	say(nbs, sizeof nbs);
	silence(5100);
	CHECK(rx.state == TETRAPOL_TRYING && tuned == 392185000, "the first neighbor: %u", (unsigned)tuned);
	silence(1700);
	CHECK(rx.state == TETRAPOL_TRYING && tuned == 390495000, "the second: %u", (unsigned)tuned);
	say(sysinfo, sizeof sysinfo);
	CHECK(rx.state == TETRAPOL_CONTROL && rx.control_hz == 390495000, "camped on it");
	silence(12000);
	CHECK(rx.state == TETRAPOL_LOST, "none left");
	// The same network, had its channels been 12.5 kHz apart
	tetrapol_rx_groups(&rx, NULL, 0);
	tetrapol_rx_spacing(&rx, TETRAPOL_STEP_12K5);
	CHECK(tetrapol_rx_hz(&rx, 2882) == 394425000, "brmlab's example: %u", (unsigned)tetrapol_rx_hz(&rx, 2882));
	tetrapol_rx_start(&rx, 394425000);
	say(sysinfo, sizeof sysinfo);
	call(0x123, 2701, 88, 0);
	CHECK(rx.state == TETRAPOL_CALL && tuned == 392162500, "a call, 12.5 kHz apart: %u", (unsigned)tuned);
	tetrapol_rx_spacing(&rx, TETRAPOL_STEP_10K);
	CHECK(tetrapol_rx_hz(&rx, 2416) == 392805000, "and back to 10");
	silence(20000);
	CHECK(rx.state == TETRAPOL_LOST, "lost again");
	int before = tunes;
	for (int i = 0; i < 20; i++)
		tetrapol_rx_push(&rx, (int16_t[320]){ 0 }, 320);
	CHECK(tunes == before, "lost, it waits for its owner");
}

// The speech decoder with made-up tables: the codec's aren't here
static void speech(void)
{
	tetrapol_voice_tables_t t = { .magic = TETRAPOL_TABLES_MAGIC, .version = TETRAPOL_TABLES_VERSION, .len = sizeof t - 16u };
	for (int i = 0; i < 8; i++)
		t.gain[i] = (uint16_t)(1200 + 550 * i);
	for (int i = 0; i < 32; i++)
		t.pulse[i] = (uint16_t)(i * 115);
	t.third[4] = 6750;
	t.third[5] = 1442;
	CHECK(sizeof t == 116 && !tetrapol_tables_ok(&t) && !tetrapol_tables_ok(tetrapol_tables_room()), "no tables, or without their CRC");
	uint32_t c = ~0u;
	for (unsigned i = 16; i < sizeof t; i++) {
		c ^= ((const uint8_t *)&t)[i];
		for (int k = 0; k < 8; k++)
			c = (c >> 1) ^ (c & 1u ? 0xEDB88320u : 0);
	}
	t.crc = ~c;
	CHECK(tetrapol_tables_ok(&t), "with it");
	static tetrapol_voice_t v;
	int16_t pcm[160];
	uint8_t f[15] = { 0 };
	tetrapol_voice_open(&v, &t);
	long e = 0;
	tetrapol_voice_decode(&v, f, false, pcm);
	for (int i = 0; i < 160; i++)
		e += labs(pcm[i]);
	CHECK(e == 0, "a call that starts lost is silent: %ld", e);
	// Any bits, at any level: bounded, and silent six lost frames later
	for (int n = 0; n < 20000; n++) {
		for (int k = 0; k < 15; k++)
			f[k] = (uint8_t)(rand() >> 8);
		tetrapol_voice_decode(&v, f, true, pcm);
	}
	long loud[7];
	for (int n = 0; n < 7; n++) {
		tetrapol_voice_decode(&v, f, false, pcm);
		loud[n] = 0;
		for (int i = 0; i < 160; i++)
			loud[n] += labs(pcm[i]);
	}
	CHECK(loud[0] > 0 && loud[4] < loud[0] && loud[5] == 0 && loud[6] == 0, "lost frames fade: %ld %ld %ld", loud[0], loud[4], loud[5]);
	// A filter nearly flat (the levels next to 0), no pitch: the pulses come out where the frame puts them, 7 of the
	// strongest every 8 samples from the first
	static const uint8_t flat[] = { 1, 23, 22, 21, 26, 25, 3, 28, 33, 5, 37, 41, 40, 44, 47, 48, 50,	// 23 6 9 2 8 1 3 2 5 2
		6, 52, 53, 54, 55, 56, 57, 58, 8, 61, 62, 63, 64 };	// lag 255, pulse 31
	memset(f, 0, sizeof f);
	for (unsigned i = 0; i < sizeof flat; i++)
		f[flat[i] / 8] |= (uint8_t)(1 << flat[i] % 8);
	tetrapol_voice_open(&v, &t);
	tetrapol_voice_decode(&v, f, true, pcm);
	int hits = 0;
	for (int i = 0; i < 56; i++)
		hits += i % 8 == 0 && i < 56 ? pcm[i] < -3000 : abs(pcm[i]) > 600;
	CHECK(hits == 7, "pulses: %d", hits);
}

int main(void)
{
	speech();
	messages();
	follow();
	static const uint8_t scrs[] = { 0, 1, 30, 90, 126, 127 };
	srand(1);
	for (unsigned i = 0; i < sizeof scrs; i++) {
		send(0, scrs[i]);
		result_t r = run(32000, 1000, 0, 0, 0, TETRAPOL_SCR_NONE);
		CHECK(r.ok >= FRAMES - 6 && !r.wrong && r.scr == scrs[i], "scr %d: %d good, %d wrong, found %d", scrs[i], r.ok, r.wrong, r.scr);
	}
	send(0, 90);
	static const struct { int rate, counts; double off, ppm; } tap[] = {
		{ 32000, 1000, 500, 0 }, { 32000, 1000, -500, 20 }, { 32000, 250, 200, -20 }, { 24000, 1000, 0, 5 }, { 48000, 1000, 0, -5 } };
	for (unsigned i = 0; i < sizeof tap / sizeof *tap; i++) {
		result_t r = run(tap[i].rate, tap[i].counts, tap[i].off, 0, tap[i].ppm, 90);
		CHECK(r.ok >= FRAMES - 6 && !r.wrong, "tap %u: %d good, %d wrong", i, r.ok, r.wrong);
		CHECK(abs(r.off * 1000 / tap[i].counts - (int)tap[i].off) < 80, "tap %u: offset %d", i, (int)r.off);
	}
	static const int16_t undo[8] = { -16384, 9830, -5898, 3539, -2123, 1274, -764, 459 };
	path_eq = undo;
	result_t e = run(32000, 1000, 200, 300, 10, TETRAPOL_SCR_NONE);
	CHECK(e.ok >= FRAMES - 6 && !e.wrong, "through a tap with an echo: %d good, %d wrong", e.ok, e.wrong);
	path_eq = NULL;
	// Noise the code corrects: nothing wrong may come out as good
	result_t r = run(32000, 1000, 100, 900, 0, 90);
	CHECK(r.ok > FRAMES * 8 / 10 && r.wrong <= 2, "noise: %d good, %d wrong", r.ok, r.wrong);
	// An idle channel's repeated frame doesn't pull the clock or the middle away
	for (int i = 0; i < 8; i++) {
		send(1, 88);
		r = run(32000, 1000, i % 2 ? 300 : -300, 0, 0, TETRAPOL_SCR_NONE);
		CHECK(r.ok >= FRAMES - 20 && !r.wrong, "idle %d: %d good, %d wrong", i, r.ok, r.wrong);
	}
	// Noise alone is no channel
	tetrapol_fm_t m;
	tetrapol_frame_t f;
	tetrapol_block_t b;
	int8_t soft;
	int n = 0;
	tetrapol_fm_open(&m, 32000, 1000, NULL, 0);
	tetrapol_frame_open(&f, TETRAPOL_SCR_NONE);
	for (long i = 0; i < 32000 * 60; i++)
		n += tetrapol_fm_push(&m, (int16_t)(2500 * gauss()), &soft) && tetrapol_frame_push(&f, soft, &b) && b.ok;
	CHECK(n == 0, "noise: %d frames", n);
	CHECK(!tetrapol_fm_open(&m, 8000, 1000, NULL, 0), "8 kHz is too slow");
	printf("tetrapolTest: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
