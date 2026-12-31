<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The RadioFoundry Authors -->

# NXDN Type-C codeplug

Channel kind and system type 15 use the [channel-mode records](channel-modes.md).
The editor writes listen-only systems, and new channels default to receive
only. Firmware builds the experimental receiver with `CONFIG_NXDN_TRUNK_C=y`
and parks kind 15 in builds without it.

## System block

Offsets are relative to the type block. Multibyte fields are little endian.
The identity is the first four octets.

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | Location category, 0 Global, 1 Local, 2 Regional |
| 1 | 3 | System Code, with unused high bits zero |

TS 1-A §6.5.2 defines the following ranges.

| Category | System Code | Site Code | Site Code width |
|---|---|---|---|
| Global | 1–1022 | 1–4094 | 12 bits |
| Local | 1–131070 | 1–30 | 5 bits |
| Regional | 1–16382 | 1–254 | 8 bits |

The 24-bit on-air Location ID combines the category in bits 23–22,
the System Code immediately below it and the Site Code in the low bits.
The site's RAN is the Site Code modulo 64. The system header carries the
name and optional Unit ID. For an individual call, the receiver matches the
destination against the first valid ID in order: the channel ID, the system
Unit ID, the radio-wide NXDN mode ID, then the radio ID. If all are unset or
outside the NXDN unit ID range, the receiver skips individual grants.
There is no Type-C secret record in this format.

## Site and channel entries

A class 1 site uses the entry header's group (0–254) as a codeplug-local
index. The site body's Site Code is the over-the-air identifier.

| Offset | Size | Site body field |
|---|---|---|
| 0 | 2 | Site Code |
| 2 | 1 | Bit 0 selects 9,600 bit/s when set and 4,800 bit/s when clear. Bit 1 selects Direct Frequency Assignment when set and numbered assignments when clear. Bits 2–7 are reserved. |
| 3 | 4 | Channel plan, optional: the frequency in Hz the numbering starts from (channel 0). 0 = no plan. |
| 7 | 2 | Channel plan: Hz between consecutive channel numbers |

A 3-byte body has no plan. With one, a channel's downlink is plan frequency +
number × step, for every number the class 0 entries give no downlink for;
an entry's own downlink goes first. A control candidate may then hold only
its number, with a downlink of 0. The plan is M17Forge's addition.

Class 0 entries use the generic channel body (channel number, downlink in
Hz, optional uplink in Hz) and name the site by its group index. Set the
header's control bit on each control-channel candidate, in acquisition
order. A zero channel number leaves a control-channel candidate's number
unspecified. For numbered traffic assignments, store the on-air channel
number (1–1023) and its downlink. For Direct Frequency Assignment the
control-channel downlinks still seed acquisition and the traffic grant
provides the traffic frequency.

## Channel tag

The tag references a type 15 system. Its first parameter byte uses bit 0
to follow all groups. With the bit clear, the channel supplies its group
contact and receive-group list. Calls addressed to all groups are eligible
in either setting. Bit 1 also follows individual calls between other units;
clear, only those to the radio's own unit ID are. A wanted group's grant goes
first. The remaining bits are reserved.
The channel's base record uses the normal safe stand-in for a trunked mode.

## Experimental receiver

Selecting a stored channel hunts its system's control candidates in entry
order. The receiver checks the decoded Location ID and RAN against the
selected site and resolves a numbered grant only against that site's channel
map. A candidate is left after two seconds without its SITE_INFO (five while
good frames of its RAN come in). Once the site is known any good frame of its
RAN keeps it, and it is left after six seconds without one. It returns to the
control channel on a matching DISC or after two seconds without matching call
signaling, and takes the next grant at once. Sites the control channel announces
as adjacent (ADJ_SITE_INFO) are kept until power-off and hunted after the
stored candidates, on the downlink the announcing site's channel table or
plan gives their control channel's number. The `nxdn_trunk` debug view reports the
current control and traffic frequencies, the selected destination, and the
follow and return counts. The experiment supports half-rate voice on
numbered sites. Direct Frequency Assignment sites can be stored for future
use. The receiver blocks PTT and sends no subscriber signaling.
