// Command layer: one function for MQTT and HTTP, learning, send queue, status. Runs in the worker task. No IDF calls.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "ir_dev.h"

static const char *TAG = "ir";
#ifndef CONFIG_XZG_IR_PRESS_GAP_MS
#define CONFIG_XZG_IR_PRESS_GAP_MS 300 // host tests
#endif
#define QUEUE 4            // codes waiting behind the one being sent
#define NOISE_MIN 6        // shorter frames are noise (or NEC repeat marks)
// A single mark (IR_LEAD_US) belongs to the next code after a space of at most LEAD_GAP_US, when that has LEAD_MIN timings:
#define LEAD_GAP_US 40000
#define LEAD_MIN 64        // SamsungAc and DaikinArc begin with one mark and a space longer than irIdle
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

typedef struct { ir_code_t code; int id; uint8_t left; } job_t; // left: presses of the same code still to send
static job_t s_job[QUEUE + 1];                    // [0] = being sent
static int s_jobs;
static int64_t s_tx_to = -1;                      // end of the last sending, us; -1 = none yet, INT64_MAX = running

static ir_code_t s_last;
static bool s_learned;                            // s_last was learned and is not saved yet
static int s_match;                               // preset of s_last, 0 = none
static uint32_t s_last_ms;                        // time of s_last or its last repeat frame
static const char *s_err;                         // last error
static uint32_t s_n_sent, s_n_rx, s_n_err;

static bool s_learning;
static uint32_t s_learn_ms, s_join_ms;            // start; time of the last joined frame
static int32_t *s_j;                              // joined frames
static int s_jn, s_jprev, s_jsame;                // count, start of the last frame in it, identical frames in a row
static int64_t s_jend;                            // us, end of the last mark

static int32_t s_lead;                            // single mark received last, 0 = none
static int64_t s_lead_end;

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
    s_match = 0;
    s_learned = false;
    s_lead = 0;
    s_listen = ir_core_wanted();
    s_err = NULL;
    s_n_sent = s_n_rx = s_n_err = 0;
    s_rate_ms = ir_now_ms();
    s_rate_n = 0;
    ir_store_open(s_cfg.root, s_cfg.max_presets, s_cfg.max_bytes, s_cfg.fs_free);
    ir_dev_open(s_cfg.root);
}

void ir_core_status(ir_out_t *o, bool lists)
{
#define B(x) ((x) ? "true" : "false")
    const char *st = s_learning ? "learning" : s_jobs ? "sending" : s_err ? "error" : s_learned ? "learned" : "idle";
    ir_out_fmt(o, "{\"tx\":%s,\"rx\":%s,\"listen\":%s,\"state\":\"%s\"", B(s_tx), B(s_rx), B(ir_core_wanted()), st);
    ir_out_fmt(o, ",\"count\":%d,\"max\":%u,\"bytes\":%lu,\"maxBytes\":%lu", ir_store_count(), s_cfg.max_presets,
               (unsigned long)ir_store_bytes(), (unsigned long)s_cfg.max_bytes);
    ir_out_fmt(o, ",\"storage\":%s,\"learned\":%s,\"last\":%u", B(ir_store_ready()), B(s_learned), s_last.n);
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

static const char *tx_add(ir_code_t *c, int id, uint8_t presses, int32_t gap_us) // takes the memory; gap: pause after the code
{
    if (!s_tx) return "noTx";
    if (s_cfg.blocked && s_cfg.blocked()) return "blocked";
    const char *e = ir_code_check(c);
    if (e) return e;
    if (s_jobs > QUEUE) return "busy";
    int32_t *t = (c->n & 1) && c->n < IR_TIMINGS_MAX ? realloc(c->timings, (c->n + 1) * sizeof(*t)) : NULL;
    if (t) { c->timings = t; t[c->n++] = -gap_us; } // the next code may follow at once: pause as between repeats
    else if (!(c->n & 1) && gap_us > IR_REPEAT_GAP_US && c->timings[c->n - 1] > -gap_us) c->timings[c->n - 1] = -gap_us;
    s_job[s_jobs] = (job_t){*c, id, presses};
    c->timings = NULL;
    c->proto = NULL;
    return s_jobs++ ? NULL : (tx_next(), NULL);
}

const char *ir_core_send(ir_code_t *c)
{
    const char *e = tx_add(c, 0, 1, IR_REPEAT_GAP_US);
    if (e) ir_core_reject("send", e);
    ir_pub_status();
    return e;
}

void ir_core_tx_done(void)
{
    if (!s_jobs) return;
    ir_out_t o = {0};
    s_tx_to = ir_now_us();
    if (s_job[0].left > 1) { s_job[0].left--; tx_next(); return; } // the next press of the same code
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
    s_learned = false;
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
    s_learned = set_last(s_j, s_jn);
    learn_end();
    if (!s_learned) { ir_core_reject("learn", "noMem"); return; }
    ir_out_t o = {0};
    s_err = NULL;
    publish_received(&s_last, true);
    ir_out_fmt(&o, "{\"event\":\"learned\",\"n\":%u}", s_last.n);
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
    const int64_t space = start - s_lead_end;
    const int32_t lead = s_lead;
    s_lead = n == 1 && !cut && t[0] >= IR_LEAD_US ? t[0] : 0;
    if (s_lead) s_lead_end = start + s_lead;
    int32_t *all = lead && n >= LEAD_MIN && space > 0 && space < LEAD_GAP_US ? malloc((n + 2) * sizeof(*all)) : NULL;
    if (all)
    {
        all[0] = lead;
        all[1] = -(int32_t)space;
        memcpy(all + 2, t, n * sizeof(*t));
        ir_core_frame(all, n + 2, start - space - lead, cut);
        free(all);
        return;
    }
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

void ir_core_rx_no_mem(void) // listening continuously: the driver tries again
{
    if (!s_learning) return;
    learn_end();
    ir_core_reject("learn", "noMem");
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
    changed(renamed ? *id : 0);
    ir_out_fmt(o, "{\"event\":\"%s\",\"id\":%d,\"name\":", ev, *id);
    ir_out_str(o, name);
    ir_out_raw(o, "}");
    return NULL;
}

static const char *save(ir_req_t *q, ir_out_t *o)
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
    if (!ir_name_clean(q->name)) return "badName";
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
    if (!e && (q->has & IR_H_LAST)) s_learned = false;
    return e;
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
    uint8_t times[IR_DEV_CODES];
    int n = 0;
    const char *e = ir_json_devset(js, len, &q);
    if (e) return e;
    const ir_dev_t *d = ir_dev_id(q.dev);
    const bool sync = q.has & IR_S_SYNC; // only the state, nothing is sent
    if (!d) return "notFound";
    if (!s_tx && !sync) return "noTx";
    e = ir_dev_plan(&q, press, c, times, &n);
    const int gap_ms = ir_dev_gap_ms(q.dev);
    const int32_t gap = gap_ms ? gap_ms * 1000 : d->kind == IR_DEV_LAMP ? CONFIG_XZG_IR_PRESS_GAP_MS * 1000 : IR_REPEAT_GAP_US;
    if (!e && !sync && s_jobs + n > QUEUE + 1) e = "busy"; // all or nothing
    for (int i = 0; !e && !sync && i < n; i++) e = ir_code_check(&c[i]);
    for (int i = 0; !e && !sync && i < n; i++) e = tx_add(&c[i], 0, times[i], gap);
    for (int i = 0; i < IR_DEV_CODES; i++) ir_code_free(&c[i]);
    if (e) return e;
    if (ir_dev_commit(q.dev) || !press || sync) { state_event(q.dev, o); return NULL; }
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
        if ((e = tx_add(&q->code, 0, 1, IR_REPEAT_GAP_US))) return e;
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
        e = tx_add(&c, id, 1, IR_REPEAT_GAP_US);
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
        s_learned = false;
        ir_out_raw(o, "{\"event\":\"learning\"}");
        return NULL;
    }
    if (IS("save")) return obj ? save(q, o) : "badJson";
    if (IS("rename"))
    {
        ir_code_t c = {0};
        if (!obj) return "badJson";
        if (!(q->has & IR_H_ID) || !ir_store_id(q->id)) return "notFound";
        if (!(q->has & IR_H_NAME) || !ir_name_clean(q->name)) return "badName";
        if ((e = ir_store_load(id = q->id, &c))) return e;
        e = store(&id, q->name, &c, "renamed", o);
        ir_code_free(&c);
        return e;
    }
    if (IS("delete"))
    {
        if (!obj && !is_num) return "badJson";
        if ((e = find(q, &id)) || (e = ir_store_remove(id))) return e;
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
        const bool obj = ir_json_is_object(js, len);
        e = obj ? ir_json_req(js, len, &q) : NULL;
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
