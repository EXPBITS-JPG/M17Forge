// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 M17Forge contributors
// The power-on PIN's screen (ui_pin.c), as ui.c's gate uses it before the rest of the UI is up
#ifndef UI_PIN_H
#define UI_PIN_H
#include <stdbool.h>
#include "input/input.h"

void ui_pin_start(void);
bool ui_pin_key(const input_event_t *ev);
bool ui_pin_poll(void);		// the screen changed by itself
void ui_pin_draw(void);
void ui_pin_opened(void);	// the UI is up: after the recovery code, ask for a new PIN
#endif
