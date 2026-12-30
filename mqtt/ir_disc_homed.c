// HOMEd: retained device definitions for homed-custom >= 2.2.0, one for the gateway and one per virtual device
#include <stdio.h>
#include <string.h>
#include "ir_disc.h"

static void bind(ir_out_t *o, const ir_disc_ctx_t *c, const char *name, const char *in, const char *in_pat, const char *out, const char *out_pat)
{
    const char *const key[] = {"inTopic", "inPattern", "outTopic", "outPattern"}, *const val[] = {in, in_pat, out, out_pat};
    char b[160];
    const char *sep = "";
    ir_out_str(o, name);
    ir_out_raw(o, ":{");
    for (int i = 0; i < 4; i++)
    {
        if (!val[i]) continue;
        snprintf(b, sizeof(b), "%s%s", i & 1 ? "" : c->base, val[i]);
        ir_out_fmt(o, "%s\"%s\":", sep, key[i]);
        ir_out_str(o, b);
        sep = ",";
    }
    ir_out_raw(o, "}");
}

static void head(ir_out_t *o, const ir_disc_ctx_t *c, const char *name) // ... "exposes":[
{
    char b[96];
    ir_out_raw(o, "{\"name\":");
    ir_out_str(o, name);
    snprintf(b, sizeof(b), "%s/status", c->base);
    ir_out_raw(o, ",\"real\":true,\"availabilityTopic\":");
    ir_out_str(o, b);
    ir_out_raw(o, ",\"exposes\":[");
}

void ir_homed_device(ir_out_t *o, const ir_disc_ctx_t *c)
{
    char b[96];
    snprintf(b, sizeof(b), "%s IR", c->id);
    head(o, c, b);
    ir_out_raw(o, "\"irCode\",\"irState\"],\"options\":{\"irCode\":{\"title\":\"IR code\"}"
                  ",\"irState\":{\"type\":\"sensor\",\"title\":\"Status\",\"diagnostic\":true}},\"bindings\":{");
    bind(o, c, "irCode", c->rx ? "/ir/received" : NULL, NULL, c->tx ? "/ir/send" : NULL, NULL);
    if (c->rx) { ir_out_raw(o, ","); bind(o, c, "learn", NULL, NULL, "/ir/cmd/learn", NULL); }
    ir_out_raw(o, ",");
    // HOMEd sends all values when one changes, and its web page takes the first irCode after Learn: no change of the status may
    // come between the click and the new code, or the old one is shown. So "learning" and its timeout are left out.
    bind(o, c, "irState", "/ir/status", "{{ _NULL_ if json.state == learning else _NULL_ if json.err == timeout else json.state }}", NULL, NULL);
    ir_out_raw(o, "}}");
}

// A key as button: a name of HOMEd must not have a "_" with text behind it (that is its number of a channel)
static void key_id(char b[IR_KEY_BYTES + 8], const char *k)
{
    snprintf(b, IR_KEY_BYTES + 8, "irKey-%s", k);
    for (char *p = b; *p; p++)
        if (*p == '_') *p = '-';
}

// A value both ways: .../set/<field> and <field> of .../state
static void value(ir_out_t *o, const ir_disc_ctx_t *c, int id, const char *name, const char *field, const char *in_pat, const char *out_pat)
{
    char in[32], set[40], pat[32];
    snprintf(in, sizeof(in), "/ir/dev/%d/state", id);
    snprintf(set, sizeof(set), "/ir/dev/%d/set/%s", id, field);
    snprintf(pat, sizeof(pat), "{{ json.%s }}", field);
    bind(o, c, name, in, in_pat ? in_pat : pat, set, out_pat);
}

static void words(ir_out_t *o, const char *name, const char *const *w, unsigned mask)
{
    ir_out_fmt(o, "\"%s\":{\"type\":\"select\",\"enum\":", name);
    ir_out_words(o, w, mask);
    ir_out_raw(o, "}");
}

void ir_homed_dev(ir_out_t *o, int id, const ir_dev_full_t *d, const ir_disc_ctx_t *c)
{
    const ir_ac_caps_t *a = &d->caps;
    const bool ac = d->kind == IR_DEV_AC, lamp = d->kind == IR_DEV_LAMP, fan = d->kind == IR_DEV_FAN || lamp, speed = fan && d->speeds > 1, osc = fan && ir_dev_key(d, "osc");
    const int b0 = lamp ? d->steps[0] : 0, t0 = lamp ? d->steps[1] : 0;
    char b[IR_NAME_BYTES + 96], in[64], out[64];
    snprintf(b, sizeof(b), "%s (%s d%d)", d->name, c->id, id); // HOMEd refuses a second device with the same name
    head(o, c, b);
    ir_out_raw(o, ac ? "\"thermostat\"" : lamp ? "\"light\"" : fan ? "\"switch\"" : "");
    if (speed) ir_out_raw(o, ",\"speed\"");
    if (osc) ir_out_raw(o, ",\"oscillation\"");
    const char *sep = fan ? "," : "";
    // the buttons three times: exposes, options, bindings
    for (int i = 0; !ac && i < d->nkeys; i++)
    {
        if (!ir_own_button(d, d->keys[i].k)) continue;
        key_id(b, d->keys[i].k);
        ir_out_fmt(o, "%s\"%s\"", sep, b);
        sep = ",";
    }
    ir_out_raw(o, "],\"options\":{");
    if (ac)
    {
        const char *m[IR_AC_MODES + 1];
        memcpy(m, ir_ac_modes, sizeof(m));
        m[IR_AC_FAN] = "fan"; // the word of HOMEd
        words(o, "systemMode", m, a->modes);
        if (a->tmax) ir_out_fmt(o, ",\"targetTemperature\":{\"type\":\"number\",\"min\":%u,\"max\":%u,\"step\":%s,\"unit\":\"°C\"}", a->tmin, a->tmax, a->half ? "0.5" : "1");
        if (a->fans) { ir_out_raw(o, ","); words(o, "fanMode", ir_ac_fans, a->fans); }
        if (a->swings) { ir_out_raw(o, ","); words(o, "swingMode", ir_ac_swings, a->swings); }
    }
    if (lamp) // level 0..255, colour temperature in mired: 370 (2700 K) at ct 1 .. 153 (6500 K) at ct N
    {
        ir_out_fmt(o, "\"light\":[%s%s%s]", b0 ? "\"level\"" : "", b0 && t0 ? "," : "", t0 ? "\"colorTemperature\"" : "");
        if (t0) ir_out_raw(o, ",\"colorTemperature\":{\"min\":153,\"max\":370}");
    }
    else if (fan) ir_out_raw(o, "\"switch\":{\"icon\":\"mdi:fan\"}");
    if (speed) ir_out_fmt(o, ",\"speed\":{\"type\":\"number\",\"min\":1,\"max\":%d,\"control\":true}", d->speeds);
    if (osc) ir_out_raw(o, ",\"oscillation\":{\"type\":\"toggle\",\"control\":true}");
    sep = fan ? "," : "";
    for (int i = 0; !ac && i < d->nkeys; i++)
    {
        if (!ir_own_button(d, d->keys[i].k)) continue;
        key_id(b, d->keys[i].k);
        ir_out_fmt(o, "%s\"%s\":{\"type\":\"button\",\"title\":", sep, b);
        ir_key_title(o, &d->keys[i]);
        ir_out_raw(o, ",\"icon\":\"mdi:remote\",\"control\":true}");
        sep = ",";
    }
    ir_out_raw(o, "},\"bindings\":{");
    if (ac)
    {
        value(o, c, id, "systemMode", "mode", "{{ fan if json.mode == fan_only else json.mode }}", "{{ fan_only if value == fan else value }}");
        if (a->tmax) { ir_out_raw(o, ","); value(o, c, id, "targetTemperature", "temp", NULL, NULL); }
        if (a->fans) { ir_out_raw(o, ","); value(o, c, id, "fanMode", "fan", NULL, NULL); }
        if (a->swings) { ir_out_raw(o, ","); value(o, c, id, "swingMode", "swing", NULL, NULL); }
    }
    if (fan) value(o, c, id, "status", "on", "{{ on if json.on == true else off }}", "{{ true if value == on else false }}");
    if (speed) { ir_out_raw(o, ","); value(o, c, id, "speed", "speed", NULL, NULL); }
    if (b0)
    {
        snprintf(in, sizeof(in), "{{ round ( json.br * 255 / %d ) }}", b0);
        snprintf(out, sizeof(out), "{{ max ( 1 , round ( value * %d / 255 ) ) }}", b0);
        ir_out_raw(o, ",");
        value(o, c, id, "level", "br", in, out);
    }
    if (t0)
    {
        snprintf(in, sizeof(in), "{{ round ( 370 - ( json.ct - 1 ) * 217 / %d ) }}", t0 - 1);
        snprintf(out, sizeof(out), "{{ round ( 1 + ( 370 - value ) * %d / 217 ) }}", t0 - 1);
        ir_out_raw(o, ",");
        value(o, c, id, "colorTemperature", "ct", in, out);
    }
    if (osc) { ir_out_raw(o, ","); value(o, c, id, "oscillation", "osc", NULL, NULL); }
    sep = fan ? "," : "";
    char leaf[32];
    snprintf(leaf, sizeof(leaf), "/ir/dev/%d/press", id);
    for (int i = 0; !ac && i < d->nkeys; i++)
    {
        if (!ir_own_button(d, d->keys[i].k)) continue;
        key_id(b, d->keys[i].k);
        ir_out_raw(o, sep);
        bind(o, c, b, NULL, NULL, leaf, d->keys[i].k);
        sep = ",";
    }
    ir_out_raw(o, "}}");
}
