# basic example

Sends a NEC code every 10 s and prints what the component would publish over MQTT. No network, no MQTT client and no filesystem
(presets are off): connect those through the function tables described in the component README.

Pins: `idf.py menuconfig`, menu "IR example" (transmitter GPIO4; receiver GPIO34 on the ESP32, GPIO5 on the ESP32-S3; -1 = none).

```sh
idf.py set-target esp32s3
idf.py build
```
