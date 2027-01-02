// Small JSON reader / writer: 1024 timings must not become 1024 tree nodes. No IDF calls.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ir_dev.h"

// ---- writer ----
void ir_out_mem(ir_out_t *o, const char *s, size_t n)
{
    if (o->fail) return;
    if (o->n + n + 1 > o->cap)
    {
        size_t cap = o->cap ? o->cap : 128;
        while (cap < o->n + n + 1) cap += cap < 4096 ? cap : 4096;
        char *p = realloc(o->p, cap);
        if (!p) { o->fail = true; return; }
        o->p = p;
        o->cap = cap;
    }
    memcpy(o->p + o->n, s, n);
    o->n += n;
    o->p[o->n] = 0;
}
void ir_out_raw(ir_out_t *o, const char *s) { ir_out_mem(o, s, strlen(s)); }
void ir_out_fmt(ir_out_t *o, const char *fmt, ...)
{
    char b[128];
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    if (n < 0 || n >= (int)sizeof(b)) o->fail = true;
    else ir_out_mem(o, b, n);
}
void ir_out_str(ir_out_t *o, const char *s)
{
    ir_out_mem(o, "\"", 1);
    for (; *s; s++)
    {
        if (*s == '"' || *s == '\\') { ir_out_mem(o, "\\", 1); ir_out_mem(o, s, 1); }
        else if ((unsigned char)*s < 0x20) ir_out_fmt(o, "\\u%04x", *s);
        else ir_out_mem(o, s, 1);
    }
    ir_out_mem(o, "\"", 1);
}
void ir_out_proto(ir_out_t *o, const ir_proto_t *p)
{
    ir_out_raw(o, ",\"protocol\":");
    ir_out_str(o, ir_proto_name(p->id));
    if (!ir_proto_has_data(p->id)) ir_out_fmt(o, ",\"address\":%lu,\"command\":%lu", (unsigned long)p->address, (unsigned long)p->command);
    else if (p->len)
    {
        ir_out_raw(o, ",\"data\":\"");
        for (int i = 0; i < p->len; i++) ir_out_fmt(o, "%02X", p->data[i]);
        ir_out_raw(o, "\"");
    }
    if (p->repeat) ir_out_raw(o, ",\"repeat\":true");
}
void ir_out_code(ir_out_t *o, const ir_code_t *c, bool received)
{
    if (received || !c->proto)
    {
        ir_out_raw(o, "\"timings\":[");
        for (int i = 0; i < c->n; i++) ir_out_fmt(o, i ? ",%ld" : "%ld", (long)c->timings[i]);
        ir_out_raw(o, "],");
    }
    ir_out_fmt(o, "\"modulation\":%lu", (unsigned long)c->modulation);
    if (c->proto) ir_out_proto(o, c->proto);
    if (!received) ir_out_fmt(o, ",\"times\":%u", c->times ? c->times : 1);
}
const char *const ir_ac_modes[] = {"off", "auto", "cool", "heat", "dry", "fan_only", NULL};
const char *const ir_ac_fans[] = {"auto", "quiet", "low", "medium_low", "medium", "medium_high", "high", "turbo", NULL};
const char *const ir_ac_swings[] = {"off", "vertical", "horizontal", "both", NULL};
const char *const ir_dev_kinds[] = {"remote", "ac", "fan", "lamp", NULL};
void ir_out_words(ir_out_t *o, const char *const *words, unsigned mask)
{
    const char *sep = "[";
    if (!mask) ir_out_raw(o, sep);
    for (int i = 0; words[i]; i++)
        if (mask & 1u << i) { ir_out_raw(o, sep); ir_out_str(o, words[i]); sep = ","; }
    ir_out_raw(o, "]");
}
void ir_out_free(ir_out_t *o) { free(o->p); memset(o, 0, sizeof(*o)); }

// ---- reader ----
static void ws(ir_rd_t *r) { while (r->p < r->e && (*r->p == ' ' || *r->p == '\t' || *r->p == '\n' || *r->p == '\r')) r->p++; }
bool ir_rd_ch(ir_rd_t *r, char c)
{
    ws(r);
    if (r->p >= r->e || *r->p != c) return false;
    r->p++;
    return true;
}
bool ir_rd_word(ir_rd_t *r, const char *w)
{
    const size_t n = strlen(w);
    ws(r);
    if ((size_t)(r->e - r->p) < n || memcmp(r->p, w, n)) return false;
    r->p += n;
    return true;
}

static int hex(ir_rd_t *r, int n) // n digits, -1 = bad
{
    int v = 0;
    if (r->e - r->p < n) return -1;
    while (n--)
    {
        const char c = *r->p++;
        const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) return -1;
        v = v * 16 + d;
    }
    return v;
}

// 1 = read, 0 = valid but longer than cap (out = ""), -1 = bad. out may be NULL.
int ir_rd_str(ir_rd_t *r, char *out, size_t cap)
{
    size_t n = 0;
    bool fit = true;
    if (!ir_rd_ch(r, '"')) return -1;
    while (r->p < r->e && *r->p != '"')
    {
        char u[4];
        int l = 1;
        u[0] = *r->p++;
        if ((unsigned char)u[0] < 0x20) return -1;
        if (u[0] == '\\')
        {
            if (r->p >= r->e) return -1;
            const char c = *r->p++;
            const char *from = "\"\\/bfnrt", *to = "\"\\/\b\f\n\r\t", *f = c ? strchr(from, c) : NULL;
            if (f) u[0] = to[f - from];
            else if (c == 'u')
            {
                long v = hex(r, 4);
                if (v <= 0) return -1; // \u0000 would cut the text
                if (v >= 0xD800 && v < 0xDC00)
                {
                    if (r->e - r->p < 6 || r->p[0] != '\\' || r->p[1] != 'u') return -1;
                    r->p += 2;
                    const int lo = hex(r, 4);
                    if (lo < 0xDC00 || lo > 0xDFFF) return -1;
                    v = 0x10000 + ((v - 0xD800) << 10) + (lo - 0xDC00);
                }
                else if (v >= 0xDC00 && v < 0xE000) return -1;
                if (v < 0x80) u[0] = v;
                else if (v < 0x800) { l = 2; u[0] = 0xC0 | v >> 6; u[1] = 0x80 | (v & 63); }
                else if (v < 0x10000) { l = 3; u[0] = 0xE0 | v >> 12; u[1] = 0x80 | (v >> 6 & 63); u[2] = 0x80 | (v & 63); }
                else { l = 4; u[0] = 0xF0 | v >> 18; u[1] = 0x80 | (v >> 12 & 63); u[2] = 0x80 | (v >> 6 & 63); u[3] = 0x80 | (v & 63); }
            }
            else return -1;
        }
        if (n + l + 1 > cap) fit = false;
        else if (out) memcpy(out + n, u, l);
        n += l;
    }
    if (r->p >= r->e) return -1;
    r->p++;
    if (out) out[fit ? n : 0] = 0;
    return fit ? 1 : 0;
}

// Number * mul, which has to be whole; a fraction or exponent is accepted (562.0)
bool ir_rd_num(ir_rd_t *r, long *v, int mul)
{
    ws(r);
    const char *s = r->p;
    bool neg = false, plain = true;
    long x = 0;
    int digits = 0;
    if (r->p < r->e && *r->p == '-') { neg = true; r->p++; }
    for (; r->p < r->e; r->p++)
    {
        const char c = *r->p;
        if (c >= '0' && c <= '9')
        {
            if (plain && ++digits > 9) return false;
            if (plain) x = x * 10 + (c - '0');
        }
        else if (digits && (c == '.' || c == 'e' || c == 'E' || ((c == '+' || c == '-') && !plain))) plain = false;
        else break;
    }
    if (!digits) return false;
    if (plain) { *v = (neg ? -x : x) * mul; return true; }
    char b[32], *end;
    const size_t n = r->p - s;
    if (n >= sizeof(b)) return false;
    memcpy(b, s, n);
    b[n] = 0;
    const double d = strtod(b, &end) * mul;
    if (*end || d > 1e9 || d < -1e9 || d != (double)(long)d) return false;
    *v = (long)d;
    return true;
}

static bool u32(ir_rd_t *r, uint32_t *v)
{
    uint64_t x = 0;
    ws(r);
    const char *s = r->p;
    for (; r->p < r->e && *r->p >= '0' && *r->p <= '9' && x <= UINT32_MAX; r->p++) x = x * 10 + (*r->p - '0');
    *v = (uint32_t)x;
    return r->p > s && x <= UINT32_MAX;
}

bool ir_rd_skip(ir_rd_t *r) // any value
{
    int depth = 0;
    do
    {
        ws(r);
        if (r->p >= r->e) return false;
        const char c = *r->p;
        if (c == '"') { if (ir_rd_str(r, NULL, 0) < 0) return false; }
        else if (c == '{' || c == '[') { depth++; r->p++; }
        else if (c == '}' || c == ']') { if (!depth--) return false; r->p++; }
        else if (depth && (c == ',' || c == ':')) r->p++;
        else
        {
            const char *s = r->p;
            while (r->p < r->e && !strchr(",:]}[{\" \t\r\n", *r->p)) r->p++;
            if (r->p == s) return false;
        }
    } while (depth);
    return true;
}

static const char *timings(ir_rd_t *r, ir_code_t *c)
{
    int cap = 0;
    c->n = 0;
    if (!ir_rd_ch(r, '[')) return "badTimings";
    if (ir_rd_ch(r, ']')) return "badTimings";
    do
    {
        long v;
        if (!ir_rd_num(r, &v, 1)) return "badTimings";
        if (c->n >= IR_TIMINGS_MAX) return "tooLong";
        if (c->n >= cap)
        {
            cap = cap ? cap * 2 : 128;
            int32_t *t = realloc(c->timings, cap * sizeof(int32_t));
            if (!t) return "noMem";
            c->timings = t;
        }
        c->timings[c->n++] = (int32_t)v;
    } while (ir_rd_ch(r, ','));
    return ir_rd_ch(r, ']') ? NULL : "badTimings";
}

const char *ir_rd_object(const char *js, int len, ir_field_fn fn, void *arg)
{
    ir_rd_t r = {js, js + len};
    char key[16];
    if (!ir_rd_ch(&r, '{')) return "badJson";
    if (!ir_rd_ch(&r, '}'))
    {
        do
        {
            if (ir_rd_str(&r, key, sizeof(key)) < 0 || !ir_rd_ch(&r, ':')) return "badJson";
            const char *e = fn(&r, key, arg);
            if (e) return e;
        } while (ir_rd_ch(&r, ','));
        if (!ir_rd_ch(&r, '}')) return "badJson";
    }
    ws(&r);
    return r.p == r.e ? NULL : "badJson";
}

static const char *req_field(ir_rd_t *r, const char *key, void *arg)
{
    ir_req_t *q = arg;
    long v;
    if (!strcmp(key, "timings"))
    {
        q->has |= IR_H_TIMINGS;
        return timings(r, &q->code);
    }
    if (!strcmp(key, "protocol"))
    {
        char b[32];
        q->has |= IR_H_PROTO;
        if (!ir_proto_name(1)) return ir_rd_skip(r) ? NULL : "badJson"; // refused at the end: the name of the preset may follow
        return ir_rd_str(r, b, sizeof(b)) == 1 && (q->proto.id = ir_proto_find(b, strlen(b))) ? NULL : "badCode";
    }
    if (ir_proto_name(1) && (!strcmp(key, "address") || !strcmp(key, "command")))
    {
        const bool a = key[0] == 'a';
        q->has |= a ? IR_H_ADDR : IR_H_CMD;
        return u32(r, a ? &q->proto.address : &q->proto.command) ? NULL : "badCode";
    }
    if (ir_proto_name(1) && !strcmp(key, "data"))
    {
        char b[IR_DATA_MAX * 2 + 1];
        if (ir_rd_str(r, b, sizeof(b)) != 1) return "badCode";
        const int l = strlen(b);
        ir_rd_t h = {b, b + l};
        q->has |= IR_H_DATA;
        q->proto.len = l / 2;
        for (int i = 0, x; i < l / 2; i++)
        {
            if ((x = hex(&h, 2)) < 0) return "badCode";
            q->proto.data[i] = x;
        }
        return l && !(l & 1) ? NULL : "badCode";
    }
    if (!strcmp(key, "modulation"))
    {
        if (ir_rd_word(r, "null")) return NULL; // absent
        if (!ir_rd_num(r, &v, 1) || v < 0 || v > IR_MOD_MAX || (v && v < IR_MOD_MIN)) return "badValue";
        q->code.modulation = v;
        q->has |= IR_H_MOD;
        return NULL;
    }
    if (!strcmp(key, "times"))
    {
        if (!ir_rd_num(r, &v, 1) || v < 1 || v > IR_TIMES_MAX) return "badValue";
        q->code.times = v;
        q->has |= IR_H_TIMES;
        return NULL;
    }
    if (!strcmp(key, "id"))
    {
        if (!ir_rd_num(r, &v, 1) || v < 0 || v > 65535) return "notFound";
        q->id = v;
        q->has |= IR_H_ID;
        return NULL;
    }
    if (!strcmp(key, "name"))
    {
        ws(r);
        const bool is_str = r->p < r->e && *r->p == '"';
        const int k = is_str ? ir_rd_str(r, q->name, sizeof(q->name)) : 0;
        q->has |= IR_H_NAME;
        return k > 0 ? NULL : k < 0 ? "badJson" : "badName";
    }
    if (!strcmp(key, "last") || !strcmp(key, "raw"))
    {
        bool *b = key[0] == 'l' ? &q->last : &q->raw;
        *b = ir_rd_word(r, "true");
        if (!*b && !ir_rd_word(r, "false")) return "badValue";
        if (q->last) q->has |= IR_H_LAST;
        return NULL;
    }
    return ir_rd_skip(r) ? NULL : "badJson";
}

const char *ir_json_req(const char *js, int len, ir_req_t *q)
{
    memset(q, 0, sizeof(*q));
    q->code.modulation = IR_MOD_DEFAULT;
    q->code.times = 1;
    const char *e = ir_rd_object(js, len, req_field, q);
    if (e || (q->has & (IR_H_PROTO | IR_H_TIMINGS)) != IR_H_PROTO) return e;
    if (!ir_proto_name(1)) return "noProtocols";
    if ((q->has & (IR_H_ADDR | IR_H_CMD | IR_H_DATA)) != (ir_proto_has_data(q->proto.id) ? IR_H_DATA : IR_H_ADDR | IR_H_CMD)) return "badCode";
    const ir_code_t c = {.times = (q->has & IR_H_TIMES) ? q->code.times : 0, .proto = &q->proto};
    return ir_code_copy(&q->code, &c) ? ir_code_encode(&q->code) : "noMem";
}
void ir_req_free(ir_req_t *q) { ir_code_free(&q->code); }

static const char *set_field(ir_rd_t *r, const char *key, void *arg)
{
    ir_settings_t *s = arg;
    static const char *const keys[] = {"irDuty", "irIdle", "irJoin", "irMute", "irRxHz", "irRxPub"};
    static const long lo[] = {25, 5, 0, 0, IR_MOD_MIN, 0}, hi[] = {50, 32, 200, 1000, IR_MOD_MAX, 1};
    for (int i = 0; i < 6; i++)
    {
        if (strcmp(key, keys[i])) continue;
        long v;
        if (i == 5 && ir_rd_word(r, "true")) v = 1;
        else if (i == 5 && ir_rd_word(r, "false")) v = 0;
        else if (!ir_rd_num(r, &v, 1)) return "badValue";
        if (v < lo[i] || v > hi[i]) return "badValue";
        switch (i)
        {
        case 0: s->duty = v; break;
        case 1: s->idle = v; break;
        case 2: s->join = v; break;
        case 3: s->mute = v; break;
        case 4: s->rx_hz = v; break;
        default: s->rx_pub = v; break;
        }
        return NULL;
    }
    return ir_rd_skip(r) ? NULL : "badJson";
}
const char *ir_json_settings(const char *js, int len, ir_settings_t *s) { return ir_rd_object(js, len, set_field, s); }

int ir_word(const char *const *words, const char *s, int len)
{
    for (int i = 0; words[i]; i++)
        if ((int)strlen(words[i]) == len && !memcmp(words[i], s, len)) return i;
    return -1;
}

static const char *devset_field(ir_rd_t *r, const char *key, void *arg)
{
    ir_devset_t *q = arg;
    const struct { const char *key; const char *const *words; uint8_t *v; unsigned bit; } W[] = {
        {"mode", ir_ac_modes, &q->mode, IR_S_MODE}, {"last", ir_ac_modes, &q->last, IR_S_LAST},
        {"fan", ir_ac_fans, &q->fan, IR_S_FAN}, {"swing", ir_ac_swings, &q->swing, IR_S_SWING}};
    long v;
    for (int i = 0; i < 4; i++)
    {
        char b[16];
        if (strcmp(key, W[i].key)) continue;
        const int w = ir_rd_str(r, b, sizeof(b)) == 1 ? ir_word(W[i].words, b, strlen(b)) : -1;
        if (w < 0) return "badValue";
        *W[i].v = w;
        q->has |= W[i].bit;
        return NULL;
    }
    if (!strcmp(key, "dev"))
    {
        if (!ir_rd_num(r, &v, 1) || v < 1 || v > 65535) return "notFound";
        q->dev = v;
        return NULL;
    }
    if (!strcmp(key, "k")) return ir_rd_str(r, q->k, sizeof(q->k)) == 1 ? NULL : "notFound";
    if (!strcmp(key, "on") || !strcmp(key, "osc") || !strcmp(key, "sync"))
    {
        bool sync = false, *b = key[0] == 's' ? &sync : key[1] == 'n' ? &q->on : &q->osc;
        if (key[0] != 's' && ir_rd_word(r, "\"toggle\""))
        {
            q->has |= key[1] == 'n' ? IR_S_ON_TGL : IR_S_OSC_TGL;
            return NULL;
        }
        *b = ir_rd_word(r, "true");
        q->has |= key[0] == 's' ? (sync ? IR_S_SYNC : 0) : key[1] == 'n' ? IR_S_ON : IR_S_OSC;
        return *b || ir_rd_word(r, "false") ? NULL : "badValue";
    }
    if (!strcmp(key, "temp") || !strcmp(key, "speed") || !strcmp(key, "br") || !strcmp(key, "ct"))
    {
        const bool t = key[0] == 't', l = key[1] == 'r' || key[1] == 't';
        if (!ir_rd_num(r, &v, t ? 2 : 1) || v < 0 || v > 200) return "badValue";
        *(t ? &q->t2 : l ? &q->lv[key[0] == 'c'] : &q->speed) = v;
        q->has |= t ? IR_S_TEMP : l ? IR_S_BR << (key[0] == 'c') : IR_S_SPEED;
        return NULL;
    }
    return ir_rd_skip(r) ? NULL : "badJson";
}
const char *ir_json_devset(const char *js, int len, ir_devset_t *q)
{
    memset(q, 0, sizeof(*q));
    return ir_rd_object(js, len, devset_field, q);
}

bool ir_settings_ok(const ir_settings_t *s)
{
    return s->duty >= 25 && s->duty <= 50 && s->idle >= 5 && s->idle <= 32 && s->join <= 200 && s->mute <= 1000 &&
           s->rx_hz >= IR_MOD_MIN && s->rx_hz <= IR_MOD_MAX;
}

bool ir_json_is_object(const char *js, int len)
{
    ir_rd_t r = {js, js + len};
    return ir_rd_ch(&r, '{');
}

bool ir_json_int(const char *js, int len, int *v)
{
    ir_rd_t r = {js, js + len};
    long x;
    if (!ir_rd_num(&r, &x, 1)) return false;
    ws(&r);
    *v = (int)x;
    return r.p == r.e;
}

bool ir_json_text(const char *js, int len, char *out, size_t cap)
{
    ir_rd_t r = {js, js + len};
    ws(&r);
    if (r.p < r.e && *r.p == '"')
    {
        const int k = ir_rd_str(&r, out, cap);
        ws(&r);
        if (k >= 0 && r.p == r.e) return k > 0;
    }
    if (len < 0 || (size_t)len >= cap || memchr(js, 0, len)) { out[0] = 0; return false; }
    memcpy(out, js, len);
    out[len] = 0;
    return true;
}

bool ir_text_clean(char *s, int max)
{
    size_t a = 0, n = strlen(s);
    while (n && s[n - 1] == ' ') s[--n] = 0;
    while (s[a] == ' ') a++;
    memmove(s, s + a, n - a + 1);
    int chars = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; chars++)
    {
        const int l = *p < 0x80 ? 1 : *p >= 0xC2 && *p < 0xE0 ? 2 : *p >= 0xE0 && *p < 0xF0 ? 3 : *p >= 0xF0 && *p < 0xF5 ? 4 : 0;
        if (!l || *p < 0x20 || *p == 0x7f) return false;
        for (int i = 1; i < l; i++)
            if ((p[i] & 0xC0) != 0x80) return false;
        if ((p[0] == 0xE0 && p[1] < 0xA0) || (p[0] == 0xED && p[1] > 0x9F) || (p[0] == 0xF0 && p[1] < 0x90) || (p[0] == 0xF4 && p[1] > 0x8F)) return false;
        if (p[0] == 0xC2 && p[1] < 0xA0) return false; // C1 control characters
        p += l;
    }
    return chars >= 1 && chars <= max;
}
bool ir_name_clean(char *s) { return ir_text_clean(s, IR_NAME_CHARS); }
