// Virtual devices: <root>/d<id>.json, one file each, and devices.json with the states and the removed ids. No IDF calls.
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "ir_dev.h"

static const char *TAG = "ir_dev";
#define STATES "devices.json"
#define WRITE_MS 5000      // from the last change of a state to its file
#define CLEAR_MAX 32       // removed devices whose messages wait to be cleared; without MQTT nobody clears them
#define SPEEDS 12
#define STEPS 16          // lamp: most steps of brightness and colour temperature
#define TEXT_MAX 128       // characters of roomTopic, roomTpl
#define IDENT "abcdefghijklmnopqrstuvwxyz0123456789_"

typedef struct { ir_dev_t d; uint16_t size; uint8_t model, speeds, steps[2]; ir_ac_caps_t caps; } rec_t; // d is the first member
static rec_t *s_r;
static int s_n;
static uint16_t s_clear[CLEAR_MAX];
static int s_nclear;
static bool s_dirty;
static uint32_t s_dirty_ms;
static ir_dev_state_t s_plan;
static const char *const LAMP_KEYS[2][3] = {{"br", "br_up", "br_down"}, {"ct", "ct_up", "ct_down"}}; // one key cycles, two stop at 1 and N

typedef struct {           // in front of the text in ir_dev_full_t.mem
    int id, base_len;      // id -1 = missing
    const char *tpl, *model, *base;
    const char *ic[IR_DEV_KEYS];
    ir_key_t keys[IR_DEV_KEYS];
    char text[];
} priv_t;
#define PRIV(d) ((priv_t *)(void *)(d)->mem)

static rec_t *rec(int id)
{
    for (int i = 0; i < s_n; i++)
        if (s_r[i].d.id == id) return &s_r[i];
    return NULL;
}
int ir_dev_count(void) { return s_n; }
ir_dev_t *ir_dev_at(int i) { return i >= 0 && i < s_n ? &s_r[i].d : NULL; }
ir_dev_t *ir_dev_id(int id) { return (ir_dev_t *)rec(id); }
uint32_t ir_dev_bytes(void)
{
    uint32_t b = 0;
    for (int i = 0; i < s_n; i++) b += ir_store_cost(s_r[i].size);
    return b;
}
static void file_of(int id, char out[16]) { snprintf(out, 16, "d%u.json", (unsigned)(uint16_t)id); }

// ---- states ----
static bool has(unsigned mask, int v) { return v < 8 && mask >> v & 1; }
static int first(unsigned mask) { return mask ? __builtin_ctz(mask) : 0; }
static bool temp_ok(const ir_ac_caps_t *c, int t2) { return t2 >= c->tmin * 2 && t2 <= c->tmax * 2 && (c->half || !(t2 & 1)); }
static void fit(const rec_t *r, ir_dev_state_t *st) // values the device does not have (any more) become its first ones
{
    const ir_ac_caps_t *c = &r->caps;
    ir_ac_state_t *a = &st->ac;
    if (r->d.kind == IR_DEV_FAN && (st->fan.speed < 1 || st->fan.speed > r->speeds)) st->fan.speed = 1;
    for (int i = 0; r->d.kind == IR_DEV_LAMP && i < 2; i++) // new: full brightness, the warmest light
    {
        const uint8_t n = r->steps[i], v = st->lamp.lv[i];
        st->lamp.lv[i] = !n ? 0 : v > n ? n : v ? v : i ? 1 : n;
    }
    if (r->d.kind != IR_DEV_AC) return;
    if (!has(c->modes, a->mode)) a->mode = IR_AC_OFF;
    if (!a->last || !has(c->modes, a->last)) a->last = first(c->modes & ~1u);
    if (!temp_ok(c, a->t2)) a->t2 = c->tmin * 2;
    if (!has(c->fans, a->fan)) a->fan = first(c->fans);
    if (!has(c->swings, a->swing)) a->swing = first(c->swings);
}
static bool same_state(const rec_t *r, const ir_dev_state_t *b)
{
    const ir_dev_state_t *a = &r->d.st;
    if (r->d.kind == IR_DEV_AC) return !memcmp(&a->ac, &b->ac, sizeof(a->ac)); // bytes only, no padding
    if (r->d.kind == IR_DEV_LAMP) return !memcmp(&a->lamp, &b->lamp, sizeof(a->lamp));
    return a->fan.on == b->fan.on && a->fan.osc == b->fan.osc && a->fan.speed == b->fan.speed;
}
static bool take(rec_t *r, const ir_dev_state_t *st)
{
    if (same_state(r, st)) return false;
    r->d.st = *st;
    s_dirty = true;
    s_dirty_ms = ir_now_ms();
    return true;
}

static void ac_state(ir_out_t *o, const ir_ac_state_t *a, const ir_ac_caps_t *c)
{
    ir_out_fmt(o, "{\"mode\":\"%s\",\"last\":\"%s\"", ir_ac_modes[a->mode], ir_ac_modes[a->last]);
    if (c->tmax) ir_out_fmt(o, ",\"temp\":%d%s", a->t2 / 2, a->t2 & 1 ? ".5" : "");
    if (c->fans) ir_out_fmt(o, ",\"fan\":\"%s\"", ir_ac_fans[a->fan]);
    if (c->swings) ir_out_fmt(o, ",\"swing\":\"%s\"", ir_ac_swings[a->swing]);
    ir_out_raw(o, "}");
}
void ir_dev_state(ir_out_t *o, const ir_dev_t *d)
{
    const ir_fan_state_t *f = &d->st.fan;
    if (d->kind == IR_DEV_AC) ac_state(o, &d->st.ac, &((const rec_t *)d)->caps);
    if (d->kind == IR_DEV_FAN)
        ir_out_fmt(o, "{\"on\":%s,\"speed\":%u,\"osc\":%s}", f->on ? "true" : "false", f->speed, f->osc ? "true" : "false");
    if (d->kind != IR_DEV_LAMP) return;
    ir_out_fmt(o, "{\"on\":%s", d->st.lamp.on ? "true" : "false");
    for (int i = 0; i < 2; i++)
        if (d->st.lamp.lv[i]) ir_out_fmt(o, ",\"%s\":%u", LAMP_KEYS[i][0], d->st.lamp.lv[i]);
    ir_out_raw(o, "}");
}

// {"clear":[3],"states":[{"dev":32,"mode":"cool",...}]}
static const char *states_save(void)
{
    ir_out_t o = {0};
    const char *sep = "";
    ir_out_raw(&o, "{\"clear\":[");
    for (int i = 0; i < s_nclear; i++) ir_out_fmt(&o, i ? ",%u" : "%u", s_clear[i]);
    ir_out_raw(&o, "],\"states\":[");
    for (int i = 0; i < s_n; i++)
    {
        if (s_r[i].d.kind == IR_DEV_REMOTE) continue;
        ir_out_fmt(&o, "%s{\"dev\":%u", sep, s_r[i].d.id);
        const size_t at = o.n;
        ir_dev_state(&o, &s_r[i].d);
        if (!o.fail) o.p[at] = ','; // was {
        sep = ",";
    }
    ir_out_raw(&o, "]}");
    const char *e = o.fail ? "noMem" : ir_store_write(STATES, o.p, o.n);
    ir_out_free(&o);
    if (!e) s_dirty = false;
    return e;
}
static const char *states_field(ir_rd_t *r, const char *key, void *arg)
{
    const bool st = !strcmp(key, "states");
    if (!st && strcmp(key, "clear")) return ir_rd_skip(r) ? NULL : "badJson";
    if (!ir_rd_ch(r, '[')) return "badJson";
    if (ir_rd_ch(r, ']')) return NULL;
    do
    {
        long id;
        ir_devset_t q;
        const char *s = r->p;
        if (!st)
        {
            if (!ir_rd_num(r, &id, 1)) return "badJson";
            if (id > 0 && id < 65536 && s_nclear < CLEAR_MAX) s_clear[s_nclear++] = id;
            continue;
        }
        if (!ir_rd_skip(r)) return "badJson";
        rec_t *d = ir_json_devset(s, r->p - s, &q) ? NULL : rec(q.dev);
        if (!d) continue;
        if (d->d.kind == IR_DEV_AC) d->d.st.ac = (ir_ac_state_t){q.mode, q.last, q.t2, q.fan, q.swing};
        else if (d->d.kind == IR_DEV_LAMP) d->d.st.lamp = (ir_lamp_state_t){q.on, {q.lv[0], q.lv[1]}};
        else d->d.st.fan = (ir_fan_state_t){.on = q.on, .osc = q.osc, .speed = q.speed};
        fit(d, &d->d.st);
    } while (ir_rd_ch(r, ','));
    return ir_rd_ch(r, ']') ? NULL : "badJson";
}

// ---- reading a device. The strings are decoded in place, in the text behind priv_t. ----
static const char *text(ir_rd_t *r, const char **out, int max)
{
    char *s = (char *)r->p;
    *out = NULL;
    if (ir_rd_word(r, "null")) return NULL;
    if (ir_rd_str(r, s, SIZE_MAX) < 0) return "badJson";
    if (!*s) return NULL;
    if (!ir_text_clean(s, max)) return "badValue";
    *out = s;
    return NULL;
}
static const char *name(ir_rd_t *r, const char **out)
{
    const char *e = text(r, out, IR_NAME_CHARS);
    if (e) return !strcmp(e, "badValue") ? "badName" : e;
    return *out && strlen(*out) > IR_NAME_BYTES ? "badName" : NULL;
}
static const char *ident(ir_rd_t *r, const char **out, bool minus)
{
    const char *e = text(r, out, IR_KEY_ID);
    return e ? e : *out && (*out)[strspn(*out, minus ? IDENT "-" : IDENT)] ? "badValue" : NULL;
}
static const char *span(ir_rd_t *r, const char **s, int *len)
{
    *s = NULL;
    if (ir_rd_word(r, "null")) return NULL;
    const char *p = r->p;
    if (!ir_rd_skip(r)) return "badJson";
    *s = p;
    *len = r->p - p;
    return NULL;
}

typedef struct { ir_key_t *k; const char **ic; } key_arg_t;
static const char *key_field(ir_rd_t *r, const char *key, void *arg)
{
    const key_arg_t *a = arg;
    long v;
    if (!strcmp(key, "k")) return text(r, &a->k->k, IR_KEY_BYTES - 1);
    if (!strcmp(key, "name")) return name(r, &a->k->name);
    if (!strcmp(key, "ic")) return ident(r, a->ic, true);
    if (!strcmp(key, "code")) return span(r, &a->k->code, &a->k->code_len);
    if (!strcmp(key, "preset"))
    {
        if (ir_rd_word(r, "null")) return NULL;
        if (!ir_rd_num(r, &v, 1) || v < 1 || v > 65535) return "badValue";
        a->k->preset = v;
        return NULL;
    }
    return ir_rd_skip(r) ? NULL : "badJson";
}

static const char *dev_field(ir_rd_t *r, const char *key, void *arg)
{
    ir_dev_full_t *d = arg;
    priv_t *p = PRIV(d);
    const char *e, *s;
    long v;
    if (!strcmp(key, "id"))
    {
        if (!ir_rd_num(r, &v, 1) || v < 0 || v > 65535) return "notFound";
        p->id = v;
        return NULL;
    }
    if (!strcmp(key, "kind"))
    {
        if ((e = text(r, &s, IR_KEY_ID))) return e;
        const int k = s ? ir_word(ir_dev_kinds, s, strlen(s)) : -1;
        d->kind = k < 0 ? IR_DEV_KINDS : k;
        return NULL;
    }
    if (!strcmp(key, "name")) return name(r, &d->name);
    if (!strcmp(key, "tpl")) return ident(r, &p->tpl, true);
    if (!strcmp(key, "model")) return text(r, &p->model, IR_NAME_CHARS);
    if (!strcmp(key, "base")) return span(r, &p->base, &p->base_len);
    if (!strcmp(key, "roomTopic")) return text(r, &d->room, TEXT_MAX);
    if (!strcmp(key, "roomTpl")) return text(r, &d->room_tpl, TEXT_MAX);
    if (!strcmp(key, "gap"))
    {
        if (ir_rd_word(r, "null")) return NULL;
        if (!ir_rd_num(r, &v, 1) || (v && (v < 50 || v > 5000))) return "badValue";
        d->gap_ms = v;
        return NULL;
    }
    for (int i = 0; i < 2; i++)
    {
        static const char *const DIRS[] = {"-", "up", "down", NULL};
        if (!strcmp(key, LAMP_KEYS[i][0]))
        {
            if (ir_rd_word(r, "null")) return NULL;
            if (!ir_rd_num(r, &v, 1) || v < 2 || v > STEPS) return "badValue";
            d->steps[i] = v;
            return NULL;
        }
        if (strncmp(key, LAMP_KEYS[i][0], 2) || strcmp(key + 2, "Dir")) continue;
        if ((e = text(r, &s, IR_KEY_ID))) return e;
        const int w = s ? ir_word(DIRS, s, strlen(s)) : 0;
        if (w < 1) return s ? "badValue" : NULL;
        d->dir[i] = w;
        return NULL;
    }
    if (strcmp(key, "keys")) return ir_rd_skip(r) ? NULL : "badJson";
    d->nkeys = 0;
    if (!ir_rd_ch(r, '[')) return "badJson";
    if (ir_rd_ch(r, ']')) return NULL;
    do
    {
        s = r->p;
        if (!ir_rd_skip(r)) return "badJson";
        if (d->nkeys >= IR_DEV_KEYS) return "tooLong";
        const key_arg_t a = {&p->keys[d->nkeys], &p->ic[d->nkeys]};
        *a.k = (ir_key_t){0};
        *a.ic = NULL;
        if ((e = ir_rd_object(s, r->p - s, key_field, (void *)&a))) return e;
        d->nkeys++;
    } while (ir_rd_ch(r, ','));
    return ir_rd_ch(r, ']') ? NULL : "badJson";
}

static int speed_of(const char *k) // s1..s12, 0 = another key
{
    const int v = k[0] == 's' && k[1] >= '1' && k[1] <= '9' ? !k[2] ? k[1] - '0' : !k[3] && k[2] >= '0' && k[2] <= '9' ? (k[1] - '0') * 10 + k[2] - '0' : 0 : 0;
    return v <= SPEEDS ? v : 0;
}

// "off" or "cool/23.5/auto/-". *miss: IR_S_* of the parts that are "-"
static bool state_key(const char *k, ir_ac_state_t *a, unsigned *miss)
{
    int v[4];
    *a = (ir_ac_state_t){0};
    *miss = 0;
    if (!strcmp(k, ir_ac_modes[IR_AC_OFF])) return true;
    for (int i = 0; i < 4; i++)
    {
        const char *const *const W[] = {ir_ac_modes, NULL, ir_ac_fans, ir_ac_swings};
        static const unsigned BIT[] = {0, IR_S_TEMP, IR_S_FAN, IR_S_SWING};
        const int l = strcspn(k, "/");
        if (k[l] != (i < 3 ? '/' : 0)) return false;
        if (i && l == 1 && *k == '-') { *miss |= BIT[i]; v[i] = 0; }
        else if (i != 1) v[i] = ir_word(W[i], k, l);
        else
        {
            const int d = strspn(k, "0123456789"); // one spelling: 1-99, .5
            const bool half = l == d + 2 && k[d] == '.' && k[d + 1] == '5';
            v[i] = d < 1 || d > 2 || *k == '0' || (l != d && !half) ? -1 : atoi(k) * 2 + half;
        }
        if (v[i] < 0) return false;
        k += l + 1;
    }
    *a = (ir_ac_state_t){v[0], v[0], v[1], v[2], v[3]};
    return v[0] != IR_AC_OFF;
}

static bool lamp_two(const ir_dev_full_t *d, int i) { return ir_dev_key(d, LAMP_KEYS[i][1]) && ir_dev_key(d, LAMP_KEYS[i][2]); }
static const char *lamp_check(ir_dev_full_t *d)
{
    if (!ir_dev_key(d, "power") && !(ir_dev_key(d, "on") && ir_dev_key(d, "off"))) return "badValue";
    for (int i = 0; i < 2; i++)
    {
        const bool two = lamp_two(d, i), one = ir_dev_key(d, LAMP_KEYS[i][0]);
        if (two || d->steps[i] < 3) d->dir[i] = 0; // a direction only for one key with more than 2 steps
        if (!d->steps[i] != !(one || two) || (one && !two && d->steps[i] > 2 && !d->dir[i])) return "badValue";
    }
    return NULL;
}
static const char *check(ir_dev_full_t *d) // also fills caps, model, speeds
{
    const priv_t *p = PRIV(d);
    unsigned speeds = 0;
    if (d->kind >= IR_DEV_KINDS) return "badValue";
    if (!d->name) return "badName";
    if (d->kind != IR_DEV_AC) d->room = d->room_tpl = NULL;
    else if (p->model)
    {
        if (d->nkeys) return "badValue";
        d->model = ir_ac_find(p->model, strlen(p->model));
        d->no_model = !d->model;
        if (d->model) ir_ac_caps(d->model, &d->caps);
        return NULL;
    }
    else d->caps.modes = 1 << IR_AC_OFF;
    for (int i = 0; i < d->nkeys; i++)
    {
        const ir_key_t *k = &d->keys[i];
        if (!k->k) return "badValue";
        for (int j = 0; j < i; j++)
            if (!strcmp(d->keys[j].k, k->k)) return "badValue";
        if (!k->code == !k->preset) return "badCode";
        if (d->kind != IR_DEV_AC)
        {
            if (strlen(k->k) > IR_KEY_ID || k->k[strspn(k->k, IDENT)]) return "badValue";
            if (d->kind == IR_DEV_FAN && speed_of(k->k)) speeds |= 1u << (speed_of(k->k) - 1);
            continue;
        }
        ir_ac_state_t a;
        unsigned miss;
        ir_ac_caps_t *c = &d->caps;
        if (!state_key(k->k, &a, &miss)) return "badValue";
        if (!a.mode) continue;
        c->modes |= 1 << a.mode;
        if (!(miss & IR_S_FAN)) c->fans |= 1 << a.fan;
        if (!(miss & IR_S_SWING)) c->swings |= 1 << a.swing;
        if (miss & IR_S_TEMP) continue;
        if (!c->tmin || a.t2 / 2 < c->tmin) c->tmin = a.t2 / 2;
        if ((a.t2 + 1) / 2 > c->tmax) c->tmax = (a.t2 + 1) / 2;
        c->half |= a.t2 & 1;
    }
    if (d->kind == IR_DEV_AC) return d->caps.modes == 1 << IR_AC_OFF ? "badValue" : NULL;
    if (d->kind == IR_DEV_REMOTE) return NULL;
    if (d->kind == IR_DEV_LAMP) return lamp_check(d);
    while (speeds >> d->speeds & 1) d->speeds++;
    return speeds && !(speeds >> d->speeds) && (ir_dev_key(d, "off") || ir_dev_key(d, "power")) ? NULL : "badValue";
}

static const char *parse(ir_dev_full_t *d, char *mem, size_t len) // mem: priv_t + text, belongs to d from now on
{
    memset(d, 0, sizeof(*d));
    if (!mem) return "noMem";
    memset(mem, 0, sizeof(priv_t));
    d->mem = mem;
    d->kind = IR_DEV_KINDS;
    d->keys = PRIV(d)->keys;
    PRIV(d)->id = -1;
    const char *e = ir_rd_object(PRIV(d)->text, len, dev_field, d);
    return e ? e : check(d);
}

static const char *read_dev(int id, ir_dev_full_t *d, size_t *len)
{
    char f[16];
    file_of(id, f);
    char *m = ir_store_read(f, offsetof(priv_t, text), len);
    if (!m) { memset(d, 0, sizeof(*d)); return "noStorage"; }
    return parse(d, m, *len) ? "noStorage" : NULL;
}
const char *ir_dev_load(int id, ir_dev_full_t *d)
{
    size_t len;
    memset(d, 0, sizeof(*d));
    return rec(id) ? read_dev(id, d, &len) : "notFound";
}
void ir_dev_free(ir_dev_full_t *d) { free(d->mem); memset(d, 0, sizeof(*d)); }
const ir_key_t *ir_dev_key(const ir_dev_full_t *d, const char *k)
{
    for (int i = 0; i < d->nkeys; i++)
        if (!strcmp(d->keys[i].k, k)) return &d->keys[i];
    return NULL;
}

// ---- list ----
static const char *proto_code(const char *js, int len, ir_req_t *q) // ir_req_free() always
{
    const char *e = ir_json_req(js, len, q);
    if (!e && (q->has & (IR_H_PROTO | IR_H_TIMINGS)) != IR_H_PROTO) e = "badCode";
    return e ? e : ir_code_check(&q->code);
}

static void describe(rec_t *r, const ir_dev_full_t *d, size_t size)
{
    r->d.kind = d->kind;
    r->size = size;
    r->model = d->model;
    r->speeds = d->speeds;
    memcpy(r->steps, d->steps, sizeof(r->steps));
    r->caps = d->caps;
}
static void new_state(rec_t *r, const ir_dev_full_t *d)
{
    ir_req_t q;
    r->d.st = (ir_dev_state_t){0};
    fit(r, &r->d.st);
    if (!d->model || !PRIV(d)->base) return;
    if (!proto_code(PRIV(d)->base, PRIV(d)->base_len, &q) && ir_ac_unpack(d->model, q.code.proto, &r->d.st.ac)) fit(r, &r->d.st);
    ir_req_free(&q);
}
static rec_t *add(int id, const char *nm) // keeps the ids ascending
{
    char *n = strdup(nm);
    rec_t *r = n ? realloc(s_r, (s_n + 1) * sizeof(*r)) : NULL;
    if (!r) { free(n); return NULL; }
    s_r = r;
    int i = s_n++;
    for (; i > 0 && s_r[i - 1].d.id > id; i--) s_r[i] = s_r[i - 1];
    s_r[i] = (rec_t){.d = {.id = id, .name = n}};
    return &s_r[i];
}
static void drop(rec_t *r)
{
    free(r->d.name);
    memmove(r, r + 1, (&s_r[--s_n] - r) * sizeof(*r));
}

void ir_dev_open(const char *root)
{
    size_t len;
    while (s_n) free(s_r[--s_n].d.name);
    free(s_r);
    s_r = NULL;
    s_nclear = 0;
    s_dirty = false;
    DIR *dir = root ? opendir(root) : NULL;
    if (!dir) return;
    struct dirent *e;
    while ((e = readdir(dir)))
    {
        int id = 0, end = 0;
        ir_dev_full_t d = {0};
        if (sscanf(e->d_name, "d%5d.json%n", &id, &end) != 1 || end != (int)strlen(e->d_name) || id < 1 || id > 65535) continue;
        const char *err = s_n >= IR_DEV_MAX ? "noSpace" : read_dev(id, &d, &len);
        rec_t *r = err ? NULL : add(id, d.name);
        if (r) { describe(r, &d, len); new_state(r, &d); }
        else ESP_LOGW(TAG, "%s skipped: %s", e->d_name, err ? err : "noMem");
        ir_dev_free(&d);
    }
    closedir(dir);
    char *b = ir_store_read(STATES, 0, &len);
    if (b) ir_rd_object(b, len, states_field, NULL);
    free(b);
    for (int i = 0; i < s_nclear; i++) // power cut between the two steps of a delete
    {
        char f[16];
        rec_t *r = rec(s_clear[i]);
        if (!r) continue;
        file_of(s_clear[i], f);
        ir_store_unlink(f);
        drop(r);
    }
}

bool ir_dev_unsaved(void) { return s_dirty; }
void ir_dev_tick(void)
{
    if (!s_dirty || ir_core_sending() || ir_now_ms() - s_dirty_ms < WRITE_MS) return;
    s_dirty = false; // a failed write is not repeated until the next change
    states_save();
}

void ir_dev_list(ir_out_t *o, bool states)
{
    ir_out_raw(o, "[");
    for (int i = 0; i < s_n; i++)
    {
        const ir_dev_t *r = &s_r[i].d;
        ir_out_fmt(o, "%s{\"id\":%u,\"kind\":\"%s\",\"name\":", i ? "," : "", r->id, ir_dev_kinds[r->kind]);
        ir_out_str(o, r->name);
        if (r->kind != IR_DEV_AC)
        {
            ir_dev_full_t d;
            const int n = ir_dev_load(r->id, &d) ? 0 : d.nkeys;
            ir_out_raw(o, ",\"keys\":[");
            for (int k = 0; k < n; k++) { if (k) ir_out_raw(o, ","); ir_out_str(o, d.keys[k].k); }
            ir_out_raw(o, "]");
            ir_dev_free(&d);
        }
        if (states && r->kind != IR_DEV_REMOTE) { ir_out_raw(o, ",\"state\":"); ir_dev_state(o, r); }
        ir_out_raw(o, "}");
    }
    ir_out_raw(o, "]");
}

// ---- saving ----
static void opt(ir_out_t *o, const char *key, const char *v)
{
    if (!v) return;
    ir_out_fmt(o, ",\"%s\":", key);
    ir_out_str(o, v);
}
static const char *out_code(ir_out_t *o, const char *js, int len, int model)
{
    ir_req_t q;
    ir_ac_state_t a = {0};
    const char *e = proto_code(js, len, &q);
    if (!e && model && !ir_ac_unpack(model, q.code.proto, &a)) e = "badCode";
    if (!e)
    {
        const size_t at = o->n;
        ir_out_proto(o, q.code.proto);
        if (!o->fail) o->p[at] = '{'; // was the comma
        if (q.has & IR_H_TIMES) ir_out_fmt(o, ",\"times\":%u", q.code.times);
        ir_out_raw(o, "}");
    }
    ir_req_free(&q);
    return e;
}
static const char *out_dev(ir_out_t *o, const ir_dev_full_t *d, int id) // the file: checked and without unknown keys
{
    const priv_t *p = PRIV(d);
    const char *e = NULL;
    ir_out_fmt(o, "{\"id\":%d,\"kind\":\"%s\"", id, ir_dev_kinds[d->kind]);
    opt(o, "name", d->name);
    opt(o, "tpl", p->tpl);
    opt(o, "roomTopic", d->room);
    opt(o, "roomTpl", d->room_tpl);
    if (d->gap_ms) ir_out_fmt(o, ",\"gap\":%u", d->gap_ms);
    for (int i = 0; d->kind == IR_DEV_LAMP && i < 2; i++)
    {
        if (d->steps[i]) ir_out_fmt(o, ",\"%s\":%u", LAMP_KEYS[i][0], d->steps[i]);
        if (d->dir[i]) ir_out_fmt(o, ",\"%sDir\":\"%s\"", LAMP_KEYS[i][0], d->dir[i] == 2 ? "down" : "up");
    }
    if (d->kind == IR_DEV_AC && p->model)
    {
        opt(o, "model", p->model);
        if (p->base) { ir_out_raw(o, ",\"base\":"); e = out_code(o, p->base, p->base_len, d->model); }
        ir_out_raw(o, "}");
        return e;
    }
    ir_out_raw(o, ",\"keys\":[");
    for (int i = 0; !e && i < d->nkeys; i++)
    {
        const ir_key_t *k = &d->keys[i];
        ir_out_raw(o, i ? ",{\"k\":" : "{\"k\":");
        ir_out_str(o, k->k);
        opt(o, "name", k->name);
        opt(o, "ic", p->ic[i]);
        if (k->preset) ir_out_fmt(o, ",\"preset\":%d", k->preset);
        else { ir_out_raw(o, ",\"code\":"); e = out_code(o, k->code, k->code_len, 0); }
        ir_out_raw(o, "}");
    }
    ir_out_raw(o, "]}");
    return e;
}

static const char *save(ir_dev_full_t *d, int *id, ir_out_t *o)
{
    const bool create = PRIV(d)->id < 0;
    rec_t *r = create ? NULL : rec(PRIV(d)->id);
    char f[16];
    bool lost = false;
    size_t len;
    if (!create && !r) return "notFound";
    if (d->no_model) return "noModel";
    if (!ir_store_ready()) return "noStorage";
    if (create && s_n >= IR_DEV_MAX) return "noSpace";
    const int nid = create ? ir_store_next_id() : r->d.id;
    const char *e = out_dev(o, d, nid);
    if (e || o->fail) return e ? e : "noMem";
    if (o->n > IR_JSON_MAX) return "tooLong";
    file_of(nid, f);
    if (!create)
    {
        char *b = ir_store_read(f, 0, &len);
        const bool equal = b && len == o->n && !memcmp(b, o->p, len);
        free(b);
        if (equal) { *id = nid; return NULL; }
        ir_dev_full_t old;
        lost = r->d.kind != d->kind;
        if (!lost && d->kind != IR_DEV_AC)
        {
            lost = ir_dev_load(nid, &old) != NULL; // unreadable: unknown, so announce it from the start
            for (int i = 0; !lost && i < old.nkeys; i++) lost = !ir_dev_key(d, old.keys[i].k);
            ir_dev_free(&old);
        }
    }
    if (!ir_store_room(o->n, r ? r->size : 0)) return "noSpace";
    char *nm = create ? NULL : strdup(d->name);
    if (!create && !nm) return "noMem";
    if (create)
    {
        if ((e = ir_store_new_id())) return e;
        if (!(r = add(nid, d->name))) return "noMem";
    }
    if ((e = ir_store_write(f, o->p, o->n)))
    {
        if (create) drop(r);
        free(nm);
        return e;
    }
    if (nm) { free(r->d.name); r->d.name = nm; }
    const bool fresh = create || r->d.kind != d->kind;
    describe(r, d, o->n);
    if (fresh) new_state(r, d);
    else
    {
        ir_dev_state_t st = r->d.st;
        fit(r, &st);
        take(r, &st);
    }
    *id = nid;
    ir_pub_dev(nid, lost);
    if (d->kind != IR_DEV_REMOTE) ir_pub_dev_state(nid);
    return NULL;
}
const char *ir_dev_save(const char *js, int len, int *id)
{
    ir_dev_full_t d;
    ir_out_t o = {0};
    char *m = malloc(sizeof(priv_t) + len + 1);
    if (m)
    {
        memcpy(m + offsetof(priv_t, text), js, len);
        m[offsetof(priv_t, text) + len] = 0;
    }
    const char *e = parse(&d, m, len);
    if (!e) e = save(&d, id, &o);
    ir_out_free(&o);
    ir_dev_free(&d);
    return e;
}

const char *ir_dev_remove(int id)
{
    rec_t *r = rec(id);
    char f[16];
    if (!r) return "notFound";
    if (s_nclear == CLEAR_MAX) memmove(s_clear, s_clear + 1, --s_nclear * sizeof(*s_clear));
    s_clear[s_nclear++] = id; // makes the delete final
    const char *e = states_save();
    if (e) { s_nclear--; return e; }
    file_of(id, f);
    ir_store_unlink(f);
    drop(r);
    ir_pub_dev(0, false);
    return NULL;
}
int ir_dev_clear_id(void) { return s_nclear ? s_clear[0] : 0; }
void ir_dev_cleared(int id)
{
    int n = 0;
    for (int i = 0; i < s_nclear; i++)
        if (s_clear[i] != id) s_clear[n++] = s_clear[i];
    if (n == s_nclear) return;
    s_nclear = n;
    states_save();
}

// ---- control ----
static const char *key_code(const ir_key_t *k, ir_code_t *c)
{
    ir_req_t q;
    if (!k) return "notLearned";
    if (k->preset) return ir_store_load(k->preset, c);
    const char *e = proto_code(k->code, k->code_len, &q);
    if (!e) { *c = q.code; memset(&q.code, 0, sizeof(q.code)); }
    ir_req_free(&q);
    return e;
}

static const char *plan_model(const ir_dev_full_t *d, ir_code_t *c)
{
    ir_req_t q = {0};
    ir_proto_t p;
    const priv_t *v = PRIV(d);
    const char *e = v->base ? proto_code(v->base, v->base_len, &q) : NULL;
    if (!e) e = ir_ac_pack(d->model, &s_plan.ac, q.code.proto, &p);
    ir_req_free(&q);
    if (e) return e;
    return ir_code_copy(c, &(ir_code_t){.proto = &p}) ? ir_code_encode(c) : "noMem";
}

static const char *plan_learned(const ir_dev_full_t *d, ir_code_t *c)
{
    ir_ac_state_t *a = &s_plan.ac, b = {0};
    unsigned miss, best_miss = 0;
    const ir_key_t *best = NULL;
    int min = INT32_MAX;
    if (a->mode == IR_AC_OFF) return key_code(ir_dev_key(d, "off"), c);
    for (int i = 0; i < d->nkeys; i++)
    {
        ir_ac_state_t k;
        if (!state_key(d->keys[i].k, &k, &miss) || k.mode != a->mode) continue;
#define COST(bit, f) ((miss & (bit)) ? 1 : k.f == a->f ? 0 : 2)
        const int cost = COST(IR_S_FAN, fan) * 4096 + COST(IR_S_SWING, swing) * 1024 + ((miss & IR_S_TEMP) ? 0 : abs(k.t2 - a->t2));
#undef COST
        if (cost < min) { min = cost; best = &d->keys[i]; b = k; best_miss = miss; }
    }
    const char *e = key_code(best, c);
    if (e) return e;
    if (!(best_miss & IR_S_TEMP)) a->t2 = b.t2;
    if (!(best_miss & IR_S_FAN)) a->fan = b.fan;
    if (!(best_miss & IR_S_SWING)) a->swing = b.swing;
    return NULL;
}

static const char *plan_ac(const ir_dev_full_t *d, const ir_devset_t *q, ir_code_t *c, int *n)
{
    ir_ac_state_t *a = &s_plan.ac;
    if (d->no_model) return "noModel";
    if (((q->has & IR_S_MODE) && !has(d->caps.modes, q->mode)) || ((q->has & IR_S_FAN) && !has(d->caps.fans, q->fan)) ||
        ((q->has & IR_S_SWING) && !has(d->caps.swings, q->swing)) || ((q->has & IR_S_TEMP) && (!d->caps.tmax || !temp_ok(&d->caps, q->t2))))
        return "badValue";
    if (q->has & IR_S_MODE) a->mode = q->mode;
    if (a->mode) a->last = a->mode;
    if (q->has & IR_S_ON) a->mode = q->on ? a->last : IR_AC_OFF;
    if (q->has & IR_S_TEMP) a->t2 = q->t2;
    if (q->has & IR_S_FAN) a->fan = q->fan;
    if (q->has & IR_S_SWING) a->swing = q->swing;
    if (!a->mode && !(q->has & (IR_S_MODE | IR_S_ON))) return NULL; // stays off; "off" itself is sent again: the unit may be on
    *n = 1;
    return d->model ? plan_model(d, c) : plan_learned(d, c);
}

static const char *plan_fan(const ir_dev_full_t *d, const ir_devset_t *q, ir_code_t *c, int *n)
{
    ir_fan_state_t *f = &s_plan.fan;
    const ir_fan_state_t was = *f;
    const ir_key_t *power = ir_dev_key(d, "power"), *off = ir_dev_key(d, "off");
    const char *e = NULL;
    char s[8];
    if ((q->has & IR_S_SPEED) && q->speed > d->speeds) return "badValue";
    if (q->has & IR_S_SPEED)
    {
        f->on = q->speed;
        if (q->speed) f->speed = q->speed;
    }
    if (q->has & IR_S_ON) f->on = q->on && !((q->has & IR_S_SPEED) && !q->speed);
    if (q->has & IR_S_OSC) f->osc = q->osc;
    if (was.on && !f->on) e = key_code(off ? off : power, &c[(*n)++]);
    else if (!was.on && f->on && power) e = key_code(power, &c[(*n)++]);
    if (!e && f->on && (f->speed != was.speed || (!was.on && !power)))
    {
        snprintf(s, sizeof(s), "s%u", f->speed);
        e = key_code(ir_dev_key(d, s), &c[(*n)++]);
    }
    if (!e && f->osc != was.osc) e = key_code(ir_dev_key(d, "osc"), &c[(*n)++]);
    return e;
}

static int lamp_move(const ir_dev_full_t *d, int i, int from, int to, const ir_key_t **k) // -> presses
{
    const int n = d->steps[i];
    if (lamp_two(d, i)) { *k = ir_dev_key(d, LAMP_KEYS[i][to > from ? 1 : 2]); return abs(to - from); }
    *k = ir_dev_key(d, LAMP_KEYS[i][0]);
    return d->dir[i] == 2 ? (from - to + n) % n : (to - from + n) % n; // after the end the other end
}
static const char *plan_lamp(const ir_dev_full_t *d, const ir_devset_t *q, ir_code_t *c, uint8_t *times, int *n)
{
    ir_lamp_state_t *l = &s_plan.lamp;
    const ir_lamp_state_t was = *l;
    const ir_key_t *k;
    const char *e = NULL;
    for (int i = 0; i < 2; i++)
    {
        if (!(q->has & IR_S_BR << i)) continue;
        if (q->lv[i] < 1 || q->lv[i] > d->steps[i] || ((q->has & IR_S_ON) && !q->on)) return "badValue";
        l->lv[i] = q->lv[i];
        l->on = true; // a level turns it on
    }
    if (q->has & IR_S_ON) l->on = q->on;
    if (l->on != was.on)
        e = key_code(ir_dev_key(d, l->on ? "on" : "off") ?: ir_dev_key(d, "power"), &c[(*n)++]);
    for (int i = 0; !e && l->on && i < 2; i++)
    {
        if (l->lv[i] == was.lv[i]) continue;
        const int m = lamp_move(d, i, was.lv[i], l->lv[i], &k);
        times[*n] = m;
        e = key_code(k, &c[(*n)++]);
    }
    return e;
}
static void lamp_press(const ir_dev_full_t *d, const char *k)
{
    ir_lamp_state_t *l = &s_plan.lamp;
    if (!strcmp(k, "power")) l->on = !l->on;
    else if (!strcmp(k, "on") || !strcmp(k, "off")) l->on = k[1] == 'n';
    for (int i = 0; l->on && i < 2; i++)
        for (int j = 0; j < 3; j++)
        {
            const int n = d->steps[i], v = l->lv[i];
            if (!n || strcmp(k, LAMP_KEYS[i][j])) continue;
            if (j) l->lv[i] = j == 1 ? (v < n ? v + 1 : n) : (v > 1 ? v - 1 : 1);
            else l->lv[i] = d->dir[i] == 2 ? (v + n - 2) % n + 1 : v % n + 1;
        }
}

static const char *plan_press(const ir_dev_full_t *d, const char *k, ir_code_t *c, int *n)
{
    ir_fan_state_t *f = &s_plan.fan;
    const ir_key_t *key = d->kind == IR_DEV_AC ? NULL : ir_dev_key(d, k);
    if (!key) return "notFound";
    if (d->kind == IR_DEV_FAN)
    {
        const int s = speed_of(k);
        if (s) { f->on = true; f->speed = s; }
        else if (!strcmp(k, "off")) f->on = false;
        else if (!strcmp(k, "power")) f->on = !f->on;
        else if (!strcmp(k, "osc")) f->osc = !f->osc;
    }
    if (d->kind == IR_DEV_LAMP) lamp_press(d, k);
    *n = 1;
    return key_code(key, c);
}

int ir_dev_gap_ms(int id) // 0 = default
{
    ir_dev_full_t d;
    const int g = ir_dev_load(id, &d) ? 0 : d.gap_ms;
    ir_dev_free(&d);
    return g;
}
const char *ir_dev_plan(const ir_devset_t *q0, bool press, ir_code_t c[IR_DEV_CODES], uint8_t times[IR_DEV_CODES], int *n)
{
    const rec_t *r = rec(q0->dev);
    ir_devset_t qq = *q0;
    const ir_devset_t *q = &qq;
    ir_dev_full_t d;
    const char *e = ir_dev_load(q0->dev, &d);
    *n = 0;
    memset(times, 1, IR_DEV_CODES);
    if (r) s_plan = r->d.st;
    if (qq.has & IR_S_ON_TGL) // flip the assumed state
    {
        qq.on = d.kind == IR_DEV_AC ? !s_plan.ac.mode : d.kind == IR_DEV_LAMP ? !s_plan.lamp.on : !s_plan.fan.on;
        qq.has = (qq.has & ~IR_S_ON_TGL) | IR_S_ON;
    }
    if (qq.has & IR_S_OSC_TGL)
    {
        qq.osc = !s_plan.fan.osc;
        qq.has = (qq.has & ~IR_S_OSC_TGL) | IR_S_OSC;
    }
    if (!e) e = press                   ? plan_press(&d, q->k, c, n)
                : d.kind == IR_DEV_AC   ? plan_ac(&d, q, c, n)
                : d.kind == IR_DEV_FAN  ? plan_fan(&d, q, c, n)
                : d.kind == IR_DEV_LAMP ? plan_lamp(&d, q, c, times, n)
                                        : "notFound";
    ir_dev_free(&d);
    return e;
}
bool ir_dev_commit(int id)
{
    rec_t *r = rec(id);
    if (!r || r->d.kind == IR_DEV_REMOTE) return false;
    const bool changed = take(r, &s_plan);
    ir_pub_dev_state(id); // also unchanged: who asked for another value sees that it was not taken
    return changed;
}
bool ir_dev_received(int id, const ir_proto_t *p)
{
    rec_t *r = rec(id);
    if (!r || !r->model) return false;
    ir_dev_state_t st = r->d.st;
    if (!ir_ac_unpack(r->model, p, &st.ac)) return false;
    fit(r, &st);
    if (!take(r, &st)) return false;
    ir_pub_dev_state(id);
    return true;
}

// ---- models ----
void ir_dev_models(ir_out_t *o)
{
    const char *n;
    ir_out_raw(o, "[");
    for (int i = 1; (n = ir_ac_name(i)); i++)
    {
        ir_ac_caps_t c;
        ir_ac_caps(i, &c);
        ir_out_fmt(o, "%s{\"model\":\"%s\",\"protocol\":", i > 1 ? "," : "", n);
        ir_out_str(o, ir_proto_name(ir_ac_proto(i)));
        ir_out_fmt(o, ",\"beta\":%s,\"caps\":{\"modes\":", ir_ac_beta(i) ? "true" : "false");
        ir_out_words(o, ir_ac_modes, c.modes);
        ir_out_raw(o, ",\"fans\":");
        ir_out_words(o, ir_ac_fans, c.fans);
        ir_out_raw(o, ",\"swings\":");
        ir_out_words(o, ir_ac_swings, c.swings);
        ir_out_fmt(o, ",\"tmin\":%u,\"tmax\":%u,\"step\":%s}}", c.tmin, c.tmax, c.half ? "0.5" : "1");
    }
    ir_out_raw(o, "]");
}
void ir_dev_identify(ir_out_t *o, const ir_proto_t *p)
{
    const char *n, *sep = "";
    ir_out_raw(o, "[");
    for (int pass = 0; p && pass < 2; pass++) // first the models that would send exactly this frame
        for (int i = 1; (n = ir_ac_name(i)); i++)
        {
            rec_t r = {.d.kind = IR_DEV_AC};
            ir_proto_t back;
            ir_ac_caps(i, &r.caps);
            fit(&r, &r.d.st);
            if (!ir_ac_unpack(i, p, &r.d.st.ac)) continue;
            fit(&r, &r.d.st);
            const bool same = !ir_ac_pack(i, &r.d.st.ac, NULL, &back) && ir_proto_hash(&back) == ir_proto_hash(p);
            if (same == pass) continue;
            ir_out_fmt(o, "%s{\"model\":\"%s\",\"state\":", sep, n);
            ac_state(o, &r.d.st.ac, &r.caps);
            ir_out_raw(o, "}");
            sep = ",";
        }
    ir_out_raw(o, "]");
}
