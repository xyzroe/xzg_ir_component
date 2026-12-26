// Stand-in until core/ir_proto.c is there: NEC (8 bit address) and a byte protocol without a decoder
#include <stdlib.h>
#include <string.h>
#include "ir_proto.h"

static const char *const NAMES[] = {"NEC", "DaikinAc"};
const char *ir_proto_name(int id) { return id >= 1 && id <= 2 ? NAMES[id - 1] : NULL; }
int ir_proto_find(const char *name, int len)
{
    for (int i = 0; i < 2; i++)
        if (strlen(NAMES[i]) == (size_t)len && !memcmp(name, NAMES[i], len)) return i + 1;
    return 0;
}
bool ir_proto_has_data(int id) { return id == 2; }
const char *ir_proto_check(const ir_proto_t *p)
{
    return p->id == 1 && p->address < 256 && p->command < 256 ? NULL : p->id == 2 && p->len ? NULL : "badCode";
}
const char *ir_proto_encode(const ir_proto_t *p, ir_code_t *out)
{
    uint8_t nec[4] = {p->address, ~p->address, p->command, ~p->command};
    const uint8_t *b = p->id == 2 ? p->data : nec;
    const int bits = p->id == 2 ? p->len * 8 : 32;
    int32_t *t = malloc((3 + 2 * bits) * sizeof(*t));
    if (!t) return "noMem";
    t[0] = 9000;
    t[1] = -4500;
    for (int i = 0; i < bits; i++)
    {
        t[2 + 2 * i] = 562;
        t[3 + 2 * i] = b[i / 8] >> (i % 8) & 1 ? -1687 : -562;
    }
    t[2 + 2 * bits] = 562;
    out->timings = t;
    out->n = 3 + 2 * bits;
    out->modulation = 38000;
    return NULL;
}
static bool near(int32_t v, int32_t w) { return abs(v - w) <= abs(w) / 4; }
bool ir_proto_decode(const int32_t *t, int n, ir_proto_t *out)
{
    uint32_t v = 0;
    memset(out, 0, sizeof(*out));
    out->id = 1;
    if (n < 3 || !near(t[0], 9000)) return false;
    if (n == 3) return out->repeat = near(t[1], -2250);
    if (n != 67 || !near(t[1], -4500)) return false;
    for (int i = 0; i < 32; i++)
    {
        if (!near(t[2 + 2 * i], 562)) return false;
        if (near(t[3 + 2 * i], -1687)) v |= 1u << i;
        else if (!near(t[3 + 2 * i], -562)) return false;
    }
    out->address = v & 255;
    out->command = v >> 16 & 255;
    return (v >> 8 & 255) == (out->address ^ 255) && v >> 24 == (out->command ^ 255);
}
uint32_t ir_proto_hash(const ir_proto_t *p)
{
    uint32_t h = p->id * 0x10001u + p->address * 257 + p->command;
    for (int i = 0; i < p->len; i++) h = h * 31 + p->data[i];
    return h;
}
