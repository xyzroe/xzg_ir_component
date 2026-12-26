// Topics <base>/ir/...
#include <stdio.h>
#include <string.h>
#include "ir_disc.h"

static const ir_mqtt_io_t *s_io;
static bool s_up;                    // connected at least once; later a failed publish just waits
static bool s_status, s_status_sse, s_presets, s_devices;
static uint32_t s_retry_ms;
static bool s_retry;

void ir_mqtt_set_io(const ir_mqtt_io_t *io) { s_io = io; }
const ir_mqtt_io_t *ir_mqtt_io(void) { return s_io; }
static const char *base(void)
{
    const char *b = s_io && s_io->base ? s_io->base() : NULL;
    return b ? b : "XZG";
}

static bool pub(const char *leaf, const char *data, size_t n, bool retain)
{
    char t[128];
    if (!s_up || !s_io || !s_io->pub) return false;
    snprintf(t, sizeof(t), "%s/ir/%s", base(), leaf);
    return s_io->pub(t, data, (int)n, 0, retain) >= 0;
}

// ---- incoming, any task ----
// The part after "<base>/ir/": "send", "cmd/<name>", "dev/<id>/press", "dev/<id>/set", "dev/<id>/set/<field>"
typedef struct { char name[16], field[16]; int dev; } ir_topic_t; // name = command; dev -1 = not a topic of a device
static bool split(const char *topic, int tlen, ir_topic_t *r)
{
    const char *b = base();
    const int bl = strlen(b);
    char t[48];
    int used = 0;
    *r = (ir_topic_t){.dev = -1};
    if (tlen <= bl + 4 || memcmp(topic, b, bl) || memcmp(topic + bl, "/ir/", 4)) return false;
    snprintf(t, sizeof(t), "%.*s", tlen - bl - 4, topic + bl + 4); // what is cut off here is unknown anyway
    if (!strcmp(t, "send")) { strcpy(r->name, t); return true; }
    if (!strncmp(t, "cmd/", 4) && t[4]) { snprintf(r->name, sizeof(r->name), "%.15s", t + 4); return true; }
    if (sscanf(t, "dev/%5d/%n", &r->dev, &used) != 1 || !used || r->dev < 0) return false;
    if (!strcmp(t + used, "press") || !strcmp(t + used, "set")) { strcpy(r->name, t + used); return true; }
    if (strncmp(t + used, "set/", 4) || !t[used + 4]) return false;
    strcpy(r->name, "set");
    snprintf(r->field, sizeof(r->field), "%.15s", t + used + 4);
    return true;
}

// Payload of a topic of a device -> JSON of the command
static void dev_json(ir_out_t *o, const ir_topic_t *t, const char *data, int n)
{
    const bool press = t->name[0] == 'p';
    if (!press && !t->field[0]) // an object without "dev"; anything else gets its badJson from the command
    {
        int i = 0, k;
        while (i < n && strchr(" \t\r\n", data[i])) i++;
        if (i < n && data[i] == '{')
        {
            for (k = ++i; k < n && strchr(" \t\r\n", data[k]); k++) {}
            ir_out_fmt(o, "{\"dev\":%d%s", t->dev, k < n && data[k] == '}' ? "" : ",");
        }
        if (n > i) ir_out_mem(o, data + i, n - i);
        return;
    }
    char v[64]; // no valid key or value is longer
    snprintf(v, sizeof(v), "%.*s", n, data ? data : "");
    ir_out_fmt(o, "{\"dev\":%d,", t->dev);
    ir_out_str(o, press ? "k" : t->field);
    ir_out_raw(o, ":");
    if (!press && v[0] && (!v[strspn(v, "0123456789.-")] || !strcmp(v, "true") || !strcmp(v, "false"))) ir_out_raw(o, v);
    else ir_out_str(o, v);
    ir_out_raw(o, "}");
}

static bool web_only(const char *name)
{
    static const char *const no[] = {"save", "rename", "delete", "name", "select", "dev_save", "dev_delete"};
    for (int i = 0; i < 7; i++)
        if (!strcmp(name, no[i])) return true;
    return false;
}

bool ir_mqtt_is_topic(const char *topic, int tlen)
{
    ir_topic_t t;
    return topic && split(topic, tlen, &t);
}

bool ir_mqtt_on_data(const char *topic, int tlen, const char *data, int dlen, bool retained)
{
    ir_topic_t t;
    ir_out_t o = {0};
    if (!topic || !split(topic, tlen, &t)) return false;
    if (retained) return true; // otherwise a code would be sent after every reconnect
    const char *no = web_only(t.name) ? "webOnly" : dlen > IR_JSON_MAX ? "tooLong" : NULL;
    if (!no && t.dev >= 0)
    {
        dev_json(&o, &t, data, dlen);
        if (o.fail) no = "noMem";
        data = o.p;
        dlen = o.n;
    }
    if (no) ir_post_cmd(t.name, NULL, 0, no);
    else if (!ir_post_cmd(t.name, data, dlen, NULL)) ir_post_cmd(t.name, NULL, 0, "busy");
    ir_out_free(&o);
    return true;
}

void ir_mqtt_reject(const char *topic, int tlen, const char *reason)
{
    ir_topic_t t;
    if (topic && split(topic, tlen, &t)) ir_post_cmd(t.name, NULL, 0, reason);
}
void ir_mqtt_on_connect(void) { ir_post_connect(false); }
void ir_mqtt_on_ha_birth(void) { ir_post_connect(true); }

// ---- worker task ----
void ir_pub_connect(void)
{
    char t[128];
    if (!s_io) return;
    s_up = true;
    s_retry = false;
    static const char *const subs[] = {"send", "cmd/+", "dev/+/press", "dev/+/set", "dev/+/set/+"};
    for (int i = 0; s_io->sub && i < 5; i++)
    {
        snprintf(t, sizeof(t), "%s/ir/%s", base(), subs[i]);
        s_io->sub(t, 0);
    }
    if (ir_core_tx() || ir_core_rx() || ir_store_count() || ir_dev_count() || ir_store_disc()) s_status = s_presets = s_devices = true; // else IR is not used here
    ir_dev_t *d;
    for (int i = 0; (d = ir_dev_at(i)); i++) d->state = 1;
    ir_disc_connected();
}
void ir_pub_birth(void) { ir_disc_birth(); }
void ir_pub_event(const char *json, size_t n) { pub("event", json, n, false); }
void ir_pub_received(const char *json, size_t n) { pub("received", json, n, false); }
void ir_pub_status(void) { s_status = s_status_sse = true; }
void ir_pub_presets(int id) { s_presets = true; }
void ir_pub_dev(int id, bool removed)
{
    s_devices = true;
    ir_pub_dev_state(id);
    ir_disc_dev(id, removed);
}
void ir_pub_dev_state(int id)
{
    ir_dev_t *d = ir_dev_id(id);
    if (d) d->state = 1;
}
static ir_dev_t *next_state(void)
{
    ir_dev_t *d;
    for (int i = 0; (d = ir_dev_at(i)); i++)
        if (d->state) return d;
    return NULL;
}
bool ir_pub_busy(void)
{
    return s_status_sse || (s_up && (s_status || s_presets || s_devices || next_state() || ir_dev_clear_id() || ir_disc_pending()));
}

static bool send(const char *leaf, ir_out_t *o) // frees o; false = try again in a second
{
    const bool ok = !o->fail && pub(leaf, o->n ? o->p : "", o->n, true);
    ir_out_free(o);
    if (!ok) { s_retry = true; s_retry_ms = ir_now_ms(); }
    return ok;
}

void ir_pub_tick(void)
{
    ir_out_t o = {0};
    ir_dev_t *d;
    char leaf[24];
    int id;
    ir_disc_tick();
    if (s_retry && ir_now_ms() - s_retry_ms >= 1000) s_retry = false;
    const bool can = s_up && !s_retry;
    if (s_status_sse || (can && s_status))
    {
        ir_core_status(&o, false);
        if (!o.fail && s_status_sse) ir_core_notify("ir_status", o.p);
        s_status_sse = false;
        if (can && s_status && send("status", &o)) s_status = false;
        ir_out_free(&o);
    }
    if (can && !s_retry && s_presets)
    {
        ir_core_presets(&o);
        if (send("presets", &o)) s_presets = false;
    }
    if (can && !s_retry && s_devices)
    {
        ir_dev_list(&o, false);
        if (send("devices", &o)) s_devices = false;
    }
    if (can && !s_retry && (d = next_state())) // one per tick
    {
        ir_dev_state(&o, d);
        snprintf(leaf, sizeof(leaf), "dev/%u/state", d->id);
        if (!o.n && !o.fail) d->state = 0; // a remote has none
        else if (send(leaf, &o)) d->state = 0;
    }
    if (can && !s_retry && (id = ir_dev_clear_id()) && ir_disc_dev_gone(id))
    {
        snprintf(leaf, sizeof(leaf), "dev/%d/state", id);
        if (send(leaf, &o)) ir_dev_cleared(id);
    }
}

#ifdef IR_HOST_TEST
void ir_pub_reset(void) { s_up = s_status = s_status_sse = s_presets = s_devices = s_retry = false; }
#endif
