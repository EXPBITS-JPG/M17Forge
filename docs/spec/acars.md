<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright (c) 2026 M17Forge contributors -->
# ACARS

**Tools > Aircraft ACARS** shows the text messages airliners and the ground exchange on the air band (ARINC 618): the
aircraft, its flight, the label and the text. An app ([apps.md](apps.md)), receive only.

| Channel | Used in |
|---|---|
| 131.725, 131.525, 131.825 MHz | Europe |
| 131.550, 131.450, 130.025, 136.900 MHz | Elsewhere |

**#** changes the channel in that order. **OK** opens a message, and there **#** turns its pages. The radio keeps 16.

## The receiver

The board gives the envelope of the AM carrier (`rx_wide_tap(HAL_WIDE_AM)`), 32000 samples a second, with its gain held
where it is straight. The message is 2400 bit/s MSK on 1800 Hz. The decoder (`core/acars`) mixes it with its own
1800 Hz, follows the phase through the message, and locks on SYN SYN SOH. Characters carry odd parity, and the block a
16-bit check. Up to two characters whose parity is wrong are repaired, when one wrong bit in each explains the check
(`fixed` counts them).

## Checked

On air on 26 December 2026: three messages of one aircraft on 131.725 MHz.
