// Stand-in for core/ir_dev.c: knows only the devices of devices.h, in RAM. Deleted when the real file is merged.
#include <stdlib.h>
#include <string.h>
#include "ir_dev.h"
#include "../devices.h"

static const struct { const char *js; ir_dev_full_t d; ir_key_t k[5]; ir_dev_state_t st; } KNOWN[] = {
    {DEV_REMOTE, {.kind = IR_DEV_REMOTE, .name = "TV \"1\"", .nkeys = 3}, {{"power", .preset = 1}, {"vol_up", .preset = 2}, {"c1", "Netflix", 3}}, {{0}}},
    {DEV_AC, {.kind = IR_DEV_AC, .name = "Bedroom", .room = "zigbee2mqtt/bedroom", .room_tpl = "{{ value_json.temperature }}", .nkeys = 4,
              .caps = {1 << IR_AC_OFF | 1 << IR_AC_COOL | 1 << IR_AC_HEAT, 1 << IR_FAN_AUTO | 1 << IR_FAN_LOW, 0, 22, 26, false}},
     {{"off", .preset = 4}, {"cool/22/auto/-", .preset = 5}, {"cool/26/auto/-", .preset = 6}, {"heat/22/low/-", .preset = 7}},
     {.ac = {IR_AC_OFF, IR_AC_COOL, 44, IR_FAN_AUTO, IR_SWING_OFF}}},
    {DEV_FAN, {.kind = IR_DEV_FAN, .name = "Fan", .speeds = 3, .nkeys = 5},
     {{"off", .preset = 8}, {"s1", .preset = 9}, {"s2", .preset = 10}, {"s3", .preset = 11}, {"osc", .preset = 12}}, {.fan = {.speed = 1}}},
};
static ir_dev_t s_d[IR_DEV_MAX];
static int s_what[IR_DEV_MAX], s_n, s_next, s_clear[IR_DEV_MAX], s_nclear;

void ir_dev_open(const char *root) { s_n = s_nclear = 0; s_next = 1; }
void ir_dev_tick(void) {}
int ir_dev_count(void) { return s_n; }
ir_dev_t *ir_dev_at(int i) { return i >= 0 && i < s_n ? &s_d[i] : NULL; }
ir_dev_t *ir_dev_id(int id)
{
    for (int i = 0; i < s_n; i++)
        if (s_d[i].id == id) return &s_d[i];
    return NULL;
}
const char *ir_dev_load(int id, ir_dev_full_t *d)
{
    const ir_dev_t *r = ir_dev_id(id);
    memset(d, 0, sizeof(*d));
    if (!r) return "notFound";
    const int w = s_what[r - s_d];
    *d = KNOWN[w].d;
    d->keys = (ir_key_t *)KNOWN[w].k;
    return NULL;
}
void ir_dev_free(ir_dev_full_t *d) { memset(d, 0, sizeof(*d)); }
const ir_key_t *ir_dev_key(const ir_dev_full_t *d, const char *k)
{
    for (int i = 0; i < d->nkeys; i++)
        if (!strcmp(d->keys[i].k, k)) return &d->keys[i];
    return NULL;
}
const char *ir_dev_save(const char *js, int len, int *id)
{
    for (int i = 0; i < 3; i++)
    {
        if ((int)strlen(KNOWN[i].js) != len || memcmp(js, KNOWN[i].js, len) || s_n >= IR_DEV_MAX) continue;
        s_what[s_n] = i;
        s_d[s_n] = (ir_dev_t){.id = s_next, .kind = i, .name = (char *)KNOWN[i].d.name, .st = KNOWN[i].st};
        s_n++;
        ir_pub_dev(*id = s_next++, false);
        return NULL;
    }
    return "badJson";
}
const char *ir_dev_remove(int id)
{
    ir_dev_t *r = ir_dev_id(id);
    if (!r) return "notFound";
    const int i = r - s_d;
    s_n--;
    memmove(r, r + 1, (s_n - i) * sizeof(*r));
    memmove(s_what + i, s_what + i + 1, (s_n - i) * sizeof(int));
    s_clear[s_nclear++] = id;
    ir_pub_dev(0, false);
    return NULL;
}
int ir_dev_clear_id(void) { return s_nclear ? s_clear[0] : 0; }
void ir_dev_cleared(int id)
{
    if (s_nclear && s_clear[0] == id) memmove(s_clear, s_clear + 1, --s_nclear * sizeof(int));
}
void ir_dev_list(ir_out_t *o, bool states)
{
    ir_out_raw(o, "[");
    for (int i = 0; i < s_n; i++)
    {
        const ir_dev_full_t *d = &KNOWN[s_what[i]].d;
        ir_out_fmt(o, "%s{\"id\":%u,\"kind\":\"%s\",\"name\":", i ? "," : "", s_d[i].id, ir_dev_kinds[d->kind]);
        ir_out_str(o, d->name);
        for (int k = 0; d->kind != IR_DEV_AC && k < d->nkeys; k++)
        {
            ir_out_raw(o, k ? "," : ",\"keys\":[");
            ir_out_str(o, KNOWN[s_what[i]].k[k].k);
        }
        ir_out_raw(o, d->kind != IR_DEV_AC ? "]" : "");
        if (states && d->kind != IR_DEV_REMOTE) { ir_out_raw(o, ",\"state\":"); ir_dev_state(o, &s_d[i]); }
        ir_out_raw(o, "}");
    }
    ir_out_raw(o, "]");
}
void ir_dev_state(ir_out_t *o, const ir_dev_t *d)
{
    const ir_ac_state_t *a = &d->st.ac;
    const ir_fan_state_t *f = &d->st.fan;
    if (d->kind == IR_DEV_AC)
        ir_out_fmt(o, "{\"mode\":\"%s\",\"last\":\"%s\",\"temp\":%d%s,\"fan\":\"%s\"}", ir_ac_modes[a->mode], ir_ac_modes[a->last], a->t2 / 2, a->t2 & 1 ? ".5" : "", ir_ac_fans[a->fan]);
    if (d->kind == IR_DEV_FAN)
        ir_out_fmt(o, "{\"on\":%s,\"speed\":%u,\"osc\":%s}", f->on ? "true" : "false", f->speed, f->osc ? "true" : "false");
}
