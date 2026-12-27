// SPDX-License-Identifier: MIT
// Copyright (c) 2026 M17Forge contributors
// An image of one language (make UI_LANG=es, CONFIG_LANG_ONLY): a mark is that language's text itself, with no table;
// the language list says which one is in, and nothing else can be picked
#include <stdio.h>
#include <string.h>
#include "ui/i18n.h"
#include "ui/font.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

int main(void)
{
	static const tr_id_t table[] = { TRN(TITLE_SETTINGS, "Settings"), TRX(CHAN_LABEL_RX, "RX"), TR_NONE };
	uint8_t es = lang_find('e' << 8 | 's');
	CHECK(lang_built(es) && lang_current() == es && lang_find(0) == es && strcmp(lang_code(es), "es") == 0);
	for (uint8_t i = 0; i < lang_count(); i++)
		CHECK(lang_built(i) == (i == es));	// English neither: its text is not in the image
	// a radio that stored another language: refused, and it stays in the one it has
	CHECK(!lang_set(lang_find('f' << 8 | 'r')) && !lang_set(LANG_ENGLISH) && lang_current() == es);
	CHECK(lang_set(es));

	CHECK(strcmp(TR(TITLE_SETTINGS, "Settings"), "Ajustes") == 0);
	CHECK(strcmp(tr(table[0]), "Ajustes") == 0 && tr_en(table[0]) == table[0]);
	CHECK(strcmp(tr(table[1]), "RX") == 0 && tr(table[2]) == NULL && tr_en(table[2]) == NULL);
	CHECK(strcmp(TR(SET_ROW_POWER_SAVING, "Power saving"), "Ahorro de energ\xED" "a") == 0);	// Latin-1, one byte each
	CHECK(strcmp(TR(HINT_BACK, "Back"), "Atr\xE1" "s") == 0);
	CHECK(strcmp(TR(QUICK_LABEL_POWER, TEXT_ALT_OPEN "Power" TEXT_ALT_NEXT "Pwr" TEXT_ALT_CLOSE),
		     TEXT_ALT_OPEN "Pot" TEXT_ALT_NEXT "Pt" TEXT_ALT_CLOSE) == 0);
	CHECK(font_8x16.latin1);	// the accented letters are in

	printf("i18n, one language: %s\n", fails ? "FAILED" : "all tests passed");
	return fails != 0;
}
