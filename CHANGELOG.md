# Changelog

All notable changes to this component are documented here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and the project uses [Semantic Versioning](https://semver.org/).

## [Unreleased]

## [0.5.0] - 2027-01-02

### Added

- `set` accepts `"toggle"` for `on` and `osc` (bool stays valid): the assumed state is flipped, also with `sync`. Works for fan, lamp and AC (`on`).
- Optional per-device `gap` (50..5000 ms, device file): pause between the presses of one `set`. Without it the old defaults apply (`CONFIG_XZG_IR_PRESS_GAP_MS` for a lamp, 40 ms otherwise). An older component ignores the field.

## [0.4.0] - 2026-12-30

### Added

- Lamp device (`kind` `lamp`): power, brightness and colour temperature in 2..16 steps, by one cycling key or up/down keys; a set sends as many presses as needed (`CONFIG_XZG_IR_PRESS_GAP_MS`, 300 ms apart). Home Assistant `light`, HOMEd `light`. A firmware with an older component skips lamp files.
- `set` with `"sync":true` takes the state without sending, for every device kind.

### Changed

- Package metadata: description names the 152 protocols and 33 air conditioner models; tags esp32, ir-remote, climate.

## [0.3.1] - 2026-12-28

### Changed

- About 8 KB less internal RAM on ESP32 with IR pins set and `irRxPub` off: the worker task runs only while a request is served, a code is
  sent or the receiver is wanted, and the receive buffers exist only while listening or learning. Before, both were permanent.

## [0.3.0] - 2026-12-26

### Added

- Virtual devices: remotes, air conditioners and fans made of codes. At most 16, one file each. They are added and changed over REST
  (`dev_save`, `dev_delete`) and used over REST and MQTT (`press`, `set`, `<base>/ir/dev/<id>/...`), with a retained state.
- Home Assistant: one device per virtual device with buttons, `climate` or `fan`. HOMEd: one device definition per virtual device.
- Models of 33 air conditioners (`CONFIG_XZG_IR_CLIMATE`, default on): mode, temperature, fan and swing instead of one code per state.
  `ac_identify` finds the model of a scanned code, `GET /api/ir/ac_models` lists them. While listening the state follows the real remote.

### Changed

- **The preset entities are gone from Home Assistant and HOMEd** (select, name, learn, save, delete, one button per preset). Their
  retained configs are removed once after the update. The presets stay; make a remote with them to get buttons again.
- **Over MQTT presets and devices cannot be changed any more**: `save`, `rename`, `delete`, `dev_save` and `dev_delete` answer `webOnly`.
- Removed what only the old entities used: the commands `select` and `name`, `save` and `delete` without an object or id, the status
  fields `preset` and `name`, `IR_NEW_PRESET`.
- 40 ms pause after each sent code: two commands in a row could run together to one signal.

### Fixed

- Repeat frames of a held NEC key were never reported on a board (`"repeat":true`).
- Codes with a single mark and a long space at the start (`SamsungAc`, `DaikinArc`) were received without it and not recognised.
- HOMEd showed the previous code after *Learn*.

## [0.2.0] - 2026-12-26

### Added

- Codes by protocol: `{"protocol":"NEC","address":4,"command":8}` or, for air conditioners, `"data":"<hex>"`, in the same places as raw
  codes (send, save, preset files, export). Received codes still have `timings`; a recognised one also has its protocol fields, and
  repeat frames of a held key are published with `"repeat":true`.
- `CONFIG_XZG_IR_PROTOCOLS` (default on) builds all of this in or leaves it out. `GET /api/ir/status` lists the names:
  `protocols` (address and command) and `dataProtocols` (data).
- 152 protocols, see the README.
- Received codes carry `preset` and `name` of the preset they match (while `irRxPub` is on).
- Callback `received` in `xzg_ir_config_t`: every received code, independent of MQTT and its rate limit.
- `save` with `"raw":true` stores timings instead of the protocol.

### Changed

- `save` with `"last":true` and the save button store a recognised code by its protocol.
- `ir_code_t` has a new last field `proto`: initialise the struct by field names or with zeros. Raw presets and requests work as before.

## [0.1.1] - 2026-12-25

### Changed

- `irRxPub` now means "listen continuously" and is **off by default**. When it is off, the RMT receiver is stopped and runs only
  while learning; before, it always ran and the setting only stopped the publishing. The name and the JSON key are unchanged; stored
  settings keep their value.
- The Home Assistant receiver entity is announced only while `irRxPub` is on; its retained config is removed when it is switched off.

- The receiver is really stopped while sending and for `irMute` ms after it, also while learning; before, it kept running and the
  overlapping frames were thrown away. `irMute` 0 still keeps it on.

### Added

- Status field `listen`: the receiver is in use.

## [0.1.0] - 2026-12-25

First version. Sending and receiving are verified on a classic ESP32; not yet on ESP32-S3 hardware or with a real IR appliance.

- RMT driver for one transmitter and one receiver (ESP32, ESP32-S3)
- Raw-timing code format, the same for MQTT, HTTP and files
- Learning, also of codes with several frames
- Named presets on a filesystem, written atomically
- MQTT topics and commands, Home Assistant and HOMEd discovery
- REST API `/api/ir/*`
