// Host tests of the protocol codec (core/ir_proto.c)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ir_proto.h"
#include "vectors.h"
#include "proto_vectors.h"

static int s_checks, s_failed;
#define CHECK(c, ...) do { s_checks++; if (!(c)) { s_failed++; printf("FAIL %d: ", __LINE__); printf(__VA_ARGS__); puts(""); } } while (0)

static uint32_t s_seed = 1;
static uint32_t rnd(void) { s_seed ^= s_seed << 13; s_seed ^= s_seed >> 17; return s_seed ^= s_seed << 5; }
static int32_t jitter(int32_t t, int pct) { return t + (int64_t)t * ((int)(rnd() % 2001) - 1000) / 1000 * pct / 100; }

static bool same(const ir_proto_t *a, const ir_proto_t *b)
{
    return a->id == b->id && a->repeat == b->repeat && a->address == b->address && a->command == b->command && a->len == b->len && !memcmp(a->data, b->data, a->len);
}

static const char *show(const ir_proto_t *p)
{
    static char s[4][IR_DATA_MAX * 2 + 60];
    static int k;
    char *o = s[k++ & 3];
    int n = snprintf(o, sizeof(s[0]), "%s %x/%x ", ir_proto_name(p->id), (unsigned)p->address, (unsigned)p->command);
    for (int i = 0; i < p->len; i++) n += snprintf(o + n, sizeof(s[0]) - n, "%02x", p->data[i]);
    return o;
}

static int32_t s_t[8192];
static int unpack(const pvec_t *v)
{
    int n = 0;
    for (const char *c = v->sig; *c; c++, n++)
    {
        const int k = *c <= '9' ? *c - '0' : *c >= 'a' ? *c - 'a' + 10 : *c - 'A' + 36;
        s_t[n] = n & 1 ? -v->us[k] : v->us[k];
    }
    return n;
}

// The first frame of t must be the encoded one. The pause after it is only compared where the protocol fixes it.
static void check_frame(const char *what, const ir_proto_t *p, const int32_t *t, int n, int mod, bool pause)
{
    ir_code_t c = { .times = 7 };
    const char *e = ir_proto_encode(p, &c);
    CHECK(!e, "%s: encode %s: %s", what, show(p), e);
    if (e) return;
    CHECK(c.times == 7 && (!mod || c.modulation == mod), "%s: carrier %u, not %d", what, (unsigned)c.modulation, mod);
    CHECK(c.n <= n + 2, "%s: %d timings, not %d", what, c.n, n);
    for (int i = 0; i < c.n && i < n; i++)
    {
        if (i == c.n - 1 && (i & 1) && !pause) break;
        if (i == n - 1 && (i & 1) && !pause) break;
        CHECK(abs(c.timings[i] - t[i]) <= 1, "%s: timing %d is %d, not %d", what, i, (int)c.timings[i], (int)t[i]);
    }
    free(c.timings);
}

// ---- the vectors the component already had ----
static void test_base_vectors(void)
{
    static const struct { const char *name; uint32_t address, command; bool pause; } want[] = {
        { "NEC", 0, 0, false }, { "Samsung32", 0, 0, true }, { "Sony20", 0, 0, true }, { "RC5", 0, 0, false }, { "LG28", 0, 0, false },
        { "PanasonicAc", 0, 0, true }, { "DaikinAc", 0, 0, true }, { "Mitsubishi", 0, 0, true }, { "HitachiAc424", 0, 0, true } };
    for (unsigned k = 0; k < sizeof(VEC) / sizeof(VEC[0]); k++)
    {
        ir_proto_t p, q;
        CHECK(ir_proto_decode(VEC[k].t, VEC[k].n, &p), "%s: not decoded", VEC[k].name);
        CHECK(!strcmp(ir_proto_name(p.id), want[k].name), "%s: decoded as %s", VEC[k].name, show(&p));
        printf("  %-20s %s\n", VEC[k].name, show(&p));
        if (strcmp(want[k].name, "RC5")) // its toggle bit is set, we send 0
            check_frame(VEC[k].name, &p, VEC[k].t, VEC[k].n, VEC[k].modulation, want[k].pause);
        for (int r = 0; r < 500; r++)
        {
            for (int i = 0; i < VEC[k].n; i++) s_t[i] = jitter(VEC[k].t[i], 20);
            const bool ok = ir_proto_decode(s_t, VEC[k].n, &q);
            CHECK(ok && ir_proto_hash(&p) == ir_proto_hash(&q), "%s: 20 %% jitter gives %s", VEC[k].name, ok ? show(&q) : "nothing");
        }
    }
}

// ---- reference signals ----
static int s_count = sizeof(PVEC) / sizeof(PVEC[0]);
static void test_reference(void)
{
    for (int k = 0; k < s_count; k++)
    {
        const pvec_t *v = &PVEC[k];
        const int n = unpack(v);
        ir_proto_t p = { .id = ir_proto_find(v->name, strlen(v->name)), .address = v->address, .command = v->command }, q;
        for (const char *d = v->data; *d; d += 2) { unsigned x; sscanf(d, "%2x", &x); p.data[p.len++] = x; }
        CHECK(p.id && ir_proto_has_data(p.id) == (p.len > 0), "%s: name or kind", v->name);
        if (v->exact == 2) { check_frame(v->src, &p, s_t, n, v->mod, false); continue; }
        bool ok = ir_proto_decode(s_t, n, &q);
        CHECK(ok && same(&p, &q), "%s (%s): decoded %s", v->name, v->src, ok ? show(&q) : "nothing");
        if (v->exact) check_frame(v->src, &p, s_t, n, v->mod, false);
        // a receiver module makes marks longer and spaces shorter, or the reverse
        const int bias = v->us[0] < 300 || strstr(v->name, "RCMM") ? 40 : 80;
        for (int sign = -1; sign <= 1 && *v->src != 'c'; sign += 2)
        {
            unpack(v);
            for (int i = 0; i < n; i++) s_t[i] += sign * bias;
            ok = ir_proto_decode(s_t, n, &q);
            CHECK(ok && q.address == p.address && q.command == p.command && q.len == p.len && (!p.len || ir_proto_hash(&p) == ir_proto_hash(&q)),
                  "%s (%s): bias %d gives %s", v->name, v->src, sign * bias, ok ? show(&q) : "nothing");
        }
        // cut off anywhere: no crash (sanitizers)
        for (int m = 0; m < n; m += 1 + n / 40)
        {
            int32_t *cut = malloc(sizeof(int32_t) * (m + !m)); // exact size, so that reading too far is seen
            memcpy(cut, s_t, sizeof(int32_t) * m);
            ir_proto_decode(cut, m, &q);
            free(cut);
        }
    }
}

// ---- every protocol: random fields -> timings -> fields ----
static bool random_fields(int id, ir_proto_t *p)
{
    static uint32_t mask[256][2];
    static uint8_t lens[256][65];
    *p = (ir_proto_t){ .id = id };
    if (ir_proto_has_data(id))
    {
        if (!lens[id][0]) for (int l = 1; l <= IR_DATA_MAX; l++) if (p->len = l, !ir_proto_check(p)) lens[id][++lens[id][0]] = l;
        if (!lens[id][0]) return false;
        int l;
        do l = lens[id][1 + rnd() % lens[id][0]]; while (lens[id][0] > 9 && l < 5);
        for (int k = 0; k < 2000; k++)
        {
            p->len = l;
            for (int i = 0; i < l; i++) p->data[i] = rnd() >> 8;
            if (k > 20) p->data[l - 1] &= k & 1 ? 0xf0 : 0x0f; // unused bits of the last byte
            if (k > 1000) p->data[l - 1] &= k & 1 ? 0xe0 : 0x07;
            if (!ir_proto_check(p)) return true;
        }
        return false;
    }
    if (!mask[id][0] && !mask[id][1])
        for (int b = 0; b < 32; b++)
        {
            if (p->command = 0, p->address = 1u << b, !ir_proto_check(p)) mask[id][0] |= 1u << b;
            if (p->address = 0, p->command = 1u << b, !ir_proto_check(p)) mask[id][1] |= 1u << b;
        }
    p->address = rnd() & mask[id][0];
    p->command = rnd() & mask[id][1];
    return !ir_proto_check(p);
}

static void test_round_trip(void)
{
    int id, own = 0;
    printf("  sent with another name after decoding (same signal):");
    for (id = 1; ir_proto_name(id); id++)
    {
        int alias = 0, rounds = 200, last = 0;
        CHECK(ir_proto_find(ir_proto_name(id), strlen(ir_proto_name(id))) == id, "%s: name twice", ir_proto_name(id));
        for (int r = 0; r < rounds; r++)
        {
            ir_proto_t p, q;
            ir_code_t a = { 0 }, b = { 0 };
            const bool good = random_fields(id, &p);
            CHECK(good, "%s: no good fields", ir_proto_name(id));
            if (!good) break;
            CHECK(!ir_proto_encode(&p, &a) && a.n && a.timings[0] > 0 && a.modulation >= IR_MOD_MIN && a.modulation <= IR_MOD_MAX, "%s: encode", show(&p));
            for (int i = 0; i < a.n; i++) CHECK((a.timings[i] > 0) == !(i & 1) && abs(a.timings[i]) <= IR_TIMING_US_MAX, "%s: timing %d", show(&p), i);
            if (a.n < 10 && a.n & 1 && strcmp(ir_proto_name(id), "Nikon")) { free(a.timings); continue; } // Hob2Hood 0x7e: a few long levels, not decoded on purpose
            const bool ok = ir_proto_decode(a.timings, a.n, &q);
            CHECK(ok, "%s: not decoded", show(&p));
            if (ok && !same(&p, &q))
            {
                alias++;
                last = q.id;
                if (!strcmp(ir_proto_name(id), "Argo")) q.data[11] |= p.data[11] & 0x80; // ends with a space: the last bit cannot be seen
                CHECK(p.id != q.id || same(&p, &q), "%s: decoded %s", show(&p), show(&q));
                CHECK(!ir_proto_encode(&q, &b), "%s: encode", show(&q));
                int bad = 0;
                for (int i = 0; i < a.n - 1 && i < b.n - 1; i++) bad += abs(a.timings[i] - b.timings[i]) > abs(a.timings[i]) / 4 + 150;
                CHECK(!bad, "%s: %s is another signal", show(&p), show(&q));
            }
            // without the pause at the end, as a receiver reports it
            if (ok && a.n > 1 && !(a.n & 1))
            {
                ir_proto_t q2;
                CHECK(ir_proto_decode(a.timings, a.n - 1, &q2) && same(&q, &q2), "%s: without the pause", show(&p));
            }
            free(a.timings);
            free(b.timings);
        }
        if (alias) printf(" %s->%s %d%%", ir_proto_name(id), ir_proto_name(last), alias * 100 / rounds);
        own += alias < rounds;
    }
    printf("\n  %d protocols, %d decoded with their own name\n", id - 1, own);
}

// ---- things that must not decode ----
static void test_noise(void)
{
    ir_proto_t p;
    int hits = 0, bits = 0;
    for (int r = 0; r < 300000; r++)
    {
        const int n = 1 + rnd() % 200;
        for (int i = 0; i < n; i++) s_t[i] = (50 + (int)(rnd() % (r & 1 ? 2000 : 12000))) * (i & 1 ? -1 : 1);
        if (ir_proto_decode(s_t, n, &p)) { hits++; if (hits < 5) printf("  noise n=%d: %s\n", n, show(&p)); }
    }
    CHECK(hits <= 10, "noise: %d of 300000 decoded", hits);
    for (int k = 0; k < s_count; k++) // one wrong pulse in the middle of a good frame
    {
        const int n = unpack(&PVEC[k]);
        if (n < 40) continue;
        s_t[n / 4 & ~1] = 100000;
        bits += ir_proto_decode(s_t, n, &p);
    }
    CHECK(!bits, "%d signals with a broken pulse decoded", bits);
    static const int32_t edge[] = { IR_TIMING_US_MAX, -IR_TIMING_US_MAX, 1, -1 };
    for (int r = 0; r < 2000; r++)
    {
        const int n = rnd() % (IR_TIMINGS_MAX + 1);
        for (int i = 0; i < n; i++) s_t[i] = edge[(rnd() & 2) | (i & 1)];
        ir_proto_decode(s_t, n, &p);
    }
}

static void test_limits(void)
{
    const int nec = ir_proto_find("NEC", 3), aeha = ir_proto_find("aeha", 4), daikin = ir_proto_find("DaikinAc", 8);
    ir_proto_t p = { .id = nec, .address = 4, .command = 8 };
    CHECK(nec == 1 && aeha && daikin && !ir_proto_find("NE", 2) && !ir_proto_find("NECx", 4) && !ir_proto_find("", 0), "find");
    CHECK(!ir_proto_name(0) && !ir_proto_name(255) && !ir_proto_has_data(0) && !ir_proto_has_data(nec) && ir_proto_has_data(aeha), "names");
    CHECK(!ir_proto_check(&p), "NEC 4/8");
    CHECK(ir_proto_check(&(ir_proto_t){ .id = 0 }) && ir_proto_check(&(ir_proto_t){ .id = 255 }), "id");
    CHECK(ir_proto_check(&(ir_proto_t){ .id = nec, .repeat = true }), "repeat");
    CHECK(ir_proto_check(&(ir_proto_t){ .id = nec, .command = 256 }) && ir_proto_check(&(ir_proto_t){ .id = nec, .address = 65536 }), "range");
    CHECK(ir_proto_check(&(ir_proto_t){ .id = nec, .len = 1 }), "data in an address protocol");
    CHECK(ir_proto_check(&(ir_proto_t){ .id = daikin, .len = 34 }) && !ir_proto_check(&(ir_proto_t){ .id = daikin, .len = 35 }) &&
          ir_proto_check(&(ir_proto_t){ .id = daikin, .len = 36 }) && ir_proto_check(&(ir_proto_t){ .id = daikin }), "length");
    CHECK(!ir_proto_check(&(ir_proto_t){ .id = aeha, .len = 60 }) && ir_proto_check(&(ir_proto_t){ .id = aeha, .len = 65 }), "any length");
    ir_proto_t ext = p, q;
    ext.address = 0xfb04; // the long form of the same signal
    CHECK(ir_proto_hash(&p) == ir_proto_hash(&ext), "hash of the long address");
    ext.command = 9;
    CHECK(ir_proto_hash(&p) != ir_proto_hash(&ext), "hash");
    ir_proto_t tcl = { .id = ir_proto_find("Tcl112", 6), .len = 14, .data = { 0x23, 0xcb } }, pd = { .id = ir_proto_find("PdPioneer", 9), .len = 14, .data = { 0xc4, 0xd3 } };
    CHECK(ir_proto_hash(&tcl) == ir_proto_hash(&pd), "hash of the same bits in another order");
    const int32_t rep[] = { 9000, -2250, 562, -96000 };
    CHECK(ir_proto_decode(rep, 3, &q) && q.repeat && q.id == nec && ir_proto_decode(rep, 4, &q) && q.repeat, "repeat frame");
    CHECK(!ir_proto_decode(rep, 2, &q) && !ir_proto_decode(rep, 0, &q), "too short");
    ir_code_t c = { 0 };
    CHECK(ir_proto_encode(&(ir_proto_t){ 0 }, &c) && !c.timings, "encode of nothing");
}

int main(void)
{
    test_base_vectors();
    test_reference();
    test_round_trip();
    test_noise();
    test_limits();
    printf("%d reference signals, %d checks, %d failed\n", s_count, s_checks, s_failed);
    return s_failed != 0;
}
