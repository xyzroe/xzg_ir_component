<div align="center">

# xzg_ir_component

**Infrared transmitter and receiver for ESP-IDF: learn, store and send remote control codes, and make remotes, air conditioners and fans of them. MQTT, REST and C, with Home Assistant and HOMEd discovery.**

<a href="https://github.com/xyzroe/xzg_ir_component/releases"><img src="https://img.shields.io/github/v/release/xyzroe/xzg_ir_component" alt="GitHub version"></img></a>
<a href="https://github.com/xyzroe/xzg_ir_component/actions/workflows/ci.yml"><img src="https://img.shields.io/github/actions/workflow/status/xyzroe/xzg_ir_component/ci.yml?label=ci" alt="CI"></img></a>
<a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0-orange" alt="License"></img></a>
<a href="https://github.com/espressif/esp-idf"><img src="https://img.shields.io/badge/ESP--IDF-%E2%89%A5%206.1-red" alt="ESP-IDF"></img></a>
<a href="#-hardware"><img src="https://img.shields.io/badge/targets-ESP32%20%7C%20ESP32--S3-blue" alt="Targets"></img></a>
<a href="https://github.com/xyzroe/xzg_ir_component/issues"><img src="https://img.shields.io/github/issues/xyzroe/xzg_ir_component" alt="GitHub Issues"></img></a>

</div>

## 📖 About

`xzg_ir_component` drives an IR LED and an IR receiver module with the RMT peripheral of an ESP32 / ESP32-S3. A code is a list
of on / off times plus the carrier frequency (raw), or a protocol with its fields. MQTT, the REST API and the preset files use the same
JSON format.

It is written in C for the [XZG firmware](https://github.com/xyzroe/XZG), but has **no dependency on the application**: it owns no MQTT
client, web server, settings or pins. The application passes a config struct and a few function tables, see
[Integration API](#-integration-api).

> [!NOTE]
> **Hardware status:** sending and receiving are verified on a classic ESP32 (LED to own receiver, Home Assistant and HOMEd over MQTT).
> Not yet verified: ESP32-S3 on hardware, a real remote or IR appliance (also for the protocols and the air conditioner models), range
> and carrier frequency.

## ⭐ Features

- Sending of raw codes: up to 1024 timings, carrier 20-60 kHz or none, up to 10 sends per request
- Protocols: codes are encoded and decoded on the device; what is not recognised stays raw. Can be left out of the build
- Virtual devices: up to 16 remotes, air conditioners and fans, added over REST, used over MQTT, REST, Home Assistant and HOMEd
- Air conditioners of 33 models are set by mode, temperature, fan and swing: one scanned code is enough. Others are learned state by state
- Received codes are matched with the presets and passed to the application by a callback, for its own automations
- Learning, also of codes with several frames (air conditioners); a held key is cut to at most 3 identical frames
- Up to 24 named presets in 48 KB by default (both configurable) on a filesystem of the application. Files are replaced atomically
  (fsync + rename), so a power cut leaves the old or the new preset
- MQTT topics for status, presets, devices and their states, received codes, events and commands
- Home Assistant MQTT discovery: infrared transmitter and receiver, status, and one device with buttons, `climate` or `fan` per virtual device
- HOMEd custom device definitions: learning and sending of codes, and one device per virtual device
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

### Protocols

152 protocols, all built in or left out together by `CONFIG_XZG_IR_PROTOCOLS`. Not decoded = still received, stored and sent as raw timings.

<details><summary>71 with address and command</summary>

NEC, Samsung32, LG28, LG2, Sony, Sony15, Sony20, RC5, RC6, RC6A, RC6A31, JVC, Panasonic, Kaseikyo, Denon, Sharp, Pioneer\*, NEC32,
Samsung, Samsung36, SamsungAH\*, LG32, Marantz, RCA, Nikai, Sanyo, Aiwa, NEC16\*, Mitsubishi16, Mitsubishi2, GEAC, Proton, Dish, Dyson,
DysonCool, CanalSat, CanalSatLD, Gobox, Hob2Hood, Roomba, MagiQuestLegacy, Symphony, Whynter, RCMM12, RCMM24, RCMM32, Milestag2,
GICable, LegoPF, Inax, Zepeal, Metz, EliteScreens, Bose, Arris, Gorenje, WowWee, Nokia\*, Thomson\*, RECS80\*, RECS80Ext\*, FDC\*, RCCar\*,
Nikon, Kathrein\*, Telefunken\*, Vincent\*, Technics\*, Pentax\*, IRMP16\*, Samsung48\*

</details>
<details><summary>81 with data bytes (mostly air conditioners)</summary>

MagiQuest, XMP, Lutron, Toto, PanasonicAc, PanasonicAc32, DaikinAc, DaikinArc, DaikinArcQuery, DaikinBrc, Daikin64, Daikin128,
Daikin152, Daikin160, Daikin200, Daikin216, Daikin312, Mitsubishi, Mitsubishi112, Mitsubishi136, MitsubishiHeavy88, MitsubishiHeavy152,
HitachiAc424, HitachiAc1, HitachiAc, FujitsuAc, SharpAc, Teknopoint, SanyoAc152, SanyoAc88, SanyoAc, Coolix, Midea, Midea24,
ToshibaRac, BoschAc, Toshiba, Gree, GreeYap1f, Noblex, Teco, Whirlpool, SamsungAc, SamsungAc21, Ballu, Delonghi, DelonghiAc, Technibel,
Kelon, Mirage, CarrierAc, CarrierAc40, CarrierAc84, CarrierAc128, Haier, Tcl112, PdPioneer28, PdPioneer, Islandaire, Airton, Argo,
Voltas, Trotec, Trotec3550, Zhlt01, Neoclima, Goodweather, Transcold, Remko, Amcor, Airwell, Corona, Vestel, Ecoclim, Truma, Rhoss,
York, BluestarHeavy, Eurom, Ira211, Aeha

</details>

- Verification: 136 are compared with reference signals of
  [infrared-protocols](https://github.com/home-assistant-libs/infrared-protocols) or
  [IRremoteESP8266](https://github.com/crankyoldgit/IRremoteESP8266) in the host tests; the 16 marked with \* are only checked by
  encoding and decoding again.
- On an ESP32 each protocol was also sent with the own LED and received again: 148 of 152 were recognised: 119 while
  listening and 138 while learning with the default settings, the rest with a longer `irIdle`. Not recognised: CanalSat (pulses too short for
  the receiver module) and HitachiAc424, SanyoAc88, PdPioneer28 (longer than the 384 timings an ESP32 can receive). None of this is a test with the real remote or device.
- Codes of several parts (air conditioners): a pause longer than `irIdle` ends a frame, so with the default of 10 ms the parts arrive one
  by one, and a part can look like another protocol. Learning joins the parts. For listening set `irIdle` to the remote: `Gree` needs 25,
  but then `Mitsubishi` air conditioners, whose two parts become longer than an ESP32 can receive, are lost. So 10 stays the default.
- Some protocols look the same on the air. The more common name is reported then (Pioneer as NEC, PdPioneer as Tcl112); the signal sent
  for it is the same except for the carrier and the pause.

### Air conditioner models

33 models of Coolix, Midea, Gree, Kelvinator, Daikin, Mitsubishi (Electric, Heavy), Fujitsu, Hitachi, LG, Haier, Toshiba, Panasonic, Samsung,
TCL, Teknopoint and Ballu, built with `CONFIG_XZG_IR_CLIMATE`: [docs/IR_AC.md](docs/IR_AC.md). 31 of them read at least one frame recorded
from a real remote. On an ESP32 29 were learned from the own LED and recognised with the right state; `Panasonic`, `Hitachi`, `HitachiAc344`
and `HitachiAc424` are longer than the 384 timings it can receive: choose the model by name, sending works.

**Limits**

- 5 s of air time per request, including all sends and pauses.
- The receiver module removes the carrier, so its frequency cannot be measured. Correct it in the preset when the remote does not use 38 kHz.
- Carriers above 60 kHz (Bang & Olufsen, 455 kHz) are refused.

## 🚀 Quick start

Use the component as a git dependency in the `idf_component.yml` of your main component (it is not published to the ESP Component Registry):

```yaml
dependencies:
  xyzroe/xzg_ir_component:
    git: https://github.com/xyzroe/xzg_ir_component.git
    version: v0.3.1 # tag, branch or commit
```

It is enabled by default (`CONFIG_XZG_IR=y`). Start it once, before the MQTT client
(`mqtt_io` and `discovery_io` are shown in [Connecting MQTT](#connecting-mqtt)):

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

ir_http_register(server, NULL);  // NULL = no login check, see REST API below
```

Then connect your MQTT client, see [Connecting MQTT](#connecting-mqtt).

A code, sent to `<base>/ir/send` or `POST /api/ir/send`:

```json
{"timings":[9000,-4500,562,-1687,562],"modulation":38000,"times":1}
```

or by protocol ([list](#protocols), or `protocols` and `dataProtocols` in `GET /api/ir/status`):

```json
{"protocol":"NEC","address":4,"command":8}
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
 | core/    commands, learning, JSON, codec, presets, virtual devices     |
 | driver/  worker task, RMT send and receive                             |
 +-----------------------------------------------------------------------+
      IR LED (transistor)            IR receiver module
```

Commands from MQTT, HTTP and C go through one command layer in one worker task; other tasks only post to its queue. The task
exists only while there is work, a code is sent or the receiver listens. Topics, commands, events and errors:
[docs/IR_INTERFACES.md](docs/IR_INTERFACES.md).

Discovery needs Home Assistant 2026.8 or newer for the infrared transmitter and receiver (everything else works with older versions)
and the HOMEd Custom service 2.2.0 or newer. All entities and their
conditions: [Discovery](docs/IR_INTERFACES.md#discovery).

## ⚙️ Configuration

| Symbol | Default | Meaning |
|---|---|---|
| `XZG_IR` | y | build the component; only offered on chips with RMT (`SOC_RMT_SUPPORTED`) |
| `XZG_IR_PROTOCOLS` | y | encode, decode and match protocols. Off: raw timings only, protocol codes are refused with `noProtocols` |
| `XZG_IR_CLIMATE` | y | models of air conditioners, needs the protocols. Off: only learned states, a device with a model answers `noModel` |
| `XZG_IR_TASK_STACK` | 5120 | stack of the worker task, bytes |
| `XZG_IR_TASK_PRIO` | 6 | priority of the worker task (1-20) |
| `XZG_IR_MIN_FREE_HEAP` | 40000 | free internal heap needed to start the IR parts, bytes; below it only the presets work |

Settings that change at run time (`ir_settings_t`, MQTT / REST command `settings`):

| Name | Default | Range | Meaning |
|---|---|---|---|
| `irDuty` | 33 | 25-50 % | carrier duty |
| `irIdle` | 10 | 5-32 ms | silence that ends a received frame |
| `irJoin` | 100 | 0-200 ms | learning: frames with a pause up to this are one code |
| `irMute` | 50 | 0-1000 ms | receiver switched off while sending and this long after; 0 = stays on and hears the own transmitter |
| `irRxHz` | 38000 | 20000-60000 Hz | carrier reported for received codes |
| `irRxPub` | false | | listen continuously: receive and publish every code. false = the receiver is off and runs only while learning (until a code or 30 s) |

The component does not store them: the application gets `settings_changed()` and passes them to the next start.

## 🔌 Integration API

- `xzg_ir.h`: `xzg_ir_start()`, `xzg_ir_send()`, `xzg_ir_command()` (the command layer of MQTT and HTTP),
  `xzg_ir_get_settings()` / `xzg_ir_set_settings()`
- `ir_mqtt.h`: the MQTT client and the discovery settings as function tables, and the calls for your MQTT event handler
- `ir_http.h`: `ir_http_register()` with an optional hook for the login check

### Config (`xzg_ir_config_t`)

| Field | Meaning |
|---|---|
| `tx_pin`, `rx_pin` | GPIO, -1 = not fitted. **0 is GPIO0**: set both |
| `tx_inverted` | true = LED on at low level |
| `rx_inverted` | false = usual receiver module, output active low |
| `root` | preset directory, at most 63 characters; NULL = no presets |
| `max_presets`, `max_bytes` | 0 = 24 presets, 48 KB for presets and virtual devices |
| `fs_free` | free bytes of the filesystem; NULL = not checked |
| `blocked` | true = refuse sending, for example during a firmware update; NULL = never |
| `settings` | start values, `IR_SETTINGS_DEFAULT` or the stored ones; if one is out of range, all defaults are used |
| `settings_changed` | store the new settings (command `settings`; not called for `xzg_ir_set_settings()`) |
| `notify` | browser events `ir_status` and `ir_event` with their JSON |
| `received` | every received code as JSON, see [For the application](docs/IR_INTERFACES.md#for-the-application); must not block |

The struct and the `root` text are copied. The callbacks run in the worker task: keep them short.

### Filesystem

- It must be mounted before `xzg_ir_start()`, support directories and replace an existing file on `rename()`. LittleFS does; SPIFFS
  (no directories) and FAT (no replacing rename) do not.
- Only the last directory of `root` is created, its parent must exist: `/persist/ir` needs a filesystem mounted at `/persist`.
- A preset or a virtual device (one file) counts as 512 bytes up to that size, above it in blocks of 4 KB; the sum is limited by `max_bytes`.
- With `fs_free` set, a save is refused (`noSpace`) when less than 32 KB would stay free.

### Connecting MQTT

The application must

1. publish `<base>/status`: `online` (retained) after connecting and `offline` as retained last will. All entities use it as availability,
   without it they stay unavailable;
2. subscribe to `<ha prefix>/status` and call `ir_mqtt_on_ha_birth()` on `online`;
3. call `ir_mqtt_on_connect()` after every connect;
4. pass every message to `ir_mqtt_on_data()` **with its retained flag**: retained commands are ignored, otherwise a code would be sent
   again after each reconnect.

With `esp_mqtt_client`, base topic `XZG`:

```c
static esp_mqtt_client_handle_t client;

static int pub(const char *topic, const char *data, int len, int qos, int retain)
{
    return esp_mqtt_client_publish(client, topic, data, len, qos, retain);
}
static int sub(const char *topic, int qos) { return esp_mqtt_client_subscribe_single(client, topic, qos); }
static const char *base(void) { return "XZG"; }
static bool on(void) { return true; }
static const char *device_id(void) { return "XZG-1A2B"; }

static const ir_mqtt_io_t mqtt_io = {.pub = pub, .sub = sub, .base = base};
static const ir_disc_io_t discovery_io = {.ha_enabled = on, .homed_enabled = on, .device_id = device_id};

static void on_mqtt(void *arg, esp_event_base_t event_base, int32_t id, void *data)
{
    const esp_mqtt_event_handle_t ev = data;
    if (id == MQTT_EVENT_CONNECTED)
    {
        esp_mqtt_client_publish(client, "XZG/status", "online", 0, 1, 1);
        esp_mqtt_client_subscribe_single(client, "homeassistant/status", 0);
        ir_mqtt_on_connect();
    }
    else if (id == MQTT_EVENT_DATA)
    {
        if (ev->data_len < ev->total_data_len) // in parts: larger than the client buffer
        {
            if (!ev->current_data_offset && !ev->retain) ir_mqtt_reject(ev->topic, ev->topic_len, "tooLong");
        }
        else if (ir_mqtt_on_data(ev->topic, ev->topic_len, ev->data, ev->data_len, ev->retain)) return;
        else if (ev->topic_len == 20 && !memcmp(ev->topic, "homeassistant/status", 20) &&
                 ev->data_len == 6 && !memcmp(ev->data, "online", 6)) ir_mqtt_on_ha_birth();
    }
}

void mqtt_start(void) // after ir_mqtt_set_io(), ir_disc_set_io() and xzg_ir_start()
{
    const esp_mqtt_client_config_t cfg = {
        .broker.address.uri = "mqtt://192.168.1.10",
        .session.last_will = {.topic = "XZG/status", .msg = "offline", .qos = 1, .retain = 1},
        .buffer.size = IR_JSON_MAX + 256, // complete messages, no reassembly
    };
    client = esp_mqtt_client_init(&cfg);
    esp_mqtt_client_register_event(client, ESP_EVENT_ANY_ID, on_mqtt, NULL);
    esp_mqtt_client_start(client);
}
```

`ir_mqtt_on_data()` expects complete messages (up to 8192 bytes). With a smaller client buffer join the parts yourself;
`ir_mqtt_is_topic()` tells which messages are worth it, `ir_mqtt_reject()` reports a dropped one.

| `ir_mqtt_io_t` | |
|---|---|
| `pub` | publish; below 0 = failed, status, presets and discovery are tried again |
| `sub` | subscribe |
| `base` | base topic; NULL = `XZG` |

| `ir_disc_io_t` | |
|---|---|
| `ha_enabled`, `homed_enabled` | switches; NULL = off |
| `ha_prefix`, `homed_prefix` | at most 31 characters; NULL or empty = `homeassistant`, `homed` |
| `device_id` | unique id of the device; NULL = `xzg-ir`, not suitable for two devices |
| `ha_device` | Home Assistant `dev` block as JSON text from `malloc()`, freed by the component. It must have the device id in `ids`. NULL = id and name only |

Without `ir_disc_set_io()` there is no discovery. The tables are not copied, keep them `static`. The discovery functions are called about
once per second, so changes apply without a restart.

### Commands from C

```c
ir_reply_t r;
if (xzg_ir_command("run", "{\"name\":\"TV power\"}", 19, &r) == ESP_OK)
{
    printf("%s: %s\n", r.reason ? r.reason : "ok", r.json ? r.json : "");
    xzg_ir_reply_free(&r);
}
```

With a reply the call waits for the worker task. **Never do that in the MQTT event handler or in a callback of this component**, it can
block forever; pass `NULL` there, the result then arrives as an event. `xzg_ir_send()` never waits: `ESP_OK` means queued, and `blocked`
or `busy` arrive as events.

### REST API

- The server needs `uri_match_fn = httpd_uri_match_wildcard` and two free handler slots (`max_uri_handlers`).
- **Without the `register_uri` hook `/api/ir/*` is open to everyone in the network.** The hook gets both handlers and registers them
  with your login check around them:

```c
static const ir_http_hooks_t hooks = {.register_uri = my_register_with_login};
ir_http_register(server, &hooks);
```

### Memory

Component archive in `examples/basic` (ESP-IDF v6.1.1, default options, `idf.py size-components`), bytes. The RMT and GPIO drivers of
ESP-IDF are not included.

| Chip | Build | Flash code | Flash data | IRAM | Static RAM |
|---|---|---|---|---|---|
| ESP32 | everything | 45218 | 8666 | 764 | 814 |
| ESP32 | `XZG_IR_CLIMATE=n` | 40392 | 5718 | 764 | 814 |
| ESP32 | `XZG_IR_PROTOCOLS=n` | 34971 | 493 | 764 | 814 |
| ESP32-S3 | everything | 45375 | 8666 | 798 | 745 |
| ESP32-S3 | `XZG_IR_CLIMATE=n` | 40555 | 5718 | 798 | 745 |
| ESP32-S3 | `XZG_IR_PROTOCOLS=n` | 35151 | 493 | 798 | 745 |

The protocols cost 10.6 KB of flash and the air conditioner models 7.6 KB, both without static RAM (debug optimisation).

Heap, calculated from the code: the task stack (5 KB), only while there is work, and, with a receiver, the frame buffers (3.8 KB on the
ESP32, 8 KB on the ESP32-S3), only while listening or learning (since 0.3.1). Requests, codes and discovery messages are allocated while they are processed; loading a virtual device takes the size of its file and
about 1.7 KB.

## 🧪 Tests

Host tests need a C compiler and Python 3, no other sources:

```sh
sh host_test/run.sh        # code format, send generator, learning, commands, presets and devices with file errors, discovery goldens, REST
sh host_test/run_proto.sh  # protocol codec against reference signals, with jitter and noise; prints its size
sh host_test/run_ac.sh     # air conditioner models: recorded frames, every state packed and read back; prints its size
```

The first script runs its tests in three builds: with protocols and models, without models, without both. `BUILDS=11`, `10` or `00` in
front of it runs one.

They run with address and undefined-behaviour sanitizers. `UPDATE=1` writes new golden files. `driver/` needs hardware and is only built
by the CI (`examples/basic` for the ESP32 and ESP32-S3).

## 🤝 Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md). Changes are listed in [CHANGELOG.md](CHANGELOG.md); security issues: [SECURITY.md](SECURITY.md).

## 📄 License

GPL-3.0, see [LICENSE](LICENSE).

The test codes in `host_test/vectors.h` and part of `host_test/proto_vectors.h` come from the test suite of
[home-assistant-libs/infrared-protocols](https://github.com/home-assistant-libs/infrared-protocols), MIT License, Copyright (c) 2026
Home Assistant Team: [host_test/LICENSE.infrared-protocols](host_test/LICENSE.infrared-protocols).

Positions, codes and checksums of the air conditioner models and part of the test frames were taken by value from
[IRremoteESP8266](https://github.com/crankyoldgit/IRremoteESP8266) (LGPL-2.1); no code of it is used. Details: [docs/IR_AC.md](docs/IR_AC.md#sources-and-checks).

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
