#pragma once
// MQTT topics <base>/ir/... and discovery (Home Assistant, HOMEd). Contract: docs/IR_INTERFACES.md
#include <stdbool.h>
#include "esp_err.h"
#ifdef __cplusplus
extern "C" {
#endif

// The host's MQTT client. Called from the worker task. Set before xzg_ir_start().
typedef struct {
    int (*pub)(const char *topic, const char *data, int len, int qos, int retain); // < 0 = failed / not connected
    int (*sub)(const char *topic, int qos);
    const char *(*base)(void);        // base topic, e.g. "XZG"
} ir_mqtt_io_t;
void ir_mqtt_set_io(const ir_mqtt_io_t *io); // pointer is kept

// Discovery settings, read live (polled about once per second): a changed switch or prefix clears / re-sends the configs.
typedef struct {
    bool (*ha_enabled)(void);
    const char *(*ha_prefix)(void);   // "homeassistant"
    bool (*homed_enabled)(void);
    const char *(*homed_prefix)(void);// "homed"
    const char *(*device_id)(void);   // "XZG-1A2B"
    char *(*ha_device)(void);         // HA "dev" block as JSON text, malloc'd (cJSON_PrintUnformatted), freed here. NULL = {"ids":[id],"name":id}
} ir_disc_io_t;
void ir_disc_set_io(const ir_disc_io_t *io); // pointer is kept
// Availability topic of all entities: <base>/status (online / offline), published by the host.

// The next three only copy and queue: call them from the MQTT event handler.
void ir_mqtt_on_connect(void);                // every (re)connect: subscribe, status, presets, discovery
void ir_mqtt_on_ha_birth(void);               // <ha prefix>/status = "online": HA configs again
// true = topic belongs to IR (consumed). Retained messages are consumed and ignored. data is one COMPLETE message.
bool ir_mqtt_on_data(const char *topic, int tlen, const char *data, int dlen, bool retained);

// Helpers for the host's reassembly of messages longer than the client buffer (up to IR_JSON_MAX bytes)
bool ir_mqtt_is_topic(const char *topic, int tlen);                         // <base>/ir/send or <base>/ir/cmd/<name>
void ir_mqtt_reject(const char *topic, int tlen, const char *reason);       // error event for a dropped message; reason = string literal: "tooLong", "busy", "noMem"

#ifdef __cplusplus
}
#endif
