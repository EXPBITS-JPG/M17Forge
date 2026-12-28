<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright (c) 2026 M17Forge contributors -->
# 406 MHz distress beacons

**Tools > 406 beacons** shows the Cospas-Sarsat beacons it hears direct: a ship's EPIRB, an aircraft's ELT, a person's
PLB. An app ([apps.md](apps.md)), **receive only**. 406.0-406.1 MHz is a distress band: nothing in M17Forge transmits
there, and tests use made signals, never a transmitter.

The satellites do the watching. This tool is for finding a beacon nearby and for reading one's self-test.

## On the screen

| Text | When |
|---|---|
| **DISTRESS**, in the transmit color | A normal message. The details ask the user to tell the rescue services |
| **Self-test** | The self-test's own synchronization, `0 1101 0000`. Satellites ignore it |
| **Test** | A protocol kept for tests |

Below, the kind and the country's number (as in an MMSI), and the distance when both positions are known. The details
add the identification, the 15 hexadecimal digits a beacon is registered by, the position and how many bursts came. The
line on top counts messages read / bursts that looked like one. The radio keeps the last 8 beacons.

## The signal

ITU-R M.633 and Cospas-Sarsat T.001, first generation. Second-generation beacons (T.018, spread spectrum) are not read.

| | |
|---|---|
| Channels | 406.025, 406.028, 406.031, 406.037, 406.040 MHz. The receiver stays on 406.031 |
| Burst | 160 ms of carrier, then 112 or 144 bits at 400 bit/s, about every 50 s |
| Modulation | Biphase-L, the phase 1.1 rad to either side |
| Bits 1-15, 16-24 | Ones; synchronization `0 0010 1111` |
| Bit 25, 26 | Long message; user protocol, or a location one |
| Bits 27-85, 86-106 | Country and identification; BCH (82,61) |
| Bits 107-132, 133-144 | Rest of the position; BCH (38,26), long messages only |

| Protocol | Identification shown |
|---|---|
| Standard and national location | MMSI, 24-bit aircraft address, or serial number; position to 4 s. Aircraft operator: its 24 bits as they are |
| ELT(DT) and RLS location | Hexadecimal identity only, no position |
| User: maritime, radio call sign, aviation | The call sign or registration. An MMSI has its last six digits only |
| User: serial | The serial number |

In the hexadecimal identity of a location protocol the position reads as none, so it is the same in every burst.

## The receiver

`core/beacon406`, from the decoder of Manuel, EA7JRS (WAVE-X+, GPL-3.0-or-later). The board gives its discriminator at
32,000 samples a second (`rx_wide_start`); a mean of four makes 8,000, 20 a bit. Summed, the samples are the carrier's
phase again. A bit is the first half's phase less the second's. The synchronization is looked for at the 20 places a bit
can start, either way up; up to three candidates are read at once, each keeping its timing on the bits' middles. When a
check fails, one or two of the five least sure bits are changed.

## Checked

`tests/host/beacon406Test.c`: messages of six protocols, and bursts through a modeled FM receiver.

| Carrier to noise in 25 kHz | Bursts read, of 40 |
|---|---|
| 12 dB | 40 |
| 10 dB | 38 |
| 8 dB | 31 |
| 6 dB | 6 |

Nothing came out of 32 s of noise. **Not tried on a radio, nor with a real beacon's self-test.**
