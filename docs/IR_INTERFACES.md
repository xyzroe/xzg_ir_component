# IR interfaces

`T` = base topic of the host's MQTT client (`XZG`).

## Code
```json
{"timings":[9000,-4500,562,-1687,562],"modulation":38000,"times":1}
```
- `timings`: 1-1024 whole numbers in µs, first positive (on), alternating signs, each up to 500000.
- `modulation`: 0 (no carrier) or 20000-60000 Hz, default 38000.
- `times`: 1-10 complete sends, default 1. A code that ends with a mark gets a 40 ms pause between two sends; one that ends with a space uses that space.
- At most 5 s of air time per request, including `times` and pauses.
- `repeat_count` and unknown keys are ignored. Home Assistant already puts the repeats into `timings`.

## MQTT
| Topic | Dir | Retained | Content |
|---|---|---|---|
| `T/ir/status` | out | yes | see below |
| `T/ir/presets` | out | yes | `[{"id":3,"name":"TV power","n":68,"modulation":38000,"times":1}]` |
| `T/ir/received` | out | no | `{"timings":[..],"modulation":38000}` |
| `T/ir/event` | out | no | result of each command |
| `T/ir/send` | in | - | a code |
| `T/ir/cmd/<name>` | in | - | a command |

Subscriptions: `T/ir/send`, `T/ir/cmd/+`. Retained incoming messages are ignored.

### Status
```json
{"tx":true,"rx":true,"state":"idle","preset":"New preset","name":"","count":7,"max":24,"bytes":9216,"maxBytes":49152,
 "storage":true,"learned":false,"last":68,"sent":41,"received":12,"errors":0,"err":""}
```
- `state`: `idle`, `learning`, `learned` (a learned code waits for save), `sending`, `error` (the last command failed; until the next command).
- `preset`: name of the selected preset or `New preset`. `name`: drafted name. `last`: number of timings of the last received code, 0 = none.
- `err`: reason of the last error, stays until the next error-free command.

### Commands
`T/ir/cmd/<name>` and `POST /api/ir/<name>` take the same payload.

| Name | Payload | Effect |
|---|---|---|
| `send` | a code | send (MQTT: `T/ir/send`) |
| `run` | `3`, `{"id":3}`, `{"name":"TV power"}` | send a preset |
| `learn` | any; `false` stops | wait up to 30 s for a code |
| `save` | `{"name":..,"timings":[..],"modulation":..,"times":..}` | create; without a name: `IR <id>` |
| `save` | `{"name":..,"last":true}` | create from the last received code |
| `save` | `{"id":3, ...}` | change; missing fields stay as they are; `"last":true` takes the last received code |
| `save` | anything that is not a JSON object | the learned code into the selected preset, with the drafted name |
| `rename` | `{"id":3,"name":".."}` | rename |
| `delete` | `3`, `{"id":3}`; anything else that is no object = selected preset | delete |
| `get` | `3`, `{"id":3}`, `{"last":true}` | the full code |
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
{"event":"last","timings":[..],"modulation":38000}
{"event":"selected","id":3,"name":"TV power"}  (id 0 = New preset)   {"event":"name","name":".."}
{"event":"settings","irDuty":33, ...}
{"event":"error","cmd":"save","reason":"noSpace"}
```
Reasons: `badJson` `badTimings` `badName` `badValue` `nameUsed` `notFound` `noLast` `busy` `blocked` `noTx` `noRx` `noSpace` `noStorage` `tooLong` `timeout` (nothing learned in 30 s) `noMem` `unknownCmd` `sendFailed`.

Over HTTP `get` publishes no event. All other commands publish their result on MQTT and SSE too.

### Details
- Names: 1-32 characters (up to 96 bytes UTF-8), unique, spaces at the ends are removed.
- Learning again (`save` button, `last`, or `timings` for an existing `id`) keeps the carrier and `times` of the preset unless they are given.
- The learned code is used up by a successful save. A second press then only changes the name.
- While learning, at most 3 identical frames in a row are joined (held key). The result comes `irJoin` + 500 ms after the last frame; with `irJoin` 0 at once.
- Frames below 6 timings are noise. At most 5 received codes per second are published, all are counted.
- `irMute` 0 switches the muting off completely, also while sending: for a loopback test of the own transmitter.
- Four codes can wait behind the one being sent, then `busy`.
- `T/ir/status` with a new preset name is held back until the select options were announced to Home Assistant.

## HTTP
| Request | Answer |
|---|---|
| `GET /api/ir/status` `/presets` `/settings` | the objects above (settings without `event`) |
| `GET /api/ir/preset?id=3` or `?last=1` | the `preset` / `last` object |
| `GET /api/ir/export` | `{"presets":[{"id":3,"name":"..","timings":[..],"modulation":38000,"times":1}, ...]}` |
| `POST /api/ir/<command>` | the event object |

Errors: the `error` object with status 400, 404 (`notFound`, `noLast`, `unknownCmd`), 409 (`busy`, `blocked`, `nameUsed`, `noTx`, `noRx`), 413 (`tooLong`), 507 (`noSpace`, `noStorage`), 500 (`noMem`, `sendFailed`).
Import = one `POST /api/ir/save` per preset, without the `id`.

## SSE
The host forwards `notify(event, json)`: `ir_status` (status object, on each change) and `ir_event` (event object).
