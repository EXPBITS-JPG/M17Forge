<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright (c) 2026 M17Forge contributors -->
# Single sideband and Morse receive

**Tools > SSB and CW** receives USB, LSB and CW: the voice or the tone in the speaker, and Morse also as text. An app
([apps.md](apps.md)), receive only. The radio's chips have no sideband mode: the receiver is software (`core/ssb`).

## 1. The receiver

The board gives the receiver's raw output (`rx_wide_tap(HAL_WIDE_IF)`), 32000 samples a second, where a signal is at its
distance from the frequency tuned. The radio is tuned about 6 kHz below the dial.

| Step | How |
|---|---|
| Tuning | A software oscillator, from 4.5 to 8.5 kHz over the frequency tuned. Beyond, the radio is tuned again, to a whole kHz |
| Sideband | Weaver's receiver: the middle of the voice, 1500 Hz from the carrier, mixed to zero, down to 8 kHz, both halves through one 96-tap low pass of 1300 Hz, and back up |
| CW | The same with the carrier in the middle, 180 Hz to each side, heard at 700 Hz |
| Gain | The peaks at one level: up in 1 ms, held 0.3 s, down in some 0.25 s. The board's level loop holds the chip's own gain where it is straight |
| Sound | A ring of 128 ms to the audio stream, with the keys' beeps mixed in |

In the host test the other sideband is over 40 dB down.

One branch of the signal does not tell above from below: what is as far under the frequency tuned as the dial is over it
is heard too, upside down. That is some 12 kHz under the dial.

## 2. Morse to text

The size of the carrier in the CW filter, every 2 ms. On is over the middle between the noise's mean and the carrier's
top, when the top is 2.2 times the mean at least. The dot's length comes from the last 8 marks. In the host test: 8 to
40 words a minute, noise alone writes some letters a minute. The first word may be lost while the speed is found.

## 3. Checked

On air on 26 December 2026, indoors: a carrier on 110.500 MHz, heard at 1004, 1504 and 2002 Hz with the dial 1.0, 1.5
and 2.0 kHz under it in USB, at 996 Hz from 1 kHz over it in LSB, at 701 Hz in CW. 24 % of the processor and no hole in the
sound. No voice and no Morse heard on air yet.

## 4. Keys

| Key | |
|---|---|
| Up, Down, knob | Tune by the step |
| **OK** | The step: 10, 100, 1000 or 5000 Hz |
| **#** | USB, LSB, CW |
| Digits | A frequency, three digits of MHz first: 027555 is 27.555. **OK** ends it |
| Hold **OK** | The memories |

In the memories the first row saves the frequency and mode on the dial, 16 at most. The user's follow, then the usual ones,
which are part of the app: 27.555, 28.360, 28.500, 50.110, 50.150, 144.300 and 432.200 in USB; 28.060, 50.090, 144.050 and
432.050 in CW, and the beacons of 28.200. **OK** tunes one, **#** deletes one of the user's. They are kept in the codeplug's
settings area (key 0x1E60, [codeplug-settings.md](codeplug-settings.md)), so an update keeps them.

It starts on the frequency of the channel or VFO, in LSB under 10 MHz and USB over it.
