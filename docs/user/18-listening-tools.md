<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright (c) 2026 M17Forge contributors -->

# Ships, aircraft and weather sensors

On radios that keep tools in their data flash (`CONFIG_APPS`, [radios](23-radios.md)), the **Tools** menu has
screens that receive data and show it as text, and a receiver of single sideband. None of them transmits.

| Tool | What it hears | What you need |
|---|---|---|
| **Weather 433** | Home weather sensors around 433.92 MHz | Be within some tens of meters. Most send once a minute |
| **Ships AIS** | Ships' positions, 161.975 and 162.025 MHz | The sea in view |
| **Marine DSC** | Ships' calls on channel 70, 156.525 MHz | The sea in view. Calls are few |
| **Aircraft ACARS** | Airliners' text messages, 131 MHz | Aircraft or an airport in view |

While one is open **DMR voice does not sound**, and the radio does not hear your channel. PTT still transmits, on your
channel. **Back** closes the tool and everything returns.

| Key | Weather 433 | Ships AIS | Marine DSC | Aircraft ACARS |
|---|---|---|---|---|
| Up / Down, knob | Move the list | Choose a ship | Choose a call | Choose a message |
| **OK** | Frequency: automatic or a fixed one | Details | Details | The text |
| **#** | | Channel: both, A or B. In the details, the ship's place as a code for your phone's camera | | Channel. In the text, the next page |

Ships are in order of distance when the radio knows where it is ([Position](17-settings.md#position)).

**Marine DSC is not a safety watch.** Don't rely on it for distress calls.

## SSB and CW

**Tools > SSB and CW** plays single sideband voice and Morse, and writes Morse and RTTY as text. It opens on the
frequency of your channel or VFO.

| Key | Action |
|---|---|
| Up / Down, knob | Tune |
| **OK** | The step: 10 Hz, 100 Hz, 1 kHz or 5 kHz |
| **#** | USB, LSB, CW or RTTY |
| 0-9 | Type a frequency, three digits of MHz first: 027555 is 27.555, 1443 is 144.300. **OK** ends it |
| Hold **OK** | The memories |

**Memories.** The first row saves the frequency you are on, up to 16. Yours follow, then the usual calling
frequencies of CB, 10 m, 6 m, 2 m and 70 cm. **OK** tunes one, **#** deletes one of yours. They stay after an update.

Tune until the voice sounds natural. In CW, a station on the frequency sounds at 700 Hz. The radio's antenna is made for
VHF and UHF: on 27, 28 and 50 MHz it hears little without one for the band.

**RTTY** is the amateur one: 45 baud, 170 Hz of shift. Type the frequency the station gives, its upper tone, or open the
memory 28.085 RTTY. The line over the text shows how far off the station is: tune until it reads near 0 Hz. The tool
follows a station up to about 50 Hz to either side, and one sent upside down too.

## FT8

**Tools > FT8** shows the messages of amateur FT8 stations, every 15 seconds: the report in dB, the text, and at the
right the kilometers to the station when its message carries a locator and the radio knows its own place. Calls to
everyone (CQ) are in another color.

**The clock must be right within a second.** The tool takes the time from the GPS when it has a fix. The web
installer's GPS quick start and an FM station with RDS set the clock too. By hand, in **Tools > Clock**, type the next
minute and press **OK** as it begins. Once two stations are heard, the tool corrects what is left.

| Key | Action |
|---|---|
| Up / Down, knob | Move the list |
| **#** | The log. **#** again: the farthest first |
| **OK** | The band: 28.074, 50.313, 50.323, 144.174, 432.174, 18.100, 21.074 or 24.915 MHz |

FT8 is busiest on 28 and 50 MHz, where the radio needs an antenna for the band.

**The log** keeps each station once a day and band, some 2000 of them, also with the radio switched off. Leave the radio
listening and look later at how far it heard: it does not switch itself off while the tool is open.

## Take it to your computer

SSTV keeps its last 12 pictures and FT8 its log. The site's **Tools > What your radio heard** page reads both over the
cable. It saves the pictures as PNG and the log as ADIF or CSV, makes an image of your farthest stations to share, and
can empty the radio.

## The tool doesn't open

The tools belong to one firmware version. The web installer loads them after the firmware. If the radio says
**Tool of another version** or **Install the tools again**, run the web installer's update again.

A radio next to a computer or a charger hears much less: move it away, near a window or outdoors.
