<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright (c) 2026 M17Forge contributors -->

# The Tools menu

Press **OK**, then **6**. This chapter says what each tool is for, and links to the page that explains it in full. Your
radio lists only the tools its image has, and dims those that need something it lacks:
the [radio reference](23-radios.md) and the [feature matrix](../feature-matrix.md) say which radio has which.

Most tools listen with the radio's one receiver. While one of those is open you don't hear your channel; **Back** brings
it back.

## Listen to something else

| Tool | What it is | What you need |
|---|---|---|
| **FM radio** | Broadcast stations, with their name and text (RDS) and 20 memories. [More](07-channels-zones-vfo.md#fm-radio) | A station in range |
| **SSB and CW** | Single sideband, the voice mode of amateur HF and long distance. It also writes Morse and RTTY as text. [More](18-listening-tools.md#ssb-and-cw) | An antenna for the band on 27, 28 and 50 MHz |
| **FT8** | The messages of amateur FT8 stations and how far away they are, with a log you can take to your computer. [More](18-listening-tools.md#ft8) | The clock right within a second |
| **SSTV** | Pictures sent as sound on an FM channel, by amateurs and at times by the space station on 145.800 MHz. [More](12-scan.md#sstv-pictures) | The channel or VFO on the frequency first |
| **TETRA** | Voice of TETRA networks and direct mode, receive only. [More](24-tetra.md) | The voice tables, added when you install |

## Receive data

| Tool | What it is | What you need |
|---|---|---|
| **Ships AIS** | Who the ships around you are, where they are and where they go. [More](18-listening-tools.md) | The sea in view |
| **Marine DSC** | The digital calls ships make on channel 70 before they talk. It is not a safety watch. [More](18-listening-tools.md) | The sea in view, and patience |
| **Aircraft ACARS** | Short text messages between airliners and the ground. [More](18-listening-tools.md) | Aircraft or an airport in view |
| **TETRAPOL** | The group calls of a TETRAPOL network, and the voice of those sent in clear. [More](18-listening-tools.md#tetrapol) | A network on 390-400 MHz in range |
| **406 beacons** | The distress beacons of ships, aircraft and people, and their self-tests. [More](18-listening-tools.md#406-beacons) | A beacon within a few kilometers |
| **Weather 433** | The readings of wireless thermometers and home weather stations nearby, yours and the neighbors'. [More](18-listening-tools.md) | Be within some tens of meters, and wait a few minutes |
| **LoRa APRS** | The amateur stations of the LoRa APRS network on 433.775 MHz. It also sends your position and messages. [More](18-listening-tools.md#lora-aprs) | A LoRa APRS gateway nearby; to send, a license and your callsign |
| **Pager** | A pager of DAPNET, the amateur paging network: messages for you, news and the time. [More](18-pager.md) | A DAPNET transmitter in range and your pager number |

A radio next to a computer or a charger hears much less: move it away, near a window or outdoors.

## Explore

| Tool | What it is |
|---|---|
| **Scan** | Goes through the channels of the zone, or the band in the VFO, and stops where somebody talks. [More](12-scan.md) |
| **DMR monitor** | What the DMR signal you hear says about itself: who calls whom, privacy type and key number, direct or repeater, slot, color code, signal and bit errors. The last call stays on screen. It does not decrypt anything. **Digital monitor**, its last row, lets in other color codes and slots. Not on every radio: see the [feature matrix](../feature-matrix.md) |
| **Panorama** | The spectrum and waterfall around your frequency, to see where the signals are. [More](12-scan.md#panorama) |
| **Satellite** | When each FM satellite passes and where to look; it corrects the frequency (Doppler) while you follow one. Load the satellites from the web site first. [More](18-satellite.md) |

## Position, repeaters and links

| Tool | What it is |
|---|---|
| **Position** | What the GPS knows: coordinates, altitude, speed, satellites and your grid locator. [More](13-aprs.md#gps-status) |
| **APRS** | Sends your position to other amateurs and shows theirs. [More](13-aprs.md) |
| **Roaming** | Changes by itself to the DMR repeater of your network that you hear best. [More](09-dmr.md#roaming) |
| **Hotspot** | The radio as the modem of a hotspot, connected to a computer. [More](14-hotspot.md) |
| **Single-freq repeater** | The radio repeats DMR on one frequency: it hears in one timeslot and repeats in the other. Experimental. [More](14-hotspot.md#standalone-sfr) |
| **USB network** | The USB connection as a network instead of a serial port. [More](15-usb-network.md) |
| **Zones/Chs Received** | The zone or channels another radio has sent you. It shows only while there is something to accept |

## Utilities

| Tool | What it is |
|---|---|
| **OOK remote** | A simple 433 MHz remote with a fixed code, for a lamp, a relay or a gate of yours. On radios with the clock it can send at a set time. [More](18-ook-remote.md) |
| **Clock** | The time of day in the top bar. FT8 and the remote's timers need it. Set it by hand; the GPS quick start page, an FM station with RDS or the pager network can set it too |
| **Diagnostics** | Raw readings to look for a fault. [More](20-troubleshooting.md#diagnostics) |

## Where to start

- **Nothing to prepare:** FM radio, Panorama and Weather 433.
- **By the sea or an airport:** Ships AIS and Aircraft ACARS, on a balcony with the radio's own antenna.
- **With a few minutes on the web site:** Satellite, after you load the satellites.
- **With an antenna for 10 or 6 meters:** SSB and CW, and FT8.
- **To keep what you received:** the site's **Tools > What your radio heard** page saves the SSTV pictures and the FT8
  log. [More](18-listening-tools.md#take-it-to-your-computer)
