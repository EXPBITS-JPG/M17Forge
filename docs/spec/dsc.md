<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright (c) 2026 M17Forge contributors -->
# Marine digital selective calling

**Tools > Marine DSC** lists the calls ships and coast stations send on VHF channel 70, 156.525 MHz (ITU-R M.493). An
app ([apps.md](apps.md)), receive only. **It is not a safety watch**: it hears only while its screen is open.

The decoder (`core/dsc`) takes the FM discriminator at 32000 samples a second. 1200 bit/s, tones of 1300 and 2100 Hz,
each measured over about a bit. A symbol is 10 bits: 7 of information, the lowest first, then how many of them are
0. Every symbol is sent twice, five places apart: the second replaces a bad first. The last symbol is the
exclusive or of the rest, and a message that fails it is not shown.

| Shown | From |
|---|---|
| Kind | Distress and its nature, relay, urgency, safety, test, routine |
| Who | The caller's MMSI and the called one, or all ships or an area |
| Channel | The one proposed to talk on |
| Position | In distress calls and their relays, when the ship knew it |

**OK** opens a call, **Up** and **Down** choose it.

Not checked on air: on 26 December 2026 one phasing was heard and no whole call. The test signals decode.
