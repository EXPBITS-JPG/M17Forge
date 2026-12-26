<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright (c) 2026 M17Forge contributors -->
# 433 MHz weather sensors

**Tools > Weather 433** shows the readings of the weather sensors around: temperature, humidity, wind, rain. An app
([apps.md](apps.md)), receive only. The decoder (`core/weather`, GPL-3.0-or-later) follows the formats that
[rtl_433](https://github.com/merbanan/rtl_433) (GPL-2.0-or-later) documents.

## 1. Receiving

The sensors key a carrier on and off, which FM reception does not hear as such. The board gives the receiver's raw
output (`rx_wide_tap(HAL_WIDE_IF)`), 32000 samples a second, where a carrier is a tone at its distance from the
frequency tuned. Six filters, 2 to 12 kHz in steps of 2, each measure their own pulses and decode by themselves.

The sensors are not exact, so the radio changes its frequency every 62 s: 433.9125, 433.9375 and 433.8875 MHz. **OK**
holds one. A carrier exactly on the frequency tuned gives no tone, hence not 433.920.

The gain matters: at the most, a strong sensor saturates the output and its pulses run together. A board's level loop
holds it in the straight part.

## 2. Sensors

Nexus, Vocoo, TS-808, Rubicson, Prologue, inFactory, Kedsum, Auriol, GT-WT-02, Alecto, TX141, TX141W, Bresser (3CH),
GT-WT-03, WH2, WH1080, Oregon Scientific (2.1 and 3).

A reading must pass its format's check. Formats without a strong one must also come twice alike. The screen keeps 12
stations, and the one silent the longest makes room.

## 3. Checked

On air on 26 December 2026: a TX141 at 15.7 C and 65 %, repeatedly. The other formats only on test signals
made from their descriptions.
