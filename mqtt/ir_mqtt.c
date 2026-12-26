// Topics <base>/ir/...
#include <stdio.h>
#include <string.h>
#include "ir_disc.h"

static const ir_mqtt_io_t *s_io;
static bool s_up;                    // connected at least once; later a failed publish just waits
static bool s_status, s_status_sse, s_presets;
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
// The part after "<base>/ir/": "send" or "cmd/<name>"; name = command. false = not ours
static bool split(const char *topic, int tlen, char name[16])
{
    const char *b = base();
    const int bl = strlen(b);
    if (tlen <= bl + 4 || memcmp(topic, b, bl) || memcmp(topic + bl, "/ir/", 4)) return false;
    const char *p = topic + bl + 4;
    int n = tlen - bl - 4;
    if (n == 4 && !memcmp(p, "send", 4)) { strcpy(name, "send"); return true; }
    if (n < 5 || memcmp(p, "cmd/", 4)) return false;
    p += 4;
    n -= 4;
    if (n > 15) n = 15; // unknown anyway
    memcpy(name, p, n);
    name[n] = 0;
    return true;
}

bool ir_mqtt_is_topic(const char *topic, int tlen)
{
    char name[16];
    return topic && split(topic, tlen, name);
}

bool ir_mqtt_on_data(const char *topic, int tlen, const char *data, int dlen, bool retained)
{
    char name[16];
    if (!topic || !split(topic, tlen, name)) return false;
    if (retained) return true; // otherwise a code would be sent after every reconnect
    if (dlen > IR_JSON_MAX) ir_post_cmd(name, NULL, 0, "tooLong");
    else if (!ir_post_cmd(name, data, dlen, NULL)) ir_post_cmd(name, NULL, 0, "busy");
    return true;
}

void ir_mqtt_reject(const char *topic, int tlen, const char *reason)
{
    char name[16];
    if (topic && split(topic, tlen, name)) ir_post_cmd(name, NULL, 0, reason);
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
    if (s_io->sub)
    {
        snprintf(t, sizeof(t), "%s/ir/send", base());
        s_io->sub(t, 0);
        snprintf(t, sizeof(t), "%s/ir/cmd/+", base());
        s_io->sub(t, 0);
    }
    if (ir_core_tx() || ir_core_rx() || ir_store_count() || ir_store_disc()) s_status = s_presets = true; // else IR is not used here
    ir_disc_connected();
}
void ir_pub_birth(void) { ir_disc_birth(); }
void ir_pub_event(const char *json, size_t n) { pub("event", json, n, false); }
void ir_pub_received(const char *json, size_t n) { pub("received", json, n, false); }
void ir_pub_status(void) { s_status = s_status_sse = true; }
void ir_pub_presets(int id)
{
    s_presets = true;
    ir_disc_changed(id);
}
void ir_pub_dev(int id, bool removed) {}
void ir_pub_dev_state(int id) {}
bool ir_pub_busy(void) { return s_status_sse || (s_up && (s_status || s_presets || ir_disc_pending())); }

void ir_pub_tick(void)
{
    ir_out_t o = {0};
    const uint32_t now = ir_now_ms();
    ir_disc_tick();
    if (s_retry && now - s_retry_ms >= 1000) s_retry = false;
    const bool can = s_up && !s_retry;
    if (s_status_sse || (can && s_status && !ir_disc_select_pending()))
    {
        ir_core_status(&o, false);
        if (!o.fail && s_status_sse) ir_core_notify("ir_status", o.p);
        s_status_sse = false;
        if (can && s_status && !ir_disc_select_pending() && !o.fail)
        {
            if (pub("status", o.p, o.n, true)) s_status = false;
            else { s_retry = true; s_retry_ms = now; }
        }
        ir_out_free(&o);
    }
    if (can && !s_retry && s_presets)
    {
        ir_core_presets(&o);
        if (!o.fail && pub("presets", o.p, o.n, true)) s_presets = false;
        else { s_retry = true; s_retry_ms = now; }
        ir_out_free(&o);
    }
}

#ifdef IR_HOST_TEST
void ir_pub_reset(void) { s_up = s_status = s_status_sse = s_presets = s_retry = false; }
#endif
