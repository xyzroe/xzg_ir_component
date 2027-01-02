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

## Virtual devices
A remote, an air conditioner, a fan or a lamp made of codes. They are added and changed only over HTTP (the web page), used over HTTP and MQTT.
One device is one file `d<id>.json` next to the presets, at most 8192 bytes, and counts in `maxBytes`. At most 16 devices with 64 keys each.
Ids are shared with the presets and are never used again.
```json
{"id":31,"kind":"remote","name":"TV","tpl":"tv","keys":[
  {"k":"power","code":{"protocol":"NEC","address":4,"command":8}},
  {"k":"c1","name":"Netflix","ic":"star","preset":9}]}
{"id":32,"kind":"ac","name":"Bedroom","model":"Coolix","base":{"protocol":"Coolix","data":"B21FC8"},
 "roomTopic":"zigbee2mqtt/bedroom","roomTpl":"{{ value_json.temperature }}"}
{"id":33,"kind":"ac","name":"Office","keys":[{"k":"off","preset":11},{"k":"cool/23/auto/-","preset":12}]}
{"id":34,"kind":"fan","name":"Fan","keys":[{"k":"power","code":{}},{"k":"s1","code":{}},{"k":"s2","code":{}},{"k":"osc","code":{}}]}
{"id":40,"kind":"lamp","name":"Lamp","br":5,"brDir":"up","ct":3,"keys":[{"k":"power","code":{}},{"k":"br","code":{}},{"k":"ct_up","code":{}},{"k":"ct_down","code":{}}]}
```
(`{}` stands for a code.)
- `name`: like a preset name, but two devices may have the same.
- `keys`: `k` unique in the device, 1-16 characters `a-z` `0-9` `_`; `name` (optional) 1-32 characters. Each key has either `code`, a [protocol code](#protocol) (raw is refused with `badCode`), or `preset`, the id of a preset. That a preset exists is checked when the key is used (`notFound`).
- `tpl` (device) and `ic` (key): up to 16 characters `a-z` `0-9` `_` `-` for the web page. The component only keeps them.
- Unknown keys of the JSON are dropped. Refused: `badValue` for a wrong kind, key id, layout or set of keys, `tooLong` for more than 64 keys or a file above 8192 bytes, `noSpace` for a 17th device, `badCode` for a `base` of another model.
- **Fan**: `s1` ... `s12` are the speeds, without gaps, at least one. `off` switches it off, `power` toggles, one of the two is needed; `osc` toggles the oscillation. Other keys are plain buttons.
- **Lamp**: `power` toggles, or `on` + `off` (all three allowed). Brightness `br` and colour temperature `ct` are optional: the field is the number of steps N (2..16) and needs keys: `br_up` + `br_down` (stop at 1 and N) or one `br` key that cycles (after the end the other end). One key with N > 2 also needs `brDir` `"up"` or `"down"`: where one press moves; it is dropped otherwise. The same for `ct` (`ct_up`, `ct_down`, `ct`, `ctDir`). A field without keys or keys without the field: `badValue`. Other keys are buttons. An older firmware does not know `lamp` and skips such a file.
- **Air conditioner with a `model`** (a name of `ac_models`): no `keys`. `base` (optional) is a code scanned from the remote of the unit; it gives the bits that the model does not know.
- **Air conditioner without `model`** = learned: each key is a whole state, `off` or `<mode>/<temperature>/<fan>/<swing>`, `-` for a part that the unit does not have. What it can do follows from its keys. The nearest key is sent: the mode must fit, then fan, swing and temperature count in this order; the state takes the values of that key. No key of this mode: `notLearned`. With keys only for 22 and 26 a step from 22 to 23 goes back to 22: offer only learned temperatures.
- `roomTopic` and `roomTpl` (up to 128 characters each, only `ac`) go into the Home Assistant config as current temperature, nothing else uses them.
- `gap` (50..5000 ms, optional, any device that sends several presses in one `set`): pause between the presses; without it 40 ms, a lamp `CONFIG_XZG_IR_PRESS_GAP_MS`.

Words: mode `off` `auto` `cool` `heat` `dry` `fan_only`; fan `auto` `quiet` `low` `medium_low` `medium` `medium_high` `high` `turbo`; swing `off` `vertical` `horizontal` `both`.

### State
```json
{"mode":"off","last":"cool","temp":23,"fan":"auto","swing":"off"}
{"on":false,"speed":2,"osc":false}
{"on":false,"br":5,"ct":1}
```
First an `ac`, then a `fan`; a `remote` has none. Assumed: what was sent last, or received from the same `model` while `irRxPub` is on. `last` is the mode, `speed` the speed for `"on":true`. `temp`, `fan`, `swing` are missing when the device has no such control. States are written to flash 5 s after the last change, not while sending.

### Air conditioner models
`GET /api/ir/ac_models`, `[]` when built without `CONFIG_XZG_IR_CLIMATE`:
```json
[{"model":"Coolix","protocol":"Coolix","beta":false,
  "caps":{"modes":["off","auto","cool","heat","dry"],"fans":["auto","low","medium","high"],"swings":[],"tmin":17,"tmax":30,"step":1}}]
```
`beta`: never checked against a frame of a real unit. `tmin` and `tmax` 0: no temperature. `step`: 1 or 0.5.

## MQTT
| Topic | Dir | Retained | Content |
|---|---|---|---|
| `T/ir/status` | out | yes | see below |
| `T/ir/presets` | out | yes | `[{"id":3,"name":"TV power","n":68,"modulation":38000,"times":1}]`; protocol codes also have `protocol` and, without `data`, `address` and `command` |
| `T/ir/received` | out | no | a [received](#received) code |
| `T/ir/event` | out | no | result of each command |
| `T/ir/devices` | out | yes | `[{"id":31,"kind":"remote","name":"TV","keys":["power","c1"]}]`, `ac` without `keys` |
| `T/ir/dev/<id>/state` | out | yes | a [state](#state), not for a remote |
| `T/ir/send` | in | - | a code |
| `T/ir/cmd/<name>` | in | - | a command |
| `T/ir/dev/<id>/press` | in | - | id of a key, plain text: command `press` |
| `T/ir/dev/<id>/set` | in | - | JSON: command `set` without `dev` |
| `T/ir/dev/<id>/set/<field>` | in | - | plain value of one field, `cool`, `23.5`, `true` |

Subscriptions: `T/ir/send`, `T/ir/cmd/+`, `T/ir/dev/+/press`, `T/ir/dev/+/set`, `T/ir/dev/+/set/+`. Retained incoming messages are ignored. These topics and the subscriptions use QoS 0.

A request is at most 8192 bytes, over MQTT and HTTP; a longer one is refused with `tooLong`.

The host publishes `T/status` (`online` / `offline`, retained), the availability topic of all entities.

### Status
```json
{"tx":true,"rx":true,"listen":false,"state":"idle","count":7,"max":24,"bytes":9216,"maxBytes":49152,
 "storage":true,"learned":false,"last":68,"sent":41,"received":12,"errors":0,"err":""}
```
- `tx`, `rx`: part fitted. `listen`: the receiver is in use (`irRxPub` on, or learning); the short pauses while sending are not shown.
- `state`: `idle`, `learning`, `learned` (the last code was learned and is not saved as a preset yet), `sending`, `error` (the last command failed; until the next command).
- `last`: number of timings of the last received code, 0 = none.
- Only `GET /api/ir/status` also has `"protocols":["NEC","Sony",...]` (codes with `address` and `command`) and `"dataProtocols":["DaikinAc",...]` (codes with `data`): all names this build can encode and decode, both empty when built without protocols. MQTT and SSE leave the two lists out (about 2 KB that never change).
- `err`: reason of the last error, stays until the next error-free command (a successful `get` does not clear it) or a learned code.

### Commands
`T/ir/cmd/<name>` and `POST /api/ir/<name>` take the same payload. The commands that change presets or devices (`save` `rename` `delete` `dev_save` `dev_delete`) work only over HTTP; over MQTT they are refused with `webOnly`.

| Name | Payload | Effect |
|---|---|---|
| `send` | a code | send (MQTT: `T/ir/send`) |
| `run` | `3`, `{"id":3}`, `{"name":"TV power"}` | send a preset |
| `learn` | any; `false` stops | wait up to 30 s for a code |
| `save` | `{"name":..,"timings":[..],"modulation":..,"times":..}` | create; without a name: `IR <id>` |
| `save` | `{"name":..,"protocol":..,"address":..,"command":..,"times":..}` | the same with a protocol code |
| `save` | `{"name":..,"last":true}` | create from the last received code: as protocol code when it was recognised, else raw. `"raw":true` always stores the timings |
| `save` | `{"id":3, ...}` | change; missing fields stay as they are; `"last":true` takes the last received code |
| `rename` | `{"id":3,"name":".."}` | rename |
| `delete` | `3`, `{"id":3}`, `{"name":"TV power"}` | delete |
| `get` | `3`, `{"id":3}`, `{"name":"TV power"}`, `{"last":true}` | the full code |
| `settings` | any of `irDuty` `irIdle` `irJoin` `irMute` `irRxHz` `irRxPub` | change settings; one bad value = nothing changes |
| `press` | `{"dev":31,"k":"power"}` | send a key of a remote or fan. Fan: `off`, `power`, `s1`.. and `osc` also change the state; lamp: `power`, `on`, `off` and, while on, `br*` `ct*` one step |
| `set` | `{"dev":32,"mode":"cool","temp":23,"fan":"auto","swing":"off"}` | air conditioner: change some fields and send the whole state. `"on":true` = `last` mode, `"on":false` = `off`. Off is sent also when the state is off already: the unit may be on. Other fields while it is off: only the state changes, nothing is sent |
| `set` | `{"dev":34,"on":true,"speed":2,"osc":true}` | fan: sends the keys of the changed fields. A speed above 0 also switches it on, 0 = off. Switching on uses `power`, without that key the speed. No key for a field: `notLearned` `on` and `osc` also accept `"toggle"` (flips the assumed state, also with `sync`). |
| `set` | `{"dev":40,"on":true,"br":3,"ct":1}` | lamp: sends the presses from the assumed level to the wanted one (power first, then `br`, then `ct`), with `CONFIG_XZG_IR_PRESS_GAP_MS` (300) between presses. A level also switches it on; `"on":false` with a level = `badValue`. New lamp: off, `br` N, `ct` 1 |
| `set` | `{"dev":40,"br":3,"sync":true}` | any `ac` / `fan` / `lamp`: takes the fields into the state and publishes it, sends nothing (also without a transmitter). To correct the assumed state |
| `dev_save` | a [device](#virtual-devices) | create, or with `id` replace the whole device |
| `dev_delete` | `{"id":31}` | delete; its presets stay |
| `ac_identify` | a protocol code or `{"last":true}` | the models that fit, the best first. Reads only: no event over HTTP; over MQTT the answer is the event |

### Events (also the HTTP answers)
```text
{"event":"sending","id":3}      accepted (id only for run)
{"event":"sent","id":3}         air time over (MQTT and SSE only)
{"event":"learning"}            {"event":"learned","n":68}     {"event":"learnStopped"}
{"event":"saved","id":3,"name":"TV power"}   {"event":"renamed","id":3,"name":".."}   {"event":"deleted","id":3}
{"event":"preset","id":3,"name":"TV power","timings":[..],"modulation":38000,"times":1}
{"event":"preset","id":4,"name":"TV mute","modulation":38000,"protocol":"NEC","address":4,"command":9,"times":1}
{"event":"last","timings":[..],"modulation":38000}   and the other fields of a received code
{"event":"settings","irDuty":33, ...}
{"event":"sending","dev":31,"k":"power"}      answer of press
{"event":"state","dev":32,"state":{..}}       answer of set, of press when it changed the state, and after a received code
{"event":"dev_saved","id":31}                 {"event":"dev_deleted","id":31}
{"event":"identified","models":[{"model":"Coolix","state":{..}}]}      answer of ac_identify, [] = none
{"event":"error","cmd":"save","reason":"noSpace"}
```
Reasons: `badJson` `badTimings` `badCode` `noProtocols` `badName` `badValue` `nameUsed` `notFound` `noLast` `busy` `blocked` `noTx` `noRx` `noSpace` `noStorage` `tooLong` `timeout` (nothing learned in 30 s) `noMem` `unknownCmd` `sendFailed` `webOnly` `notLearned` `noModel` (the model of the device is not in this build).

Over HTTP `get` publishes no event. All other commands publish their result on MQTT and SSE too.

### Details
- Names: 1-32 characters (up to 96 bytes UTF-8), unique (`nameUsed`), spaces at the ends are removed. Control characters and invalid UTF-8 are refused (`badName`; `badJson` for an unescaped control character inside JSON).
- Learning again (`last` or `timings` for an existing `id`) keeps the carrier (raw) and `times` of the preset unless they are given, if the preset was raw and the new code is too, or both have the same protocol.
- While learning, at most 3 identical frames in a row are joined (held key). The result comes `irJoin` + 500 ms after the last frame; with `irJoin` 0 at once.
- Frames below 6 timings are noise, except repeat frames within 200 ms after their code. At most 5 received codes per second are published, repeat frames only among the first 3; all codes are counted, repeat frames are not.
- `irRxPub` = listen continuously, default `false`. Off: the receiver hardware is stopped and runs only while learning (started by `learn`, stopped by a learned code, an error, `learn` `false` or after 30 s). Nothing else is received, counted or published; the learned code still goes to `T/ir/received`.
- The receiver is stopped before a code is sent and starts again `irMute` ms after the end of the last one (repeats and waiting codes included), also while learning. A code that was being received then is dropped and learning waits for a new one; so is the rest of a code that began before the receiver started.
- After each code the transmitter waits 40 ms (a code that ends with a space: that space), so that two commands in a row do not run together. The keys of one `set` are sent all or none.
- A single mark followed by a space of up to 40 ms belongs to the next code when that has at least 64 timings (`SamsungAc`, `DaikinArc`), also with a shorter `irIdle`.
- `irMute` 0 leaves the receiver on while sending: for a loopback test of the own transmitter.
- Four codes can wait behind the one being sent, then `busy`.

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
| `GET /api/ir/devices` | the list of `T/ir/devices`, `ac`, `fan` and `lamp` also with `state` |
| `GET /api/ir/device?id=31` | the device as it was saved, and its `state` |
| `GET /api/ir/ac_models` | the [models](#air-conditioner-models) |
| `GET /api/ir/export` | `{"presets":[{"id":3,"name":"..","timings":[..],"modulation":38000,"times":1}, ...]}` (protocol codes with their fields instead of `timings`), sent as a download (`Content-Disposition`, `ir-presets.json`) |
| `POST /api/ir/<command>` | the event object |

Errors: the `error` object with status 400, 404 (`notFound`, `noLast`, `unknownCmd`, `notLearned`), 409 (`busy`, `blocked`, `nameUsed`, `noTx`, `noRx`), 413 (`tooLong`), 507 (`noSpace`, `noStorage`), 500 (`noMem`, `sendFailed`).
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
| `sensor` / `ir_state` | IR status | any | `T/ir/status` |

Each virtual device is one message for a device of its own, `<ha prefix>/device/<id>-ir_d<device id>/config`, only with a transmitter:
- `dev`: `ids` `["<id>-ir_d<device id>"]`, `name`, `via_device` `<id>`. `o`: `{"name":"xzg_ir_component"}`. `avty_t` for all.
- `cmps`: the id of a component is the key or `ac` / `fan` / `lamp`, `uniq_id` = `<id>-ir_d<device id>-<component id>`.
- remote: one `button` per key, `T/ir/dev/<device id>/press`. Name: `name` of the key, else its id (`vol_up` = `Vol up`).
- `ac`: one `climate`, commands to `.../set/mode` `temp` `fan` `swing`, states from `.../state`; only the controls the device has. The power topic is `.../set/on`: `climate.turn_on` brings the last mode back.
- `fan`: one `fan`, commands to `.../set/on` `speed` `osc`, states from `.../state`, and a `button` for each key that is not `off`, `power`, `osc` or a speed. No speed control with a single speed (Home Assistant refuses that range); an own key with the id `fan` gets no button.
- `lamp`: one `light` (default schema), commands to `.../set/on`, `.../set/br` (`bri_scl` = N) and `.../set/ct` (Kelvin, ct 1..N = 2700..6500 K linear), states from `.../state`; only what the lamp has. A `button` for each key that is not `power`, `on`, `off`, `br*` or `ct*`.
- A device that lost keys or changed its kind is removed with an empty message first: Home Assistant 2026.8 keeps components that are only missing. When the gateway restarts before it could send that (broker away), the old buttons stay until the device is saved again without a key or deleted.

The entities of version 0.2 for presets (`ir_preset` `ir_name` `ir_learn` `ir_save` `ir_delete` `ir_p<preset id>`) are removed once after the update.

- `infrared` needs Home Assistant 2026.8 or newer; the other entities work with older versions.
- The receiver entity exists only with `irRxPub` on (default off): it is announced when the setting is switched on and removed when it is switched off.
- `dev` is the text from `ha_device()`; without it `{"ids":["<id>"],"name":"<id>"}`. An own block must have `<id>` in `ids`: the virtual devices point to it.

### HOMEd
One device definition for the Custom service 2.2.0 or newer: `<homed prefix>/custom/ir_<id in lower case>`, name `<id> IR`, availability `T/status`.

| Expose | Present with | Use |
|---|---|---|
| `irCode` | any | last received code; *Send* needs a transmitter, *Learn* a receiver |
| `irState` | any | `state` of `T/ir/status`, without `learning` and its timeout: HOMEd sends all values when one changes, and its page would take the old code for the learned one |

- Each virtual device is a definition of its own, `<homed prefix>/custom/ir_<id in lower case>_d<device id>`. Topics as for Home Assistant.
  - Name: `TV (XZG-1A2B d31)`, because HOMEd refuses a second device with the same name. HOMEd keeps the first name: a later rename does not arrive there.
  - Remote, and the other keys of a fan: buttons `irKey-<key id>` with `-` instead of `_` (`irKey-vol-up`), as the HOMEd page cuts names at `_`.
  - `ac`: `thermostat` with `systemMode`, `targetTemperature`, `fanMode`, `swingMode`, only what the device has. The mode `fan_only` is called `fan` in HOMEd.
  - `fan`: `switch`, `speed` (with two or more speeds), `oscillation`.
  - `lamp`: `light` with the options `level` (0..255, scaled to 1..N in the bindings) and `colorTemperature` (mired 370..153 = ct 1..N); names as in HOMEd `expose.cpp` `LightObject`.
- Learning works: the web interface of HOMEd has its own *Learn* and *Send* buttons in the `irCode` field, so there is no separate learn expose. *Learn* goes to `T/ir/cmd/learn` and the code from `T/ir/received` appears in the field. HOMEd shows both buttons always; without the matching part they do nothing.
- HOMEd does not report an unchanged value, so the same code received twice in a row is one update.
- Tried with HOMEd Custom 2.2.0 and Web 2.25.2.
