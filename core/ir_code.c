// Checks and conversions of raw timings. No IDF calls. The generator is used in the RMT interrupt.
#include <stdlib.h>
#include <string.h>
#include "ir_int.h"
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#include "esp_attr.h"
#endif
#if CONFIG_RMT_TX_ISR_CACHE_SAFE || CONFIG_RMT_TX_ISR_HANDLER_IN_IRAM
#define GEN_ATTR IRAM_ATTR
#else
#define GEN_ATTR
#endif

int64_t ir_timings_us(const int32_t *t, int n)
{
    int64_t s = 0;
    for (int i = 0; i < n; i++) s += t[i] < 0 ? -(int64_t)t[i] : t[i];
    return s;
}

int64_t ir_code_air_us(const ir_code_t *c)
{
    const int times = c->times ? c->times : 1;
    return ir_timings_us(c->timings, c->n) * times + ((c->n & 1) ? (int64_t)IR_REPEAT_GAP_US * (times - 1) : 0);
}

const char *ir_code_check(const ir_code_t *c)
{
    if (!c->timings || c->n < 1) return "badTimings";
    if (c->n > IR_TIMINGS_MAX) return "tooLong";
    for (int i = 0; i < c->n; i++)
    {
        const int32_t v = c->timings[i];
        if ((i & 1) ? (v >= 0 || v < -IR_TIMING_US_MAX) : (v <= 0 || v > IR_TIMING_US_MAX)) return "badTimings";
    }
    if (c->modulation && (c->modulation < IR_MOD_MIN || c->modulation > IR_MOD_MAX)) return "badValue";
    if (c->times > IR_TIMES_MAX) return "badValue";
    return ir_code_air_us(c) > IR_AIR_US_MAX ? "tooLong" : NULL;
}

void ir_code_free(ir_code_t *c)
{
    free(c->timings);
    memset(c, 0, sizeof(*c));
}

bool ir_code_copy(ir_code_t *dst, const ir_code_t *src)
{
    int32_t *t = malloc(sizeof(int32_t) * (src->n ? src->n : 1));
    if (!t) return false;
    if (src->n) memcpy(t, src->timings, sizeof(int32_t) * src->n);
    free(dst->timings);
    *dst = *src;
    dst->timings = t;
    return true;
}

bool ir_frames_equal(const int32_t *a, int na, const int32_t *b, int nb)
{
    if (na != nb) return false;
    for (int i = 0; i < na; i++)
    {
        const int32_t x = abs(a[i]), y = abs(b[i]);
        if (abs(x - y) > (x > y ? x : y) / 4 + 100) return false;
    }
    return true;
}

int ir_symbols_to_timings(const uint32_t *sym, int nsym, int32_t *out, int max)
{
    int n = 0;
    for (int i = 0; i < nsym * 2; i++)
    {
        const uint32_t half = (sym[i / 2] >> ((i & 1) * 16)) & 0xffff;
        const int32_t us = half & 0x7fff;
        const bool on = half & 0x8000;
        if (!us) break;                          // end marker
        if (!n && !on) continue;                 // starts with a mark
        if (n && on == (out[n - 1] > 0)) out[n - 1] += on ? us : -us; // same level: one long pulse
        else if (n >= max) break;
        else out[n++] = on ? us : -us;
    }
    return n && out[n - 1] < 0 ? n - 1 : n;
}

GEN_ATTR static void gen_load(ir_gen_t *g)
{
    const int32_t v = g->c->timings[g->i];
    g->on = v > 0;
    g->rem = v > 0 ? v : -v;
}

GEN_ATTR void ir_gen_init(ir_gen_t *g, const ir_code_t *c)
{
    g->c = c;
    g->i = 0;
    g->rep = c->times ? c->times : 1;
    g->gap = false;
    gen_load(g);
}

GEN_ATTR bool ir_gen_half(ir_gen_t *g, uint32_t *half)
{
    if (!g->rem)
    {
        if (g->gap) { g->gap = false; g->i = 0; gen_load(g); }
        else if (g->i + 1 < g->c->n) { g->i++; gen_load(g); }
        else if (g->rep > 1)
        {
            g->rep--;
            if (g->on) { g->gap = true; g->on = false; g->rem = IR_REPEAT_GAP_US; }
            else { g->i = 0; gen_load(g); }
        }
        else return false;
    }
    const int32_t us = g->rem > IR_PIECE_US ? IR_PIECE_US : g->rem;
    g->rem -= us;
    *half = (uint32_t)us | (g->on ? 0x8000u : 0);
    return true;
}
