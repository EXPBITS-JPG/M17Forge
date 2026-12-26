/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Copyright (c) 2026 M17Forge contributors */
/* An app (docs/spec/apps.md): linked against the firmware's symbols (-R), it runs from the start of the codec window.
 * One contiguous image, then its zeroed memory. */
SECTIONS
{
	. = __codec_run_lo;
	.app : {
		__app_start_ = .;
		KEEP(*(.app_ops))
		*(.text .text.* .ramfunc .ramfunc.*)
		*(.rodata .rodata.* .srodata .srodata.*)
		. = ALIGN(4);
		*(.data .data.* .sdata .sdata.*)
		. = ALIGN(4);
	}
	.app_bss (NOLOAD) : {
		*(.bss .bss.* .sbss .sbss.* COMMON .ram_lo .ram_lo.* .modem_bss .modem_bss.*)
		. = ALIGN(4);
		__app_end_ = .;
	}
	/DISCARD/ : { *(.eh_frame*) *(.comment) *(.csky.attributes) }
	ASSERT(__app_end_ <= __codec_run_hi, "the app does not fit the codec window")
}
