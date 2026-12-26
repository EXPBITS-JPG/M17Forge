<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright (c) 2026 M17Forge contributors -->

# The power-on PIN

`CONFIG_POWER_PIN` (core/settings/power_pin.c, core/ui/ui_pin.c): an optional PIN of 4 to 6 digits asked at power-on. For the user:
[keys and navigation](../user/05-keys-and-navigation.md#power-on-pin). Which radios have it:
[feature-matrix.md](../feature-matrix.md).

## 1. What waits for it

`power_pin_start` runs right after `settings_init`, before any task that asks `power_pin_locked`:

| Part | While locked |
| --- | --- |
| Radio core (`radio_task`) | set up, but its loop doesn't start: no reception is played, nothing is transmitted, no request is taken |
| Keys (`input_forward`) | PTT, tone burst and Monitor go nowhere |
| Host link (`hostlink_task`) | what arrives is read and dropped: debug link, CPS, fast codeplug protocol, hotspot, network |
| UI (`pin_gate` in ui.c) | only the PIN screen; `ui_app_init` runs once it is open |
| Housekeeping | runs: power switch, settings saves, the erase of section 3 |

## 2. What is stored

In `settings_t` ([settings-store.md](settings-store.md)), never in the codeplug, which a computer reads and replaces:

| Field | Bytes | Meaning |
| --- | --- | --- |
| `pin_salt` | 4 | 0: no PIN |
| `pin_hash` | 8 | the PIN's hash |
| `pin_code` | 8 | the recovery code's hash |
| `pin_check` | 4 | CRC-32 of the 20 bytes above, started from "M17F" |

Without the right `pin_check` there is no PIN. Firmwares from the same base keep their settings in the same region, with the same
magic and layout, and other fields after the common ones; an update from one of them keeps the record. v26.12.28 had no such check, so
those fields could be taken for a PIN nobody knew. A PIN set with v26.12.28 is dropped by a later version and has to be set again.

The hash is SHA-256 of the salt and the ASCII digits, then 255 more times of the salt and the result; its first 8 bytes are kept.

The recovery code has 8 digits, so it can't be taken for a PIN and one field takes both. It and the salt are SHA-256 of the
times of the key presses in microseconds, the time and the chip's unique ID. There is no master code: this source is public, and
so would be any formula, one from the date included.

The PIN is stored only on **OK** at the recovery code's screen. Three wrong ones are free; from the third on each costs 30 s. The
count starts over at power-on.

## 3. Without the PIN or the code

Holding Back and then OK posts one storage job: `storage_openfw_erase` (the 64 KB "EEPROM" image, which holds the keys and settings of
the codeplug, and the first 1 MB of the "flash" image), then the factory reset, which clears the PIN, and a restart. The PIN goes last, so
a power cut in the middle leaves the radio locked and the erase can be repeated. The ID database, the tools and the calibration stay.

## 4. Limits

- Another firmware, or a version of this one from before the PIN, doesn't ask for it, and the bootloader takes any.
- The codeplug isn't encrypted: whoever reads the memory chip has it. The hash slows trying every PIN on such a copy, no more.

## 5. Checked

Host tests: the store, another firmware's fields in its place, the erase with a power cut (`powerPinTest`), the screens (`uiFlowTest`, "PIN"). On one radio: set, asked at power-on, opened and turned
off, and the debug link unanswered while it was asked. The erase has not run on a radio.
