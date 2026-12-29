<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright (c) 2026 M17Forge contributors -->
# TETRAPOL

**Tools > TETRAPOL** camps on a network's control channel, lists its group calls, goes to those sent in clear and plays
them. An app ([apps.md](apps.md)), **receive only**. A ciphered call is listed and never followed nor played: there is
no deciphering in it.

Checked on recordings of one UHF network and, with them, in an emulated radio. **Not tried on air yet.** VHF networks
use another interleaving and no precoding, and are not read.

| File | What |
|---|---|
| `core/tetrapol/tetrapol_fm.c` | Bits from a discriminator |
| `core/tetrapol/tetrapol_frame.c` | Frames: scrambling, interleaving, the code, the check |
| `core/tetrapol/tetrapol_dl.c` | Blocks joined into messages; the cell, its neighbors, the calls |
| `core/tetrapol/tetrapol_rx.c` | The receiver: which channel to be on |
| `core/tetrapol/tetrapol_voice.c` | The speech decoder |
| `apps/tetrapol.c` | The tool |

The layouts of frames and messages are tetrapol-kit's (GPL-2.0, no version named), written anew for this receiver.

## 1. The signal (PAS 0001-2, UHF)

| | |
|---|---|
| Modulation | GMSK, 8000 bit/s, channels 10 or 12.5 kHz apart |
| Frame | 160 bits, 20 ms: 8 of synchronization, 152 coded |
| Synchronization | Bits 1 to 7 are `1010011` as sent; bit 0 depends on the frame before |
| Scrambling | `s[k] = s[k-1] ^ s[k-7]`, 127 bits long, from the place the constant (SCR) gives; SCR 0: none |
| Code | Rate 1/2, K = 3 (5, 7), closed on itself: 26 bits, then 50 more in a data frame |
| Check | Data 5 bits, voice 3 |

The channel's differential coding and the frame's precoding nearly cancel, so the soft bits reach the decoder one to
one. The board's tap has its own inverse (`rx_wide_eq`), which goes into the receive filter; it may come upside down,
and the synchronization word wouldn't be found without it.

A channel at rest repeats one frame. Three things follow from it:

- The clock and the carrier's offset are taken from `0011` and `1100` only: a lone bit pulls the crossings beside it.
- Until the clock holds, the middle is half way between the highest and the lowest sample.
- A synchronization word found by chance inside the frame comes back in each one, so the scrambling is only taken from
  frames with few corrections.

The SCR is found from the signal, or given by the message that sends a call to its channel.

## 2. Messages (PAS 0001-3-2, 0001-3-3)

A data frame carries 64 bits and `fn`, its place in a message: `00` alone; `01 11` two; `01 10 11.. 10 01` more, the
last being the XOR of the others, which gives back one lost. The message is an HDLC frame. Long ones come in segments.

On a control channel the frames count 0 to 199. System information starts at 0 and 100 and gives the count. Frames 14,
39, 64... (access answers) and 98, 99 (paging) are no part of the messages around them.

| Code | Message | Used for |
|---|---|---|
| 0x90 | System information | The cell; without it a channel isn't taken for a control channel |
| 0x94 | Neighboring cells | Where to go when this one fades |
| 0x55 | Group activation | A call: group, channel, SCR, key reference |
| 0x0B 0x0C 0x57 0x58 | Back to control, release, group end, group idle | The end of a call |

A key reference with index 0 is a call in clear. On a call's channel each turn opens and closes with an HDLC frame of
command 0xA3 whose fifth byte is 0xF0 in clear and 0xA0 ciphered: seen in every turn of the recordings, not in the PAS.
Both have to say clear for a turn to be played.

A network's channels are 10 or 12.5 kHz apart (PAS 0001-2, which also allows 6.25; not done). No message is known to say
which, so the user chooses: it sets the frequencies of the search, the calls and the neighbors.

| Spacing | Channel N | From |
|---|---|---|
| 10 kHz | 368.645 MHz + N x 10 kHz | Measured in one network, recordings |
| 12.5 kHz | 358.4 MHz + N x 12.5 kHz | [brmlab](https://www.brmlab.cz/project/sdr/tetrapol/howto), for one network. No recording to check it with |

Another network may count from elsewhere: then calls are listed and nothing is heard on their channels.

## 3. What it does

| State | Leaves it |
|---|---|
| On the control channel | To a call in clear of a group wanted. After 5 s without a good frame, to the neighbors in turn |
| On a call | At its end, at a ciphered turn, 1.5 s without a frame, 8 s without speech. Then it waits before that same call (group, channel and SCR) again: 3 s, or 15 s after a ciphered turn. A new call on the channel has another SCR and is taken at once |
| Lost | No neighbor answered. The user searches |

The search goes over 390-400 MHz on the channels of the spacing chosen: 40 ms on an empty channel, 300 ms to find frames, 2.6 s for system
information. The control channel, the group and the spacing are kept (`CODEPLUG_KEY_TETRAPOL`).

## 4. Voice

RP-CELP: 120 bits (20 protected) to 160 samples at 8 kHz every 20 ms. Ten log area ratios, and three parts of 56, 48 and
56 samples with a pitch in thirds of a sample and evenly spaced pulses. A lost frame repeats the last one, fading out in
six.

**Tables.** What the decoder needs, and where it comes from:

| Table | From | In the repository |
|---|---|---|
| Long term gains, pulse gains, the filter for thirds of a sample | PAS 0001-7 V1.0.3, tables 6, 8 and 5 | No |
| Levels of the log area ratios | jmbe's estimates: PAS 0001-7 omits them | Yes |
| Which bit is which | jmbe: PAS 0001-7 omits it | Yes |

The first three are the TETRAPOL Forum's, whose document allows no copy without written permission. So, as with TETRA's
([tetra.md](tetra.md#voice)), the repository and the published images have an empty room for them
(`tetrapol_tables_room`, 116 bytes of the firmware, which the app reads), and the user fills it on their own computer:

```sh
tools/tetrapol_tables.py 17080916172323088_7v103.pdf --image rfoundry.bin -o rfoundry_filled.bin
```

The web flasher does the same in the browser (`site/static/js/flasher/tetrapoltables.js`) with a step before the install
one, and keeps the tables for the next update. Both know the document by its SHA-256. Without the tables the tool lists
the calls and says "No sound: no tables". The apps' check of the firmware counts a filled room as empty, so the same apps
file goes with both. A filled image is for your own radio.

[jmbe](https://github.com/DSheirer/jmbe) (Dennis Sheirer, GPL-3.0-or-later) fitted the levels to recorded speech and to
test tones, so a voice comes out a little sharper than it was. The filter's bandwidth is widened a little (1.001 x
1.05^i) against ringing, and a repeated frame's pitch gain is held to 0.9.

## 5. Checks

| Check | Result |
|---|---|
| `tests/host/tetrapolTest.c` | A made-up transmitter, network and speech tables |
| Recorded channels | 99.8 % of the frames or more |
| Recorded, noise added, no channel filter | Voice frames good: 96 % at 14 dB of Eb/N0, 88 % at 12 dB |
| The speech decoder, the same tables in both, against another one | 57 dB below the speech, over 19 s |
| The document's tables, `tools/tetrapol_tables.py` and the browser's code | The same 116 bytes (`RFOUNDRY_PAS_PDF=<pdf> node --test site/tests/tetrapoltables.test.mjs`) |
| Emulated radio, both RF set-ups | A call followed and played at 32 % of the CPU |
