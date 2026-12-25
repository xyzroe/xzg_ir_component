# basic example

Sends a NEC code every 10 s and prints what the component would publish over MQTT, including the discovery messages. There is no MQTT
client and no filesystem (presets are off): connect those as described in the [component README](../../README.md#-integration-api).

It also starts an HTTP server with the REST API `/api/ir/*`, without a login. The example brings up no Wi-Fi or Ethernet, so the API can
be reached only after you add a network interface.

Pins: `idf.py menuconfig`, menu "IR example" (transmitter GPIO4; receiver GPIO34 on the ESP32, GPIO5 on the ESP32-S3; -1 = none).

```sh
idf.py set-target esp32s3   # or: idf.py set-target esp32
idf.py build
idf.py -p PORT flash monitor
```

`set-target` resets the pins to the defaults of the chip.
