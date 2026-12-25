// Home Assistant MQTT discovery configs
#include <stdio.h>
#include <string.h>
#include "ir_disc.h"

static const struct { const char *comp, *obj; bool tx, rx; } FIXED[IR_HA_FIXED] = { // needs tx / rx; both = any of them
    {"infrared", "ir_tx", true, false},  {"infrared", "ir_rx", false, true},   {"select", "ir_preset", true, true},
    {"text", "ir_name", true, true},     {"button", "ir_learn", false, true},  {"button", "ir_save", false, true},
    {"button", "ir_delete", true, true}, {"sensor", "ir_state", true, true},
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
    static const char *const names[IR_HA_FIXED] = {"IR transmitter", "IR receiver", "IR preset", "IR preset name", "IR learn",
                                                  "IR save learned code", "IR delete preset", "IR status"};
    ir_out_raw(o, i == 0 ? "{\"schema\":\"emitter\"," : i == IR_HA_RX ? "{\"schema\":\"receiver\"," : "{");
    ir_out_fmt(o, "\"name\":\"%s\"", names[i]);
    uid(o, c, FIXED[i].obj);
    const ir_preset_t *p;
    switch (i)
    {
    case 0: topic(o, "cmd_t", c, "/ir/send"); break;
    case IR_HA_RX: topic(o, "stat_t", c, "/ir/received"); break;
    case 2:
        topic(o, "stat_t", c, "/ir/status");
        topic(o, "cmd_t", c, "/ir/cmd/select");
        ir_out_raw(o, ",\"val_tpl\":\"{{ value_json.preset }}\",\"options\":[\"" IR_NEW_PRESET "\"");
        for (int k = 0; (p = ir_store_at(k)); k++) { ir_out_raw(o, ","); ir_out_str(o, p->name); }
        ir_out_raw(o, "],\"ic\":\"mdi:remote\",\"ent_cat\":\"config\"");
        break;
    case 3:
        topic(o, "stat_t", c, "/ir/status");
        topic(o, "cmd_t", c, "/ir/cmd/name");
        ir_out_fmt(o, ",\"val_tpl\":\"{{ value_json.name }}\",\"min\":0,\"max\":%d,\"ic\":\"mdi:form-textbox\",\"ent_cat\":\"config\"", IR_NAME_CHARS);
        break;
    case 4: topic(o, "cmd_t", c, "/ir/cmd/learn"); ir_out_raw(o, ",\"ic\":\"mdi:record-rec\",\"ent_cat\":\"config\""); break;
    case 5: topic(o, "cmd_t", c, "/ir/cmd/save"); ir_out_raw(o, ",\"ic\":\"mdi:content-save\",\"ent_cat\":\"config\""); break;
    case 6: topic(o, "cmd_t", c, "/ir/cmd/delete"); ir_out_raw(o, ",\"ic\":\"mdi:delete\",\"ent_cat\":\"config\",\"en\":false"); break;
    default:
        topic(o, "stat_t", c, "/ir/status");
        ir_out_raw(o, ",\"val_tpl\":\"{{ value_json.state }}\",\"dev_cla\":\"enum\"");
        ir_out_raw(o, ",\"options\":[\"idle\",\"learning\",\"learned\",\"sending\",\"error\"],\"ic\":\"mdi:remote\",\"ent_cat\":\"diagnostic\"");
        break;
    }
    topic(o, "avty_t", c, "/status");
    ir_out_raw(o, ",\"dev\":");
    ir_out_raw(o, c->dev);
    ir_out_raw(o, "}");
}

void ir_ha_preset(ir_out_t *o, const ir_preset_t *p, const ir_disc_ctx_t *c)
{
    char obj[16];
    snprintf(obj, sizeof(obj), "ir_p%u", p->id);
    ir_out_raw(o, "{\"name\":");
    ir_out_str(o, p->name);
    uid(o, c, obj);
    topic(o, "cmd_t", c, "/ir/cmd/run");
    ir_out_fmt(o, ",\"pl_prs\":\"%u\",\"ic\":\"mdi:remote\"", p->id);
    topic(o, "avty_t", c, "/status");
    ir_out_raw(o, ",\"dev\":{\"ids\":[");
    ir_out_str(o, c->id);
    ir_out_raw(o, "]}}");
}
