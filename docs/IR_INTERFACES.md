# IR interfaces

`T` = base topic of the host's MQTT client (`XZG`).

## Code
One format for MQTT, HTTP, preset files and export. A code is raw or a protocol code; the field `protocol` makes the difference.

### Raw
```json
{"timings":[9000,-4500,562,-1687,562],"modulation":38000,"times":1}
```
- `timings`: 1-1024 whole numbers in µs, first positive (on), alternating signs, each up to 500000.
- `modulation`: 0 (no carrier) or 20000-60000 Hz, default 38000.
- `times`: 1-10 complete sends, default 1. A code that ends with a mark gets a 40 ms pause between two sends; one that ends with a space uses that space.
- At most 5 s of air time per request, including `times` and pauses.
- `repeat_count` and unknown keys are ignored. Home Assistant already puts the repeats into `timings`.

### Protocol
```json
{"protocol":"NEC","address":4,"command":8,"times":1}
{"protocol":"DaikinAc","data":"11DA2700C5","times":1}
```
- `protocol`: a name from `protocols` of `GET /api/ir/status`. `address` and `command`: whole numbers, both needed. The protocols in `dataProtocols` (mostly air conditioners) take `data` instead: 1-64 bytes as hex text, without a model of temperature or mode.
- `times`: default 1, for `Sony`, `Sony15` and `Sony20` 3. `modulation` is ignored, the protocol has its own carrier; answers show it.
- Unknown names, missing or wrong fields: `badCode`. The timings are made when the code is sent.
- Built without protocols (`CONFIG_XZG_IR_PROTOCOLS=n`): `protocols` and `dataProtocols` are empty and protocol codes are refused with `noProtocols`. A preset file with a protocol code stays in the list with `"n":0` and can be deleted or overwritten, not sent, read or renamed; the export leaves it out.

### Received
```json
{"timings":[9000,-4500,562,-562,562],"modulation":38000,"protocol":"NEC","address":4,"command":8,"preset":3,"name":"TV power"}
```
- `timings` and `modulation` are always there, the protocol fields only for a recognised code.
- `"repeat":true`: repeat frame of a held key (NEC). `timings` are those of the short frame, the fields those of the key. It does not become the last code.
- `preset`, `name`: the preset with this code, see [Matching](#matching).
- `send` takes such an object as it is and sends its `timings`. `save` refuses a code with both `timings` and `protocol` (`badCode`).

## MQTT
| Topic | Dir | Retained | Content |
|---|---|---|---|
| `T/ir/status` | out | yes | see below |
| `T/ir/presets` | out | yes | `[{"id":3,"name":"TV power","n":68,"modulation":38000,"times":1}]`; protocol codes also have `protocol` and, without `data`, `address` and `command` |
| `T/ir/received` | out | no | a [received](#received) code |
| `T/ir/event` | out | no | result of each command |
| `T/ir/send` | in | - | a code |
| `T/ir/cmd/<name>` | in | - | a command |

Subscriptions: `T/ir/send`, `T/ir/cmd/+`. Retained incoming messages are ignored. These topics and the subscriptions use QoS 0.

A request is at most 8192 bytes, over MQTT and HTTP; a longer one is refused with `tooLong`.

The host publishes `T/status` (`online` / `offline`, retained), the availability topic of all entities.

### Status
```json
{"tx":true,"rx":true,"listen":false,"state":"idle","preset":"New preset","name":"","count":7,"max":24,"bytes":9216,"maxBytes":49152,
 "storage":true,"learned":false,"last":68,"sent":41,"received":12,"errors":0,"err":""}
```
- `tx`, `rx`: part fitted. `listen`: the receiver is in use (`irRxPub` on, or learning); the short pauses while sending are not shown.
- `state`: `idle`, `learning`, `learned` (a learned code waits for save), `sending`, `error` (the last command failed; until the next command).
- `preset`: name of the selected preset or `New preset`. `name`: drafted name. `last`: number of timings of the last received code, 0 = none.
- Only `GET /api/ir/status` also has `"protocols":["NEC","Sony",...]` (codes with `address` and `command`) and `"dataProtocols":["DaikinAc",...]` (codes with `data`): all names this build can encode and decode, both empty when built without protocols. MQTT and SSE leave the two lists out (about 2 KB that never change).
- `err`: reason of the last error, stays until the next error-free command (a successful `get` does not clear it) or a learned code.

### Commands
`T/ir/cmd/<name>` and `POST /api/ir/<name>` take the same payload.

| Name | Payload | Effect |
|---|---|---|
| `send` | a code | send (MQTT: `T/ir/send`) |
| `run` | `3`, `{"id":3}`, `{"name":"TV power"}` | send a preset |
| `learn` | any; `false` stops | wait up to 30 s for a code |
| `save` | `{"name":..,"timings":[..],"modulation":..,"times":..}` | create; without a name: `IR <id>` |
| `save` | `{"name":..,"protocol":..,"address":..,"command":..,"times":..}` | the same with a protocol code |
| `save` | `{"name":..,"last":true}` | create from the last received code: as protocol code when it was recognised, else raw. `"raw":true` always stores the timings |
| `save` | `{"id":3, ...}` | change; missing fields stay as they are; `"last":true` takes the last received code |
| `save` | anything that is not a JSON object or a number (a button press) | the learned code into the selected preset, with the drafted name; no preset selected = a new one; nothing learned = only the name of the selected preset. Nothing learned and nothing selected: `noLast`. A bare number: `badJson` |
| `rename` | `{"id":3,"name":".."}` | rename |
| `delete` | `3`, `{"id":3}`, `{"name":"TV power"}`; anything else that is no object = selected preset | delete |
| `get` | `3`, `{"id":3}`, `{"name":"TV power"}`, `{"last":true}` | the full code |
| `select` | a name, `{"id":3}` or `{"name":".."}` | select a preset (`New preset` = none) |
| `name` | text or `{"name":".."}` | drafted name, may be empty |
| `settings` | any of `irDuty` `irIdle` `irJoin` `irMute` `irRxHz` `irRxPub` | change settings; one bad value = nothing changes |

### Events (also the HTTP answers)
```text
{"event":"sending","id":3}      accepted (id only for run)
{"event":"sent","id":3}         air time over (MQTT and SSE only)
{"event":"learning"}            {"event":"learned","n":68}     {"event":"learnStopped"}
{"event":"saved","id":3,"name":"TV power"}   {"event":"renamed","id":3,"name":".."}   {"event":"deleted","id":3}
{"event":"preset","id":3,"name":"TV power","timings":[..],"modulation":38000,"times":1}
{"event":"preset","id":4,"name":"TV mute","modulation":38000,"protocol":"NEC","address":4,"command":9,"times":1}
{"event":"last","timings":[..],"modulation":38000}   and the other fields of a received code
{"event":"selected","id":3,"name":"TV power"}  (id 0 = New preset)   {"event":"name","name":".."}
{"event":"settings","irDuty":33, ...}
{"event":"error","cmd":"save","reason":"noSpace"}
```
Reasons: `badJson` `badTimings` `badCode` `noProtocols` `badName` `badValue` `nameUsed` `notFound` `noLast` `busy` `blocked` `noTx` `noRx` `noSpace` `noStorage` `tooLong` `timeout` (nothing learned in 30 s) `noMem` `unknownCmd` `sendFailed`.

Over HTTP `get` publishes no event. All other commands publish their result on MQTT and SSE too.

### Details
- Names: 1-32 characters (up to 96 bytes UTF-8), unique (`nameUsed`), spaces at the ends are removed. `New preset` is reserved; it, control characters and invalid UTF-8 are refused (`badName`; `badJson` for an unescaped control character inside JSON).
- Learning again (`save` button, `last`, or `timings` for an existing `id`) keeps the carrier (raw) and `times` of the preset unless they are given, if the preset was raw and the new code is too, or both have the same protocol.
- The learned code is used up by a successful save. A second press then only changes the name.
- While learning, at most 3 identical frames in a row are joined (held key). The result comes `irJoin` + 500 ms after the last frame; with `irJoin` 0 at once.
- Frames below 6 timings are noise, except repeat frames within 200 ms after their code. At most 5 received codes per second are published, repeat frames only among the first 3; all codes are counted, repeat frames are not.
- `irRxPub` = listen continuously, default `false`. Off: the receiver hardware is stopped and runs only while learning (started by `learn`, stopped by a learned code, an error, `learn` `false` or after 30 s). Nothing else is received, counted or published; the learned code still goes to `T/ir/received`.
- The receiver is stopped before a code is sent and starts again `irMute` ms after the end of the last one (repeats and waiting codes included), also while learning. A code that was being received then is dropped and learning waits for a new one; so is the rest of a code that began before the receiver started.
- `irMute` 0 leaves the receiver on while sending: for a loopback test of the own transmitter.
- Four codes can wait behind the one being sent, then `busy`.
- `T/ir/status` with a new preset name is held back until the select options were announced to Home Assistant.

### Matching
Received codes are compared with the presets while `irRxPub` is on.
- Recognised code: exact, the protocol and all fields. A raw preset that holds a code of a known protocol is found too.
- Other codes: raw presets of the same length, each timing with a tolerance of 25 % + 100 µs. A preset with several equal frames (a held key was learned) matches one frame. At most 4 preset files are compared for a code, the most similar presets first.
- A raw code of several different frames (some air conditioners) is received frame by frame and matches no preset.

### For the application
`received(json, n)` in `xzg_ir_config_t` gets every received code with the JSON of `T/ir/received`, also without MQTT and above the limit of 5 per second. It runs in the worker task and must not block: copy the text to a queue. A preset is sent with `xzg_ir_command("run", "{\"id\":3}", 8, NULL)`.

## HTTP
| Request | Answer |
|---|---|
| `GET /api/ir/status` `/presets` `/settings` | the objects above (settings without `event`; status with the two lists of [protocol names](#status)) |
| `GET /api/ir/preset?id=3` or `?last=1` | the `preset` / `last` object |
| `GET /api/ir/export` | `{"presets":[{"id":3,"name":"..","timings":[..],"modulation":38000,"times":1}, ...]}` (protocol codes with their fields instead of `timings`), sent as a download (`Content-Disposition`, `ir-presets.json`) |
| `POST /api/ir/<command>` | the event object |

Errors: the `error` object with status 400, 404 (`notFound`, `noLast`, `unknownCmd`), 409 (`busy`, `blocked`, `nameUsed`, `noTx`, `noRx`), 413 (`tooLong`), 507 (`noSpace`, `noStorage`), 500 (`noMem`, `sendFailed`).
A request that fails before it reaches a command (body too long, unknown `GET` path, missing or wrong query, no memory) answers with `"cmd":"http"`, without an event and without a change of the status.

Import = one `POST /api/ir/save` per preset, without the `id`. Every valid preset fits into the request limit as compact JSON; the whole export file does not have to.

## SSE
The host forwards `notify(event, json)`: `ir_status` (status object, on each change) and `ir_event` (event object).

## Discovery
Works only after the host called `ir_disc_set_io()`, and with at least one IR pin. The configs are retained. They are sent after every connect, the Home Assistant ones also after its birth message, and when a preset, a switch or a prefix changes: one message per 200 ms, after a failed one 1 s pause. Configs use QoS 0; the empty message that removes one uses QoS 1. A switch turned off, a changed prefix or a deleted preset removes the old configs, also after a restart when the presets have a filesystem.

`<id>` is `device_id()`, for example `XZG-1A2B`.

### Home Assistant
Topic `<ha prefix>/<component>/<id>/<object>/config`, `uniq_id` = `<id>-<object>`, availability `T/status`.

| Component / object | Entity | Announced with | Topics |
|---|---|---|---|
| `infrared` / `ir_tx` | IR transmitter | transmitter | command `T/ir/send` |
| `infrared` / `ir_rx` | IR receiver | receiver and `irRxPub` on | state `T/ir/received` |
| `select` / `ir_preset` | IR preset | any | `T/ir/status`, `T/ir/cmd/select` |
| `text` / `ir_name` | IR preset name | any | `T/ir/status`, `T/ir/cmd/name` |
| `button` / `ir_learn` | IR learn | receiver | `T/ir/cmd/learn` |
| `button` / `ir_save` | IR save learned code | receiver | `T/ir/cmd/save` |
| `button` / `ir_delete` | IR delete preset, **disabled by default** (enable it in Home Assistant) | any | `T/ir/cmd/delete` |
| `sensor` / `ir_state` | IR status | any | `T/ir/status` |
| `button` / `ir_p<preset id>` | one per preset, with its name | transmitter | `T/ir/cmd/run` |

- `infrared` needs Home Assistant 2026.8 or newer; the other entities work with older versions.
- The receiver entity exists only with `irRxPub` on (default off): it is announced when the setting is switched on and removed when it is switched off.
- `dev` is the text from `ha_device()`; without it `{"ids":["<id>"],"name":"<id>"}`. The preset buttons always use only `{"ids":["<id>"]}`, so an own block must have `<id>` in `ids`.

### HOMEd
One device definition for the Custom service 2.2.0 or newer: `<homed prefix>/custom/ir_<id in lower case>`, name `<id> IR`, availability `T/status`.

| Expose | Present with | Use |
|---|---|---|
| `irCode` | any | last received code; *Send* needs a transmitter, *Learn* a receiver |
| `irPreset` | any | select a preset |
| `irSave` | receiver | button: save the learned code |
| `irDelete` | any | button: delete the selected preset |
| `irState` | any | `state` of `T/ir/status` |
| `irRun<preset id>` | transmitter | one button per preset |

- Learning works: the web interface of HOMEd has its own *Learn* and *Send* buttons in the `irCode` field, so there is no separate learn expose. *Learn* goes to `T/ir/cmd/learn` and the code from `T/ir/received` appears in the field. HOMEd shows both buttons always; without the matching part they do nothing.
- A preset name cannot be typed in HOMEd (there is no text expose): use `T/ir/cmd/name`, `rename` or REST.
- HOMEd does not report an unchanged value, so the same code received twice in a row is one update.
- Taken from the HOMEd sources; not yet tried with a running HOMEd.
