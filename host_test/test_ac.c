// Host tests of the air conditioner models (core/ir_ac.c)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ir_ac.h"
#include "ir_proto.h"
#include "ac_vectors.h"

static int s_checks, s_failed;
#define CHECK(c, ...) do { s_checks++; if (!(c)) { s_failed++; printf("FAIL %d: ", __LINE__); printf(__VA_ARGS__); puts(""); } } while (0)

static uint32_t s_seed = 1;
static uint32_t rnd(void) { s_seed ^= s_seed << 13; s_seed ^= s_seed >> 17; return s_seed ^= s_seed << 5; }

// Fields that the frame cannot carry in some modes (bits): the remote sends a fixed value there. lowest: fan only has no automatic speed
#define B(m) (1 << IR_AC_##m)
static const struct { const char *name; int temp, fan, lowest; } FIXED[] = {
    {"Coolix", B(FAN), 0, 0}, {"Gree", B(AUTO), B(DRY), 0}, {"Kelvinator", B(AUTO) | B(DRY), 0, 0}, {"Daikin152", B(FAN), 0, 0}, {"Panasonic", B(FAN), 0, 0},
    {"HitachiAc424", B(FAN), B(DRY), IR_FAN_QUIET}, {"HitachiAc344", B(FAN), B(DRY), IR_FAN_QUIET}, {"Hitachi", B(FAN), B(DRY), IR_FAN_LOW}, {"Samsung", 0, B(AUTO), 0},
};

static const char *show(const ir_proto_t *p)
{
    static char s[4][IR_DATA_MAX * 2 + 40];
    static int k;
    char *o = s[k++ & 3];
    int n = snprintf(o, sizeof(s[0]), "%s %x/%x ", ir_proto_name(p->id), (unsigned)p->address, (unsigned)p->command);
    for (int i = 0; i < p->len; i++) n += snprintf(o + n, sizeof(s[0]) - n, "%02x", p->data[i]);
    return o;
}
static const char *text(const ir_ac_state_t *s)
{
    static char b[4][80];
    static int k;
    char *o = b[k++ & 3];
    snprintf(o, sizeof(b[0]), "%s(%d) %g fan %d swing %d", s->mode < IR_AC_MODES ? ir_ac_modes[s->mode] : "?", s->last, s->t2 / 2., s->fan, s->swing);
    return o;
}
static bool same(const ir_proto_t *a, const ir_proto_t *b)
{
    return a->id == b->id && a->repeat == b->repeat && a->address == b->address && a->command == b->command && a->len == b->len && !memcmp(a->data, b->data, a->len);
}
static bool equal(const ir_ac_state_t *a, const ir_ac_state_t *b)
{
    return a->mode == b->mode && a->last == b->last && a->t2 == b->t2 && a->fan == b->fan && a->swing == b->swing;
}
static int find(const char *name) { return ir_ac_find(name, strlen(name)); }

// Frame of a test vector. The byte length decides between SamsungAc and SamsungAc21
static ir_proto_t frame(int id, const char *hex)
{
    ir_proto_t p = {.id = ir_ac_proto(id)};
    const char *name = ir_proto_name(p.id);
    if (!strncmp(name, "LG", 2))
    {
        const uint32_t v = strtoul(hex, NULL, 16);
        p.address = v >> 20;
        p.command = v & 0xFFFFF;
        return p;
    }
    p.len = strlen(hex) / 2;
    for (int i = 0; i < p.len; i++)
    {
        unsigned x;
        sscanf(hex + 2 * i, "%2x", &x);
        p.data[i] = x;
    }
    if (p.len == 14 && !strcmp(name, "SamsungAc21")) p.id = ir_proto_find("SamsungAc", 9);
    return p;
}

// Which models claim a frame: only m, or a second row for the same remote family
static void claims(int m, const ir_proto_t *p)
{
    for (int i = 1; ir_ac_name(i); i++)
    {
        ir_ac_state_t x = {0};
        const bool got = ir_ac_unpack(i, p, &x);
        const bool twin = ir_ac_proto(i) == ir_ac_proto(m) && (!strncmp(ir_ac_name(m), "LG2", 3) ||
            (!strncmp(ir_ac_name(m), "Fujitsu", 7) && p->len == 7)); // same "off" / same layout
        CHECK(i == m ? got : !got || twin, "%s %s %s", ir_ac_name(i), got ? "claims" : "refuses", show(p));
    }
}

// On the air and back. skew: a receiver makes marks longer and spaces shorter (us), 3 % noise
static void air(int id, const ir_proto_t *p, int skew)
{
    ir_code_t c = {0};
    const char *e = ir_proto_encode(p, &c);
    CHECK(!e, "encode %s: %s", show(p), e);
    if (e) return;
    for (int i = 0; skew && i < c.n; i++) c.timings[i] += skew + c.timings[i] / 100 * ((int)(rnd() % 7) - 3);
    ir_proto_t q;
    const bool ok = ir_proto_decode(c.timings, c.n, &q);
    ir_ac_state_t a = {77, 1, 2, 3, 4}, b = a;
    ir_ac_unpack(id, p, &a);
    CHECK(ok && ir_ac_unpack(id, &q, &b) && equal(&a, &b), "%s received as %s", show(p), ok ? show(&q) : "raw");
    if (ok) claims(id, &q);
    free(c.timings);
}

static void vectors(void)
{
    for (int i = 0; i < (int)(sizeof(AVEC) / sizeof(AVEC[0])); i++)
    {
        const avec_t *v = &AVEC[i];
        const int id = find(v->model);
        CHECK(id, "no model %s", v->model);
        if (!id) continue;
        const ir_proto_t p = frame(id, v->hex);
        const ir_ac_state_t old = {.mode = 77, .last = IR_AC_HEAT, .t2 = 40, .fan = IR_FAN_AUTO, .swing = IR_SWING_OFF};
        const ir_ac_state_t want = {.mode = v->mode, .last = v->last ? v->last : old.last, .t2 = v->temp ? v->temp * 2 : old.t2,
                                    .fan = v->fan < 0 ? old.fan : v->fan, .swing = v->swing < 0 ? old.swing : v->swing};
        ir_ac_state_t s = old;
        CHECK(ir_ac_unpack(id, &p, &s) && equal(&s, &want), "%s %s: %s, not %s", v->model, v->hex, text(&s), text(&want));
        claims(id, &p);
        air(id, &p, 0);
        ir_proto_t q;
        const char *e = ir_ac_pack(id, &want, &p, &q);
        CHECK(!e, "%s %s: pack: %s", v->model, v->hex, e);
        if (e) continue;
        CHECK(same(&p, &q) == v->same, "%s %s: packed %s", v->model, v->hex, show(&q));
        s = old;
        CHECK(ir_ac_unpack(id, &q, &s) && equal(&s, &want), "%s %s: back %s, not %s", v->model, v->hex, text(&s), text(&want));
    }
    for (int i = 0; i < (int)(sizeof(AREJECT) / sizeof(AREJECT[0])); i++)
    {
        const ir_proto_t p = frame(find(AREJECT[i].model), AREJECT[i].hex);
        for (int id = 1; ir_ac_name(id); id++)
        {
            ir_ac_state_t s = {.mode = 77}, x = s;
            ir_proto_t q;
            CHECK(!ir_ac_unpack(id, &p, &s) && equal(&s, &x), "%s takes %s (%s)", ir_ac_name(id), AREJECT[i].hex, AREJECT[i].what);
            x = (ir_ac_state_t){.mode = IR_AC_COOL, .last = IR_AC_COOL, .t2 = 48};
            CHECK(ir_ac_pack(id, &x, &p, &q), "%s packs on %s", ir_ac_name(id), AREJECT[i].hex);
        }
    }
}

// All states of a model, on top of the given frame
static int states(int id, const ir_proto_t *base, bool full)
{
    ir_ac_caps_t c;
    ir_ac_caps(id, &c);
    int fixt = 0, fixf = 0, lowest = 0, n = 0;
    for (int i = 0; i < (int)(sizeof(FIXED) / sizeof(FIXED[0])); i++)
        if (!strcmp(FIXED[i].name, ir_ac_name(id))) fixt = FIXED[i].temp, fixf = FIXED[i].fan, lowest = FIXED[i].lowest;
    for (int on = 0; on < 2; on++)
        for (int m = 1; m < IR_AC_MODES; m++)
            for (int f = 0; f < IR_AC_FANS; f++)
                for (int w = 0; w < IR_AC_SWINGS; w++)
                    for (int t = c.tmin * 2; t <= c.tmax * 2; t += c.half ? 1 : 2)
                    {
                        if (!(c.modes >> m & 1) || !(c.fans >> f & 1) || !((c.swings | 1) >> w & 1)) continue;
                        const ir_ac_state_t s = {.mode = on ? m : IR_AC_OFF, .last = m, .t2 = t, .fan = f, .swing = w};
                        ir_proto_t p;
                        const char *e = ir_ac_pack(id, &s, base, &p);
                        CHECK(!e, "%s %s: %s", ir_ac_name(id), text(&s), e);
                        if (e) return n;
                        n++;
                        // Twice with different old values: a field that keeps them is not in the frame
                        ir_ac_state_t a = {77, 78, 79, 80, 81}, b = {87, 88, 89, 90, 91}, want = s;
                        CHECK(ir_ac_unpack(id, &p, &a) && ir_ac_unpack(id, &p, &b), "%s refuses its frame %s", ir_ac_name(id), show(&p));
                        const bool notemp = a.t2 == 79 && b.t2 == 89, nofan = a.fan == 80 && b.fan == 90, bare = a.last == 78 && b.last == 88;
                        if (!on && bare && notemp) { CHECK(a.mode == IR_AC_OFF && a.swing == 81, "%s off", ir_ac_name(id)); continue; } // one frame for "off"
                        CHECK(!bare || (!on && !strcmp(ir_ac_name(id), "Toshiba")), "%s: no mode in %s", ir_ac_name(id), show(&p));
                        CHECK(notemp == (fixt >> m & 1), "%s: temperature of %s in %s", ir_ac_name(id), text(&s), show(&p));
                        CHECK(nofan == (fixf >> m & 1), "%s: fan of %s in %s", ir_ac_name(id), text(&s), show(&p));
                        if (!c.swings && a.swing == 81) a.swing = 0; // no such field
                        if (bare) a.last = m;
                        if (notemp) a.t2 = t;
                        if (nofan) a.fan = f;
                        else if (lowest && m == IR_AC_FAN && f == IR_FAN_AUTO) want.fan = lowest;
                        CHECK(equal(&a, &want), "%s: %s came back as %s, %s", ir_ac_name(id), text(&s), text(&a), show(&p));
                        if (full && (t == 46 || !(rnd() % 8))) claims(id, &p), air(id, &p, 0), air(id, &p, (int)(rnd() % 161) - 80);
                    }
    return n;
}

static void refuse(int id)
{
    ir_ac_caps_t c;
    ir_ac_caps(id, &c);
    CHECK(c.modes & 1 && c.modes >> 1 && c.fans && c.tmin && c.tmin < c.tmax && c.tmin * 2 <= 48 && c.tmax * 2 >= 48, "%s: caps", ir_ac_name(id));
    ir_proto_t p;
    int good = 0;
    for (int i = 0; i < 20000; i++)
    {
        const ir_ac_state_t s = {rnd() % 8, rnd() % 8, rnd() % 80, rnd() % 10, rnd() % 6};
        const int m = s.mode ? s.mode : s.last;
        const bool ok = m && c.modes >> m & 1 && c.fans >> s.fan & 1 && (c.swings | 1) >> s.swing & 1 && s.t2 >= c.tmin * 2 && s.t2 <= c.tmax * 2 && (c.half || !(s.t2 & 1));
        const char *e = ir_ac_pack(id, &s, NULL, &p);
        CHECK(ok ? !e : e && !strcmp(e, "badValue"), "%s: %s: %s", ir_ac_name(id), text(&s), e ? e : "taken");
        good += ok;
    }
    CHECK(good, "%s: nothing taken", ir_ac_name(id));
}

// Damaged and random frames: no crash, and what is taken is always a state that the model can have
static void noise(int id)
{
    ir_ac_caps_t c;
    ir_ac_caps(id, &c);
    const ir_ac_state_t old = {.mode = IR_AC_OFF, .last = IR_AC_COOL, .t2 = 48, .fan = __builtin_ctz(c.fans)};
    ir_proto_t p, q;
    CHECK(!ir_ac_pack(id, &(ir_ac_state_t){IR_AC_COOL, IR_AC_COOL, 48, old.fan, 0}, NULL, &p), "%s: cool", ir_ac_name(id));
    for (int i = 0; i < 20000; i++)
    {
        q = p;
        if (!p.len) q.command ^= rnd() & rnd() & rnd() & 0xFFFFF;
        else
        {
            if (!(rnd() % 8)) q.len = rnd() % 256;
            for (int k = rnd() % 4; k >= 0; k--) q.data[rnd() % p.len] ^= 1 << rnd() % 8;
        }
        ir_ac_state_t s = old;
        if (!ir_ac_unpack(id, &q, &s)) continue;
        CHECK(c.modes >> s.mode & 1 && s.last && c.modes >> s.last & 1 && c.fans >> s.fan & 1 && (c.swings | 1) >> s.swing & 1 && s.t2 >= c.tmin * 2 && s.t2 <= c.tmax * 2,
              "%s: %s from %s", ir_ac_name(id), text(&s), show(&q));
        ir_proto_t r;
        CHECK(!ir_ac_pack(id, &s, &q, &r), "%s: cannot pack %s on %s", ir_ac_name(id), text(&s), show(&q));
    }
}

int main(void)
{
    vectors();
    int models = 0, frames = 0;
    for (int id = 1; ir_ac_name(id); id++, models++)
    {
        const char *name = ir_ac_name(id);
        CHECK(find(name) == id && ir_ac_proto(id), "%s: name or protocol", name);
        int real = 0;
        for (int i = 0; i < (int)(sizeof(AVEC) / sizeof(AVEC[0])); i++)
            if (!strcmp(AVEC[i].model, name))
            {
                const ir_proto_t p = frame(id, AVEC[i].hex);
                real += strncmp(AVEC[i].src, "synthetic", 9) != 0;
                frames += states(id, &p, false);
            }
        CHECK(ir_ac_beta(id) == !real, "%s: beta", name);
        frames += states(id, NULL, true);
        refuse(id);
        noise(id);
    }
    ir_proto_t p;
    ir_ac_caps_t c;
    CHECK(!ir_ac_find("Nope", 4) && !ir_ac_find("Cool", 4) && !ir_ac_name(0) && !ir_ac_name(models + 1) && !ir_ac_proto(0) && !ir_ac_beta(99), "unknown model");
    CHECK(!strcmp(ir_ac_pack(0, &(ir_ac_state_t){0}, NULL, &p), "noModel") && !ir_ac_unpack(99, &p, &(ir_ac_state_t){0}), "unknown model");
    ir_ac_caps(0, &c);
    CHECK(!c.modes && !c.fans && !c.tmax, "caps of no model");
    // The scanned frame gives what the model does not know: here the number of the unit, the light and a fixed flap
    ir_proto_t b = frame(find("FujitsuArrew4e"), "1463201010fe093151010017075420eb");
    ir_ac_pack(find("FujitsuArrew4e"), &(ir_ac_state_t){IR_AC_OFF, IR_AC_COOL, 48, IR_FAN_AUTO, 0}, &b, &p);
    CHECK(p.len == 7 && p.data[2] == 0x20, "unit number: %s", show(&p));
    b = p;
    ir_ac_pack(find("FujitsuArrew4e"), &(ir_ac_state_t){IR_AC_COOL, IR_AC_COOL, 48, IR_FAN_AUTO, 0}, &b, &p);
    CHECK(p.len == 16 && p.data[2] == 0x20, "unit number after off: %s", show(&p));
    b = frame(find("Gree"), "190a6050022300f0");
    ir_ac_pack(find("Gree"), &(ir_ac_state_t){IR_AC_HEAT, IR_AC_HEAT, 40, IR_FAN_HIGH, 0}, &b, &p);
    CHECK(p.data[4] == 0x02 && p.data[5] == 0x23 && p.data[0] == 0x3C, "flap kept: %s", show(&p));

    printf("%d models, %d frames packed and read back, %d checks, %d failed\n", models, frames, s_checks, s_failed);
    return s_failed != 0;
}
