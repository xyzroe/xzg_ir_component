// Home Assistant MQTT discovery configs
#include <stdio.h>
#include <string.h>
#include "ir_disc.h"

static const struct { const char *comp, *obj; bool tx, rx; } FIXED[IR_HA_FIXED] = { // needs tx / rx; both = any of them
    {"infrared", "ir_tx", true, false}, {"infrared", "ir_rx", false, true}, {"sensor", "ir_state", true, true},
    // version 0.2: never wanted
    {"select", "ir_preset", false, false}, {"text", "ir_name", false, false}, {"button", "ir_learn", false, false},
    {"button", "ir_save", false, false}, {"button", "ir_delete", false, false},
};

const char *ir_ha_fixed_component(int i, const char **obj) { *obj = FIXED[i].obj; return FIXED[i].comp; }
bool ir_ha_fixed_wanted(int i, const ir_disc_ctx_t *c)
{
    if (i == IR_HA_RX && !c->listen) return false; // it would never get a code
    return (FIXED[i].tx && c->tx) || (FIXED[i].rx && c->rx);
}

static void topic(ir_out_t *o, const char *key, const ir_disc_ctx_t *c, const char *leaf) // ,"key":"<base><leaf>"
{
    char b[160];
    snprintf(b, sizeof(b), "%s%s", c->base, leaf);
    ir_out_fmt(o, ",\"%s\":", key);
    ir_out_str(o, b);
}
static void uid(ir_out_t *o, const ir_disc_ctx_t *c, const char *obj)
{
    char b[96];
    snprintf(b, sizeof(b), "%s-%s", c->id, obj);
    ir_out_raw(o, ",\"uniq_id\":");
    ir_out_str(o, b);
}

void ir_ha_fixed(ir_out_t *o, int i, const ir_disc_ctx_t *c)
{
    static const char *const head[IR_HA_LIVE] = {"{\"schema\":\"emitter\",\"name\":\"IR transmitter\"", "{\"schema\":\"receiver\",\"name\":\"IR receiver\"",
                                                 "{\"name\":\"IR status\""};
    ir_out_raw(o, head[i]);
    uid(o, c, FIXED[i].obj);
    if (i == 0) topic(o, "cmd_t", c, "/ir/send");
    else if (i == IR_HA_RX) topic(o, "stat_t", c, "/ir/received");
    else
    {
        topic(o, "stat_t", c, "/ir/status");
        ir_out_raw(o, ",\"val_tpl\":\"{{ value_json.state }}\",\"dev_cla\":\"enum\"");
        ir_out_raw(o, ",\"options\":[\"idle\",\"learning\",\"learned\",\"sending\",\"error\"],\"ic\":\"mdi:remote\",\"ent_cat\":\"diagnostic\"");
    }
    topic(o, "avty_t", c, "/status");
    ir_out_raw(o, ",\"dev\":");
    ir_out_raw(o, c->dev);
    ir_out_raw(o, "}");
}

// ---- virtual devices: one message per device ----
bool ir_own_button(const ir_dev_full_t *d, const char *k)
{
    int n, used = 0;
    static const char *const LAMP[] = {"power", "on", "off", "br", "br_up", "br_down", "ct", "ct_up", "ct_down", NULL};
    if (d->kind == IR_DEV_LAMP) return ir_word(LAMP, k, strlen(k)) < 0;
    if (d->kind != IR_DEV_FAN) return true;
    if (sscanf(k, "s%2d%n", &n, &used) == 1 && !k[used] && n >= 1 && n <= d->speeds) return false;
    return strcmp(k, "off") && strcmp(k, "power") && strcmp(k, "osc");
}
void ir_key_title(ir_out_t *o, const ir_key_t *k)
{
    char b[IR_KEY_BYTES];
    if (k->name) { ir_out_str(o, k->name); return; }
    snprintf(b, sizeof(b), "%s", k->k);
    for (char *p = b; *p; p++)
        if (*p == '_') *p = ' ';
    if (b[0] >= 'a' && b[0] <= 'z') b[0] -= 'a' - 'A';
    ir_out_str(o, b);
}

// One control: command topic .../set/<field>, state = <field> of .../state; tpl_key NULL: no template
static void control(ir_out_t *o, const ir_disc_ctx_t *c, int id, const char *ha, const char *field, const char *tpl_key, const char *filter)
{
    char k[24], leaf[40];
    snprintf(k, sizeof(k), "%scmd_t", ha);
    snprintf(leaf, sizeof(leaf), "/ir/dev/%d/set/%s", id, field);
    topic(o, k, c, leaf);
    snprintf(k, sizeof(k), "%sstat_t", ha);
    snprintf(leaf, sizeof(leaf), "/ir/dev/%d/state", id);
    topic(o, k, c, leaf);
    if (tpl_key) ir_out_fmt(o, ",\"%s%s\":\"{{ value_json.%s%s }}\"", ha, tpl_key, field, filter);
}

static void climate(ir_out_t *o, int id, const ir_dev_full_t *d, const ir_disc_ctx_t *c)
{
    const ir_ac_caps_t *a = &d->caps;
    control(o, c, id, "mode_", "mode", "stat_tpl", "");
    ir_out_raw(o, ",\"modes\":");
    ir_out_words(o, ir_ac_modes, a->modes);
    char leaf[32];
    snprintf(leaf, sizeof(leaf), "/ir/dev/%d/set/on", id);
    topic(o, "pow_cmd_t", c, leaf); // "turn on" = the last mode, without it Home Assistant picks one
    ir_out_raw(o, ",\"pl_on\":\"true\",\"pl_off\":\"false\"");
    if (a->tmax)
    {
        control(o, c, id, "temp_", "temp", "stat_tpl", "");
        ir_out_fmt(o, ",\"temp_unit\":\"C\",\"min_temp\":%u,\"max_temp\":%u,\"temp_step\":%s", a->tmin, a->tmax, a->half ? "0.5" : "1");
    }
    if (a->fans)
    {
        control(o, c, id, "fan_mode_", "fan", "stat_tpl", "");
        ir_out_raw(o, ",\"fan_modes\":");
        ir_out_words(o, ir_ac_fans, a->fans);
    }
    if (a->swings)
    {
        control(o, c, id, "swing_mode_", "swing", "stat_tpl", "");
        ir_out_raw(o, ",\"swing_modes\":");
        ir_out_words(o, ir_ac_swings, a->swings);
    }
    if (d->room)
    {
        ir_out_raw(o, ",\"curr_temp_t\":");
        ir_out_str(o, d->room);
        if (d->room_tpl) { ir_out_raw(o, ",\"curr_temp_tpl\":"); ir_out_str(o, d->room_tpl); }
    }
}

static void fan(ir_out_t *o, int id, const ir_dev_full_t *d, const ir_disc_ctx_t *c)
{
    control(o, c, id, "", "on", "stat_val_tpl", "|lower"); // a JSON true is "True" in a template
    ir_out_raw(o, ",\"pl_on\":\"true\",\"pl_off\":\"false\"");
    if (d->speeds > 1) // Home Assistant refuses a range of one speed
    {
        control(o, c, id, "pct_", "speed", "val_tpl", "");
        ir_out_fmt(o, ",\"spd_rng_max\":%d", d->speeds);
    }
    if (ir_dev_key(d, "osc"))
    {
        control(o, c, id, "osc_", "osc", "val_tpl", "|lower");
        ir_out_raw(o, ",\"pl_osc_on\":\"true\",\"pl_osc_off\":\"false\"");
    }
}

// ct 1..N = 2700..6500 K
static void light(ir_out_t *o, int id, const ir_dev_full_t *d, const ir_disc_ctx_t *c)
{
    const int b = d->steps[0], t = d->steps[1];
    control(o, c, id, "", "on", "stat_val_tpl", "|lower");
    ir_out_raw(o, ",\"pl_on\":\"true\",\"pl_off\":\"false\"");
    if (b)
    {
        control(o, c, id, "bri_", "br", "val_tpl", "");
        ir_out_fmt(o, ",\"bri_scl\":%d,\"bri_cmd_tpl\":\"{{ [value, 1]|max }}\"", b);
    }
    if (!t) return;
    control(o, c, id, "clr_temp_", "ct", NULL, NULL);
    ir_out_fmt(o, ",\"clr_temp_val_tpl\":\"{{ 2700 + (value_json.ct - 1) * 3800 // %d }}\"", t - 1);
    ir_out_fmt(o, ",\"clr_temp_cmd_tpl\":\"{{ ((value - 2700) * %d / 3800)|round|int + 1 }}\"", t - 1);
    ir_out_raw(o, ",\"clr_temp_klv\":true,\"min_klv\":2700,\"max_klv\":6500");
}
void ir_ha_dev(ir_out_t *o, int id, const ir_dev_full_t *d, const ir_disc_ctx_t *c)
{
    char b[96], leaf[32];
    snprintf(b, sizeof(b), "%s-ir_d%d", c->id, id);
    ir_out_raw(o, "{\"dev\":{\"ids\":[");
    ir_out_str(o, b);
    ir_out_raw(o, "],\"name\":");
    ir_out_str(o, d->name);
    ir_out_raw(o, ",\"via_device\":");
    ir_out_str(o, c->id);
    ir_out_raw(o, "},\"o\":{\"name\":\"xzg_ir_component\"}");
    topic(o, "avty_t", c, "/status");
    snprintf(leaf, sizeof(leaf), "/ir/dev/%d/press", id);
    if (d->kind != IR_DEV_AC) topic(o, "cmd_t", c, leaf); // of all buttons
    ir_out_raw(o, ",\"cmps\":{");
    const char *sep = "";
    for (int i = 0; d->kind != IR_DEV_AC && i < d->nkeys; i++)
    {
        const ir_key_t *k = &d->keys[i];
        if (!ir_own_button(d, k->k)) continue;
        ir_out_raw(o, sep);
        ir_out_str(o, k->k);
        ir_out_raw(o, ":{\"p\":\"button\",\"name\":");
        ir_key_title(o, k);
        snprintf(b, sizeof(b), "ir_d%d-%s", id, k->k);
        uid(o, c, b);
        ir_out_raw(o, ",\"pl_prs\":");
        ir_out_str(o, k->k);
        ir_out_raw(o, "}");
        sep = ",";
    }
    if (d->kind != IR_DEV_REMOTE) // last: it wins over a key with the id "fan" or "lamp"
    {
        static const char *const ENT[IR_DEV_KINDS][2] = {{0}, {"ac", "climate"}, {"fan", "fan"}, {"lamp", "light"}};
        const char *const *e = ENT[d->kind];
        ir_out_fmt(o, "%s\"%s\":{\"p\":\"%s\",\"name\":null", sep, e[0], e[1]); // null: the name of the device
        snprintf(b, sizeof(b), "ir_d%d-%s", id, e[0]);
        uid(o, c, b);
        (d->kind == IR_DEV_AC ? climate : d->kind == IR_DEV_FAN ? fan : light)(o, id, d, c);
        ir_out_raw(o, "}");
    }
    ir_out_raw(o, "}}");
}
