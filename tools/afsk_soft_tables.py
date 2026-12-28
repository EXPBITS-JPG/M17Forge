#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Manuel - EA7JRS (the filters: WAVE-X+ afsk12_tab.h)
# Copyright (c) 2026 The M17Forge Authors (at 8 kHz)
"""afsk_soft_tables: the filters of core/aprs/afsk_soft.c, printed as core/aprs/afsk_soft_tab.h

    python3 tools/afsk_soft_tables.py > core/aprs/afsk_soft_tab.h
"""
import math

FS, BAUD = 8000, 1200
BAND, LOW = 55, 17                    # taps
LO_HZ, HI_HZ = 1014.0, 2386.0         # the band pass
ROLL_OFF = 0.2                        # of the root raised cosine low pass


def band():
    """The band pass, a plain windowless cut. Its middle is where both tones come through at gain 2 (Q14)"""
    m, out = BAND // 2, []
    for i in range(BAND):
        t = i - m
        out.append(2 * (HI_HZ - LO_HZ) / FS if t == 0 else
                   (math.sin(2 * math.pi * HI_HZ * t / FS) - math.sin(2 * math.pi * LO_HZ * t / FS)) / (math.pi * t))
    return [round(16384 * v) for v in out]


def rrc(t, b):
    if abs(t) < 1e-9:
        return 1 - b + 4 * b / math.pi
    if abs(abs(4 * b * t) - 1) < 1e-9:
        return b / math.sqrt(2) * ((1 + 2 / math.pi) * math.sin(math.pi / (4 * b)) +
                                   (1 - 2 / math.pi) * math.cos(math.pi / (4 * b)))
    return ((math.sin(math.pi * t * (1 - b)) + 4 * b * t * math.cos(math.pi * t * (1 + b))) /
            (math.pi * t * (1 - (4 * b * t) ** 2)))


def low():
    """The low pass after the mixers: a root raised cosine, sum 1 (Q15)"""
    h = [rrc((i - LOW // 2) * BAUD / FS, ROLL_OFF) for i in range(LOW)]
    return [round(32768 * v / sum(h)) for v in h]


def tone(hz, f):
    """40 samples hold 6 cycles of 1200 Hz and 11 of 2200 Hz (Q14)"""
    return [round(16384 * f(2 * math.pi * hz * i / FS)) for i in range(40)]


def table(name, size, values, note):
    print(f"// {note}\nstatic const int16_t {name}[{size}] = {{")
    for i in range(0, len(values), 12):
        print("\t" + ", ".join(str(v) for v in values[i:i + 12]) + ",")
    print("};")


print("// SPDX-License-Identifier: GPL-3.0-or-later")
print("// Copyright (c) 2026 Manuel - EA7JRS (the filters: WAVE-X+ afsk12_tab.h)")
print("// Copyright (c) 2026 The M17Forge Authors (at 8 kHz)")
print("// Made by tools/afsk_soft_tables.py: don't edit")
print("#ifndef RFOUNDRY_AFSK_SOFT_TAB_H\n#define RFOUNDRY_AFSK_SOFT_TAB_H\n\n#include <stdint.h>\n#include \"aprs/afsk.h\"\n")
table("band_pass", "AFSK_SOFT_BAND", band(), "Band pass, 1014 to 2386 Hz (Q14)")
table("low_pass", "AFSK_SOFT_LOW", low(), "Low pass after the mixers, root raised cosine of 0.2 (Q15)")
print("// The two tones over 40 samples (Q14)")
for n, hz, f, note in (("mark_cos", 1200, math.cos, "1200 Hz"), ("mark_sin", 1200, math.sin, "1200 Hz, a quarter turn on"),
                       ("space_cos", 2200, math.cos, "2200 Hz"), ("space_sin", 2200, math.sin, "2200 Hz, a quarter turn on")):
    table(n, "40", tone(hz, f), note)
print("\n#endif")
