// Host tests of everything except driver/. Run: host_test/run.sh ; new golden files: UPDATE=1 host_test/run.sh
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "../mqtt/ir_disc.h"
#include "ir_http.h"
#include "vectors.h"

static int s_fail, s_ok;
#define OK(x) do { if (x) s_ok++; else { s_fail++; printf("FAIL %s:%d %s\n", __func__, __LINE__, #x); } } while (0)
#define EQ(a, b) do { const char *a_ = (a), *b_ = (b); if (a_ && b_ && !strcmp(a_, b_)) s_ok++; else { s_fail++; printf("FAIL %s:%d\n  got  %.300s\n  want %.300s\n", __func__, __LINE__, a_ ? a_ : "(null)", b_ ? b_ : "(null)"); } } while (0)

// ---- faults ----
static int s_cut, s_enospc; // the n-th step ends the process / fails; 0 = never
static void step(void) { if (s_cut && !--s_cut) _exit(7); }
size_t t_fwrite(const void *p, size_t s, size_t n, FILE *f)
{
    if (s_enospc) { errno = ENOSPC; return 0; }
    if (s_cut == 1) { fwrite(p, s, n / 2, f); fflush(f); }
    step();
    return fwrite(p, s, n, f);
}
int t_fsync(int fd) { step(); return fsync(fd); }
static int s_renames;
int t_rename(const char *a, const char *b) { step(); s_renames++; return rename(a, b); }
int t_unlink(const char *p) { step(); return unlink(p); }
int t_mkdir(const char *p, mode_t m) { step(); return mkdir(p, m); }

// ---- platform ----
static uint32_t s_ms = 1000;
static int64_t s_us_add;
static ir_code_t s_air; // code "being sent"
static int s_air_n, s_duty;
static bool s_air_listen; // the receiver may run during this sending
static bool s_drv_ok = true;
uint32_t ir_now_ms(void) { return s_ms; }
int64_t ir_now_us(void) { return s_ms * 1000LL + s_us_add; }
void ir_lock(void) {}
void ir_unlock(void) {}
bool ir_drv_send(const ir_code_t *c, uint8_t duty)
{
    if (!s_drv_ok) return false;
    ir_code_copy(&s_air, c);
    s_duty = duty;
    s_air_listen = ir_core_listen();
    s_air_n++;
    return true;
}
bool ir_post_cmd(const char *name, const char *js, int len, const char *reject)
{
    if (reject) { ir_core_reject(name, reject); return true; }
    ir_out_t o = {0};
    ir_core_exec(name, js, len, true, &o);
    ir_out_free(&o);
    return true;
}
void ir_post_connect(bool birth) { birth ? ir_pub_birth() : ir_pub_connect(); }
esp_err_t xzg_ir_command(const char *name, const char *js, int len, ir_reply_t *r)
{
    ir_out_t o = {0};
    r->reason = ir_core_exec(name, js, len, false, &o);
    r->json = o.p;
    return ESP_OK;
}
void xzg_ir_reply_free(ir_reply_t *r) { free(r->json); r->json = NULL; }

// ---- broker: remembers retained messages ----
typedef struct { char *t, *d; } ret_t;
static ret_t s_ret[400];
static int s_nret, s_pubs, s_subs;
static bool s_online = true;
static char *s_event, *s_received; // last ones
static int s_nreceived;
static void setp(char **p, const char *d, int n) { free(*p); *p = strndup(d, n); }
static int b_pub(const char *t, const char *d, int n, int qos, int retain)
{
    if (!s_online) return -1;
    s_pubs++;
    if (!strcmp(t, "XZG/ir/event")) { OK(!retain); setp(&s_event, d, n); return 0; }
    if (!strcmp(t, "XZG/ir/received")) { OK(!retain); setp(&s_received, d, n); s_nreceived++; return 0; }
    OK(retain);
    int i = 0;
    while (i < s_nret && strcmp(s_ret[i].t, t)) i++;
    if (i == s_nret) { s_ret[s_nret++] = (ret_t){strdup(t), NULL}; }
    setp(&s_ret[i].d, d, n);
    return 0;
}
static int b_sub(const char *t, int qos) { s_subs++; OK(!strcmp(t, "XZG/ir/send") || !strcmp(t, "XZG/ir/cmd/+")); return 0; }
static const char *b_base(void) { return "XZG"; }
static const char *ret(const char *t)
{
    for (int i = 0; i < s_nret; i++)
        if (!strcmp(s_ret[i].t, t)) return s_ret[i].d;
    return NULL;
}
static int live(const char *prefix) // retained, not empty
{
    int n = 0;
    for (int i = 0; i < s_nret; i++) n += !strncmp(s_ret[i].t, prefix, strlen(prefix)) && s_ret[i].d[0];
    return n;
}
static void broker_wipe(void) { while (s_nret) { free(s_ret[--s_nret].t); free(s_ret[s_nret].d); } }
static bool s_ha = true, s_homed = true;
static const char *s_hap = "homeassistant";
static bool ha_en(void) { return s_ha; }
static bool homed_en(void) { return s_homed; }
static const char *ha_pre(void) { return s_hap; }
static const char *homed_pre(void) { return "homed"; }
static const char *dev_id(void) { return "XZG-1A2B"; }
static char *ha_dev(void) { return strdup("{\"ids\":[\"XZG-1A2B\"],\"name\":\"XZG-1A2B\"}"); }
static const ir_mqtt_io_t MQ = {b_pub, b_sub, b_base};
static const ir_disc_io_t DI = {ha_en, ha_pre, homed_en, homed_pre, dev_id, ha_dev};

// ---- helpers ----
static char s_dir[64], s_root_[80];
static size_t s_fsfree = 1 << 20;
static size_t fsfree(void) { return s_fsfree; }
static bool s_blocked;
static bool blocked(void) { return s_blocked; }
static char *s_cb; // last JSON of the received callback
static int s_ncb;
static void on_received(const char *js, size_t n) { OK(strlen(js) == n); setp(&s_cb, js, n); s_ncb++; }
static ir_settings_t s_saved;
static int s_nsaved, s_nstatus;
static void saved(const ir_settings_t *s) { s_saved = *s; s_nsaved++; }
static void notify(const char *ev, const char *js) { s_nstatus += !strcmp(ev, "ir_status"); }
void ir_disc_reset(void);
void ir_pub_reset(void);
static bool s_cont = true; // listen continuously
static void boot(bool tx, bool rx)
{
    const xzg_ir_config_t c = {.tx_pin = tx ? 2 : -1, .rx_pin = rx ? 38 : -1, .root = s_root_, .fs_free = fsfree, .blocked = blocked,
                               .settings = IR_SETTINGS_DEFAULT, .settings_changed = saved, .notify = notify, .received = on_received};
    xzg_ir_config_t c2 = c;
    c2.settings.rx_pub = s_cont;
    ir_disc_reset();
    ir_pub_reset();
    ir_core_init(&c2, tx, rx);
    ir_mqtt_set_io(&MQ);
    ir_disc_set_io(&DI);
}
static void run(int ms) { for (int i = 0; i < ms; i += 50) { s_ms += 50; ir_core_tick(); } }
static void fresh(void)
{
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'; mkdir -p '%s'", s_dir, s_dir);
    if (system(cmd)) abort();
    broker_wipe();
    s_ha = s_homed = s_online = s_drv_ok = true;
    s_hap = "homeassistant";
    s_blocked = false;
    s_fsfree = 1 << 20;
    boot(true, true);
}
static const char *mq(const char *leaf, const char *data) // -> event
{
    char t[64];
    snprintf(t, sizeof(t), "XZG/ir/%s", leaf);
    setp(&s_event, "", 0);
    OK(ir_mqtt_on_data(t, strlen(t), data, strlen(data), false));
    return s_event;
}
static const char *err(const char *cmd, const char *reason)
{
    static char b[100];
    snprintf(b, sizeof(b), "{\"event\":\"error\",\"cmd\":\"%s\",\"reason\":\"%s\"}", cmd, reason);
    return b;
}
static const char *status(void)
{
    static char b[4096];
    ir_out_t o = {0};
    ir_core_status(&o, false);
    snprintf(b, sizeof(b), "%s", o.p);
    ir_out_free(&o);
    return b;
}
static bool st(const char *part) { return strstr(status(), part) != NULL; }
static char *code_json(const int32_t *t, int n, int mod, const char *more)
{
    ir_out_t o = {0};
    const ir_code_t c = {(int32_t *)t, n, mod, 1};
    ir_out_raw(&o, "{");
    ir_out_code(&o, &c, true);
    ir_out_raw(&o, more);
    ir_out_raw(&o, "}");
    return o.p;
}
#define NEC (VEC[0].t) // address 4, command 8
#define ON CONFIG_XZG_IR_PROTOCOLS
#define NEC_FIELDS ",\"protocol\":\"NEC\",\"address\":4,\"command\":8"
// no known protocol
static const int32_t ODD[] = {3100, -900, 350, -1900, 350, -700, 1300, -350, 350, -1900, 1300, -700, 350, -350, 1300, -1900, 350, -350, 350, -700, 1300, -350, 350};
#define ODD_N 23
static void frame_at(const int32_t *t, int n, int64_t us) { ir_core_frame(t, n, us, false); }
static void learn(const int32_t *t, int n)
{
    mq("cmd/learn", "PRESS");
    frame_at(t, n, ir_now_us());
    run(700);
}
static void learn_nec(void) { learn(NEC, 67); }

static void golden(const char *name, const char *got)
{
    char p[128];
    snprintf(p, sizeof(p), "golden/%s", name);
    if (getenv("UPDATE")) { FILE *f = fopen(p, "w"); fprintf(f, "%s\n", got ? got : ""); fclose(f); return; }
    FILE *f = fopen(p, "r");
    static char b[16384];
    const size_t n = f ? fread(b, 1, sizeof(b) - 1, f) : 0;
    if (f) fclose(f);
    b[n ? n - 1 : 0] = 0;
    EQ(got, b);
}

// ---- tests ----
static void t_vectors(void)
{
    for (size_t v = 0; v < sizeof(VEC) / sizeof(VEC[0]); v++)
    {
        ir_req_t q;
        char *js = code_json(VEC[v].t, VEC[v].n, VEC[v].modulation, ",\"repeat_count\":3");
        EQ(ir_json_req(js, strlen(js), &q) ? "bad" : "ok", "ok");
        OK(!ir_code_check(&q.code) && q.code.n == VEC[v].n && !memcmp(q.code.timings, VEC[v].t, VEC[v].n * 4) && (int)q.code.modulation == VEC[v].modulation);
        // timings -> RMT words -> timings
        static uint32_t sym[4096];
        static int32_t back[IR_TIMINGS_MAX];
        ir_gen_t g;
        uint32_t h;
        int n = 0;
        memset(sym, 0, sizeof(sym));
        ir_gen_init(&g, &q.code);
        for (; ir_gen_half(&g, &h); n++) { OK((h & 0x7fff) > 0); sym[n / 2] |= h << (n & 1) * 16; }
        const int m = ir_symbols_to_timings(sym, n / 2 + 1, back, IR_TIMINGS_MAX);
        OK(m == (VEC[v].n | 1) - (VEC[v].n & 1 ? 0 : 2) || m == VEC[v].n); // a trailing space cannot be received
        OK(!memcmp(back, VEC[v].t, m * 4));
        ir_req_free(&q);
        free(js);
    }
}

static void t_generator(void)
{
    int32_t t[] = {100, -70000, 40000};
    const ir_code_t c = {t, 3, 0, 2};
    const int32_t want[] = {100, -32767, -32767, -4466, 32767, 7233, -32767, -7233, 100, -32767, -32767, -4466, 32767, 7233};
    ir_gen_t g;
    uint32_t h;
    int n = 0;
    ir_gen_init(&g, &c);
    for (; ir_gen_half(&g, &h); n++) OK(n < 14 && (int)(h & 0x7fff) * (h & 0x8000 ? 1 : -1) == want[n]);
    OK(n == 14);
    OK(ir_code_air_us(&c) == 2 * 110100 + 40000);
    const ir_code_t d = {t, 2, 0, 3}; // ends with a space: no extra pause
    int64_t sum = 0;
    ir_gen_init(&g, &d);
    while (ir_gen_half(&g, &h)) sum += h & 0x7fff;
    OK(sum == 3 * 70100 && ir_code_air_us(&d) == sum);
    // leading space and glitch splitting are normalised
    const uint32_t s[] = {500u | (0x8000u | 300) << 16, (0x8000u | 200) | 400u << 16, (0x8000u | 9)};
    int32_t o[8];
    OK(ir_symbols_to_timings(s, 3, o, 8) == 3 && o[0] == 500 && o[1] == -400 && o[2] == 9);
}

static const char *chk(const char *js)
{
    ir_req_t q;
    const char *e = ir_json_req(js, strlen(js), &q);
    if (!e) e = ir_code_check(&q.code);
    ir_req_free(&q);
    return e ? e : "ok";
}
static void t_bad_input(void)
{
    static const struct { const char *js, *want; } T[] = {
        {"{\"timings\":[1]}", "ok"}, {"{ \"timings\" : [ 9000 , -4500.0, 5.6e2 ] , \"x\":{\"a\":[1,{\"b\":\"}]\"}]},\"y\":null }", "ok"},
        {"{\"timings\":[]}", "badTimings"}, {"{\"timings\":[-1,2]}", "badTimings"}, {"{\"timings\":[1,2]}", "badTimings"},
        {"{\"timings\":[1,0,1]}", "badTimings"}, {"{\"timings\":[1.5]}", "badTimings"}, {"{\"timings\":[\"1\"]}", "badTimings"},
        {"{\"timings\":[1,]}", "badTimings"}, {"{\"timings\":[1", "badTimings"}, {"{\"timings\":[500001]}", "badTimings"},
        {"{\"timings\":[500000]}", "ok"}, {"{\"timings\":[99999999999]}", "badTimings"}, {"{\"timings\":5}", "badTimings"},
        {"{\"timings\":[1]", "badJson"}, {"{\"timings\":[1]}x", "badJson"}, {"[1]", "badJson"}, {"", "badJson"}, {"{", "badJson"}, {"{\"a", "badJson"},
        {"{\"a\":}", "badJson"}, {"{\"a\":[1,2}", "badJson"}, {"{\"modulation\":38000}", "badTimings"},
        {"{\"timings\":[1],\"modulation\":0}", "ok"}, {"{\"timings\":[1],\"modulation\":null}", "ok"}, {"{\"timings\":[1],\"modulation\":19999}", "badValue"},
        {"{\"timings\":[1],\"modulation\":60001}", "badValue"}, {"{\"timings\":[1],\"modulation\":-1}", "badValue"},
        {"{\"timings\":[1],\"times\":0}", "badValue"}, {"{\"timings\":[1],\"times\":11}", "badValue"}, {"{\"timings\":[1],\"times\":10}", "ok"},
        {"{\"timings\":[500000,-500000],\"times\":5}", "ok"}, {"{\"timings\":[500000,-500000],\"times\":6}", "tooLong"},
        {"{\"name\":\"\\ud83d\"}", "badJson"}, {"{\"name\":5,\"timings\":[1]}", "badName"},
    };
    for (size_t i = 0; i < sizeof(T) / sizeof(T[0]); i++)
        if (strcmp(chk(T[i].js), T[i].want)) { s_fail++; printf("FAIL %s: %s, want %s\n", T[i].js, chk(T[i].js), T[i].want); }
        else s_ok++;
    static int32_t t[1025];
    for (int i = 0; i < 1025; i++) t[i] = i & 1 ? -1000 : 1000;
    char *a = code_json(t, 1024, 38000, ""), *b = code_json(t, 1025, 38000, "");
    EQ(chk(a), "ok");
    EQ(chk(b), "tooLong");
    // every prefix and random damage: no crash (run with the address sanitizer)
    ir_req_t q;
    for (int i = 0; i < 300; i++) { char *p = strndup(a, i); ir_json_req(p, i, &q); ir_req_free(&q); free(p); }
    const char *seed = "{\"id\":3,\"name\":\"a\\u00e9\\n\",\"last\":true,\"timings\":[1,-2,3],\"q\":[{}],\"modulation\":38000,\"irDuty\":33}";
    srand(1);
    for (int i = 0; i < 200000; i++)
    {
        char *p = strdup(seed);
        const int l = strlen(p);
        for (int k = rand() % 4; k >= 0; k--) p[rand() % l] = "{}[]\",:\\u0-1e.\x01\xff"[rand() % 17];
        ir_settings_t s = IR_SETTINGS_DEFAULT;
        ir_json_req(p, l, &q);
        ir_req_free(&q);
        ir_json_settings(p, l, &s);
        free(p);
    }
    free(a);
    free(b);
}

static void t_names(void)
{
    char s[200];
#define NM(x) (strcpy(s, x), ir_name_clean(s))
    OK(NM("a") && NM("  TV power ") && !strcmp(s, "TV power"));
    OK(!NM("") && !NM("   ") && !NM("a\tb") && !NM("\xff") && !NM("\xc0\x80") && !NM("\xed\xa0\x80") && !NM("a\xc3"));
    OK(NM("12345678901234567890123456789012") && !NM("123456789012345678901234567890123"));
    OK(NM("ТелевизорТелевизорТелевизорТелев") && strlen(s) == 64); // 32 characters, 64 bytes
}

static void t_commands(void)
{
    fresh();
    ir_mqtt_on_connect();
    OK(s_subs == 2);
    EQ(mq("cmd/save", "{\"name\":\"TV power\",\"timings\":[9000,-4500,562],\"modulation\":36000,\"times\":2}"), "{\"event\":\"saved\",\"id\":1,\"name\":\"TV power\"}");
    EQ(mq("cmd/save", "{\"name\":\"TV power\",\"timings\":[1]}"), err("save", "nameUsed"));
    EQ(mq("cmd/save", "{\"name\":\"New preset\",\"timings\":[1]}"), err("save", "badName"));
    EQ(mq("cmd/save", "{\"name\":\"x\"}"), err("save", "badTimings"));
    EQ(mq("cmd/save", "{\"name\":\"x\",\"last\":true}"), err("save", "noLast"));
    EQ(mq("cmd/save", "{\"id\":9,\"timings\":[1]}"), err("save", "notFound"));
    EQ(mq("cmd/save", "{\"timings\":[1,-2,3]}"), "{\"event\":\"saved\",\"id\":2,\"name\":\"IR 2\"}");
    EQ(mq("cmd/save", "{\"id\":1,\"timings\":[8000,-4000,500]}"), "{\"event\":\"saved\",\"id\":1,\"name\":\"TV power\"}");
    EQ(mq("cmd/get", "{\"id\":1}"), "{\"event\":\"preset\",\"id\":1,\"name\":\"TV power\",\"timings\":[8000,-4000,500],\"modulation\":36000,\"times\":2}");
    EQ(mq("cmd/get", "{\"last\":true}"), err("get", "noLast"));
    const int r = s_renames;
    mq("cmd/save", "{\"id\":1,\"timings\":[8000,-4000,500]}");
    OK(s_renames == r); // identical: no write
    // run
    EQ(mq("cmd/run", "1"), "{\"event\":\"sending\",\"id\":1}");
    OK(s_air.n == 3 && s_air.times == 2 && s_air.modulation == 36000 && s_duty == 33 && st("\"state\":\"sending\""));
    EQ(mq("cmd/run", "{\"name\":\"IR 2\"}"), "{\"event\":\"sending\",\"id\":2}");
    ir_core_tx_done();
    EQ(s_event, "{\"event\":\"sent\",\"id\":1}");
    OK(s_air.timings[0] == 1);
    ir_core_tx_done();
    OK(st("\"state\":\"idle\"") && st("\"sent\":2"));
    EQ(mq("cmd/run", "PRESS"), err("run", "badJson"));
    EQ(mq("cmd/run", "7"), err("run", "notFound"));
    OK(st("\"state\":\"error\"") && st("\"err\":\"notFound\""));
    // send, queue of 4, blocked
    EQ(mq("send", "nonsense"), err("send", "badJson"));
    for (int i = 0; i < 5; i++) EQ(mq("send", "{\"timings\":[562],\"modulation\":38000,\"repeat_count\":3}"), "{\"event\":\"sending\"}");
    EQ(mq("send", "{\"timings\":[562]}"), err("send", "busy"));
    const int an = s_air_n;
    for (int i = 0; i < 5; i++) ir_core_tx_done();
    OK(s_air_n == an + 4 && s_air.times == 1);
    ir_core_tx_done(); // stray
    s_blocked = true;
    EQ(mq("send", "{\"timings\":[562]}"), err("send", "blocked"));
    s_blocked = false;
    s_drv_ok = false;
    mq("send", "{\"timings\":[562]}");
    OK(!st("sending"));
    s_drv_ok = true;
    // retained and foreign messages
    const int a = s_air_n;
    OK(ir_mqtt_on_data("XZG/ir/send", 11, "{\"timings\":[562]}", 17, true) && s_air_n == a);
    OK(!ir_mqtt_on_data("XZG/ir/status", 13, "{}", 2, false) && !ir_mqtt_on_data("XZG/zigbee/cmd/x", 16, "", 0, false) && !ir_mqtt_on_data("XZG/ir/cmd/", 11, "", 0, false));
    EQ(mq("cmd/nope", ""), err("nope", "unknownCmd"));
    EQ(mq("cmd/_next", "0"), err("_next", "unknownCmd"));
    EQ(mq("cmd/status", ""), err("status", "unknownCmd"));
    char *big = calloc(1, IR_JSON_MAX + 2);
    memset(big, ' ', IR_JSON_MAX + 1);
    EQ(mq("send", big), err("send", "tooLong"));
    free(big);
    ir_mqtt_reject("XZG/ir/cmd/save", 15, "tooLong");
    EQ(s_event, err("save", "tooLong"));
    // rename, select, delete
    EQ(mq("cmd/rename", "{\"id\":2,\"name\":\"TV power\"}"), err("rename", "nameUsed"));
    EQ(mq("cmd/rename", "{\"id\":2}"), err("rename", "badName"));
    EQ(mq("cmd/rename", "{\"id\":2,\"name\":\"Fan \\\"1\\\"\"}"), "{\"event\":\"renamed\",\"id\":2,\"name\":\"Fan \\\"1\\\"\"}");
    EQ(mq("cmd/delete", "PRESS"), err("delete", "notFound"));
    EQ(mq("cmd/select", "Fan \"1\""), "{\"event\":\"selected\",\"id\":2,\"name\":\"Fan \\\"1\\\"\"}");
    OK(st("\"name\":\"Fan \\\"1\\\"\""));
    EQ(mq("cmd/select", "gone"), err("select", "notFound"));
    EQ(mq("cmd/delete", "true"), "{\"event\":\"deleted\",\"id\":2}");
    OK(st("\"preset\":\"New preset\",\"name\":\"\"") && st("\"count\":1"));
    EQ(mq("cmd/delete", "PRESS"), err("delete", "notFound")); // a second press deletes nothing
    EQ(mq("cmd/select", "{\"id\":1}"), "{\"event\":\"selected\",\"id\":1,\"name\":\"TV power\"}");
    EQ(mq("cmd/select", "New preset"), "{\"event\":\"selected\",\"id\":0,\"name\":\"New preset\"}");
    EQ(mq("cmd/name", "{odd"), "{\"event\":\"name\",\"name\":\"{odd\"}");
    EQ(mq("cmd/name", ""), "{\"event\":\"name\",\"name\":\"\"}");
    // settings
    EQ(mq("cmd/settings", "{\"irDuty\":40,\"irRxPub\":false}"), "{\"event\":\"settings\",\"irDuty\":40,\"irIdle\":10,\"irJoin\":100,\"irMute\":50,\"irRxHz\":38000,\"irRxPub\":false}");
    OK(s_nsaved == 1 && s_saved.duty == 40);
    EQ(mq("cmd/settings", "{\"irIdle\":8,\"irDuty\":60}"), err("settings", "badValue"));
    ir_settings_t s;
    ir_core_settings(&s);
    OK(s.idle == 10 && s_nsaved == 1);
    // no transmitter / receiver
    boot(false, false);
    EQ(mq("cmd/run", "1"), "");
    ir_mqtt_on_connect();
    EQ(mq("cmd/run", "1"), err("run", "noTx"));
    EQ(mq("cmd/learn", ""), err("learn", "noRx"));
    EQ(mq("cmd/rename", "{\"id\":1,\"name\":\"still\"}"), "{\"event\":\"renamed\",\"id\":1,\"name\":\"still\"}");
}

static void t_receive(void)
{
    fresh();
    ir_mqtt_on_connect();
    s_nreceived = 0;
    for (int i = 0; i < 8; i++) { s_ms += 20; frame_at(NEC, 67, ir_now_us()); }
    OK(s_nreceived == 5 && st("\"received\":8") && st("\"last\":67")); // 5 per second
    char *w = code_json(NEC, 67, 38000, ON ? NEC_FIELDS : "");
    EQ(s_received, w);
    free(w);
    s_ms += 1500;
    frame_at((const int32_t[]){9000, -2250, 562}, 3, ir_now_us());
    OK(s_nreceived == 5 && st("\"received\":8")); // noise
    // own light
    mq("send", "{\"timings\":[9000,-4500,562]}");
    OK(!s_air_listen && ir_core_mute_ms() == UINT32_MAX); // off before the first pulse
    frame_at(NEC, 67, ir_now_us());
    mq("send", "{\"timings\":[9000,-4500,562]}"); // waits
    s_ms += 20;
    ir_core_tx_done();
    OK(!ir_core_listen() && ir_core_mute_ms() == UINT32_MAX); // not between two codes
    s_ms += 20;
    ir_core_tx_done();
    OK(ir_core_mute_ms() == 50 && st("\"listen\":true"));
    s_ms += 49;
    OK(!ir_core_listen() && ir_core_mute_ms() == 1);
    frame_at(NEC, 67, ir_now_us());
    OK(s_nreceived == 5);
    s_ms += 1;
    OK(ir_core_listen());
    frame_at(NEC, 67, ir_now_us());
    OK(s_nreceived == 6);
    // while learning: the part before the sending is dropped, a new code is learned
    mq("cmd/learn", "PRESS");
    frame_at(VEC[1].t, 67, ir_now_us());
    mq("send", "{\"timings\":[9000,-4500,562]}");
    OK(!s_air_listen);
    run(1000);
    ir_core_tx_done();
    OK(!ir_core_listen() && st("\"state\":\"learning\""));
    run(50);
    OK(ir_core_listen());
    run(1000);
    OK(s_nreceived == 6 && st("\"state\":\"learning\""));
    frame_at(NEC, 67, ir_now_us());
    run(700);
    OK(s_nreceived == 7 && st("\"last\":67"));
    s_nreceived = 6;
    s_ms += 1500;
    mq("cmd/settings", "{\"irMute\":0}"); // loopback test
    mq("send", "{\"timings\":[9000,-4500,562]}");
    OK(s_air_listen && !ir_core_mute_ms());
    frame_at(NEC, 67, ir_now_us() + 100);
    OK(s_nreceived == 7);
    ir_core_tx_done();
    mq("cmd/settings", "{\"irRxPub\":false}");
    frame_at(NEC, 67, ir_now_us());
    OK(s_nreceived == 7);
    learn_nec();
    OK(s_nreceived == 8);
    EQ(s_event, "{\"event\":\"learned\",\"n\":67}");
}

// irRxPub off (default): the receiver runs only while learning
static void t_listen(void)
{
    const ir_settings_t def = IR_SETTINGS_DEFAULT;
    const char *rx = "homeassistant/infrared/XZG-1A2B/ir_rx/config";
    OK(!def.rx_pub);
    s_cont = false;
    fresh();
    ir_mqtt_on_connect();
    run(4000);
    OK(!ir_core_listen() && live("homeassistant/") == 7 && !*ret(rx)); // also removes one left from before
    s_nreceived = 0;
    frame_at(NEC, 67, ir_now_us());
    ir_core_frame(NEC, 67, ir_now_us(), true);
    OK(s_nreceived == 0 && st("\"received\":0") && st("\"errors\":0") && st("\"last\":0"));
    // learned
    mq("cmd/learn", "PRESS");
    OK(ir_core_listen());
    frame_at(NEC, 67, ir_now_us());
    OK(ir_core_listen()); // more frames may follow
    run(700);
    OK(!ir_core_listen() && s_nreceived == 1 && st("\"learned\":true"));
    // timeout, stopped, too long
    mq("cmd/learn", "PRESS");
    run(29000);
    OK(ir_core_listen());
    run(1500);
    OK(!ir_core_listen());
    EQ(s_event, err("learn", "timeout"));
    mq("cmd/learn", "PRESS");
    mq("cmd/learn", "false");
    OK(!ir_core_listen());
    mq("cmd/learn", "PRESS");
    ir_core_frame(NEC, 67, ir_now_us(), true);
    OK(!ir_core_listen());
    // switched on and off
    mq("cmd/settings", "{\"irRxPub\":true}");
    run(1000);
    OK(ir_core_listen() && live(rx) == 1 && strstr(ret("XZG/ir/status"), "\"listen\":true"));
    frame_at(NEC, 67, ir_now_us());
    OK(s_nreceived == 2);
    learn_nec();
    OK(ir_core_listen());
    mq("cmd/settings", "{\"irRxPub\":false}");
    run(1000);
    OK(strstr(ret("XZG/ir/status"), "\"listen\":false") != NULL);
    OK(!ir_core_listen() && !live(rx) && live("homeassistant/") == 7 && !ir_pub_busy());
    // switched off while the broker is away, restart
    mq("cmd/settings", "{\"irRxPub\":true}");
    run(1000);
    OK(live(rx) == 1);
    boot(true, true);
    ir_mqtt_on_connect();
    run(4000);
    OK(!live(rx));
    // no receiver: the setting changes nothing
    mq("cmd/settings", "{\"irRxPub\":true}");
    s_cont = true;
    boot(true, false);
    OK(!ir_core_listen());
}

static void t_learn(void)
{
    fresh();
    ir_mqtt_on_connect();
    // air conditioner: 3 frames with pauses of 35 ms and 29.5 ms
    int64_t t0 = ir_now_us();
    const vec_t *a = &VEC[1];
    mq("cmd/learn", "true");
    OK(st("\"state\":\"learning\""));
    frame_at(a->t, 67, t0);
    const int64_t d = ir_timings_us(a->t, 67);
    s_ms += 200;
    frame_at(NEC, 67, t0 + d + 35000);
    const int64_t d2 = ir_timings_us(NEC, 67);
    s_ms += 200;
    frame_at(a->t, 67, t0 + d + 35000 + d2 + 29500);
    run(550);
    OK(st("learning"));
    run(100);
    EQ(s_event, "{\"event\":\"learned\",\"n\":203}");
    OK(st("\"state\":\"learned\""));
    mq("cmd/get", "{\"last\":true}");
    ir_req_t q;
    OK(!ir_json_req(s_event, strlen(s_event), &q) && q.code.n == 203 && q.code.timings[67] == -35000 && q.code.timings[135] == -29500 && !ir_code_check(&q.code));
    ir_req_free(&q);
    // held key: identical frames, at most 3
    t0 = ir_now_us();
    mq("cmd/learn", "");
    for (int i = 0; i < 6; i++) frame_at(NEC, 67, t0 + i * (d2 + 40000));
    OK(st("\"last\":67")); // the later ones are normal receptions again
    OK(st("\"learned\":true"));
    mq("cmd/save", "PRESS");
    OK(ir_store_id(1) && ir_store_id(1)->n == 203);
    // pause longer than irJoin; timeout; stop; too long
    mq("cmd/learn", "");
    t0 = ir_now_us();
    frame_at(NEC, 67, t0);
    frame_at(NEC, 67, t0 + d2 + 150000);
    EQ(s_event, "{\"event\":\"learned\",\"n\":67}");
    mq("cmd/learn", "");
    run(29900);
    OK(st("learning"));
    run(200);
    EQ(s_event, err("learn", "timeout"));
    mq("cmd/learn", "");
    EQ(mq("cmd/learn", "false"), "{\"event\":\"learnStopped\"}");
    OK(st("\"state\":\"idle\""));
    mq("cmd/learn", "");
    ir_core_frame(NEC, 67, ir_now_us(), true);
    EQ(s_event, err("learn", "tooLong"));
}

static void t_save_button(void)
{
    fresh();
    ir_mqtt_on_connect();
    EQ(mq("cmd/save", "PRESS"), err("save", "noLast"));
    frame_at(NEC, 67, ir_now_us()); // a stray press is not a learned code
    EQ(mq("cmd/save", "PRESS"), err("save", "noLast"));
    mq("cmd/name", "TV power");
    learn_nec();
    EQ(mq("cmd/save", "PRESS"), "{\"event\":\"saved\",\"id\":1,\"name\":\"TV power\"}");
    OK(st("\"preset\":\"TV power\",\"name\":\"TV power\"") && st("\"state\":\"idle\""));
    // rename without a new code; the carrier stays when learned again
    mq("cmd/name", "TV on");
    EQ(mq("cmd/save", "true"), "{\"event\":\"saved\",\"id\":1,\"name\":\"TV on\"}");
    learn(ODD, ODD_N);
    mq("cmd/save", "PRESS");
    mq("cmd/save", "{\"id\":1,\"modulation\":36000}");
    learn(ODD, ODD_N);
    mq("cmd/save", "PRESS");
    OK(ir_store_id(1)->modulation == 36000 && ir_store_id(1)->n == ODD_N && ir_store_count() == 1);
    // new preset without a name
    mq("cmd/select", "New preset");
    EQ(mq("cmd/save", "PRESS"), err("save", "noLast"));
    learn_nec();
    EQ(mq("cmd/save", "PRESS"), "{\"event\":\"saved\",\"id\":2,\"name\":\"IR 2\"}");
    // used name: the learned code is not lost
    mq("cmd/select", "New preset");
    learn_nec();
    mq("cmd/name", "TV on");
    EQ(mq("cmd/save", "PRESS"), err("save", "nameUsed"));
    mq("cmd/name", "Third");
    EQ(mq("cmd/save", "PRESS"), "{\"event\":\"saved\",\"id\":3,\"name\":\"Third\"}");
}

static void jitter(int32_t *out, const int32_t *t, int n, int pct)
{
    for (int i = 0; i < n; i++) out[i] = t[i] + t[i] / 100 * (rand() % (2 * pct + 1) - pct);
}
static bool matched(const char *want) // the last received code; "" = no preset
{
    const char *p = strstr(s_received, ",\"preset\":");
    EQ(s_received, s_cb);
    if (strcmp(p ? p : "", want)) printf("matched: %s\n", p ? p : "no");
    return !strcmp(p ? p : "", want);
}
static void press(const int32_t *t, int n) { run(1000); frame_at(t, n, ir_now_us()); }

// raw presets, both builds: tolerance, no wrong preset, more presets of the same length than file reads
static void t_match(void)
{
    int32_t t[10][ODD_N], j[ODD_N], three[3 * ODD_N + 2];
    fresh();
    ir_mqtt_on_connect();
    for (int k = 0; k < 10; k++)
    {
        char more[40];
        memcpy(t[k], ODD, sizeof(ODD));
        t[k][3 + 2 * k] = t[k][3 + 2 * k] == -1900 ? -700 : -1900; // one space differs
        snprintf(more, sizeof(more), ",\"name\":\"k%d\"", k);
        char *js = code_json(t[k], ODD_N, 38000, more);
        mq("cmd/save", js);
        free(js);
    }
    OK(ir_store_count() == 10);
    for (int i = 0; i < 200; i++)
    {
        char want[40];
        const int k = i % 10;
        jitter(j, t[k], ODD_N, 9);
        press(j, ODD_N);
        snprintf(want, sizeof(want), ",\"preset\":%d,\"name\":\"k%d\"}", k + 1, k);
        OK(matched(want));
    }
    press(ODD, ODD_N); // like all of them, but none
    OK(matched(""));
    press(ODD, ODD_N - 2);
    OK(matched(""));
    // a held key was learned: three frames; the fields are also in the "last" answer, the new name too
    for (int i = 0; i < 3; i++) { memcpy(three + i * (ODD_N + 1), ODD, sizeof(ODD)); if (i) three[i * (ODD_N + 1) - 1] = -40000; }
    char *js = code_json(three, 3 * ODD_N + 2, 38000, ",\"name\":\"held\"");
    mq("cmd/save", js);
    free(js);
    press(ODD, ODD_N);
    OK(matched(",\"preset\":11,\"name\":\"held\"}"));
    mq("cmd/rename", "{\"id\":11,\"name\":\"Held \\\"x\\\"\"}");
    OK(strstr(mq("cmd/get", "{\"last\":true}"), ",\"preset\":11,\"name\":\"Held \\\"x\\\"\"}") != NULL);
    mq("cmd/delete", "11");
    OK(!strstr(mq("cmd/get", "{\"last\":true}"), "preset\":"));
    // the callback gets every code: above the rate limit and without a broker
    s_ncb = s_nreceived = 0;
    run(1000);
    for (int i = 0; i < 8; i++) { s_ms += 20; frame_at(t[0], ODD_N, ir_now_us()); }
    OK(s_nreceived == 5 && s_ncb == 8);
    s_online = false;
    press(t[0], ODD_N);
    OK(s_nreceived == 5 && s_ncb == 9 && strstr(s_cb, "\"name\":\"k0\"}"));
    s_online = true;
    // listening only while learning: no match
    mq("cmd/settings", "{\"irRxPub\":false}");
    learn(t[0], ODD_N);
    OK(s_ncb == 10 && matched(""));
}

#if ON
static void t_protocols(void)
{
    static const struct { const char *js, *want; } T[] = {
        {"{\"protocol\":\"NEC\",\"address\":4,\"command\":8}", "ok"}, {"{\"command\":8,\"times\":2,\"address\":4,\"modulation\":36000,\"protocol\":\"NEC\"}", "ok"},
        {"{\"protocol\":\"nope\",\"address\":4,\"command\":8}", "badCode"}, {"{\"protocol\":5,\"address\":4,\"command\":8}", "badCode"},
        {"{\"protocol\":\"NEC\",\"address\":4}", "badCode"}, {"{\"protocol\":\"NEC\"}", "badCode"}, {"{\"protocol\":\"NEC\",\"data\":\"00\"}", "badCode"},
        {"{\"protocol\":\"NEC\",\"address\":4,\"command\":99999}", "badCode"}, {"{\"protocol\":\"NEC\",\"address\":4,\"command\":4294967304}", "badCode"},
        {"{\"protocol\":\"NEC\",\"address\":-4,\"command\":8}", "badCode"}, {"{\"protocol\":\"NEC\",\"address\":4,\"command\":8,\"times\":11}", "badValue"},
        {"{\"protocol\":\"DaikinAc\",\"address\":4,\"command\":8}", "badCode"}, {"{\"protocol\":\"DaikinAc\",\"data\":\"123\"}", "badCode"},
        {"{\"protocol\":\"DaikinAc\",\"data\":\"1x\"}", "badCode"}, {"{\"protocol\":\"DaikinAc\",\"data\":\"\"}", "badCode"}, {"{\"protocol\":\"DaikinAc\",\"data\":5}", "badCode"},
    };
    for (size_t i = 0; i < sizeof(T) / sizeof(T[0]); i++)
        if (strcmp(chk(T[i].js), T[i].want)) { s_fail++; printf("FAIL %s: %s, want %s\n", T[i].js, chk(T[i].js), T[i].want); }
        else s_ok++;
    char hx[200] = "{\"protocol\":\"DaikinAc\",\"data\":\"";
    char *end = hx + strlen(hx);
    memset(end, '0', 130);
    strcpy(end + 130, "\"}"); // 65 bytes
    EQ(chk(hx), "badCode");
    ir_req_t q;
    const char *seed = "{\"protocol\":\"NEC\",\"address\":4,\"command\":8,\"data\":\"00ffAA\",\"raw\":true,\"times\":2}";
    for (int i = 0; i < 100000; i++)
    {
        char *p = strdup(seed);
        const int l = strlen(p);
        for (int k = rand() % 3; k >= 0; k--) p[rand() % l] = "{}[]\",:\\u0-1e.\x01\xff"[rand() % 17];
        ir_json_req(p, l, &q);
        ir_req_free(&q);
        free(p);
    }
    // fields -> timings
    fresh();
    ir_mqtt_on_connect();
    EQ(mq("send", T[0].js), "{\"event\":\"sending\"}");
    OK(s_air.n >= 67 && s_air.modulation == 38000 && s_air.times == 1 && ir_frames_equal(s_air.timings, 67, NEC, 67));
    const int n = s_air.n;
    ir_core_tx_done();
    EQ(mq("send", T[2].js), err("send", "badCode"));
    mq("send", "{\"protocol\":\"Sony\",\"address\":1,\"command\":21}");
    OK(s_air.times == 3 && s_air.modulation == 40000);
    ir_core_tx_done();
    mq("send", "{\"protocol\":\"Sony\",\"address\":1,\"command\":21,\"times\":1}");
    OK(s_air.times == 1);
    ir_core_tx_done();
    mq("send", "{\"protocol\":\"Sony15\",\"address\":1,\"command\":21}");
    OK(s_air.times == 3);
    ir_core_tx_done();
    // a received code as it is (HOMEd sends it back): its timings; for a preset it has to be one of the two
    press(NEC, 67);
    char *rx = strdup(s_received);
    golden("received.json", rx);
    EQ(mq("send", rx), "{\"event\":\"sending\"}");
    OK(s_air.n == 67 && !memcmp(s_air.timings, NEC, 67 * 4));
    ir_core_tx_done();
    run(100);
    EQ(mq("cmd/save", rx), err("save", "badCode"));
    free(rx);
    // presets: protocol form by default, raw on request
    char w[200], p[128];
#define STORED "\"modulation\":38000" NEC_FIELDS ",\"times\":"
    EQ(mq("cmd/save", "{\"name\":\"TV\",\"last\":true}"), "{\"event\":\"saved\",\"id\":1,\"name\":\"TV\"}");
    EQ(mq("cmd/get", "1"), "{\"event\":\"preset\",\"id\":1,\"name\":\"TV\"," STORED "1}");
    OK(strstr(mq("cmd/get", "{\"last\":true}"), NEC_FIELDS ",\"preset\":1,\"name\":\"TV\"}") != NULL); // known at once
    press(NEC, 67);
    OK(matched(",\"preset\":1,\"name\":\"TV\"}"));
    mq("cmd/save", "{\"id\":1,\"last\":true,\"raw\":true}");
    OK(ir_store_id(1)->proto == 0 && ir_store_id(1)->n == 67 && !strstr(mq("cmd/get", "1"), "protocol"));
    press(NEC, 67);
    OK(matched(",\"preset\":1,\"name\":\"TV\"}")); // a raw preset of a known protocol too
    mq("cmd/save", "{\"id\":1,\"modulation\":36000}");
    mq("cmd/save", "{\"id\":1,\"protocol\":\"NEC\",\"address\":4,\"command\":8,\"times\":2,\"modulation\":36000}");
    EQ(mq("cmd/get", "1"), "{\"event\":\"preset\",\"id\":1,\"name\":\"TV\"," STORED "2}"); // carrier of the protocol
    learn_nec();
    OK(strstr(s_received, NEC_FIELDS) != NULL);
    mq("cmd/select", "TV");
    mq("cmd/save", "PRESS"); // learned again: repeats stay
    EQ(mq("cmd/get", "1"), "{\"event\":\"preset\",\"id\":1,\"name\":\"TV\"," STORED "2}");
    learn(ODD, ODD_N);
    mq("cmd/save", "PRESS"); // another type: nothing of the old one stays
    OK(ir_store_id(1)->proto == 0 && ir_store_id(1)->n == ODD_N && ir_store_id(1)->times == 1 && ir_store_id(1)->modulation == 38000);
    learn_nec();
    mq("cmd/save", "PRESS");
    mq("cmd/save", "{\"name\":\"AC\",\"protocol\":\"NEC\",\"address\":4,\"command\":9}");
    boot(true, true); // from the files
    ir_mqtt_on_connect();
    run(1000);
    snprintf(w, sizeof(w), "[{\"id\":1,\"name\":\"TV\",\"n\":%d," STORED "1},{\"id\":2,\"name\":\"AC\",\"n\":%d,", n, n);
    OK(!strncmp(ret("XZG/ir/presets"), w, strlen(w)));
    mq("cmd/run", "{\"name\":\"TV\"}");
    OK(s_air.n == n && ir_frames_equal(s_air.timings, 67, NEC, 67));
    ir_core_tx_done();
    for (int i = 0; i < 50; i++)
    {
        int32_t j[67];
        jitter(j, NEC, 67, 9);
        press(j, 67);
        OK(matched(",\"preset\":1,\"name\":\"TV\"}"));
    }
    // held key: repeat frames with the fields of the code, not the last code, not the whole rate
    const int32_t rep[] = {9000, -2250, 562};
    run(1000);
    s_ncb = s_nreceived = 0;
    press(NEC, 67);
    for (int i = 0; i < 6; i++) { s_ms += 108; frame_at(rep, 3, ir_now_us()); }
    OK(s_ncb == 7 && s_nreceived == 3 && st("\"last\":67"));
    EQ(s_cb, "{\"timings\":[9000,-2250,562],\"modulation\":38000" NEC_FIELDS ",\"repeat\":true,\"preset\":1,\"name\":\"TV\"}");
    s_ms += 300;
    frame_at(rep, 3, ir_now_us()); // of which key?
    frame_at(ODD, ODD_N, ir_now_us());
    frame_at(rep, 3, ir_now_us());
    OK(s_ncb == 8 && matched(""));
    // unknown protocol, of a newer version: skipped, its id stays used
    EQ(mq("cmd/save", "{\"id\":2,\"protocol\":\"DaikinAc\",\"data\":\"zz\"}"), err("save", "badCode"));
    snprintf(p, sizeof(p), "%s/2.json", s_root_);
    FILE *f = fopen(p, "w"); fputs("{\"id\":2,\"name\":\"AC\",\"protocol\":\"Future\",\"address\":1,\"command\":1}", f); fclose(f);
    boot(true, true);
    OK(ir_store_count() == 1 && ir_store_next_id() == 3);
    // public API: protocol only
    ir_proto_t pr = {.id = ir_proto_find("NEC", 3), .address = 4, .command = 8};
    ir_code_t c = {0};
    OK(ir_code_copy(&c, &(ir_code_t){.proto = &pr}) && !c.timings && !ir_code_encode(&c) && c.n == n && c.times == 1 && !ir_code_check(&c));
    OK(!ir_core_send(&c) && !c.timings && !c.proto);
    ir_core_tx_done();
    pr.id = 0;
    OK(ir_code_copy(&c, &(ir_code_t){.proto = &pr}) && !strcmp(ir_code_encode(&c), "badCode"));
    ir_code_free(&c);
}
#else
static void t_protocols(void) // built without: raw works, protocol codes are refused, protocol presets are listed
{
    char p[128];
    fresh();
    EQ(chk("{\"protocol\":\"NEC\",\"address\":4,\"command\":8}"), "noProtocols");
    EQ(chk("{\"protocol\":[1]}"), "noProtocols");
    EQ(chk("{\"protocol\":\"NEC\",\"address\":4,\"command\":8,\"timings\":[9]}"), "ok");
    int id = 0;
    OK(!ir_store_put(&id, "TV", &(ir_code_t){(int32_t *)NEC, 67, 38000, 1}));
    snprintf(p, sizeof(p), "%s/1.json", s_root_);
    FILE *f = fopen(p, "w"); fputs("{\"id\":1,\"name\":\"TV\",\"modulation\":38000,\"protocol\":\"NEC\",\"address\":4,\"command\":8,\"times\":2}", f); fclose(f);
    boot(true, true);
    ir_mqtt_on_connect();
    run(1000);
    EQ(ret("XZG/ir/presets"), "[{\"id\":1,\"name\":\"TV\",\"n\":0,\"modulation\":0,\"times\":1}]");
    EQ(mq("send", "{\"protocol\":\"NEC\",\"address\":4,\"command\":8}"), err("send", "noProtocols"));
    EQ(mq("cmd/run", "1"), err("run", "noProtocols"));
    EQ(mq("cmd/get", "1"), err("get", "noProtocols"));
    EQ(mq("cmd/rename", "{\"id\":1,\"name\":\"x\"}"), err("rename", "noProtocols"));
    press(NEC, 67);
    golden("received_raw.json", s_received);
    EQ(mq("cmd/save", "{\"id\":1,\"last\":true}"), "{\"event\":\"saved\",\"id\":1,\"name\":\"TV\"}");
    OK(ir_store_id(1)->modulation == 38000 && ir_store_id(1)->n == 67);
    press(NEC, 67);
    OK(matched(",\"preset\":1,\"name\":\"TV\"}"));
    EQ(mq("cmd/delete", "1"), "{\"event\":\"deleted\",\"id\":1}");
}
#endif

static void t_store(void)
{
    char p[128];
    fresh();
    int id = 0;
    const ir_code_t nec = {(int32_t *)NEC, 67, 38000, 1};
    ir_code_t c = {0};
    // power cut at every step of create, change and delete: old or new state, never a broken one, ids not used twice
    for (int op = 0; op < 3; op++)
        for (int cut = 1;; cut++)
        {
            fresh();
            id = 0;
            OK(!ir_store_put(&id, "keep", &nec));
            const int keep = id;
            fflush(NULL);
            const pid_t pid = fork();
            if (!pid)
            {
                s_cut = cut;
                int n = op ? keep : 0;
                const char *e = op == 2 ? ir_store_remove(keep) : ir_store_put(&n, "new", &(ir_code_t){(int32_t *)VEC[8].t, VEC[8].n, 38000, 1});
                _exit(e ? 1 : 0);
            }
            int ws;
            waitpid(pid, &ws, 0);
            boot(true, true);
            const ir_preset_t *k = ir_store_id(keep), *nw = ir_store_name("new");
            if (op == 0) OK(k && !strcmp(k->name, "keep") && ir_store_count() == 1 + (nw != NULL) && ir_store_next_id() > (nw ? nw->id : keep));
            if (op == 1) OK(k && ir_store_count() == 1 && (nw ? k->n == VEC[8].n : k->n == 67));
            if (op == 2) OK(ir_store_count() == (k != NULL) && ir_store_next_id() == keep + 1);
            for (int i = 0; i < ir_store_count(); i++) OK(!ir_store_load(ir_store_at(i)->id, &c) && c.n == ir_store_at(i)->n);
            DIR *d = opendir(s_root_);
            struct dirent *e;
            while (d && (e = readdir(d))) OK(!strstr(e->d_name, ".tmp"));
            if (d) closedir(d);
            if (WEXITSTATUS(ws) == 0) { OK(op == 2 ? !k : nw != NULL); OK(cut > 3); break; }
            OK(WEXITSTATUS(ws) == 7);
        }
    ir_code_free(&c);
    // index lost: rebuilt; damaged preset: skipped, its id is not used again
    fresh();
    for (int i = 0; i < 4; i++) { char nm[8]; snprintf(nm, 8, "p%d", i); id = 0; ir_store_put(&id, nm, &nec); }
    snprintf(p, sizeof(p), "%s/index.json", s_root_);
    unlink(p);
    snprintf(p, sizeof(p), "%s/4.json", s_root_);
    FILE *f = fopen(p, "w"); fputs("{\"id\":4,\"na", f); fclose(f);
    boot(true, true);
    OK(ir_store_count() == 3 && ir_store_next_id() == 5 && ir_store_disc() == 3);
    // limits
    fresh();
    ir_mqtt_on_connect();
    for (int i = 0; i < 24; i++) { id = 0; char nm[8]; snprintf(nm, 8, "n%d", i); OK(!ir_store_put(&id, nm, &nec)); }
    EQ(mq("cmd/save", "{\"timings\":[1]}"), err("save", "noSpace"));
    OK(ir_store_bytes() == 24 * 512);
    const ir_code_t big = {(int32_t *)VEC[8].t, VEC[8].n, 38000, 1}; // 8 KB on flash
    int fit = 0;
    for (int i = 1; i <= 24; i++) { id = i; char nm[8]; snprintf(nm, 8, "n%d", i - 1); fit += !ir_store_put(&id, nm, &big); }
    OK(fit == 4 && ir_store_bytes() <= 48 * 1024); // 4 x 8 KB + 20 x 512 B; a fifth would be 50.5 KB
    fresh();
    ir_mqtt_on_connect();
    s_fsfree = 32768 + 511;
    EQ(mq("cmd/save", "{\"timings\":[1]}"), err("save", "noSpace"));
    s_fsfree = 1 << 20;
    s_enospc = 1;
    EQ(mq("cmd/save", "{\"timings\":[1]}"), err("save", "noSpace"));
    s_enospc = 0;
    OK(ir_store_count() == 0);
    // no filesystem: receiving and sending still work
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", s_dir);
    if (system(cmd)) abort();
    boot(true, true);
    ir_mqtt_on_connect();
    frame_at(NEC, 67, ir_now_us());
    EQ(mq("cmd/save", "{\"last\":true}"), err("save", "noStorage"));
    OK(st("\"storage\":false"));
    EQ(mq("send", "{\"timings\":[1]}"), "{\"event\":\"sending\"}");
}

#define HA "homeassistant/"
static void t_discovery(void)
{
    char t[96];
    fresh();
    OK(live("") == 0);
    ir_mqtt_on_connect();
    mq("cmd/save", "{\"name\":\"TV power\",\"timings\":[9000,-4500,562]}");
    mq("cmd/save", "{\"name\":\"Fan \\\"1\\\"\",\"timings\":[9000,-4500,562]}");
    const int before = s_pubs;
    run(1000);
    OK(s_pubs - before <= 5 + 4); // 5 configs per second + status / list
    run(4000);
    static const char *const f[] = {"infrared/ir_tx", "infrared/ir_rx", "select/ir_preset", "text/ir_name", "button/ir_learn", "button/ir_save",
                                    "button/ir_delete", "sensor/ir_state", "button/ir_p1", "button/ir_p2"};
    for (int i = 0; i < 10; i++)
    {
        char comp[16], g[40];
        const char *s = strchr(f[i], '/');
        snprintf(comp, sizeof(comp), "%.*s", (int)(s - f[i]), f[i]);
        snprintf(t, sizeof(t), HA "%s/XZG-1A2B/%s/config", comp, s + 1);
        snprintf(g, sizeof(g), "ha_%s.json", s + 1);
        golden(g, ret(t));
    }
    golden("homed.json", ret("homed/custom/ir_xzg-1a2b"));
    golden("status.json", ret("XZG/ir/status")); // without the lists of protocols
    golden("presets.json", ret("XZG/ir/presets"));
    OK(live(HA) == 10 && ir_store_disc() == 3);
    // delete while the broker is away, restart, connect: no dead entity
    s_online = false;
    mq("cmd/delete", "1");
    run(3000);
    boot(true, true);
    OK(ir_store_clear_id() == 1);
    s_online = true;
    ir_mqtt_on_connect();
    run(5000);
    EQ(ret(HA "button/XZG-1A2B/ir_p1/config"), "");
    OK(ir_store_clear_id() == 0 && live(HA) == 9 && !strstr(ret("homed/custom/ir_xzg-1a2b"), "TV power") && !strstr(ret(HA "select/XZG-1A2B/ir_preset/config"), "TV power"));
    // birth message after a wiped broker
    broker_wipe();
    ir_mqtt_on_ha_birth();
    run(3000);
    OK(live(HA) == 9);
    // the new option is announced before the status that uses it
    mq("cmd/save", "{\"name\":\"Zed\",\"timings\":[1]}");
    mq("cmd/select", "Zed");
    s_online = false;
    run(100);
    s_online = true;
    for (int i = 0; i < 60; i++)
    {
        run(50);
        const char *s = ret("XZG/ir/status"), *o = ret(HA "select/XZG-1A2B/ir_preset/config");
        if (s && strstr(s, "\"preset\":\"Zed\"")) OK(o && strstr(o, "\"Zed\""));
    }
    OK(strstr(ret("XZG/ir/status"), "\"preset\":\"Zed\"") != NULL);
    // other prefix, then switched off
    s_hap = "ha2";
    run(8000);
    OK(live(HA) == 0 && live("ha2/") == 10);
    s_ha = s_homed = false;
    run(4000);
    OK(live("ha2/") == 0 && live("homed/") == 0 && ir_store_disc() == 0);
    s_ha = s_homed = true;
    run(4000);
    OK(live("ha2/") == 10 && live("homed/") == 1);
    // receiver removed, then both pins
    s_hap = "homeassistant";
    broker_wipe();
    boot(true, true); ir_mqtt_on_connect(); run(4000);
    boot(true, false); ir_mqtt_on_connect(); run(4000);
    OK(live(HA) == 7 && !*ret(HA "infrared/XZG-1A2B/ir_rx/config") && !strstr(ret("homed/custom/ir_xzg-1a2b"), "learn"));
    boot(false, false); ir_mqtt_on_connect(); run(4000);
    OK(live(HA) == 0 && live("homed/") == 0 && ir_store_disc() == 0 && !ir_pub_busy());
    // never used: nothing is published and no directory is made
    fresh();
    boot(false, false);
    const int n = s_pubs;
    ir_mqtt_on_connect();
    run(3000);
    struct stat sb;
    OK(s_pubs == n && !ir_pub_busy() && stat(s_root_, &sb) != 0);
}

// ---- HTTP ----
static httpd_uri_t s_get, s_post;
static const char *s_body;
static size_t s_pos;
static char s_resp[65536], s_stat[64];
esp_err_t httpd_register_uri_handler(httpd_handle_t s, const httpd_uri_t *u) { *(u->method == HTTP_GET ? &s_get : &s_post) = *u; return 0; }
esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *t) { return 0; }
esp_err_t httpd_resp_set_hdr(httpd_req_t *r, const char *k, const char *v) { return 0; }
esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *s) { snprintf(s_stat, sizeof(s_stat), "%s", s); return 0; }
esp_err_t httpd_resp_sendstr_chunk(httpd_req_t *r, const char *s) { if (s) strcat(s_resp, s); return 0; }
esp_err_t httpd_resp_sendstr(httpd_req_t *r, const char *s) { strcat(s_resp, s); return 0; }
int httpd_req_recv(httpd_req_t *r, char *b, size_t n)
{
    if (n > 100) n = 100; // arrives in pieces
    memcpy(b, s_body + s_pos, n);
    s_pos += n;
    return (int)n;
}
esp_err_t httpd_req_get_url_query_str(httpd_req_t *r, char *b, size_t n)
{
    const char *q = strchr(r->uri, '?');
    if (!q || strlen(q + 1) >= n) return ESP_FAIL;
    strcpy(b, q + 1);
    return 0;
}
esp_err_t httpd_query_key_value(const char *q, const char *k, char *v, size_t n)
{
    const char *p = strstr(q, k);
    if (!p || p[strlen(k)] != '=') return ESP_FAIL;
    p += strlen(k) + 1;
    const size_t l = strcspn(p, "&");
    if (l >= n) return ESP_FAIL;
    memcpy(v, p, l);
    v[l] = 0;
    return 0;
}
static const char *http(const char *uri, const char *body)
{
    httpd_req_t r = {uri, body ? strlen(body) : 0};
    s_body = body;
    s_pos = 0;
    s_resp[0] = 0;
    strcpy(s_stat, "200 OK");
    OK((body ? s_post : s_get).handler(&r) == 0);
    return s_resp;
}
static void t_http(void)
{
    static const char *const SEQ[][2] = {
        {"save", "{\"name\":\"A\",\"timings\":[9000,-4500,562]}"}, {"save", "{\"name\":\"A\",\"timings\":[9]}"}, {"save", "PRESS"}, {"rename", "{\"id\":1,\"name\":\"B\"}"},
        {"select", "B"}, {"name", "C"}, {"save", "x"}, {"get", "1"}, {"run", "1"}, {"send", "{\"timings\":[5]}"}, {"send", "{}"}, {"settings", "{\"irIdle\":12}"},
        {"learn", ""}, {"learn", "false"}, {"nope", ""}, {"delete", "{\"id\":1}"}, {"delete", "{\"id\":1}"}};
    char *res[2][20] = {0}, uri[40];
    ir_http_register(NULL, NULL);
    for (int way = 0; way < 2; way++)
    {
        fresh();
        ir_mqtt_on_connect();
        for (size_t i = 0; i < sizeof(SEQ) / sizeof(SEQ[0]); i++)
        {
            snprintf(uri, sizeof(uri), way ? "/api/ir/%s" : !strcmp(SEQ[i][0], "send") ? "%s" : "cmd/%s", SEQ[i][0]);
            res[way][i] = strdup(way ? http(uri, SEQ[i][1]) : mq(uri, SEQ[i][1]));
            if (way && strcmp(SEQ[i][0], "get")) EQ(s_event, res[1][i]); // MQTT sees what HTTP did
        }
    }
    for (size_t i = 0; i < sizeof(SEQ) / sizeof(SEQ[0]); i++) { EQ(res[1][i], res[0][i]); free(res[0][i]); free(res[1][i]); }
    // status codes, reads, export and import
    EQ(s_stat, "404 Not Found");
    for (size_t v = 0; v < 9; v++)
    {
        char m[40];
        snprintf(m, sizeof(m), ",\"name\":\"%s\"", VEC[v].name);
        char *js = code_json(VEC[v].t, VEC[v].n, VEC[v].modulation, m);
        http("/api/ir/save", js);
        EQ(s_stat, "200 OK");
        free(js);
    }
    http("/api/ir/save", "{\"name\":\"NECCommand\",\"timings\":[9]}");
    EQ(s_stat, "409 Conflict");
    char *big = malloc(IR_JSON_MAX + 2);
    memset(big, 'x', IR_JSON_MAX + 1);
    big[IR_JSON_MAX + 1] = 0;
    http("/api/ir/send", big);
    EQ(s_stat, "413 Payload Too Large");
    free(big);
    OK(!strncmp(http("/api/ir/settings", NULL), "{\"irDuty\":33,", 13));
    OK(!strncmp(http("/api/ir/preset?id=2", NULL), "{\"event\":\"preset\",\"id\":2,", 25));
    http("/api/ir/preset?last=1", NULL);
    EQ(s_stat, "404 Not Found");
    http("/api/ir/_next", "0");
    EQ(s_stat, "404 Not Found");
    EQ(strstr(http("/api/ir/status", NULL), "\"count\":9") ? "yes" : "no", "yes");
    ir_out_t names = {0}; // every protocol of the codec in one of the two lists
    ir_core_status(&names, false);
    names.p[--names.n] = 0;
    for (int data = 0; data < 2; data++)
    {
        bool first = true;
        ir_out_raw(&names, data ? "],\"dataProtocols\":[" : ",\"protocols\":[");
        for (int i = 1; ir_proto_name(i); i++)
            if (ir_proto_has_data(i) == data) { ir_out_fmt(&names, "%s\"%s\"", first ? "" : ",", ir_proto_name(i)); first = false; }
    }
    ir_out_raw(&names, "]}");
    EQ(http("/api/ir/status", NULL), names.p);
    OK((strstr(names.p, "[]") == NULL) == ON);
    ir_out_free(&names);
    char *ex = strdup(http("/api/ir/export", NULL));
    FILE *f = fopen("build/export.json", "w"); // checked with a real JSON parser in run.sh
    fputs(ex, f);
    fclose(f);
    fresh();
    int n = 0;
    for (char *p = strchr(ex, '[') + 1; *p == '{' || (*p == ',' && p[1] == '\n'); n++)
    {
        if (*p == ',') p += 2;
        char *e = strchr(p, '}'), keep = e[1];
        e[1] = 0;
        char *s = strstr(p, "\"name\"") - 1; // drop the id
        *s = '{';
        http("/api/ir/save", s);
        EQ(s_stat, "200 OK");
        e[1] = keep;
        p = e + 1;
    }
    OK(n == 9 && ir_store_count() == 9 && ir_store_name("HitachiAc424Command")->n == 852);
    free(ex);
}

int main(void)
{
    snprintf(s_dir, sizeof(s_dir), "build/persist");
    snprintf(s_root_, sizeof(s_root_), "%s/ir", s_dir);
    s_event = strdup("");
    t_vectors(); t_generator(); t_bad_input(); t_names(); t_commands(); t_receive();
    t_listen(); t_learn(); t_save_button(); t_match(); t_protocols(); t_store(); t_discovery(); t_http();
    printf("%d checks, %d failed\n", s_ok + s_fail, s_fail);
    return s_fail != 0;
}
