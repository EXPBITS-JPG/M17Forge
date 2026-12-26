<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright (c) 2026 M17Forge contributors -->
# Single sideband and Morse receive

**Tools > SSB and CW** receives USB, LSB, CW and RTTY: the voice or the tones in the speaker, Morse and RTTY also as text. An app
([apps.md](apps.md)), receive only. The radio's chips have no sideband mode: the receiver is software (`core/ssb`).

## 1. The receiver

The board gives the receiver's raw output (`rx_wide_tap(HAL_WIDE_IF)`), 32000 samples a second, where a signal is at its
distance from the frequency tuned. The radio is tuned about 6 kHz below the dial.

| Step | How |
|---|---|
| Tuning | A software oscillator, from 4.5 to 8.5 kHz over the frequency tuned. Beyond, the radio is tuned again, to a whole kHz |
| Sideband | Weaver's receiver: the middle of the voice, 1500 Hz from the carrier, mixed to zero, down to 8 kHz, both halves through one 96-tap low pass of 1300 Hz, and back up |
| CW | The same with the carrier in the middle, 180 Hz to each side, heard at 700 Hz |
| RTTY | The same with the middle of the two tones, 210 Hz to each side, heard at 1000 Hz. The dial is on the upper tone, mark |
| Gain | The peaks at one level: up in 1 ms, held 0.3 s, down in some 0.25 s. The board's level loop holds the chip's own gain where it is straight |
| Sound | A ring of 128 ms to the audio stream, with the keys' beeps mixed in |

In the host test the other sideband is over 40 dB down.

One branch of the signal does not tell above from below: what is as far under the frequency tuned as the dial is over it
is heard too, upside down. That is some 12 kHz under the dial.

## 2. Morse to text

The size of the carrier in the CW filter, every 2 ms. On is over the middle between the noise's mean and the carrier's
top, when the top is 2.2 times the mean at least. The dot's length comes from the last 8 marks. In the host test: 8 to
40 words a minute, noise alone writes some letters a minute. The first word may be lost while the speed is found.

## 3. RTTY to text

The amateurs' teletype: 45.45 baud, two tones 170 Hz apart, ITA2's five bits, 1 or 1.5 stop bits (`core/ssb/rtty.c`).

| Step | How |
|---|---|
| Tones | Each one's size over a bit, 2000 times a second, at seven tunings 20 Hz apart; the loudest is read. The screen shows it: `+20 Hz` is above the dial |
| Decision | The larger one, each by its own recent size: one tone may fade alone |
| Characters | From each start bit, by its own clock. Two receivers, one upside down for a sender with the tones the other way round: it writes when its stop bits are 4 better |
| Trust | Text comes out after 4 good characters, and those with it. A tone must hold 45 % of the signal |
| Space | Back to letters, so a shift lost spoils one word |

In the host test: tuned up to 50 Hz off, either way up; 10 of 10 messages at +8 dB in the filter; noise alone wrote 12
characters in a minute. Upside down, the first words may be lost. Not heard on air yet. The idea of RTTY in a handheld is
from Sarah Rose's Mayhem port; the decoder is another one, as hers is for the tones on FM.

## 4. Checked

On air on 26 December 2026, indoors: a carrier on 110.500 MHz, heard at 1004, 1504 and 2002 Hz with the dial 1.0, 1.5
and 2.0 kHz under it in USB, at 996 Hz from 1 kHz over it in LSB, at 701 Hz in CW. 24 % of the processor and no hole in the
sound. No voice and no Morse heard on air yet.

## 5. Keys

| Key | |
|---|---|
| Up, Down, knob | Tune by the step |
| **OK** | The step: 10, 100, 1000 or 5000 Hz |
| **#** | USB, LSB, CW, RTTY |
| Digits | A frequency, three digits of MHz first: 027555 is 27.555. **OK** ends it |
| Hold **OK** | The memories |

In the memories the first row saves the frequency and mode on the dial, 16 at most. The user's follow, then the usual ones,
which are part of the app: 27.555, 28.360, 28.500, 50.110, 50.150, 144.300 and 432.200 in USB; 28.085 in RTTY; 28.060, 50.090, 144.050 and
432.050 in CW, and the beacons of 28.200. **OK** tunes one, **#** deletes one of the user's. They are kept in the codeplug's
settings area (key 0x1E60, [codeplug-settings.md](codeplug-settings.md)), so an update keeps them.

It starts on the frequency of the channel or VFO, in LSB under 10 MHz and USB over it.
