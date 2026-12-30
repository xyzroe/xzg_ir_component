#pragma once
#include "../core/ir_int.h"
#include "ir_mqtt.h"
#include "../core/ir_dev.h"
// Pure text builders of the discovery configs (golden files in host_test/golden)
typedef struct { const char *base, *id, *dev; bool tx, rx, listen; } ir_disc_ctx_t; // dev = HA device block as JSON text; listen = continuously
#define IR_HA_FIXED 8
#define IR_HA_LIVE 3 // the first ones; the others are the preset entities of version 0.2, only removed
#define IR_HA_RX 1 // index of the receiver entity
const char *ir_ha_fixed_component(int i, const char **obj);                 // "infrared", object id "ir_tx"
bool ir_ha_fixed_wanted(int i, const ir_disc_ctx_t *c);
void ir_ha_fixed(ir_out_t *o, int i, const ir_disc_ctx_t *c);
void ir_ha_dev(ir_out_t *o, int id, const ir_dev_full_t *d, const ir_disc_ctx_t *c);
void ir_homed_device(ir_out_t *o, const ir_disc_ctx_t *c);
void ir_homed_dev(ir_out_t *o, int id, const ir_dev_full_t *d, const ir_disc_ctx_t *c);
bool ir_own_button(const ir_dev_full_t *d, const char *k);                  // a key of its own, not part of the fan or lamp entity
void ir_key_title(ir_out_t *o, const ir_key_t *k);                          // name, else "Vol up" for vol_up
// Queue, called by ir_mqtt.c in the worker task
void ir_disc_connected(void);
void ir_disc_birth(void);
void ir_disc_dev(int id, bool removed);  // saved device; removed: Home Assistant has to forget its old entities first
bool ir_disc_dev_gone(int id);           // the configs of a deleted device are cleared
bool ir_disc_pending(void);
void ir_disc_tick(void);
const ir_mqtt_io_t *ir_mqtt_io(void);
