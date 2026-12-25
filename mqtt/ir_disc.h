#pragma once
#include "../core/ir_int.h"
#include "ir_mqtt.h"
// Pure text builders of the discovery configs (golden files in host_test/golden)
typedef struct { const char *base, *id, *dev; bool tx, rx, listen; } ir_disc_ctx_t; // dev = HA device block as JSON text; listen = continuously
#define IR_HA_FIXED 8
#define IR_HA_RX 1 // index of the receiver entity
const char *ir_ha_fixed_component(int i, const char **obj);                 // "infrared", object id "ir_tx"
bool ir_ha_fixed_wanted(int i, const ir_disc_ctx_t *c);
void ir_ha_fixed(ir_out_t *o, int i, const ir_disc_ctx_t *c);
void ir_ha_preset(ir_out_t *o, const ir_preset_t *p, const ir_disc_ctx_t *c);
void ir_homed_device(ir_out_t *o, const ir_disc_ctx_t *c);
// Queue, called by ir_mqtt.c in the worker task
void ir_disc_connected(void);
void ir_disc_birth(void);
void ir_disc_changed(int id);        // preset list changed; id = preset to announce again, 0 = none
bool ir_disc_select_pending(void);   // the select options must go out before the state that uses them
bool ir_disc_pending(void);
void ir_disc_tick(void);
const ir_mqtt_io_t *ir_mqtt_io(void);
