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
enum { DUE = 1, CLEAR = 2 };         // ir_dev_t.ha / homed: config to send; first an empty one

static const ir_disc_io_t *s_io;
static bool s_started;                  // connected at least once
static char s_ha[PREFIX], s_homed[PREFIX]; // prefix in use
static bool s_ha_on, s_homed_on;        // what the queue works towards
static bool s_listen;                   // receiver entity announced for this value of irRxPub
static unsigned s_fixed;                // bit per fixed HA config to send or clear
static bool s_homed_due;                // the same for the gateway in HOMEd
static int s_gone, s_gone_step;         // deleted device: configs cleared / the next one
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

// The preset entities of version 0.2 were announced and are still there. p->ha: the button of a preset is to be cleared
static bool old_ha(void) { return (ir_store_disc() & (IR_DISC_HA | IR_DISC_CLEAN)) == IR_DISC_HA; }

static void all_ha(void)
{
    ir_preset_t *p;
    ir_dev_t *d;
    s_fixed = (1u << (old_ha() ? IR_HA_FIXED : IR_HA_LIVE)) - 1;
    for (int i = 0; (p = ir_store_at(i)); i++) p->ha = old_ha();
    for (int i = 0; (d = ir_dev_at(i)); i++) d->ha |= DUE;
}
static void all_homed(void)
{
    ir_dev_t *d;
    s_homed_due = true;
    for (int i = 0; (d = ir_dev_at(i)); i++) d->homed = DUE;
}
static ir_preset_t *next_old(void)
{
    ir_preset_t *p;
    for (int i = 0; (p = ir_store_at(i)); i++)
        if (p->ha) return p;
    return NULL;
}
static ir_dev_t *next_dev(bool homed)
{
    ir_dev_t *d;
    for (int i = 0; (d = ir_dev_at(i)); i++)
        if ((homed ? d->homed : d->ha) & DUE) return d;
    return NULL;
}
static int gone(void) // deleted device whose configs are not cleared yet
{
    const int id = ir_dev_clear_id();
    return id == s_gone ? 0 : id;
}
static bool ha_due(void) { return s_fixed || next_old() || next_dev(false); }
static bool homed_due(void) { return s_homed_due || next_dev(true); }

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
    if (s_homed_on || (ir_store_disc() & IR_DISC_HOMED)) all_homed();
}

void ir_disc_birth(void)
{
    if (s_started && s_ha_on) all_ha();
}

void ir_disc_dev(int id, bool removed)
{
    ir_dev_t *d = ir_dev_id(id);
    if (!d) return;
    if (removed) d->ha |= CLEAR;
    if (s_started && s_ha_on) d->ha |= DUE;
    if (s_started && s_homed_on) d->homed = DUE;
}

bool ir_disc_dev_gone(int id) { return !s_io || id == s_gone; }
bool ir_disc_pending(void) { return s_started && (ha_due() || homed_due() || ir_store_clear_id() || gone()); }

// The goal (switch, prefix) changed: finish clearing under the old one, then start again under the new one
static void follow(void)
{
    const char *hp = prefix(s_io->ha_prefix, "homeassistant"), *mp = prefix(s_io->homed_prefix, "homed");
    const bool h = want_ha(), m = want_homed();
    const bool hsame = !strncmp(hp, s_ha, PREFIX - 1), msame = !strncmp(mp, s_homed, PREFIX - 1);
    if (s_ha_on && (!h || !hsame)) { s_ha_on = false; all_ha(); }
    else if (!s_ha_on && h && (hsame ? true : !ha_due() && !ir_store_clear_id() && !gone()))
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
    if (s_homed_on && (!m || !msame)) { s_homed_on = false; all_homed(); }
    else if (!s_homed_on && m && (msame || (!homed_due() && !gone())))
    {
        snprintf(s_homed, sizeof(s_homed), "%s", mp);
        s_homed_on = true;
        all_homed();
    }
}

static bool send(const char *topic, const ir_out_t *o)
{
    const ir_mqtt_io_t *m = ir_mqtt_io();
    if (o && o->fail) return false;
    return m && m->pub && m->pub(topic, o && o->n ? o->p : "", o ? (int)o->n : 0, o && o->n ? 0 : 1, 1) >= 0;
}

static char *ha_device(const char *id) // JSON text, malloc'd
{
    char *dev = s_io->ha_device ? s_io->ha_device() : NULL;
    if (dev) return dev;
    ir_out_t d = {0};
    ir_out_raw(&d, "{\"ids\":[");
    ir_out_str(&d, id);
    ir_out_raw(&d, "],\"name\":");
    ir_out_str(&d, id);
    ir_out_raw(&d, "}");
    if (d.fail) ir_out_free(&d);
    return d.p;
}

// Config of a virtual device. false = no memory, try again. An empty text removes it: no transmitter, unknown model, unreadable
static bool dev_config(ir_out_t *o, int id, const ir_disc_ctx_t *c, bool homed)
{
    ir_dev_full_t d = {0};
    const char *e = c->tx ? ir_dev_load(id, &d) : "noTx";
    if (!e && !d.no_model) (homed ? ir_homed_dev : ir_ha_dev)(o, id, &d, c);
    ir_dev_free(&d);
    return !e || strcmp(e, "noMem");
}

static bool one(void) // sends the next config; false = failed
{
    char topic[160], low[64];
    const char *id = s_io->device_id ? s_io->device_id() : "xzg-ir";
    const ir_mqtt_io_t *m = ir_mqtt_io();
    ir_disc_ctx_t c = {.base = m && m->base ? m->base() : "XZG", .id = id, .tx = ir_core_tx(), .rx = ir_core_rx(), .listen = ir_core_continuous()};
    ir_out_t o = {0};
    size_t i = 0;
    for (; id[i] && i < sizeof(low) - 1; i++) low[i] = tolower((unsigned char)id[i]);
    low[i] = 0;
    // order: deleted things, the entities of the gateway (the devices point to it), devices, HOMEd
    const int del = gone(), del_p = ir_store_clear_id();
    ir_preset_t *p;
    ir_dev_t *d;
    if (del)
    {
        const bool ha = !s_gone_step;
        if (ha) snprintf(topic, sizeof(topic), "%s/device/%s-ir_d%d/config", s_ha, id, del);
        else snprintf(topic, sizeof(topic), "%s/custom/ir_%s_d%d", s_homed, low, del);
        if ((ir_store_disc() & (ha ? IR_DISC_HA : IR_DISC_HOMED)) && !send(topic, NULL)) return false; // else it was never announced
        if (!ha) s_gone = del;
        s_gone_step = ha;
        return true;
    }
    if (del_p || (!s_fixed && next_old())) // button of a preset, version 0.2
    {
        const int n = del_p ? del_p : next_old()->id;
        snprintf(topic, sizeof(topic), "%s/button/%s/ir_p%d/config", s_ha, id, n);
        if (old_ha() && !send(topic, NULL)) return false;
        if (del_p) ir_store_cleared(n);
        else next_old()->ha = false;
    }
    else if (s_fixed)
    {
        const int fix = __builtin_ctz(s_fixed);
        const bool pub = s_ha_on && ir_ha_fixed_wanted(fix, &c);
        const char *obj, *comp = ir_ha_fixed_component(fix, &obj);
        snprintf(topic, sizeof(topic), "%s/%s/%s/%s/config", s_ha, comp, id, obj);
        if (pub)
        {
            if (!(ir_store_disc() & IR_DISC_HA)) ir_store_set_disc(ir_store_disc() | IR_DISC_HA | IR_DISC_CLEAN); // before the first one goes out
            char *dev = ha_device(id);
            c.dev = dev ? dev : "{}";
            ir_ha_fixed(&o, fix, &c);
            free(dev);
        }
        const bool ok = send(topic, pub ? &o : NULL);
        ir_out_free(&o);
        if (!ok) return false;
        s_fixed &= ~(1u << fix);
    }
    else if ((d = next_dev(false)))
    {
        const bool pub = s_ha_on && !(d->ha & CLEAR);
        snprintf(topic, sizeof(topic), "%s/device/%s-ir_d%u/config", s_ha, id, d->id);
        const bool ok = (!pub || dev_config(&o, d->id, &c, false)) && send(topic, &o);
        ir_out_free(&o);
        if (!ok) return false;
        d->ha = s_ha_on && !pub ? DUE : 0;
    }
    else
    {
        d = s_homed_due ? NULL : next_dev(true);
        if (d) snprintf(topic, sizeof(topic), "%s/custom/ir_%s_d%u", s_homed, low, d->id);
        else snprintf(topic, sizeof(topic), "%s/custom/ir_%s", s_homed, low);
        if (s_homed_on) ir_store_set_disc(ir_store_disc() | IR_DISC_HOMED);
        bool ok = true;
        if (s_homed_on && d) ok = dev_config(&o, d->id, &c, true);
        else if (s_homed_on) ir_homed_device(&o, &c);
        ok = ok && send(topic, &o);
        ir_out_free(&o);
        if (!ok) return false;
        if (d) d->homed = 0;
        else s_homed_due = false;
        if (!s_homed_on && !homed_due()) ir_store_set_disc(ir_store_disc() & ~IR_DISC_HOMED);
        return true;
    }
    // Home Assistant: is everything of version 0.2, or everything at all, gone now?
    p = next_old();
    if (!s_ha_on && !ha_due()) ir_store_set_disc(ir_store_disc() & ~(IR_DISC_HA | IR_DISC_CLEAN));
    else if (old_ha() && !p && !ir_store_clear_id() && !(s_fixed >> IR_HA_LIVE)) ir_store_set_disc(ir_store_disc() | IR_DISC_CLEAN);
    return true;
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
    s_fixed = s_gone = s_gone_step = 0;
    s_wait = RATE_MS;
}
#endif
