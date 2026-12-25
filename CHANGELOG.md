# Changelog

All notable changes to this component are documented here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and the project uses [Semantic Versioning](https://semver.org/).

## [Unreleased]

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
