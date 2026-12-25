# xzg_ir_component

IR transmitter and receiver for ESP32 and ESP32-S3 (ESP-IDF 6.1 or newer), made for the [XZG firmware](https://github.com/xyzroe/XZG).

- Raw timings only, one JSON format for MQTT, HTTP and files. No protocol decoding on the device.
- Learning, also of codes with several frames (air conditioners).
- Named presets on a filesystem. A power cut never leaves a broken file.
- MQTT topics, discovery for Home Assistant (MQTT Infrared needs 2026.8 or newer; the preset buttons work with older versions) and HOMEd (Custom service 2.2.0 or newer).
- REST API `/api/ir/*` with the same commands as MQTT.

The component owns no MQTT client, web server, settings or pins. The application passes them in as function tables.

## Use
```yaml
dependencies:
  xyzroe/xzg_ir_component:
    git: https://github.com/xyzroe/xzg_ir_component.git
    version: v0.1.0
```

```c
ir_mqtt_set_io(&mqtt_io);
ir_disc_set_io(&discovery_io);
xzg_ir_start(&(xzg_ir_config_t){.tx_pin = 2, .rx_pin = 38, .root = "/persist/ir", .settings = IR_SETTINGS_DEFAULT});
ir_http_register(server, NULL);      // the server needs httpd_uri_match_wildcard
// MQTT event handler: ir_mqtt_on_connect(), ir_mqtt_on_data(), ir_mqtt_on_ha_birth()
```

Topics, commands and answers: [docs/IR_INTERFACES.md](docs/IR_INTERFACES.md). Functions: `include/`. Example: `examples/basic`.

## Hardware
- Transmitter: IR LED with a transistor or MOSFET and a series resistor, pull-down at the gate or base. Never directly from a GPIO.
- Receiver: 38 kHz module (TSOP48xx type) on 3.3 V, output active low.

## Limits
- 1024 timings and 5 s of air time per request.
- A received frame can have 384 timings on the ESP32 and 1024 on the ESP32-S3. The ESP32 can send longer frames but not learn them.
- The receiver module removes the carrier, so its frequency cannot be measured. Correct it in the preset when the remote does not use 38 kHz.
- Carriers above 60 kHz (Bang & Olufsen, 455 kHz) are refused.
- RMT memory: ESP32 128 symbols for sending and 192 for receiving, ESP32-S3 96 and 144. Less is used when other drivers occupy it.

## Tests
`host_test/run.sh` runs everything except `driver/` on the computer, with sanitizers. `UPDATE=1` writes new golden files.
