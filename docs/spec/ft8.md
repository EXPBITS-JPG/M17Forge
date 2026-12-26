<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright (c) 2026 M17Forge contributors -->
# FT8 receive

**Tools > FT8** reads the messages of every 15 second slot. An app ([apps.md](apps.md)), receive only (`core/ft8`). The
search and the bits' likelihoods follow [ft8_lib](https://github.com/kgoba/ft8_lib) (MIT), whose parity checks and
description of the message formats this uses.

## 1. The signal

79 symbols of 160 ms, one of 8 tones 6.25 Hz apart, 12.64 s in all from half a second into the slot. 21 of the symbols
are three times the same 7 tones, to find it by. The other 58 carry 174 bits: 77 of message, 14 of CRC, 83 of parity.

## 2. The receiver

What the memory left beside the code holds decides it: some 73 KB. The spectra of a slot alone would take 160.

| Step | How |
|---|---|
| Tuning | The radio 6 kHz below the dial, its raw output at 32000 samples a second as in [ssb.md](ssb.md) |
| Down | 1500 Hz of the sound mixed to zero, a 160-tap low pass, 3200 pairs a second: the sound from 200 to 2800 Hz |
| Kept | 3 bits for each half of a pair, against the mean size: 17.6 s in 42 KB |
| Spectra | 50 tones at a time, 10 times over the band. A 24-tap filter takes them out at 800 a second, by tables of the 8 values a sample can have; 256 points, two symbols long, every half symbol and half tone |
| Search | The three groups of 7 tones against their neighbors: the best 20 of each strip |
| Bits | The strongest tone with the bit at 1 against the strongest with it at 0. Min-sum over the parity checks, 25 rounds at most, then the CRC |

All in whole numbers: the processors have no floating point unit.

The slot is read when the clock says it is over: the GPS's time where there is one, else the radio's clock. A message may begin from 0.8 s before its time to 1.6 s after.
What is heard then corrects the clock within the app: half of the middle message's error a slot.

Calls sent as a hash are shown when the whole call was heard before, among the last 32; else `<...>`.

Texts read: standard messages, free text and calls that are not standard. Contest exchanges and telemetry are not.

## 3. The log

Each station once a day and band, in the data flash ([apps.md](apps.md) 4): the time, the frequency, the call, the report
and the locator, added later if it was not in the first message. Room for 2048; from there on the oldest 128 go at a time.
Free text and calls sent as a hash not heard before are left out. **#** opens it: the newest first, or with **#** again the
48 farthest.

A tool left open counts as use for the automatic power off, so the radio can be left listening.

## 4. Checked

- Host test: six messages at once, each in place, with its time and its report within 4 dB; at -17 dB in 2500 Hz, 10
  of 10; noise alone, none.
- 131 recordings of busy bands that come with ft8_lib, messages read:

| Receiver | Messages |
|---|---|
| ft8_lib | 970 |
| This one with 10 bits kept and a message allowed to begin 1.3 s earlier and as much later | 1019 |
| With 10 bits | 908 |
| As it is, 3 bits | 641 |

So the 3 bits cost some 30 % where strong stations cover weak ones, and little on a quiet band.
- On the radio on 26 December 2026: two messages made in the radio itself, both read with the right text and in the
  log. A slot takes 3.8 s to read. No station heard on air yet: no antenna for 28 or 50 MHz at hand.
