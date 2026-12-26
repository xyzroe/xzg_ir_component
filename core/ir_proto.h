#pragma once
// Protocol codec: fields <-> raw timings. Pure functions, no IDF calls, any task. Built only with CONFIG_XZG_IR_PROTOCOLS.
#include "xzg_ir.h"

int ir_proto_find(const char *name, int len);      // 0 = unknown
const char *ir_proto_name(int id);                 // NULL = past the end (loop 1.. for the list)
bool ir_proto_has_data(int id);                    // byte protocol (uses data/len)
const char *ir_proto_check(const ir_proto_t *p);   // NULL = good, else "badCode"
const char *ir_proto_encode(const ir_proto_t *p, ir_code_t *out); // malloc'd timings, n, modulation; times untouched; NULL = good
bool ir_proto_decode(const int32_t *t, int n, ir_proto_t *out);   // false = not recognised
uint32_t ir_proto_hash(const ir_proto_t *p);       // fingerprint for matching (id+fields)
