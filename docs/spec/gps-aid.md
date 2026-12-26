<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright (c) 2026 M17Forge contributors -->
# Help for the GPS's first position

`CONFIG_GPS_LAST` and `CONFIG_GPS_AID` (`core/position/position.c`, `core/position/gps_aid.c`). A GPS module that is
switched on without anything kept needs each satellite's orbit, which the satellite sends in 18 s of every 30 s, and
only a signal of some 30 dB-Hz carries it. Given the orbits, the time and roughly where it is, the module only has to
measure distances.

## 1. The last position

The board GPS's last position, with its UTC and date, is a blob of the settings ring
([settings-store.md](settings-store.md) 2.2): page 13, version 1, latitude, longitude, altitude, date and UTC, each 32
bits little endian. It is saved at the first position after power-on, when it moved by some 500 m (at most every 10
minutes) and at power off.

`position_place` (how far a ship or an APRS station is) and the satellite predictions use it when there is no other
position. `position_fix`, `position_report` and `position_now`, which feed everything the radio sends, never do.
Tools > Position shows it, with its date, until the GPS has a new one, and how many satellites are strong enough for a
first position.

## 2. The orbits

| Part | Where |
|---|---|
| Sources | At BKG, of the International GNSS Service: the merged broadcast ephemerides (RINEX 3, renewed every 15 minutes) and the ultra-rapid orbits (SP3, four times a day), whose second day is a prediction |
| `site/gps_ephemeris.py` | the healthy set of each GPS satellite nearest to now, then one every 3 hours fitted to the predicted orbit (15 numbers, by least squares over 4 hours of it; its clock by a line), into `data/gps-eph.bin` of the site, four times a day (`.github/workflows/gps-eph.yml`) |
| `site/static/js/gps-radio.js` | the page Tools > GPS quick start: position, orbits, time and time zone into the radio |
| `DL_CMD_GPS` | [debuglink.md](debuglink.md) 3.31 |
| `hal_flash_map_t.aid_addr` | the radio's copy: a header (magic `GPA1`, length, CRC-32, UTC, minutes local time is ahead, CRC-32 of the header) written last, the sets from byte 256 |

A set is the 72-byte payload of the module's own MSG-GPSEPH message: the numbers the satellite sends, in the
satellite's scales. It holds for 2 h 15 min either side of its reference time. There may be several sets of a
satellite: the nearest one is used.

## 3. Giving them to the module

1.5 s after the module is powered, or when new orbits come, from storage jobs so that nothing waits for its 9600 baud:

1. AID-INI (0x0B 0x01): the last position, good to 5 km, and the time, good to 2 s.
2. MSG-GPSEPH (0x08 0x07) for each satellite with a set that holds.
3. AID-INI again, with the time as it is then.

The time is the radio's clock ([clock.md](clock.md)), taken as UTC with the time zone that came with the orbits. A
clock that is not set, is earlier than the orbits or over 27 hours later is not used, and neither are the orbits: the
module gets the position alone.

A CASIC message is `BA CE`, the payload's length (16 bits), class, id, the payload and the 32-bit sum of the words from
the length on, little endian.

## 4. Measured

Sets fitted to the prediction of 25 December 2026, 12 UTC, against what the 32 satellites sent on the 26th, 14 to 22
hours into it: the orbit off by 2 m in the median and 5 m at worst, the clock by 0.3 m and 1.4 m.

An ATGM336H (firmware URANUS5 V5.3.0.0), indoors, 26 December 2026: no satellite known before; 3 s after the
orbits, 11 satellites in view with their elevation and azimuth, the 10 GPS ones as computed from the same RINEX file
apart. The time to the first position outdoors, with and without help, has not been measured.
