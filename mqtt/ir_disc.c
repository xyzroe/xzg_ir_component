// Discovery queue: at most one config per 200 ms. Switches and prefixes are read live; what was announced under an old
// prefix or before a switch was turned off is cleared first. IR_DISC_* bits on flash remember it over a restart.
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ir_disc.h"

#define RATE_MS 200
#define RETRY_MS 1000
#define PREFIX 32

static const ir_disc_io_t *s_io;
static bool s_started;                  // connected at least once
static char s_ha[PREFIX], s_homed[PREFIX]; // prefix in use
static bool s_ha_on, s_homed_on;        // what the queue works towards
static bool s_listen;                   // receiver entity announced for this value of irRxPub
static unsigned s_fixed;                // bit per fixed HA config to send or clear
static bool s_homed_due;
static uint32_t s_last_ms, s_wait = RATE_MS;

void ir_disc_set_io(const ir_disc_io_t *io) { s_io = io; }

static const char *prefix(const char *(*fn)(void), const char *def)
{
    const char *p = fn ? fn() : NULL;
    return p && p[0] ? p : def;
}
static bool any_pin(void) { return ir_core_tx() || ir_core_rx(); }
static bool want_ha(void) { return any_pin() && s_io->ha_enabled && s_io->ha_enabled(); }
static bool want_homed(void) { return any_pin() && s_io->homed_enabled && s_io->homed_enabled(); }

static void all_ha(void)
{
    ir_preset_t *p;
    s_fixed = (1u << IR_HA_FIXED) - 1;
    for (int i = 0; (p = ir_store_at(i)); i++) p->ha = true;
}
static bool ha_due(void)
{
    const ir_preset_t *p;
    if (s_fixed) return true;
    for (int i = 0; (p = ir_store_at(i)); i++)
        if (p->ha) return true;
    return false;
}

void ir_disc_connected(void)
{
    if (!s_io) return;
    if (!s_started)
    {
        snprintf(s_ha, sizeof(s_ha), "%s", prefix(s_io->ha_prefix, "homeassistant"));
        snprintf(s_homed, sizeof(s_homed), "%s", prefix(s_io->homed_prefix, "homed"));
        s_ha_on = want_ha();
        s_homed_on = want_homed();
    }
    s_started = true;
    s_listen = ir_core_continuous();
    if (s_ha_on || (ir_store_disc() & IR_DISC_HA)) all_ha();
    if (s_homed_on || (ir_store_disc() & IR_DISC_HOMED)) s_homed_due = true;
}

void ir_disc_birth(void)
{
    if (s_started && s_ha_on) all_ha();
}

void ir_disc_changed(int id)
{
    ir_preset_t *p = ir_store_id(id);
    if (!s_started) return;
    if (s_ha_on)
    {
        if (p) p->ha = true;
        s_fixed |= 1u << 2; // select options
    }
    if (s_homed_on) s_homed_due = true;
}

bool ir_disc_select_pending(void) { return s_started && s_ha_on && (s_fixed & (1u << 2)); }
bool ir_disc_pending(void) { return s_started && (ha_due() || s_homed_due || ir_store_clear_id()); }

// The goal (switch, prefix) changed: finish clearing under the old one, then start again under the new one
static void follow(void)
{
    const char *hp = prefix(s_io->ha_prefix, "homeassistant"), *mp = prefix(s_io->homed_prefix, "homed");
    const bool h = want_ha(), m = want_homed();
    const bool hsame = !strncmp(hp, s_ha, PREFIX - 1), msame = !strncmp(mp, s_homed, PREFIX - 1);
    if (s_ha_on && (!h || !hsame)) { s_ha_on = false; all_ha(); }
    else if (!s_ha_on && h && (hsame ? true : !ha_due() && !ir_store_clear_id()))
    {
        snprintf(s_ha, sizeof(s_ha), "%s", hp);
        s_ha_on = true;
        all_ha();
    }
    if (s_listen != ir_core_continuous()) // announce or remove the receiver entity
    {
        s_listen = !s_listen;
        if (s_ha_on) s_fixed |= 1u << IR_HA_RX;
    }
    if (s_homed_on && (!m || !msame)) { s_homed_on = false; s_homed_due = true; }
    else if (!s_homed_on && m && (msame || !s_homed_due))
    {
        snprintf(s_homed, sizeof(s_homed), "%s", mp);
        s_homed_on = true;
        s_homed_due = true;
    }
}

static bool send(const char *topic, const ir_out_t *o)
{
    const ir_mqtt_io_t *m = ir_mqtt_io();
    if (o && o->fail) return false;
    return m && m->pub && m->pub(topic, o && o->n ? o->p : "", o ? (int)o->n : 0, o ? 0 : 1, 1) >= 0;
}

static bool one(void) // sends the next config; false = failed
{
    char topic[160];
    const char *id = s_io->device_id ? s_io->device_id() : "xzg-ir";
    const ir_mqtt_io_t *m = ir_mqtt_io();
    ir_disc_ctx_t c = {.base = m && m->base ? m->base() : "XZG", .id = id, .tx = ir_core_tx(), .rx = ir_core_rx(), .listen = ir_core_continuous()};
    ir_out_t o = {0};
    const int del = ir_store_clear_id();
    ir_preset_t *p = NULL;
    for (int i = 0; !p && (p = ir_store_at(i)); i++)
        if (!p->ha) p = NULL;
    // order: the select first (its new state is waiting), deleted buttons, the other fixed ones, preset buttons, HOMEd
    int fix = (s_fixed & 4) ? 2 : -1;
    if (fix < 0 && del)
    {
        snprintf(topic, sizeof(topic), "%s/button/%s/ir_p%d/config", s_ha, id, del);
        if (!send(topic, NULL)) return false;
        ir_store_cleared(del);
        return true;
    }
    for (int i = 0; fix < 0 && i < IR_HA_FIXED; i++)
        if (s_fixed & (1u << i)) fix = i;
    bool ok = true;
    if (fix >= 0 || p)
    {
        const bool pub = s_ha_on && (fix >= 0 ? ir_ha_fixed_wanted(fix, &c) : c.tx);
        if (pub) ir_store_set_disc(ir_store_disc() | IR_DISC_HA); // before the first one goes out
        if (fix >= 0)
        {
            const char *obj, *comp = ir_ha_fixed_component(fix, &obj);
            snprintf(topic, sizeof(topic), "%s/%s/%s/%s/config", s_ha, comp, id, obj);
            if (pub)
            {
                char *dev = s_io->ha_device ? s_io->ha_device() : NULL;
                ir_out_t d = {0};
                if (!dev)
                {
                    ir_out_raw(&d, "{\"ids\":[");
                    ir_out_str(&d, id);
                    ir_out_raw(&d, "],\"name\":");
                    ir_out_str(&d, id);
                    ir_out_raw(&d, "}");
                }
                c.dev = dev ? dev : d.p ? d.p : "{}";
                ir_ha_fixed(&o, fix, &c);
                free(dev);
                ir_out_free(&d);
            }
        }
        else
        {
            snprintf(topic, sizeof(topic), "%s/button/%s/ir_p%u/config", s_ha, id, p->id);
            if (pub) ir_ha_preset(&o, p, &c);
        }
        ok = send(topic, pub ? &o : NULL);
        if (ok && fix >= 0) s_fixed &= ~(1u << fix);
        else if (ok) p->ha = false;
        if (ok && !s_ha_on && !ha_due()) ir_store_set_disc(ir_store_disc() & ~IR_DISC_HA);
    }
    else if (s_homed_due)
    {
        char low[64];
        size_t i = 0;
        for (; id[i] && i < sizeof(low) - 1; i++) low[i] = tolower((unsigned char)id[i]);
        low[i] = 0;
        snprintf(topic, sizeof(topic), "%s/custom/ir_%s", s_homed, low);
        if (s_homed_on)
        {
            ir_store_set_disc(ir_store_disc() | IR_DISC_HOMED);
            ir_homed_device(&o, &c);
        }
        ok = send(topic, s_homed_on ? &o : NULL);
        if (ok)
        {
            s_homed_due = false;
            if (!s_homed_on) ir_store_set_disc(ir_store_disc() & ~IR_DISC_HOMED);
        }
    }
    ir_out_free(&o);
    return ok;
}

void ir_disc_tick(void)
{
    if (!s_io || !s_started) return;
    follow();
    const uint32_t now = ir_now_ms();
    if (!ir_disc_pending() || now - s_last_ms < s_wait) return;
    s_last_ms = now;
    s_wait = one() ? RATE_MS : RETRY_MS;
}

#ifdef IR_HOST_TEST
void ir_disc_reset(void)
{
    s_started = s_ha_on = s_homed_on = s_homed_due = false;
    s_fixed = 0;
    s_wait = RATE_MS;
}
#endif
