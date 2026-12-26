# Air conditioner models

`core/ir_ac.c` (built with `CONFIG_XZG_IR_CLIMATE`) turns a state (mode, temperature, fan, swing) into the frame of an air conditioner and back.
Every model is one row of a table: where the fields are, which codes they have, which checksum. API: `core/ir_ac.h`, use over MQTT and HTTP: [IR_INTERFACES.md](IR_INTERFACES.md).

| Model | Protocol | Modes | Temperature, C | Fan | Swing | Checked with |
|---|---|---|---|---|---|---|
| `Coolix` | `Coolix` | all | 17-30 | auto low medium high | - | capture |
| `Midea` | `Midea` | all | 17-30 | auto low medium high | - | capture |
| `Gree` | `Gree` | all | 16-30 | auto low medium high | v h both | capture |
| `Kelvinator` | `GreeYap1f` | all | 16-30 | auto low medium_low medium medium_high high | v h both | beta |
| `Daikin` | `DaikinAc` | all | 10-32, half | auto quiet low medium_low medium medium_high high | v h both | capture |
| `DaikinArc` | `DaikinArc` | all | 18-32 | auto quiet low medium_low medium medium_high high | v h both | capture |
| `Daikin152` | `Daikin152` | all | 18-32 | auto quiet low medium_low medium medium_high high | v | capture |
| `Daikin216` | `Daikin216` | all | 10-32 | auto quiet low medium_low medium medium_high high | v h both | capture |
| `Daikin312` | `Daikin312` | all | 18-32, half | auto quiet low medium_low medium medium_high high | v h both | capture |
| `Mitsubishi` | `Mitsubishi` | all | 16-31, half | auto quiet low medium medium_high high | v h both | capture |
| `Mitsubishi136` | `Mitsubishi136` | all | 17-30 | quiet low medium high | v | capture |
| `Mitsubishi112` | `Mitsubishi112` | no fan_only | 16-31 | quiet low medium high | v h both | capture |
| `MitsubishiHeavy152` | `MitsubishiHeavy152` | all | 17-31 | auto quiet low medium medium_high high turbo | v h both | capture |
| `MitsubishiHeavy88` | `MitsubishiHeavy88` | all | 17-31 | auto quiet low medium high turbo | v h both | beta |
| `Fujitsu` | `FujitsuAc` | all | 16-30 | auto quiet low medium high | v h both | capture |
| `FujitsuArrew4e` | `FujitsuAc` | all | 16-30, half | auto quiet low medium high | v h both | capture |
| `FujitsuArdb1` | `FujitsuAc` | all | 16-30 | auto quiet low medium high | v | capture |
| `Toshiba` | `Toshiba` | all | 17-30 | auto low medium_low medium medium_high high | - | capture |
| `Panasonic` | `PanasonicAc` | all | 16-30 | auto low medium_low medium medium_high high | v | capture |
| `HitachiAc424` | `HitachiAc424` | no auto | 16-32 | auto quiet low medium high turbo | - | capture |
| `HitachiAc344` | `HitachiAc` | no auto | 16-32 | auto quiet low medium high turbo | v h both | capture |
| `Hitachi` | `HitachiAc` | all | 16-32 | auto low medium high | v h both | capture |
| `Samsung` | `SamsungAc21` | all | 16-30 | auto low medium high | v h both | capture |
| `LG2` | `LG2` | all | 16-30 | auto quiet low medium high | - | capture |
| `LG2-AKB74955603` | `LG2` | all | 16-30 | auto quiet low medium high turbo | - | capture |
| `LG` | `LG28` | all | 16-30 | auto quiet low medium high | - | capture |
| `Haier` | `Haier` | all | 16-30 | auto low medium high | - | capture |
| `HaierYrw02` | `Haier` | all | 16-30 | auto low medium high | v h both | capture |
| `Haier160` | `Haier` | all | 16-30 | auto low medium high | v | capture |
| `Haier176` | `Haier` | all | 16-30 | auto low medium high | v h both | capture |
| `Tcl112` | `Tcl112` | all | 16-31, half | auto quiet low medium high | v h both | capture |
| `Teknopoint` | `Teknopoint` | all | 16-31, half | auto quiet low medium high | v h both | capture |
| `Ballu` | `Ballu` | all | 16-32 | auto low medium high | v h both | capture |

"capture": at least one frame that was recorded from the remote of a real unit is read correctly. "beta": only frames of another encoder were at hand.
None of the models was tried on a unit by this project yet. On an ESP32 each was sent with the own LED and learned again: 29 of 33 gave the right model and state.
The frames of `Panasonic`, `Hitachi`, `HitachiAc344` and `HitachiAc424` are longer than the 384 timings an ESP32 can receive: these models can be used, but not scanned.
While listening (`irRxPub`) the state follows the real remote only when its frame arrives in one piece. With `irIdle` 10 that fails for `Gree`, `Kelvinator` and `Daikin*` (`Gree` works with 25, but `Mitsubishi` then does not).

## Notes

- **Scan first.** The frame scanned from the remote of the unit is the `base`: bits that the model does not know (light, timers, ion filter, unit number, remote version, fixed flap position) are taken over. Scan with timers, sleep and turbo **off**, they would be sent again with each command.
- **Fixed values.** In some modes the original remote sends a fixed temperature or fan speed, and so does the model. The value of the state stays, the frame does not carry it:
  temperature: `Coolix`, `Daikin152`, `Panasonic`, `Hitachi*` in fan only; `Gree` in auto; `Kelvinator` in auto and dry. Fan: `Gree`, `Hitachi*` in dry; `Samsung` in auto.
  `Hitachi*` have no automatic speed in fan only: the lowest is sent, and a received frame shows it as that speed.
- **Off.** `Coolix`, `LG*` and `Fujitsu*` have one fixed frame for off, without a state. `Toshiba` keeps temperature and fan in it, but not the mode.
- **Swing.** "On" is the swinging position, every other position is "off". Models without swing here (`Coolix`, `Midea`, `Toshiba`, `LG*`, `HitachiAc424`, `Haier`) have a separate command that toggles or steps it: learn it as a key of a `remote`.
- **Same layout, two rows.** `LG2` and `LG2-AKB74955603` differ only in the codes for low and high. Frames with these codes fit one of them, others (auto, medium, off) both. The three `Fujitsu` models share the frame for off (`FujitsuArdb1` has a shorter one).
- **Names of the decoder.** Some signals are nearly the same. A frame is also accepted as: `Fujitsu*` from `HitachiAc`, `FujitsuArdb1` off from `Kaseikyo`, `Tcl112` from `Mitsubishi112`, `Samsung` from the shorter `SamsungAc`. Commands always go out with the protocol of the table.
- `Samsung` always sends the long frame (`SamsungAc21`): the short one does not switch a unit on or off.
- `Midea` frames in degrees F are read and converted, commands are sent in C. `Haier*` (except `Haier`) and `Fujitsu*` in degrees F are refused.
- `Panasonic`: the horizontal swing depends on the remote version, it stays as scanned.
- `DaikinArc`, `Daikin152` and `Daikin312` start at 18 C: lower values are for heating only.
- `Fujitsu`: also ARRAH2E, ARREB1E, ARRY4. `FujitsuArrew4e`: half degrees. `FujitsuArdb1`: also ARJW2 (its horizontal swing is not used).

## Not possible

Power is a toggle in the frame, so "on" and "off" cannot be told apart: `Whirlpool`, `Kelon`, `HitachiAc1`, `Daikin64`, `Daikin128`, `PanasonicAc32`. Not done, no layout checked: all other byte protocols. For these: an `ac` without `model` (learned states).

## Sources and checks

- Positions, codes and checksums: read from the documentation in the sources of [IRremoteESP8266](https://github.com/crankyoldgit/IRremoteESP8266) (LGPL-2.1, commit 1e2f0f3). Values only, no code.
- `host_test/ac_vectors.h`: frames by value from its tests and from [infrared-protocols](https://github.com/home-assistant-libs/infrared-protocols) (MIT), plus frames that must be refused (swing, light, sensor).
- `host_test/run_ac.sh`: vectors; every state of every model packed and read back, on the built-in frame and on every vector; encode, distort like a receiver, decode, read back; no model takes the frames of another; random and damaged frames.
- Once by hand (2026-12-26): 15376 packed frames, all models, given to the classes of IRremoteESP8266: checksums, power, mode, temperature, fan and swing agree, except the fixed values above and fields its common state does not show (swing of `FujitsuArrew4e`, `FujitsuArdb1`, horizontal swing of `Panasonic`; the mode in the off frame of `Toshiba`).

## Adding a model

One row in `MODELS[]`; new checksum kinds go to `seal()`, exceptions to `fix_in()` / `fix_out()`. Without a captured frame in `ac_vectors.h` it must have `F_BETA` (the test checks this).
Size on ESP32 (`-Os`): 7.9 KB for 33 models, of it 4.2 KB code and about 110 bytes per model; no static RAM, at most 0.5 KB of stack.
