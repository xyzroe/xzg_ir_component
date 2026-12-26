// Command layer: one function for MQTT and HTTP, learning, send queue, status. Runs in the worker task. No IDF calls.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "ir_dev.h"

static const char *TAG = "ir";
#define QUEUE 4            // codes waiting behind the one being sent
#define NOISE_MIN 6        // shorter frames are noise (or NEC repeat marks)
#define RX_PER_S 5         // published codes per second
#define REPEATS_PER_S 3    // ... of them repeat frames of a held key: leave room for another key
#define REPEAT_MS 200      // longest time from a code to its repeat frame
#define MATCH_READS 4      // raw codes: preset files compared for one received code
#define JOIN_WAIT_MS 500   // learning: longest following frame, it is reported only when it is complete
#define SAME_MAX 3         // a held key sends the same frame again and again: enough

static xzg_ir_config_t s_cfg;
static char s_root[64];
static ir_settings_t s_set = IR_SETTINGS_DEFAULT; // guarded by ir_lock()
static bool s_tx, s_rx, s_listen;                 // s_listen: value in the last status

typedef struct { ir_code_t code; int id; } job_t;
static job_t s_job[QUEUE + 1];                    // [0] = being sent
static int s_jobs;
static int64_t s_tx_to = -1;                      // end of the last sending, us; -1 = none yet, INT64_MAX = running

static ir_code_t s_last, s_learned;
static int s_match;                               // preset of s_last, 0 = none
static uint32_t s_last_ms;                        // time of s_last or its last repeat frame
static int s_sel;                                 // selected preset, 0 = none
static char s_draft[IR_NAME_BYTES + 1];
static const char *s_err;                         // last error
static uint32_t s_n_sent, s_n_rx, s_n_err;

static bool s_learning;
static uint32_t s_learn_ms, s_join_ms;            // start; time of the last joined frame
static int32_t *s_j;                              // joined frames
static int s_jn, s_jprev, s_jsame;                // count, start of the last frame in it, identical frames in a row
static int64_t s_jend;                            // us, end of the last mark

static uint32_t s_rate_ms;
static int s_rate_n;

void ir_core_settings(ir_settings_t *s)
{
    ir_lock();
    *s = s_set;
    ir_unlock();
}
bool ir_core_set_settings(const ir_settings_t *s)
{
    if (!ir_settings_ok(s)) return false;
    ir_lock();
    s_set = *s;
    ir_unlock();
    return true;
}
bool ir_core_tx(void) { return s_tx; }
bool ir_core_rx(void) { return s_rx; }
bool ir_core_continuous(void)
{
    ir_settings_t s;
    ir_core_settings(&s);
    return s_rx && s.rx_pub;
}
bool ir_core_wanted(void) { return s_learning || ir_core_continuous(); }
uint32_t ir_core_mute_ms(void)
{
    ir_settings_t s;
    ir_core_settings(&s);
    if (!s.mute || s_tx_to < 0) return 0;
    if (s_tx_to == INT64_MAX) return UINT32_MAX;
    const int64_t left = s_tx_to + s.mute * 1000 - ir_now_us();
    return left > 0 ? (uint32_t)((left + 999) / 1000) : 0;
}
bool ir_core_listen(void) { return ir_core_wanted() && !ir_core_mute_ms(); }
bool ir_core_sending(void) { return s_jobs; }
bool ir_core_busy(void) { return s_learning; }
void ir_core_notify(const char *event, const char *json) { if (s_cfg.notify) s_cfg.notify(event, json); }

static void learn_end(void)
{
    s_learning = false;
    free(s_j);
    s_j = NULL;
    s_jn = 0;
}

void ir_core_init(const xzg_ir_config_t *cfg, bool tx, bool rx)
{
    s_cfg = *cfg;
    s_tx = tx;
    s_rx = rx;
    ir_core_set_settings(&cfg->settings);
    if (cfg->root) snprintf(s_root, sizeof(s_root), "%s", cfg->root);
    s_cfg.root = cfg->root ? s_root : NULL;
    if (!s_cfg.max_presets) s_cfg.max_presets = 24;
    if (!s_cfg.max_bytes) s_cfg.max_bytes = 48 * 1024;
    // state of a fresh start (host tests call this again)
    learn_end();
    for (int i = 0; i <= QUEUE; i++) ir_code_free(&s_job[i].code);
    s_jobs = 0;
    s_tx_to = -1;
    ir_code_free(&s_last);
    ir_code_free(&s_learned);
    s_sel = s_match = 0;
    s_draft[0] = 0;
    s_listen = ir_core_wanted();
    s_err = NULL;
    s_n_sent = s_n_rx = s_n_err = 0;
    s_rate_ms = ir_now_ms();
    s_rate_n = 0;
    ir_store_open(s_cfg.root, s_cfg.max_presets, s_cfg.max_bytes, s_cfg.fs_free);
    ir_dev_open(s_cfg.root);
}

static const char *sel_name(void)
{
    const ir_preset_t *p = ir_store_id(s_sel);
    return p ? p->name : IR_NEW_PRESET;
}

void ir_core_status(ir_out_t *o, bool lists)
{
#define B(x) ((x) ? "true" : "false")
    const char *st = s_learning ? "learning" : s_jobs ? "sending" : s_err ? "error" : s_learned.n ? "learned" : "idle";
    ir_out_fmt(o, "{\"tx\":%s,\"rx\":%s,\"listen\":%s,\"state\":\"%s\",\"preset\":", B(s_tx), B(s_rx), B(ir_core_wanted()), st);
    ir_out_str(o, sel_name());
    ir_out_raw(o, ",\"name\":");
    ir_out_str(o, s_draft);
    ir_out_fmt(o, ",\"count\":%d,\"max\":%u,\"bytes\":%lu,\"maxBytes\":%lu", ir_store_count(), s_cfg.max_presets,
               (unsigned long)ir_store_bytes(), (unsigned long)s_cfg.max_bytes);
    ir_out_fmt(o, ",\"storage\":%s,\"learned\":%s,\"last\":%u", B(ir_store_ready()), B(s_learned.n), s_last.n);
    ir_out_fmt(o, ",\"sent\":%lu,\"received\":%lu,\"errors\":%lu,\"err\":\"%s\"", (unsigned long)s_n_sent, (unsigned long)s_n_rx,
               (unsigned long)s_n_err, s_err ? s_err : "");
    for (int data = 0; lists && data < 2; data++)
    {
        const char *n, *sep = "";
        ir_out_raw(o, data ? "],\"dataProtocols\":[" : ",\"protocols\":[");
        for (int i = 1; (n = ir_proto_name(i)); i++)
            if (ir_proto_has_data(i) == data) { ir_out_raw(o, sep); ir_out_str(o, n); sep = ","; }
    }
    ir_out_raw(o, lists ? "]}" : "}");
#undef B
}

void ir_core_presets(ir_out_t *o)
{
    const ir_preset_t *p;
    ir_out_raw(o, "[");
    for (int i = 0; (p = ir_store_at(i)); i++)
    {
        ir_out_fmt(o, "%s{\"id\":%u,\"name\":", i ? "," : "", p->id);
        ir_out_str(o, p->name);
        ir_out_fmt(o, ",\"n\":%u,\"modulation\":%lu", p->n, (unsigned long)p->modulation);
        if (p->proto && p->proto != IR_PROTO_OFF) ir_out_proto(o, &(ir_proto_t){.id = p->proto, .address = p->address, .command = p->command});
        ir_out_fmt(o, ",\"times\":%u}", p->times);
    }
    ir_out_raw(o, "]");
}

static void event(ir_out_t *o)
{
    if (!o->fail && o->n)
    {
        ir_pub_event(o->p, o->n);
        ir_core_notify("ir_event", o->p);
    }
}
static void state_event(int id, ir_out_t *o)
{
    ir_out_fmt(o, "{\"event\":\"state\",\"dev\":%d,\"state\":", id);
    ir_dev_state(o, ir_dev_id(id));
    ir_out_raw(o, "}");
}
static void error_text(ir_out_t *o, const char *cmd, const char *reason)
{
    ir_out_raw(o, "{\"event\":\"error\",\"cmd\":");
    ir_out_str(o, cmd);
    ir_out_fmt(o, ",\"reason\":\"%s\"}", reason);
}
static void error_json(ir_out_t *o, const char *cmd, const char *reason)
{
    s_err = reason;
    s_n_err++;
    error_text(o, cmd, reason);
}
void ir_core_reject(const char *cmd, const char *reason)
{
    ir_out_t o = {0};
    error_json(&o, cmd, reason);
    event(&o);
    ir_out_free(&o);
    ir_pub_status();
}

// ---- sending ----
static void tx_next(void)
{
    while (s_jobs)
    {
        const char *e = s_cfg.blocked && s_cfg.blocked() ? "blocked" : NULL;
        ir_settings_t s;
        ir_core_settings(&s);
        if (!e)
        {
            s_tx_to = INT64_MAX; // ir_drv_send() stops the receiver first
            if (s.mute) s_jn = 0; // learning: what came before the pause is only a part, wait for a new code
        }
        if (!e && ir_drv_send(&s_job[0].code, s.duty)) return;
        if (!e) s_tx_to = ir_now_us();
        ir_code_free(&s_job[0].code);
        memmove(s_job, s_job + 1, sizeof(job_t) * QUEUE);
        memset(&s_job[QUEUE], 0, sizeof(job_t));
        s_jobs--;
        ir_core_reject("send", e ? e : "sendFailed");
    }
}

static const char *tx_add(ir_code_t *c, int id) // takes the memory
{
    if (!s_tx) return "noTx";
    if (s_cfg.blocked && s_cfg.blocked()) return "blocked";
    const char *e = ir_code_check(c);
    if (e) return e;
    if (s_jobs > QUEUE) return "busy";
    s_job[s_jobs] = (job_t){*c, id};
    c->timings = NULL;
    c->proto = NULL;
    return s_jobs++ ? NULL : (tx_next(), NULL);
}

const char *ir_core_send(ir_code_t *c)
{
    const char *e = tx_add(c, 0);
    if (e) ir_core_reject("send", e);
    ir_pub_status();
    return e;
}

void ir_core_tx_done(void)
{
    if (!s_jobs) return;
    ir_out_t o = {0};
    s_tx_to = ir_now_us();
    s_n_sent++;
    ir_out_raw(&o, "{\"event\":\"sent\"");
    if (s_job[0].id) ir_out_fmt(&o, ",\"id\":%d", s_job[0].id);
    ir_out_raw(&o, "}");
    ir_code_free(&s_job[0].code);
    memmove(s_job, s_job + 1, sizeof(job_t) * QUEUE);
    memset(&s_job[QUEUE], 0, sizeof(job_t));
    s_jobs--;
    event(&o);
    ir_out_free(&o);
    tx_next();
    ir_pub_status();
}

// ---- receiving ----
static void out_received(ir_out_t *o, const ir_code_t *c)
{
    const ir_preset_t *p = ir_store_id(s_match);
    ir_out_code(o, c, true);
    if (p)
    {
        ir_out_fmt(o, ",\"preset\":%u,\"name\":", p->id);
        ir_out_str(o, p->name);
    }
    ir_out_raw(o, "}");
}

static void publish_received(const ir_code_t *c, bool mqtt)
{
    ir_out_t o = {0};
    if (!mqtt && !s_cfg.received) return;
    ir_out_raw(&o, "{");
    out_received(&o, c);
    if (!o.fail && mqtt) ir_pub_received(o.p, o.n);
    if (!o.fail && s_cfg.received) s_cfg.received(o.p, o.n);
    ir_out_free(&o);
}

static bool rate_ok(int max)
{
    const uint32_t now = ir_now_ms();
    if (now - s_rate_ms >= 1000) { s_rate_ms = now; s_rate_n = 0; }
    if (s_rate_n >= max) return false;
    s_rate_n++;
    return true;
}

// Preset of s_last. Protocol codes: exact. Raw codes: files of the same length are compared with tolerance, the most likely first.
static int match(void)
{
    const ir_preset_t *p;
    int reads = 0;
    if (!s_last.n || !ir_core_continuous()) return 0;
    if (s_last.proto)
    {
        const uint32_t h = ir_proto_hash(s_last.proto);
        for (int i = 0; (p = ir_store_at(i)); i++)
            if (p->hash == h) return p->id;
        return 0;
    }
    const uint32_t h = ir_frame_hash(s_last.timings, s_last.n);
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; (p = ir_store_at(i)) && reads < MATCH_READS; i++)
        {
            // one or more frames of n timings with a pause between them (and at the end)
            if (p->proto || !p->n || (p->n + 1) / 2 * 2 % (s_last.n + 1) || (p->hash == h) != !pass) continue;
            ir_code_t c = {0};
            const bool same = !ir_store_load(p->id, &c) && ir_code_repeats(&c, s_last.timings, s_last.n);
            ir_code_free(&c);
            if (same) return p->id;
            reads++;
        }
    return 0;
}

static bool set_last(const int32_t *t, int n)
{
    ir_settings_t s;
    ir_proto_t p;
    ir_core_settings(&s);
    ir_code_t c = {.timings = (int32_t *)t, .n = n, .modulation = s.rx_hz, .times = 1};
    if (ir_proto_decode(t, n, &p) && !p.repeat)
    {
        ir_code_t e = {.proto = &p}; // carrier and usual repeats of the protocol; also: it can be sent
        if (!ir_code_encode(&e)) { c.proto = &p; c.modulation = e.modulation; c.times = e.times; }
        free(e.timings);
    }
    s_n_rx++;
    ir_pub_status();
    if (!ir_code_copy(&s_last, &c)) return false;
    s_last_ms = ir_now_ms();
    s_match = match();
    return true;
}

static void repeat_frame(const int32_t *t, int n) // held key: published with the fields of its code, which stays the last one
{
    ir_proto_t p;
    if (!s_last.proto || ir_now_ms() - s_last_ms > REPEAT_MS || !ir_proto_decode(t, n, &p) || !p.repeat) return;
    s_last_ms = ir_now_ms();
    p = *s_last.proto;
    p.repeat = true;
    const ir_code_t c = {.timings = (int32_t *)t, .n = n, .modulation = s_last.modulation, .proto = &p};
    publish_received(&c, rate_ok(REPEATS_PER_S));
}

static void learn_done(void)
{
    const bool ok = set_last(s_j, s_jn) && ir_code_copy(&s_learned, &s_last);
    learn_end();
    if (!ok) { ir_core_reject("learn", "noMem"); return; }
    ir_out_t o = {0};
    s_err = NULL;
    publish_received(&s_last, true);
    ir_out_fmt(&o, "{\"event\":\"learned\",\"n\":%u}", s_learned.n);
    event(&o);
    ir_out_free(&o);
}

static void learn_frame(const int32_t *t, int n, int64_t start, int64_t dur, int join)
{
    if (s_jn)
    {
        const int64_t gap = start - s_jend;
        const bool same = ir_frames_equal(s_j + s_jprev, s_jn - s_jprev, t, n);
        s_jsame = same ? s_jsame + 1 : 1;
        if (gap <= 0 || gap > join * 1000 || s_jsame > SAME_MAX || s_jn + 1 + n > IR_TIMINGS_MAX ||
            ir_timings_us(s_j, s_jn) + gap + dur > IR_AIR_US_MAX)
        {
            learn_done();
            return;
        }
        s_j[s_jn++] = -(int32_t)gap;
    }
    else s_jsame = 1;
    memcpy(s_j + s_jn, t, n * sizeof(*t));
    s_jprev = s_jn;
    s_jn += n;
    s_jend = start + dur;
    s_join_ms = ir_now_ms();
    if (!join) learn_done();
}

void ir_core_frame(const int32_t *t, int n, int64_t start, bool cut)
{
    ir_settings_t s;
    ir_core_settings(&s);
    if (!ir_core_listen()) return; // the receiver should be off
    if (n < NOISE_MIN) { if (!cut && !s_learning) repeat_frame(t, n); return; }
    const int64_t dur = ir_timings_us(t, n);
    if (cut)
    {
        if (s_learning) { learn_end(); ir_core_reject("learn", "tooLong"); }
        else { s_n_err++; ir_pub_status(); }
        return;
    }
    const ir_code_t c = {.timings = (int32_t *)t, .n = n, .times = 1};
    if (ir_code_check(&c)) return;
    if (s_learning) { learn_frame(t, n, start, dur, s.join); return; }
    if (!set_last(t, n)) return;
    publish_received(&s_last, rate_ok(RX_PER_S));
    const ir_dev_t *d;
    for (int i = 0; s_last.proto && (d = ir_dev_at(i)); i++) // somebody used the remote of an air conditioner
    {
        if (!ir_dev_received(d->id, s_last.proto)) continue;
        ir_out_t o = {0};
        state_event(d->id, &o);
        event(&o);
        ir_out_free(&o);
    }
}

void ir_core_tick(void)
{
    if (s_learning)
    {
        ir_settings_t s;
        ir_core_settings(&s);
        const uint32_t now = ir_now_ms();
        if (s_jn) { if (now - s_join_ms >= (uint32_t)s.join + JOIN_WAIT_MS) learn_done(); }
        else if (now - s_learn_ms >= IR_LEARN_MS) { learn_end(); ir_core_reject("learn", "timeout"); }
    }
    if (s_listen != ir_core_wanted()) // also a setting changed by another task
    {
        s_listen = !s_listen;
        ir_pub_status();
    }
    ir_dev_tick();
    ir_pub_tick();
}

// ---- commands ----
static const char *find(const ir_req_t *q, int *id)
{
    const ir_preset_t *p = (q->has & IR_H_ID) ? ir_store_id(q->id) : (q->has & IR_H_NAME) ? ir_store_name(q->name) : NULL;
    if (!p) return "notFound";
    *id = p->id;
    return NULL;
}

static void changed(int id) // list or a name
{
    ir_pub_presets(id);
    ir_pub_status();
}

static void auto_name(char out[IR_NAME_BYTES + 1])
{
    snprintf(out, IR_NAME_BYTES + 1, "IR %d", ir_store_next_id());
    for (int i = 2; ir_store_name(out); i++) snprintf(out, IR_NAME_BYTES + 1, "IR %d-%d", ir_store_next_id(), i);
}

static bool name_ok(char *name) { return ir_name_clean(name) && strcmp(name, IR_NEW_PRESET); }

static void keep(ir_code_t *c, const ir_preset_t *p) // learned again, same kind of code: what the receiver cannot know
{
    if (!p || p->proto != (c->proto ? c->proto->id : 0)) return;
    if (!c->proto) c->modulation = p->modulation;
    c->times = p->times;
}

static const char *store(int *id, const char *name, const ir_code_t *c, const char *ev, ir_out_t *o)
{
    const ir_preset_t *was = ir_store_id(*id);
    const bool renamed = !was || strcmp(was->name, name);
    const char *e = ir_store_put(id, name, c);
    if (e) return e;
    s_match = match();
    if (*id == s_sel && renamed) snprintf(s_draft, sizeof(s_draft), "%s", name);
    changed(renamed ? *id : 0);
    ir_out_fmt(o, "{\"event\":\"%s\",\"id\":%d,\"name\":", ev, *id);
    ir_out_str(o, name);
    ir_out_raw(o, "}");
    return NULL;
}

// Presets keep their carrier and repeats when they are learned again: the receiver cannot measure the carrier.
static const char *save_pressed(ir_out_t *o)
{
    char name[IR_NAME_BYTES + 1];
    int id = ir_store_id(s_sel) ? s_sel : 0;
    if (!id && !s_learned.n) return "noLast";
    snprintf(name, sizeof(name), "%s", s_draft);
    if (!name[0])
    {
        if (id) snprintf(name, sizeof(name), "%s", sel_name());
        else auto_name(name);
    }
    if (!name_ok(name)) return "badName";
    ir_code_t c = {0};
    const char *e = id ? ir_store_load(id, &c) : NULL;
    if (e && !s_learned.n) return e;
    if (s_learned.n)
    {
        ir_code_t n = s_learned;
        keep(&n, ir_store_id(id));
        if (ir_code_check(&n)) n.times = 1; // repeats of the old code do not fit the longer one
        e = ir_code_copy(&c, &n) ? NULL : "noMem";
    }
    if (!e) e = store(&id, name, &c, "saved", o);
    ir_code_free(&c);
    if (e) return e;
    s_sel = id;
    snprintf(s_draft, sizeof(s_draft), "%s", name);
    ir_code_free(&s_learned); // used up: the next press must not overwrite another preset
    return NULL;
}

static const char *save_json(ir_req_t *q, ir_out_t *o)
{
    int id = 0;
    const ir_preset_t *p = NULL;
    if (q->has & IR_H_ID)
    {
        if (!(p = ir_store_id(q->id))) return "notFound";
        id = p->id;
    }
    if (!(q->has & IR_H_NAME))
    {
        if (p) snprintf(q->name, sizeof(q->name), "%s", p->name);
        else auto_name(q->name);
    }
    if (!name_ok(q->name)) return "badName";
    ir_code_t c = {0};
    const char *e = NULL;
    const unsigned type = q->has & (IR_H_TIMINGS | IR_H_PROTO);
    if (type == (IR_H_TIMINGS | IR_H_PROTO)) return "badCode"; // which one?
    if (q->has & IR_H_LAST)
    {
        if (!s_last.n) return "noLast";
        if (!ir_code_copy(&c, &s_last)) return "noMem";
        if (q->raw) c.times = 1; // the timings have all frames
    }
    else if (type)
    {
        c = q->code;
        q->code.timings = NULL;
        q->code.proto = NULL;
    }
    else if (!p) return "badTimings";
    else if ((e = ir_store_load(id, &c))) return e;
    if (q->raw) { free(c.proto); c.proto = NULL; }
    if (type || (q->has & IR_H_LAST)) keep(&c, p);
    if ((q->has & IR_H_MOD) && !c.proto) c.modulation = q->code.modulation;
    if (q->has & IR_H_TIMES) c.times = q->code.times;
    e = store(&id, q->name, &c, "saved", o);
    ir_code_free(&c);
    return e;
}

static const char *do_select(const char *js, int len, ir_req_t *q, bool obj, ir_out_t *o)
{
    int id = 0;
    if (!obj && !ir_json_text(js, len, q->name, sizeof(q->name))) return "notFound";
    if (!obj) q->has = IR_H_NAME;
    const bool none = (q->has & IR_H_ID) ? q->id == 0 : (q->has & IR_H_NAME) && !strcmp(q->name, IR_NEW_PRESET);
    const char *e = none ? NULL : find(q, &id);
    if (e) return e;
    s_sel = id;
    snprintf(s_draft, sizeof(s_draft), "%s", id ? sel_name() : "");
    ir_out_fmt(o, "{\"event\":\"selected\",\"id\":%d,\"name\":", id);
    ir_out_str(o, sel_name());
    ir_out_raw(o, "}");
    return NULL;
}

static const char *do_settings(const char *js, int len, bool event_key, ir_out_t *o)
{
    ir_settings_t s, old;
    ir_core_settings(&old);
    s = old;
    if (js && len)
    {
        const char *e = ir_json_settings(js, len, &s);
        if (e) return e;
        if (memcmp(&s, &old, sizeof(s)) != 0)
        {
            ir_core_set_settings(&s);
            if (s_cfg.settings_changed) s_cfg.settings_changed(&s);
        }
    }
    ir_out_fmt(o, "{%s\"irDuty\":%u,\"irIdle\":%u,\"irJoin\":%u", event_key ? "\"event\":\"settings\"," : "", s.duty, s.idle, s.join);
    ir_out_fmt(o, ",\"irMute\":%u,\"irRxHz\":%lu,\"irRxPub\":%s}", s.mute, (unsigned long)s.rx_hz, s.rx_pub ? "true" : "false");
    return NULL;
}

static const char *preset_json(int id, const char *ev, ir_out_t *o)
{
    ir_code_t c = {0};
    const char *e = ir_store_load(id, &c);
    if (e) return e;
    ir_out_raw(o, "{");
    if (ev) ir_out_fmt(o, "\"event\":\"%s\",", ev);
    ir_out_fmt(o, "\"id\":%d,\"name\":", id);
    ir_out_str(o, ir_store_id(id)->name);
    ir_out_raw(o, ",");
    ir_out_code(o, &c, false);
    ir_out_raw(o, "}");
    ir_code_free(&c);
    return NULL;
}

static const char *dev_send(const char *js, int len, bool press, ir_out_t *o)
{
    ir_devset_t q;
    ir_code_t c[IR_DEV_CODES] = {0};
    int n = 0;
    const char *e = ir_json_devset(js, len, &q);
    if (e) return e;
    if (!ir_dev_id(q.dev)) return "notFound";
    if (!s_tx) return "noTx";
    e = ir_dev_plan(&q, press, c, &n);
    if (!e && s_jobs + n > QUEUE + 1) e = "busy"; // all or nothing
    for (int i = 0; !e && i < n; i++)
    {
        if (i < n - 1 && (c[i].n & 1) && c[i].n < IR_TIMINGS_MAX) // the next one is another key: pause as between repeats
        {
            int32_t *t = realloc(c[i].timings, (c[i].n + 1) * sizeof(*t));
            if (!t) { e = "noMem"; break; }
            c[i].timings = t;
            t[c[i].n++] = -IR_REPEAT_GAP_US;
        }
        e = ir_code_check(&c[i]);
    }
    for (int i = 0; !e && i < n; i++) e = tx_add(&c[i], 0);
    for (int i = 0; i < IR_DEV_CODES; i++) ir_code_free(&c[i]);
    if (e) return e;
    if (ir_dev_commit(q.dev) || !press) { state_event(q.dev, o); return NULL; }
    ir_out_fmt(o, "{\"event\":\"sending\",\"dev\":%d,\"k\":", q.dev);
    ir_out_str(o, q.k);
    ir_out_raw(o, "}");
    return NULL;
}

static const char *dev_save(const char *js, int len, ir_out_t *o)
{
    int id = 0;
    const char *e = ir_dev_save(js, len, &id);
    if (!e) ir_out_fmt(o, "{\"event\":\"dev_saved\",\"id\":%d}", id);
    return e;
}

static const char *run_cmd(const char *name, const char *js, int len, ir_req_t *q, bool obj, ir_out_t *o)
{
#define IS(x) (!strcmp(name, x))
    int id = 0, num;
    const char *e = NULL;
    const bool is_num = !obj && ir_json_int(js, len, &num);
    if (is_num) { q->id = num; q->has |= IR_H_ID; }

    if (IS("send"))
    {
        if (!obj) return "badJson";
        if ((e = tx_add(&q->code, 0))) return e;
        ir_out_raw(o, "{\"event\":\"sending\"}");
        return NULL;
    }
    if (IS("run"))
    {
        ir_code_t c = {0};
        if (!obj && !is_num) return "badJson";
        if ((e = find(q, &id))) return e;
        if (!s_tx) return "noTx";
        if ((e = ir_store_load(id, &c))) return e;
        e = tx_add(&c, id);
        ir_code_free(&c);
        if (e) return e;
        ir_out_fmt(o, "{\"event\":\"sending\",\"id\":%d}", id);
        return NULL;
    }
    if (IS("learn"))
    {
        char t[8];
        if (ir_json_text(js, len, t, sizeof(t)) && !strcmp(t, "false"))
        {
            learn_end();
            ir_out_raw(o, "{\"event\":\"learnStopped\"}");
            return NULL;
        }
        if (!s_rx) return "noRx";
        if (!s_j && !(s_j = malloc(IR_TIMINGS_MAX * sizeof(*s_j)))) return "noMem";
        s_jn = 0;
        s_learn_ms = ir_now_ms();
        s_learning = true;
        ir_code_free(&s_learned);
        ir_out_raw(o, "{\"event\":\"learning\"}");
        return NULL;
    }
    if (IS("save")) return obj ? save_json(q, o) : is_num ? "badJson" : save_pressed(o);
    if (IS("rename"))
    {
        ir_code_t c = {0};
        if (!obj) return "badJson";
        if (!(q->has & IR_H_ID) || !ir_store_id(q->id)) return "notFound";
        if (!(q->has & IR_H_NAME) || !name_ok(q->name)) return "badName";
        if ((e = ir_store_load(id = q->id, &c))) return e;
        e = store(&id, q->name, &c, "renamed", o);
        ir_code_free(&c);
        return e;
    }
    if (IS("delete"))
    {
        if (obj || is_num) e = find(q, &id);
        else if (!(id = ir_store_id(s_sel) ? s_sel : 0)) e = "notFound";
        if (e || (e = ir_store_remove(id))) return e;
        if (id == s_sel) { s_sel = 0; s_draft[0] = 0; }
        changed(0);
        ir_out_fmt(o, "{\"event\":\"deleted\",\"id\":%d}", id);
        return NULL;
    }
    if (IS("get"))
    {
        if (!obj && !is_num) return "badJson";
        if (q->has & IR_H_LAST)
        {
            if (!s_last.n) return "noLast";
            ir_out_raw(o, "{\"event\":\"last\",");
            out_received(o, &s_last);
            return NULL;
        }
        return (e = find(q, &id)) ? e : preset_json(id, "preset", o);
    }
    if (IS("dev_delete"))
    {
        if (!obj && !is_num) return "badJson";
        if ((e = ir_dev_remove(q->id))) return e;
        ir_out_fmt(o, "{\"event\":\"dev_deleted\",\"id\":%d}", q->id);
        return NULL;
    }
    if (IS("ac_identify"))
    {
        if (!obj) return "badJson";
        const bool last = q->has & IR_H_LAST;
        if (last && !s_last.n) return "noLast";
        if (!last && !q->code.proto) return "badCode";
        ir_out_raw(o, "{\"event\":\"identified\",\"models\":");
        ir_dev_identify(o, last ? s_last.proto : q->code.proto);
        ir_out_raw(o, "}");
        return NULL;
    }
    if (IS("select")) return do_select(js, len, q, obj, o);
    if (IS("name"))
    {
        if (!obj && !ir_json_text(js, len, q->name, sizeof(q->name))) return "badName";
        if (obj && !(q->has & IR_H_NAME)) return "badName";
        if (q->name[0] && !name_ok(q->name)) return "badName";
        strcpy(s_draft, q->name);
        ir_out_raw(o, "{\"event\":\"name\",\"name\":");
        ir_out_str(o, s_draft);
        ir_out_raw(o, "}");
        return NULL;
    }
    return "unknownCmd";
#undef IS
}

const char *ir_core_exec(const char *name, const char *js, int len, bool async, ir_out_t *o)
{
    if (!js) { js = ""; len = 0; }
    if (!async) // reads for HTTP: no event, no error state
    {
        const ir_preset_t *p = NULL;
        if (!strcmp(name, "status")) { ir_core_status(o, true); return NULL; }
        if (!strcmp(name, "presets")) { ir_core_presets(o); return NULL; }
        if (!strcmp(name, "devices")) { ir_dev_list(o, true); return NULL; }
        if (!strcmp(name, "ac_models")) { ir_dev_models(o); return NULL; }
        if (!strcmp(name, "device")) // the file, with the state
        {
            int id = 0;
            char file[16];
            size_t n;
            const ir_dev_t *d = ir_json_int(js, len, &id) ? ir_dev_id(id) : NULL;
            snprintf(file, sizeof(file), "d%u.json", (unsigned)(uint16_t)id);
            char *b = d ? ir_store_read(file, 0, &n) : NULL;
            if (!b)
            {
                error_text(o, name, d ? "noStorage" : "notFound");
                return d ? "noStorage" : "notFound";
            }
            ir_out_mem(o, b, d->kind == IR_DEV_REMOTE ? n : n - 1);
            free(b);
            if (d->kind == IR_DEV_REMOTE) return NULL;
            ir_out_raw(o, ",\"state\":");
            ir_dev_state(o, d);
            ir_out_raw(o, "}");
            return NULL;
        }
        if (!strcmp(name, "settings") && !len) return do_settings(NULL, 0, false, o);
        if (!strcmp(name, "_next")) // export: the next readable preset after this id
        {
            int id = 0;
            ir_json_int(js, len, &id);
            for (int i = 0; (p = ir_store_at(i)); i++)
                if (p->id > id && !preset_json(p->id, NULL, o)) return NULL;
            ir_out_raw(o, "{}"); // end of the list; an empty answer would mean "no memory"
            return "notFound";
        }
    }
    const char *e;
    const bool get = !strcmp(name, "get") || !strcmp(name, "ac_identify"), press = !strcmp(name, "press");
    if (!strcmp(name, "settings")) e = do_settings(js, len, true, o);
    else if (press || !strcmp(name, "set")) e = dev_send(js, len, press, o);
    else if (!strcmp(name, "dev_save")) e = dev_save(js, len, o);
    else
    {
        ir_req_t q = {0};
        bool obj = ir_json_is_object(js, len);
        e = obj ? ir_json_req(js, len, &q) : NULL;
        if (e && !strcmp(e, "badJson") && (!strcmp(name, "name") || !strcmp(name, "select"))) // a name that starts with "{"
        {
            ir_req_free(&q);
            memset(&q, 0, sizeof(q));
            obj = false;
            e = NULL;
        }
        if (!e) e = run_cmd(name, js, len, &q, obj, o);
        ir_req_free(&q);
    }
    if (!e && o->fail) e = "noMem";
    if (e)
    {
        ir_out_free(o);
        error_json(o, name, e);
        ESP_LOGW(TAG, "%s: %s", name, e);
    }
    else if (!get) s_err = NULL;
    if (async || !get) event(o);
    ir_pub_status();
    return e;
}
