#pragma once
// Climate models: state (mode, temperature, fan, swing) <-> frame of an air conditioner. Pure functions, no IDF calls.
// The types and the words are there in every build, the functions only with CONFIG_XZG_IR_CLIMATE. Contract: docs/IR_INTERFACES.md
#include "ir_int.h"

// Numbers are only used in RAM: files, MQTT and HTTP have the words of ir_ac_modes[] ... (core/ir_json.c)
enum { IR_AC_OFF, IR_AC_AUTO, IR_AC_COOL, IR_AC_HEAT, IR_AC_DRY, IR_AC_FAN, IR_AC_MODES };
enum { IR_FAN_AUTO, IR_FAN_QUIET, IR_FAN_LOW, IR_FAN_MID_LOW, IR_FAN_MID, IR_FAN_MID_HIGH, IR_FAN_HIGH, IR_FAN_TURBO, IR_AC_FANS };
enum { IR_SWING_OFF, IR_SWING_V, IR_SWING_H, IR_SWING_BOTH, IR_AC_SWINGS };
extern const char *const ir_ac_modes[IR_AC_MODES + 1], *const ir_ac_fans[IR_AC_FANS + 1], *const ir_ac_swings[IR_AC_SWINGS + 1]; // NULL at the end

typedef struct {
    uint8_t mode, last;       // last: the mode for "on", never IR_AC_OFF
    uint8_t t2;               // temperature, half degrees C (46 = 23 C)
    uint8_t fan, swing;
} ir_ac_state_t;

typedef struct {              // what can be set; bit n = value n of the enums above
    uint8_t modes, fans, swings; // modes always has IR_AC_OFF; fans or swings 0 = no such control
    uint8_t tmin, tmax;       // whole degrees C; both 0 = no temperature
    bool half;                // steps of 0.5
} ir_ac_caps_t;

#if CONFIG_XZG_IR_CLIMATE
int ir_ac_find(const char *name, int len);         // 1.., 0 = unknown. Files keep the name, the number can change with a version
const char *ir_ac_name(int id);                    // NULL = past the end (loop 1.. for the list)
bool ir_ac_beta(int id);                           // no reference vector of a real unit
int ir_ac_proto(int id);                           // number of the protocol, for ir_proto_name()
void ir_ac_caps(int id, ir_ac_caps_t *out);
// State -> frame with checksum. base: a frame scanned from the remote of this unit, NULL = built-in; it gives the bits the
// model does not know. NULL = good, "badValue" = not in the caps, "badCode" = base is of another model.
const char *ir_ac_pack(int id, const ir_ac_state_t *s, const ir_proto_t *base, ir_proto_t *out);
// Frame -> state. false = not this model (protocol, length, checksum, fixed bits). Off: mode IR_AC_OFF, last = the mode of
// the frame if it has one, else unchanged; the same for every other field the frame does not have.
bool ir_ac_unpack(int id, const ir_proto_t *p, ir_ac_state_t *s);
#else
static inline int ir_ac_find(const char *name, int len) { return 0; }
static inline const char *ir_ac_name(int id) { return NULL; }
static inline bool ir_ac_beta(int id) { return false; }
static inline int ir_ac_proto(int id) { return 0; }
static inline void ir_ac_caps(int id, ir_ac_caps_t *out) { *out = (ir_ac_caps_t){0}; }
static inline const char *ir_ac_pack(int id, const ir_ac_state_t *s, const ir_proto_t *base, ir_proto_t *out) { return "noModel"; }
static inline bool ir_ac_unpack(int id, const ir_proto_t *p, ir_ac_state_t *s) { return false; }
#endif
