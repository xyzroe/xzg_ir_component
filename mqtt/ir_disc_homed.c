// HOMEd: one retained device definition for homed-custom >= 2.2.0
#include <stdio.h>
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

void ir_homed_device(ir_out_t *o, const ir_disc_ctx_t *c)
{
    const ir_preset_t *p;
    char b[96];
    snprintf(b, sizeof(b), "%s IR", c->id);
    ir_out_raw(o, "{\"name\":");
    ir_out_str(o, b);
    snprintf(b, sizeof(b), "%s/status", c->base);
    ir_out_raw(o, ",\"real\":true,\"availabilityTopic\":");
    ir_out_str(o, b);
    ir_out_raw(o, ",\"exposes\":[\"irCode\",\"irPreset\"");
    if (c->rx) ir_out_raw(o, ",\"irSave\"");
    ir_out_raw(o, ",\"irDelete\",\"irState\"");
    for (int i = 0; c->tx && (p = ir_store_at(i)); i++) ir_out_fmt(o, ",\"irRun%u\"", p->id);
    ir_out_raw(o, "],\"options\":{\"irCode\":{\"title\":\"IR code\"}"
                  ",\"irPreset\":{\"type\":\"select\",\"title\":\"Preset\",\"enum\":[\"" IR_NEW_PRESET "\"");
    for (int i = 0; (p = ir_store_at(i)); i++) { ir_out_raw(o, ","); ir_out_str(o, p->name); }
    ir_out_raw(o, "],\"control\":true}");
    if (c->rx) ir_out_raw(o, ",\"irSave\":{\"type\":\"button\",\"title\":\"Save learned code\"}");
    ir_out_raw(o, ",\"irDelete\":{\"type\":\"button\",\"title\":\"Delete preset\"}"
                  ",\"irState\":{\"type\":\"sensor\",\"title\":\"Status\",\"diagnostic\":true}");
    for (int i = 0; c->tx && (p = ir_store_at(i)); i++)
    {
        ir_out_fmt(o, ",\"irRun%u\":{\"type\":\"button\",\"title\":", p->id);
        ir_out_str(o, p->name);
        ir_out_raw(o, ",\"icon\":\"mdi:remote\",\"control\":true}");
    }
    ir_out_raw(o, "},\"bindings\":{");
    bind(o, c, "irCode", c->rx ? "/ir/received" : NULL, NULL, c->tx ? "/ir/send" : NULL, NULL);
    if (c->rx) { ir_out_raw(o, ","); bind(o, c, "learn", NULL, NULL, "/ir/cmd/learn", NULL); }
    ir_out_raw(o, ",");
    bind(o, c, "irPreset", "/ir/status", "{{ json.preset }}", "/ir/cmd/select", NULL);
    if (c->rx) { ir_out_raw(o, ","); bind(o, c, "irSave", NULL, NULL, "/ir/cmd/save", NULL); }
    ir_out_raw(o, ",");
    bind(o, c, "irDelete", NULL, NULL, "/ir/cmd/delete", NULL);
    ir_out_raw(o, ",");
    bind(o, c, "irState", "/ir/status", "{{ json.state }}", NULL, NULL);
    for (int i = 0; c->tx && (p = ir_store_at(i)); i++)
    {
        char n[16], id[8];
        snprintf(n, sizeof(n), "irRun%u", p->id);
        snprintf(id, sizeof(id), "%u", p->id);
        ir_out_raw(o, ",");
        bind(o, c, n, NULL, NULL, "/ir/cmd/run", id);
    }
    ir_out_raw(o, "}}");
}
