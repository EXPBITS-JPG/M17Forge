// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// Tools > SSTV as an app (docs/spec/apps.md): core/sstv, its receiver (radio_sstv.c) and its screen (ui_sstv.c), built
// with CONFIG_SSTV on here and off in the firmware. Each picture half in or more is kept (app_store.h).
#include <string.h>
#include "board.h"
#include "hal_time.h"
#include "apps/app_store.h"
#include "apps/apps.h"
#include "clock/wallclock.h"
#include "ui/ui_nav.h"
#include "ui/fmt.h"
#include "ui/i18n.h"
#include "radio/radio_sstv.h"
#include "storage/storage.h"

static bool coming;			// a picture was, at the last look
static uint8_t page[256];

static bool put(uint32_t at, const void *b, uint32_t n)
{
	storage_lock();
	bool ok = board.flash->write(at, b, n);
	storage_unlock();
	return ok;
}

// The UI task, some 0.5 s
static bool keep(const sstv_view_t *v)
{
	const hal_flash_map_t *m = storage_map();
	app_pic_t h, old;
	uint32_t at = 0, n = (uint32_t)v->w * v->h, used = 0, s;
	uint8_t row[SSTV_W_MAX];

	if (!storage_ready() || m == NULL || m->apps_size < APP_STORE_AREA || v->w > SSTV_W_MAX || n > APP_PIC_SLOT - sizeof h)
		return false;
	memset(&h, 0, sizeof h);
	// Over the first slot free, or the oldest
	for (uint32_t i = 0, least = 0xFFFFFFFFu; i < APP_PICS; i++) {
		uint32_t a = m->apps_addr + APP_PICS_AT + i * APP_PIC_SLOT, q = 0;

		storage_lock();
		bool ok = board.flash->read(a, &old, sizeof old);
		storage_unlock();
		if (!ok)
			return false;
		if (old.magic == APP_PIC_MAGIC && old.head_crc == storage_crc32(0, &old, 60)) {
			q = old.seq + 1u;
			h.seq = q > h.seq ? q : h.seq;
		}
		if (q < least) {
			least = q;
			at = a;
		}
	}
	for (uint32_t o = 0; o < APP_PIC_SLOT; o += board.flash->erase_size) {
		storage_lock();
		bool ok = board.flash->erase(at + o);
		storage_unlock();
		if (!ok)
			return false;
	}
	for (uint16_t y = 0; y < v->h; y++) {
		if (!ui_svc_sstv_row(y, row, sizeof row))
			return false;
		h.crc = storage_crc32(h.crc, row, v->w);
		for (uint16_t x = 0; x < v->w; x++) {
			page[used % sizeof page] = row[x];
			if (++used % sizeof page == 0 && !put(at + sizeof h + used - sizeof page, page, sizeof page))
				return false;
		}
	}
	if (used % sizeof page && !put(at + sizeof h + used - used % sizeof page, page, used % sizeof page))
		return false;
	h.magic = APP_PIC_MAGIC;
	h.time = wallclock_now(hal_millis(), &s) ? s : 0;
	h.hz = ui_view()->ch.rx_hz;
	h.w = v->w;
	h.h = v->h;
	h.lines_done = v->lines_done;
	h.lines = v->lines;
	str_copy(h.mode, sizeof h.mode, v->mode);
	h.head_crc = storage_crc32(0, &h, 60);
	return put(at, &h, sizeof h);
}

static void look(bool leaving)
{
	sstv_view_t v;

	if (!ui_svc_sstv_view(&v))
		return;
	if (coming && (leaving || v.state != SSTV_RX) && v.w && v.lines && v.lines_done * 2u >= v.lines)
		ui_toast(keep(&v) ? TR(TOAST_SAVED, "Saved") : TR(FMR_TOAST_NOT_SAVED, "Not saved"));
	coming = !leaving && v.state == SSTV_RX;
}

static void draw(void)
{
	look(false);
	ui_sstv_draw();
}

static bool key(const input_event_t *ev)
{
	if (ev->gesture == GESTURE_PRESS && (ev->action == ACT_SELECT || ev->action == ACT_BACK))	// it goes
		look(true);
	return ui_sstv_key(ev);
}

static void service(bool fm_rx)
{
	ui_svc_sstv_run(true);
	radio_sstv_service(fm_rx);
}

const app_ops_t app_ops __attribute__((section(".app_ops"), used)) = {
	.draw = draw, .key = key, .redraw_ms = 500,
	.service = service, .release = radio_sstv_close, .listening = radio_sstv_listening,
};
