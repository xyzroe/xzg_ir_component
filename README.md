<div align="center">

# xzg_ir_component

**Infrared transmitter and receiver for ESP-IDF: learn, store and send remote control codes over MQTT, REST or C, with Home Assistant and HOMEd discovery.**

<a href="https://github.com/xyzroe/xzg_ir_component/releases"><img src="https://img.shields.io/github/v/release/xyzroe/xzg_ir_component" alt="GitHub version"></img></a>
<a href="https://github.com/xyzroe/xzg_ir_component/actions/workflows/ci.yml"><img src="https://img.shields.io/github/actions/workflow/status/xyzroe/xzg_ir_component/ci.yml?label=ci" alt="CI"></img></a>
<a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0-orange" alt="License"></img></a>
<a href="https://github.com/espressif/esp-idf"><img src="https://img.shields.io/badge/ESP--IDF-%E2%89%A5%206.1-red" alt="ESP-IDF"></img></a>
<a href="#-hardware"><img src="https://img.shields.io/badge/targets-ESP32%20%7C%20ESP32--S3-blue" alt="Targets"></img></a>
<a href="https://github.com/xyzroe/xzg_ir_component/issues"><img src="https://img.shields.io/github/issues/xyzroe/xzg_ir_component" alt="GitHub Issues"></img></a>

</div>

## 📖 About

`xzg_ir_component` drives an IR LED and an IR receiver module with the RMT peripheral of an ESP32 / ESP32-S3. It works with raw
timings only: there is no protocol decoding on the device, a code is a list of on / off times plus the carrier frequency. MQTT, the
REST API and the preset files use the same JSON format.

It is written in C for the [XZG firmware](https://github.com/xyzroe/XZG), but has **no dependency on the application**: it owns no MQTT
client, web server, settings or pins. The application passes a config struct and a few function tables, see
[Integration API](#-integration-api).

> [!NOTE]
> **Sending and receiving are not yet verified on hardware.** The logic is covered by host tests and the example builds for both chips;
> tests on a board are in progress.

## ⭐ Features

- Sending of raw codes: up to 1024 timings, carrier 20-60 kHz or none, up to 10 repeats
- Learning, also of codes with several frames (air conditioners); a held key is cut to at most 3 identical frames
- Up to 24 named presets in 48 KB by default (both configurable) on a filesystem of the application. Files are replaced atomically
  (fsync + rename), so a power cut leaves the old or the new preset
- MQTT topics for status, presets, received codes, events and commands
- Home Assistant MQTT discovery: infrared transmitter and receiver, preset select, name, learn / save / delete, status and one button per preset
- HOMEd custom device definition
- REST `/api/ir/*` for `esp_http_server` with the same commands as MQTT, plus export
- Status and events for a browser stream (SSE) through a callback
- Runs with only a transmitter, only a receiver, or no pins at all (presets can still be edited)
- Everything except `driver/` is covered by host tests (no hardware needed)

## 🧩 Hardware

| Part | Requirements |
|---|---|
| Transmitter | IR LED with a transistor or MOSFET and a series resistor, pull-down at the gate or base. Never directly from a GPIO |
| Receiver | 38 kHz module (TSOP48xx type) on 3.3 V, output active low. Input-only GPIOs have no internal pull-up |

Both can be inverted in the config (`tx_inverted`, `rx_inverted`).

| | ESP32 | ESP32-S3 |
|---|---|---|
| Longest received frame | 384 timings | 1024 timings |
| Longest sent code | 1024 timings | 1024 timings |
| RMT memory, send / receive | 128 / 192 symbols | 96 / 144 symbols |

Less RMT memory is used when other drivers occupy it; on the ESP32 this also shortens the longest received frame.

**Limits**

- 5 s of air time per request, including repeats and pauses.
- The receiver module removes the carrier, so its frequency cannot be measured. Correct it in the preset when the remote does not use 38 kHz.
- Carriers above 60 kHz (Bang & Olufsen, 455 kHz) are refused.

## 🚀 Quick start

Use the component as a git dependency in the `idf_component.yml` of your main component (it is not published to the ESP Component Registry):

```yaml
dependencies:
  xyzroe/xzg_ir_component:
    git: https://github.com/xyzroe/xzg_ir_component.git
    version: main   # tag, branch or commit
```

It is enabled by default (`CONFIG_XZG_IR=y`). Start it once, before the MQTT client:

```c
#include "xzg_ir.h"
#include "ir_mqtt.h"
#include "ir_http.h"

ir_mqtt_set_io(&mqtt_io);        // your publish / subscribe functions
ir_disc_set_io(&discovery_io);   // discovery switches, prefixes, device id

xzg_ir_config_t cfg = {
    .tx_pin = 4, .rx_pin = 5,    // -1 = not fitted
    .root = "/persist/ir",       // directory on a mounted filesystem; NULL = no presets
    .settings = IR_SETTINGS_DEFAULT,
};
ESP_ERROR_CHECK_WITHOUT_ABORT(xzg_ir_start(&cfg));

ir_http_register(server, NULL);  // the server needs uri_match_fn = httpd_uri_match_wildcard
```

Then call `ir_mqtt_on_connect()`, `ir_mqtt_on_data()` and `ir_mqtt_on_ha_birth()` from your MQTT event handler.

A code, sent to `<base>/ir/send` or `POST /api/ir/send`:

```json
{"timings":[9000,-4500,562,-1687,562],"modulation":38000,"times":1}
```

A complete project is in [examples/basic](examples/basic):

```sh
cd examples/basic && idf.py set-target esp32s3 && idf.py build
```

## 🏗️ Architecture

```text
 application (Wi-Fi / Ethernet, HTTP server, MQTT client, settings, filesystem)
      |  xzg_ir_start(cfg) + function tables (ir_mqtt_io_t, ir_disc_io_t, ir_http_hooks_t)
 +----+------------------------------------------------------------------+
 | api/     REST /api/ir/*      mqtt/  topics, HA + HOMEd discovery       |
 | core/    commands, learning, JSON, code checks, preset store           |
 | driver/  worker task, RMT send and receive                             |
 +-----------------------------------------------------------------------+
      IR LED (transistor)            IR receiver module
```

Commands from MQTT, HTTP and C go through one command layer in one worker task; other tasks only post to its queue. With a pin set the
task is permanent, without pins it exists only while there is work. Topics, commands, events and errors:
[docs/IR_INTERFACES.md](docs/IR_INTERFACES.md).

Discovery needs Home Assistant 2026.8 or newer for the infrared transmitter and receiver (the preset buttons work with older versions)
and the HOMEd Custom service 2.2.0 or newer.

## ⚙️ Configuration

| Symbol | Default | Meaning |
|---|---|---|
| `XZG_IR` | y | build the component |
| `XZG_IR_TASK_STACK` | 5120 | stack of the worker task, bytes |
| `XZG_IR_TASK_PRIO` | 6 | priority of the worker task (1-20) |
| `XZG_IR_MIN_FREE_HEAP` | 40000 | free internal heap needed to start the IR parts, bytes; below it only the presets work |

Settings that change at run time (`ir_settings_t`, MQTT / REST command `settings`):

| Name | Default | Range | Meaning |
|---|---|---|---|
| `irDuty` | 33 | 25-50 % | carrier duty |
| `irIdle` | 10 | 5-32 ms | silence that ends a received frame |
| `irJoin` | 100 | 0-200 ms | learning: frames with a pause up to this are one code |
| `irMute` | 50 | 0-1000 ms | receiver muted while sending and this long after; 0 = never muted |
| `irRxHz` | 38000 | 20000-60000 Hz | carrier reported for received codes |
| `irRxPub` | true | | publish every received code; false = only while learning |

The component does not store them: the application gets `settings_changed()` and passes them to the next start.

## 🔌 Integration API

- `xzg_ir.h`: `xzg_ir_start()`, `xzg_ir_send()`, `xzg_ir_command()` (the command layer of MQTT and HTTP),
  `xzg_ir_get_settings()` / `xzg_ir_set_settings()`. Callbacks in the config: free space, sending blocked (firmware update),
  settings changed, browser events
- `ir_mqtt.h`: `ir_mqtt_set_io()` and `ir_disc_set_io()` take the MQTT client and the discovery settings as function tables;
  `ir_mqtt_on_connect()`, `ir_mqtt_on_data()` and `ir_mqtt_on_ha_birth()` are called by the application.
  `ir_mqtt_on_data()` expects complete messages (up to 8192 bytes), larger than the usual client buffer: `ir_mqtt_is_topic()` and
  `ir_mqtt_reject()` help with the reassembly
- `ir_http.h`: `ir_http_register()` with an optional hook for the login check

### Memory

Component archive in `examples/basic` (ESP-IDF v6.1.1, default options, `idf.py size-components`), bytes. The RMT and GPIO drivers of
ESP-IDF are not included.

| Chip | Flash code | IRAM | Static RAM |
|---|---|---|---|
| ESP32 | 21183 | 719 | 780 |
| ESP32-S3 | 21340 | 699 | 764 |

Heap, calculated from the code: the task stack (5 KB) and, with a receiver, the frame buffers (3.8 KB on the ESP32, 8 KB on the
ESP32-S3). Requests, codes and discovery messages are allocated while they are processed. Heap use has not been measured on a board yet.

## 🧪 Tests

Host tests need a C compiler and Python 3, no other sources:

```sh
sh host_test/run.sh        # code format, send generator, learning, commands, presets with file errors, discovery goldens, REST
```

They run with address and undefined-behaviour sanitizers. `UPDATE=1` writes new golden files. `driver/` needs hardware and is only built
by the CI (`examples/basic` for the ESP32 and ESP32-S3).

## 🤝 Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md). Changes are listed in [CHANGELOG.md](CHANGELOG.md); security issues: [SECURITY.md](SECURITY.md).

## 📄 License

GPL-3.0, see [LICENSE](LICENSE).

The test codes in `host_test/vectors.h` come from the test suite of
[home-assistant-libs/infrared-protocols](https://github.com/home-assistant-libs/infrared-protocols), MIT License, Copyright (c) 2026
Home Assistant Team: [host_test/LICENSE.infrared-protocols](host_test/LICENSE.infrared-protocols).

## 💖 Support

If you find this project useful and want to support further development, you can sponsor or donate to the author:

<p align="center">
  <a href="https://github.com/sponsors/xyzroe" title="GitHub Sponsors"><img alt="GitHub Sponsors" src="https://img.shields.io/github/sponsors/xyzroe" style="margin:6px;"/></a>
  <a href="https://www.buymeacoffee.com/xyzroe" title="Buy Me a Coffee"><img alt="Buy Me a Coffee" src="https://img.shields.io/badge/Buy%20me%20a%20coffee-%23FFDD00.svg?logo=buy-me-a-coffee&logoColor=black" style="margin:6px;"/></a>
  <a href="https://www.paypal.com/paypalme/xyzroe" title="PayPal Me"><img alt="PayPal" src="https://img.shields.io/badge/PayPal-Donate-blue.svg?logo=paypal" style="margin:6px;"/></a>
  <a href="https://nowpayments.io/donation/xyzroe" title="Crypto donation via NOWPayments"><img alt="NOWPayments" src="https://img.shields.io/badge/Crypto-NOWPayments-purple.svg?logo=bitcoin" style="margin:6px;"/></a>
</p>

## 🤖 Made with AI

This component was designed, written and tested with AI agents running on [OpenClaw](https://github.com/openclaw/openclaw).
Models: Claude Opus 5.6 and Claude Sonnet 5.6 (Anthropic). Maintained by [xyzroe](https://github.com/xyzroe); provided as is, use at your own risk.
