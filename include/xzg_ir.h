#pragma once
// xzg_ir_component: IR transmitter / receiver with named presets, raw timings and (CONFIG_XZG_IR_PROTOCOLS) protocols.
// The component owns no MQTT client, web server, settings or pins: the host application passes them in.
// Topics, JSON formats, commands: docs/IR_INTERFACES.md
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#ifdef __cplusplus
extern "C" {
#endif

#define IR_TIMINGS_MAX 1024      // timings of one code
#define IR_TIMING_US_MAX 500000  // one mark or space
#define IR_AIR_US_MAX 5000000    // one request, including all repeats
#define IR_TIMES_MAX 10
#define IR_MOD_MIN 20000         // 0 = no carrier is allowed too
#define IR_MOD_MAX 60000
#define IR_MOD_DEFAULT 38000
#define IR_REPEAT_GAP_US 40000   // pause between repeats (times > 1) of a code that ends with a mark
#define IR_NAME_CHARS 32         // preset name: 1-32 characters (UTF-8) ...
#define IR_NAME_BYTES 96         // ... in at most 96 bytes, without the final zero
#define IR_NEW_PRESET "New preset" // reserved name, option of the preset select
#define IR_LEARN_MS 30000
#define IR_JSON_MAX 8192         // longest request (MQTT message or HTTP body)

#define IR_DATA_MAX 64           // bytes of a byte protocol (AC)
typedef struct {
    uint8_t id;                  // protocol index, 1..; 0 = raw (not used in ir_code_t)
    uint8_t len;                 // byte protocols: bytes in data; 0 = address/command protocol
    bool repeat;                 // decoded repeat frame (NEC); never encoded
    uint32_t address, command;
    uint8_t data[IR_DATA_MAX];
} ir_proto_t;

typedef struct {
    int32_t *timings;    // us, positive = on, negative = off, alternating, starts positive
    uint16_t n;
    uint32_t modulation; // Hz, 0 = no carrier
    uint8_t times;       // complete sends, 1..IR_TIMES_MAX (0 = 1, or the default of the protocol)
    ir_proto_t *proto;   // NULL = raw; else a protocol code: timings, n and modulation are made from it
} ir_code_t;

// JSON names (web form, cmd/settings, GET /api/ir/settings): irDuty irIdle irJoin irMute irRxHz irRxPub
typedef struct {
    uint8_t duty;    // irDuty  25-50 %, carrier duty
    uint8_t idle;    // irIdle  5-32 ms, silence that ends a frame
    uint8_t join;    // irJoin  0-200 ms, learning: frames with a pause up to this are one code
    uint16_t mute;   // irMute  0-1000 ms, receiver off while sending and this long after; 0 = stays on (loopback test)
    uint32_t rx_hz;  // irRxHz  20000-60000 Hz, reported for received codes (a receiver module removes the carrier)
    bool rx_pub;     // irRxPub listen continuously: receive and publish every code; false = the receiver runs only while learning
} ir_settings_t;
#define IR_SETTINGS_DEFAULT { .duty = 33, .idle = 10, .join = 100, .mute = 50, .rx_hz = 38000, .rx_pub = false }

// All callbacks run in the worker task of the component unless noted; they must not call xzg_ir_command() with a reply.
typedef struct {
    int tx_pin, rx_pin;               // < 0 = not fitted
    bool tx_inverted;                 // true = LED on at low level
    bool rx_inverted;                 // false = usual receiver module, output active LOW; true = active high
    const char *root;                 // preset directory, "/persist/ir" (created when missing); NULL = presets off
    uint16_t max_presets;             // 0 = 24
    uint32_t max_bytes;               // space for all presets, 0 = 48 KB (counted in 4 KB blocks above 512 B)
    size_t (*fs_free)(void);          // free bytes of that filesystem; saving is refused below 32 KB. NULL = not checked
    bool (*blocked)(void);            // true = update or flash mode: sending refused (any task). NULL = never
    ir_settings_t settings;           // start values; out of range values fall back to the default
    void (*settings_changed)(const ir_settings_t *s);       // changed by cmd/settings: store them. Not called for xzg_ir_set_settings()
    void (*notify)(const char *event, const char *json);    // browser stream (SSE): "ir_status" and "ir_event", same JSON as the MQTT topics
    void (*received)(const char *json, size_t n);           // every received code, JSON of T/ir/received, also without MQTT; must not block
} xzg_ir_config_t;

// Call once, before the MQTT client starts, also when no pin is set: presets can be edited without IR parts. Without pins
// there is no RMT channel and no permanent task (a short-lived one serves requests). The struct is copied, the strings too.
// ESP_ERR_NO_MEM: not enough free heap (CONFIG_XZG_IR_MIN_FREE_HEAP), IR is off but presets work. Other errors: RMT or pin.
esp_err_t xzg_ir_start(const xzg_ir_config_t *cfg);

// Copies and queues a code, any task. ESP_ERR_INVALID_ARG = bad code, ESP_ERR_INVALID_STATE = not started or no transmitter,
// ESP_ERR_NO_MEM = request queue full or no memory. ESP_OK = queued only: "blocked", "busy" (four codes already wait) and
// "sendFailed" are found later in the worker task and arrive as an error event (T/ir/event, notify), not as a return value.
esp_err_t xzg_ir_send(const ir_code_t *code);

// Settings, any task. They apply without a restart.
void xzg_ir_get_settings(ir_settings_t *out);
esp_err_t xzg_ir_set_settings(const ir_settings_t *s); // ESP_ERR_INVALID_ARG = out of range, nothing changed

// Reply of a command: the same object that goes to T/ir/event, or the asked data.
typedef struct {
    char *json;         // malloc'd, free with xzg_ir_reply_free(); NULL = no memory
    const char *reason; // NULL = done, else a static error reason ("notFound", ...)
} ir_reply_t;

// One command layer for MQTT and HTTP. name: send run learn save rename delete get select name settings, and the
// read-only status, presets (these two publish no event). json need not be zero terminated.
// reply != NULL: waits for the result (not from the MQTT task or a callback of this component).
// reply == NULL: only queues; the result goes to T/ir/event.
// Returns ESP_OK when the command was run / queued (see reply->reason), ESP_ERR_NO_MEM / ESP_ERR_INVALID_STATE otherwise.
esp_err_t xzg_ir_command(const char *name, const char *json, int len, ir_reply_t *reply);
void xzg_ir_reply_free(ir_reply_t *reply);

#ifdef __cplusplus
}
#endif
