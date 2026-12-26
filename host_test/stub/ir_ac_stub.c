// Stand-in for core/ir_ac.c with the one model "Coolix". Deleted when the real file is merged.
#include <string.h>
#include "ir_ac.h"

static const uint8_t TEMP[] = {0, 1, 3, 2, 6, 7, 5, 4, 12, 13, 9, 8, 10, 11}; // 17..30 C
static const int8_t MODE[IR_AC_MODES] = {-1, 2, 0, 3, 1, -1}, FAN[IR_AC_FANS] = {5, -1, 4, -1, 2, -1, 1, -1};

int ir_ac_find(const char *name, int len) { return len == 6 && !memcmp(name, "Coolix", 6); }
const char *ir_ac_name(int id) { return id == 1 ? "Coolix" : NULL; }
bool ir_ac_beta(int id) { return false; }
int ir_ac_proto(int id) { return id == 1 ? ir_proto_find("Coolix", 6) : 0; }
void ir_ac_caps(int id, ir_ac_caps_t *out)
{
    *out = (ir_ac_caps_t){.modes = 0x1f, .fans = 1 << IR_FAN_AUTO | 1 << IR_FAN_LOW | 1 << IR_FAN_MID | 1 << IR_FAN_HIGH, .tmin = 17, .tmax = 30};
}
const char *ir_ac_pack(int id, const ir_ac_state_t *s, const ir_proto_t *base, ir_proto_t *out)
{
    ir_ac_state_t x = {0};
    if (base && !ir_ac_unpack(id, base, &x)) return "badCode";
    *out = (ir_proto_t){.id = ir_ac_proto(id), .len = 3, .data = {0xB2, 0x7B, 0xE0}};
    if (s->mode == IR_AC_OFF) return NULL;
    if (s->mode >= IR_AC_MODES || MODE[s->mode] < 0 || s->fan >= IR_AC_FANS || FAN[s->fan] < 0 || s->swing || s->t2 < 34 || s->t2 > 60 || s->t2 & 1) return "badValue";
    out->data[1] = FAN[s->fan] << 5 | 0x1F;
    out->data[2] = TEMP[s->t2 / 2 - 17] << 4 | MODE[s->mode] << 2;
    return NULL;
}
bool ir_ac_unpack(int id, const ir_proto_t *p, ir_ac_state_t *s)
{
    if (id != 1 || p->id != ir_ac_proto(1) || p->len != 3 || p->data[0] != 0xB2) return false;
    if (p->data[1] == 0x7B && p->data[2] == 0xE0) { s->mode = IR_AC_OFF; return true; }
    int m = 0, f = 0, t = 0;
    while (m < IR_AC_MODES && MODE[m] != (p->data[2] >> 2 & 3)) m++;
    while (f < IR_AC_FANS && FAN[f] != p->data[1] >> 5) f++;
    while (t < 14 && TEMP[t] != p->data[2] >> 4) t++;
    if (m == IR_AC_MODES || f == IR_AC_FANS || t == 14) return false;
    *s = (ir_ac_state_t){.mode = m, .last = m, .t2 = (17 + t) * 2, .fan = f};
    return true;
}
