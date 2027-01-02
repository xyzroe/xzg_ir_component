#pragma once
// Virtual devices: remote, air conditioner, fan, lamp. Runs in the worker task. JSON: docs/IR_INTERFACES.md
#include "ir_ac.h"

#define IR_DEV_MAX 16
#define IR_DEV_KEYS 64          // keys of one device
#define IR_KEY_ID 16            // characters of a key id: a-z 0-9 _
#define IR_KEY_BYTES 40         // longest key text with the final zero: "fan_only/23.5/medium_high/horizontal"

typedef enum { IR_DEV_REMOTE, IR_DEV_AC, IR_DEV_FAN, IR_DEV_LAMP, IR_DEV_KINDS } ir_dev_kind_t; // "remote" "ac" "fan" "lamp"
extern const char *const ir_dev_kinds[IR_DEV_KINDS + 1];

typedef struct { bool on, osc; uint8_t speed; } ir_fan_state_t; // speed: 1.., the one for "on" when off
typedef struct { bool on; uint8_t lv[2]; } ir_lamp_state_t; // lv: brightness, colour temperature 1..N, 0 = the lamp has none
typedef union { ir_ac_state_t ac; ir_fan_state_t fan; ir_lamp_state_t lamp; } ir_dev_state_t;

typedef struct {                // always in RAM
    uint16_t id;
    uint8_t kind;
    char *name;
    ir_dev_state_t st;          // assumed state, what was sent or received last
    uint8_t ha, homed, state;   // work of the discovery queue, only used in mqtt/
} ir_dev_t;

typedef struct {
    const char *k;              // "vol_up", "cool/23/auto/-"
    const char *name;           // NULL = none
    int preset;                 // 0 = code
    const char *code;           // JSON object for ir_json_req(), not zero terminated
    int code_len;
} ir_key_t;

typedef struct {                // the whole device, from its file; the texts belong to it
    uint8_t kind;
    const char *name;
    const char *room, *room_tpl; // ac: topic and template of a room temperature, NULL = none
    int model;                  // ac: ir_ac_find(), 0 = learned (or unknown in this build: no_model)
    bool no_model;
    ir_ac_caps_t caps;          // ac: of the model, or what the learned keys can do
    int speeds;                 // fan: keys s1..sN
    uint16_t gap_ms;            // pause between the presses of one set: 0 = default, else 50..5000
    uint8_t steps[2], dir[2];   // lamp "br" "ct": steps 0 = none or 2..16; one key: dir 0 = up (not saved), 1 = up, 2 = down
    int nkeys;
    ir_key_t *keys;
    char *mem;                  // internal
} ir_dev_full_t;

void ir_dev_open(const char *root);              // reads the list and the states; NULL = no storage. Also frees the old list
bool ir_dev_unsaved(void); // ir_dev_tick() still has to write states
void ir_dev_tick(void);                          // delayed write of the states
int ir_dev_count(void);
ir_dev_t *ir_dev_at(int i);                      // ascending ids, NULL = end
ir_dev_t *ir_dev_id(int id);
const char *ir_dev_load(int id, ir_dev_full_t *d); // NULL = good; ir_dev_free() always
void ir_dev_free(ir_dev_full_t *d);
const ir_key_t *ir_dev_key(const ir_dev_full_t *d, const char *k);
const char *ir_dev_save(const char *js, int len, int *id); // *id = the new or changed device
const char *ir_dev_remove(int id);
int ir_dev_clear_id(void);                       // removed device whose retained messages must be cleared, 0 = none; survives a restart
void ir_dev_cleared(int id);
void ir_dev_list(ir_out_t *o, bool states);      // T/ir/devices; with the states: GET /api/ir/devices
void ir_dev_state(ir_out_t *o, const ir_dev_t *d); // the state object; nothing for a remote
