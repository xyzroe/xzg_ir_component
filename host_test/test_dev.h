// Part of test_ir.c: virtual devices, their commands and files
static void t_devices(void)
{
    static const char *const D[] = {DEV_REMOTE, DEV_AC, DEV_FAN};
    static const int KEYS[] = {3, 4, 5};
    fresh();
    for (int i = 0; i < 3; i++)
    {
        int id = 0;
        ir_dev_full_t d = {0};
        OK(!ir_dev_save(D[i], strlen(D[i]), &id) && ir_dev_id(id) && ir_dev_id(id)->kind == i && ir_dev_count() == i + 1);
        OK(!ir_dev_load(id, &d) && d.kind == i && d.nkeys == KEYS[i] && d.keys[0].preset);
        if (i == IR_DEV_AC) OK(d.caps.modes == (1 << IR_AC_OFF | 1 << IR_AC_COOL | 1 << IR_AC_HEAT) && d.caps.fans == (1 << IR_FAN_AUTO | 1 << IR_FAN_LOW) &&
                               !d.caps.swings && d.caps.tmin == 22 && d.caps.tmax == 26 && !d.caps.half);
        if (i == IR_DEV_FAN) OK(d.speeds == 3 && ir_dev_key(&d, "osc"));
        ir_dev_free(&d);
    }
    ir_out_t o = {0};
    ir_dev_list(&o, false);
    EQ(o.p, DEV_LIST);
    ir_out_free(&o);
    ir_dev_state(&o, ir_dev_at(1));
    EQ(o.p, DEV_AC_STATE);
    ir_out_free(&o);
    ir_dev_state(&o, ir_dev_at(2));
    EQ(o.p, DEV_FAN_STATE);
    ir_out_free(&o);
    OK(!ir_dev_remove(ir_dev_at(0)->id) && ir_dev_clear_id() == 1 && ir_dev_count() == 2);
    ir_dev_cleared(1);
    OK(!ir_dev_clear_id());
}

static const char *dev_new(const char *js) // -> reason, "ok"
{
    int id = 0;
    const char *e = ir_dev_save(js, strlen(js), &id);
    return e ? e : "ok";
}
static const char *dev_file(int id)
{
    static char b[IR_JSON_MAX + 1];
    char p[128];
    snprintf(p, sizeof(p), "%s/d%d.json", s_root_, id);
    FILE *f = fopen(p, "r");
    const size_t n = f ? fread(b, 1, sizeof(b) - 1, f) : 0;
    if (f) fclose(f);
    b[n] = 0;
    return b;
}
static const char *dev_state(int id)
{
    static char b[200];
    ir_out_t o = {0};
    ir_dev_state(&o, ir_dev_id(id));
    snprintf(b, sizeof(b), "%s", o.p ? o.p : "");
    ir_out_free(&o);
    return b;
}
static void presets(int n) // 1..n, timings [100 * id]
{
    for (int i = 1; i <= n; i++)
    {
        char b[80];
        snprintf(b, sizeof(b), "{\"name\":\"k%d\",\"timings\":[%d]}", i, i * 100);
        mq("cmd/save", b);
    }
}
static int air(void) { return s_air.n ? s_air.timings[0] / 100 : 0; }  // preset in the air
static int drain(void) { int n = 0; for (; ir_core_sending(); n++) ir_core_tx_done(); return n; }
#define STARTS(s, p) (!strncmp(s, p, strlen(p)))
#define STATE(id, s) "{\"event\":\"state\",\"dev\":" #id ",\"state\":" s "}"

static void t_dev_json(void)
{
    fresh();
#define R(x) "{\"kind\":\"remote\",\"name\":\"a\"," x "}"
#define A(x) "{\"kind\":\"ac\",\"name\":\"a\"," x "}"
#define F(x) "{\"kind\":\"fan\",\"name\":\"a\",\"keys\":[" x "]}"
#define K(k) "{\"k\":\"" k "\",\"preset\":1}"
    static const struct { const char *js, *want; } T[] = {
        {"", "badJson"}, {"[]", "badJson"}, {"{}", "badValue"}, {"{\"kind\":\"tv\",\"name\":\"a\"}", "badValue"}, {"{\"kind\":\"remote\"}", "badName"},
        {"{\"kind\":\"remote\",\"name\":\"123456789012345678901234567890123\"}", "badName"},
        {"{\"kind\":\"remote\",\"name\":\"a\\u0001\"}", "badName"}, {"{\"kind\":\"remote\",\"name\":5}", "badJson"}, {R("\"keys\":[]") "x", "badJson"},
        {R("\"id\":9"), "notFound"}, {R("\"keys\":5"), "badJson"}, {R("\"keys\":[5]"), "badJson"}, {R("\"keys\":[{}]"), "badValue"},
        {R("\"keys\":[{\"k\":\"vol+\",\"preset\":1}]"), "badValue"}, {R("\"keys\":[{\"k\":\"12345678901234567\",\"preset\":1}]"), "badValue"},
        {R("\"keys\":[{\"k\":\"a\"}]"), "badCode"}, {R("\"keys\":[{\"k\":\"a\",\"preset\":0}]"), "badValue"}, {R("\"keys\":[" K("a") "," K("a") "]"), "badValue"},
        {R("\"keys\":[{\"k\":\"a\",\"preset\":1,\"code\":{\"protocol\":\"NEC\",\"address\":1,\"command\":1}}]"), "badCode"},
        {R("\"keys\":[{\"k\":\"a\",\"code\":{\"timings\":[1]}}]"), "badCode"}, {R("\"keys\":[{\"k\":\"a\",\"code\":{}}]"), "badCode"},
        {R("\"keys\":[{\"k\":\"a\",\"code\":{\"protocol\":\"NEC\",\"address\":4,\"command\":8}}]"), ON ? "ok" : "noProtocols"},
        {R("\"tpl\":\"A b\""), "badValue"}, {R("\"tpl\":null,\"x\":[{\"y\":1}]"), "ok"}, {R("\"keys\":[{\"k\":\"a\",\"ic\":\"/\",\"preset\":1}]"), "badValue"},
        {A("\"keys\":[]"), "badValue"}, {A("\"keys\":[" K("off") "]"), "badValue"}, {A("\"keys\":[" K("cool/-/-/-") "]"), "ok"}, {A("\"keys\":[" K("cool/22/auto") "]"), "badValue"},
        {A("\"keys\":[" K("cool/22.5/fast/-") "]"), "badValue"}, {A("\"keys\":[" K("cool/22.3/auto/-") "]"), "badValue"}, {A("\"keys\":[" K("cool/022/auto/-") "]"), "badValue"},
        {A("\"keys\":[" K("off/22/auto/-") "]"), "badValue"}, {A("\"keys\":[" K("cool/22/auto/-/") "]"), "badValue"}, {A("\"keys\":[" K("cool//auto/-") "]"), "badValue"},
        {A("\"keys\":[" K("fan_only/23.5/medium_high/horizontal") "]"), "ok"}, {A("\"model\":\"Nope\""), "noModel"},
        {A("\"model\":\"Coolix\",\"keys\":[" K("off") "]"), "badValue"}, {A("\"model\":\"Coolix\""), CONFIG_XZG_IR_CLIMATE ? "ok" : "noModel"},
        {F(""), "badValue"}, {F(K("off")), "badValue"}, {F(K("s1")), "badValue"}, {F(K("off") "," K("s2")), "badValue"}, {F(K("off") "," K("s1") "," K("s3")), "badValue"},
        {F(K("power") "," K("s2") "," K("s1") "," K("s13") "," K("timer")), "ok"},
    };
    for (size_t i = 0; i < sizeof(T) / sizeof(T[0]); i++)
        if (strcmp(dev_new(T[i].js), T[i].want)) { s_fail++; printf("FAIL %s: %s, want %s\n", T[i].js, dev_new(T[i].js), T[i].want); }
        else s_ok++;
    // what is written; strings with escapes are decoded in place
    fresh();
    ir_mqtt_on_connect();
    EQ(mq("cmd/dev_save", " { \"zz\" : [1,{\"a\":2}], \"tpl\":\"tv\", \"name\" : \" T\\u00e4\\\"\\ud83d\\ude00 \", \"kind\":\"remote\", \"roomTopic\":\"x\",\"keys\" : [ { \"preset\":7, \"k\":\"c1\", \"name\":\"\\\\\", \"ic\":\"a-b\", \"q\":1 } ] }"),
       "{\"event\":\"dev_saved\",\"id\":1}");
    EQ(dev_file(1), "{\"id\":1,\"kind\":\"remote\",\"name\":\"T\xc3\xa4\\\"\xf0\x9f\x98\x80\",\"tpl\":\"tv\",\"keys\":[{\"k\":\"c1\",\"name\":\"\\\\\",\"ic\":\"a-b\",\"preset\":7}]}");
    const int r = s_renames;
    EQ(mq("cmd/dev_save", dev_file(1)), "{\"event\":\"dev_saved\",\"id\":1}"); // what was read can be saved; equal: no write
    OK(s_renames == r);
    // every prefix and random damage
    static const char seed[] = "{\"kind\":\"ac\",\"name\":\"a\\u00e9\",\"roomTopic\":\"t\",\"keys\":[{\"k\":\"cool/22.5/auto/-\",\"name\":\"n\",\"preset\":1},{\"k\":\"off\",\"code\":{\"protocol\":\"NEC\",\"address\":1,\"command\":2}}]}";
    int id;
    s_fsfree = 0; // valid ones are not written
    for (int i = 0; i < (int)sizeof(seed) - 1; i++) { char *p = strndup(seed, i); OK(ir_dev_save(p, i, &id) != NULL); free(p); }
    for (int i = 0; i < 100000; i++)
    {
        char *p = strdup(seed);
        const int l = strlen(p);
        ir_devset_t q;
        for (int k = rand() % 4; k >= 0; k--) p[rand() % l] = "{}[]\",:\\u0-1/.\x01\xff"[rand() % 17];
        ir_dev_save(p, l, &id);
        ir_json_devset(p, l, &q);
        free(p);
    }
    s_fsfree = 1 << 20;
    // limits
    fresh();
    ir_out_t o = {0};
    for (int n = 64; n <= 65; n++)
    {
        ir_out_raw(&o, "{\"kind\":\"remote\",\"name\":\"a\",\"keys\":[");
        for (int i = 0; i < n; i++) ir_out_fmt(&o, "%s{\"k\":\"k%d\",\"preset\":1}", i ? "," : "", i);
        ir_out_raw(&o, "]}");
        EQ(dev_new(o.p), n == 64 ? "ok" : "tooLong");
        ir_out_free(&o);
    }
    ir_out_raw(&o, "{\"kind\":\"remote\",\"name\":\"a\",\"keys\":["); // 64 keys with long names: more than 8 KB
    for (int i = 0; i < 64; i++) ir_out_fmt(&o, "%s{\"k\":\"key_%d\",\"preset\":1,\"name\":\"\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80\", \"ic\":\"abcdefghijklmnop\"", i ? "," : "", i),
                                 ir_out_raw(&o, ",\"name\":\"\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80\xf0\x9f\x98\x80\"}");
    ir_out_raw(&o, "]}");
    EQ(dev_new(o.p), "tooLong");
    ir_out_free(&o);
    for (int i = 1; i < IR_DEV_MAX; i++) EQ(dev_new(R("\"keys\":[]")), "ok"); // two may have the same name
    EQ(dev_new(R("\"keys\":[]")), "noSpace");
    OK(ir_dev_count() == IR_DEV_MAX && ir_store_bytes() == 4096 + 15 * 512 && st("\"bytes\":11776"));
#undef R
#undef A
#undef F
#undef K
}

static void t_dev_control(void)
{
    fresh();
    ir_mqtt_on_connect();
    presets(12);
    mq("cmd/dev_save", DEV_REMOTE); // 13
    mq("cmd/dev_save", DEV_AC);     // 14
    mq("cmd/dev_save", DEV_FAN);    // 15
    // remote
    EQ(mq("cmd/press", "{\"dev\":13,\"k\":\"vol_up\"}"), "{\"event\":\"sending\",\"dev\":13,\"k\":\"vol_up\"}");
    OK(air() == 2 && drain() == 1);
    EQ(mq("cmd/press", "{\"dev\":13,\"k\":\"nope\"}"), err("press", "notFound"));
    EQ(mq("cmd/press", "{\"dev\":13}"), err("press", "notFound"));
    EQ(mq("cmd/press", "{\"dev\":99,\"k\":\"power\"}"), err("press", "notFound"));
    EQ(mq("cmd/press", "{\"dev\":14,\"k\":\"off\"}"), err("press", "notFound"));
    EQ(mq("cmd/press", "power"), err("press", "badJson"));
    EQ(mq("cmd/set", "{\"dev\":13,\"on\":true}"), err("set", "notFound"));
    EQ(mq("cmd/set", "{\"on\":true}"), err("set", "notFound"));
    // learned air conditioner: cool 22 + 26 auto, heat 22 low
#define AC_ST(m, l, t, f) "{\"mode\":\"" m "\",\"last\":\"" l "\",\"temp\":" t ",\"fan\":\"" f "\"}"
    const int a0 = s_air_n;
    EQ(mq("cmd/set", "{\"dev\":14,\"temp\":25.0}"), STATE(14, AC_ST("off", "cool", "25", "auto"))); // stays off: nothing sent
    OK(s_air_n == a0);
    EQ(mq("cmd/set", "{\"dev\":14,\"on\":true}"), STATE(14, AC_ST("cool", "cool", "26", "auto"))); // nearest key
    OK(air() == 6 && drain() == 1);
    EQ(mq("cmd/set", "{\"dev\":14,\"temp\":23}"), STATE(14, AC_ST("cool", "cool", "22", "auto")));
    OK(air() == 5 && drain() == 1);
    EQ(mq("cmd/set", "{\"dev\":14,\"mode\":\"heat\",\"temp\":26}"), STATE(14, AC_ST("heat", "heat", "22", "low")));
    OK(air() == 7 && drain() == 1);
    EQ(mq("cmd/set", "{\"dev\":14,\"mode\":\"off\"}"), STATE(14, AC_ST("off", "heat", "22", "low")));
    OK(air() == 4 && drain() == 1);
    EQ(mq("cmd/set", "{\"dev\":14,\"on\":false}"), STATE(14, AC_ST("off", "heat", "22", "low"))); // the unit may be on: sent again
    OK(drain() == 1);
    static const char *const BAD[] = {"\"mode\":\"dry\"", "\"mode\":\"x\"", "\"mode\":1", "\"temp\":27", "\"temp\":22.5", "\"temp\":22.3", "\"temp\":\"a\"", "\"temp\":-1",
                                      "\"fan\":\"high\"", "\"swing\":\"off\"", "\"on\":1"};
    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); i++)
    {
        char b[64];
        snprintf(b, sizeof(b), "{\"dev\":14,%s}", BAD[i]);
        EQ(mq("cmd/set", b), err("set", "badValue"));
    }
    // accepted only: a full queue, a lost preset or a blocked transmitter change nothing
    s_blocked = true;
    EQ(mq("cmd/set", "{\"dev\":14,\"mode\":\"cool\"}"), err("set", "blocked"));
    s_blocked = false;
    mq("cmd/delete", "7");
    EQ(mq("cmd/set", "{\"dev\":14,\"on\":true}"), err("set", "notFound"));
    EQ(dev_state(14), AC_ST("off", "heat", "22", "low"));
    // no key "off"; keys without temperature
    mq("cmd/dev_save", "{\"kind\":\"ac\",\"name\":\"x\",\"keys\":[{\"k\":\"dry/-/-/-\",\"preset\":1},{\"k\":\"cool/21.5/low/both\",\"preset\":2},{\"k\":\"cool/30/high/both\",\"preset\":3}]}"); // 16
    EQ(dev_state(16), "{\"mode\":\"off\",\"last\":\"cool\",\"temp\":21,\"fan\":\"low\",\"swing\":\"both\"}");
    EQ(mq("cmd/set", "{\"dev\":16,\"mode\":\"off\"}"), err("set", "notLearned"));
    EQ(mq("cmd/set", "{\"dev\":16,\"mode\":\"cool\",\"temp\":22,\"fan\":\"high\"}"), STATE(16, "{\"mode\":\"cool\",\"last\":\"cool\",\"temp\":30,\"fan\":\"high\",\"swing\":\"both\"}")); // the fan counts more
    EQ(mq("cmd/set", "{\"dev\":16,\"mode\":\"dry\"}"), STATE(16, "{\"mode\":\"dry\",\"last\":\"dry\",\"temp\":30,\"fan\":\"high\",\"swing\":\"both\"}"));
    EQ(mq("cmd/set", "{\"dev\":16,\"mode\":\"cool\",\"temp\":21.5,\"fan\":\"low\"}"), STATE(16, "{\"mode\":\"cool\",\"last\":\"cool\",\"temp\":21.5,\"fan\":\"low\",\"swing\":\"both\"}"));
    drain();
    // fan with off, s1-s3, osc (8-12)
#define FAN(o, s, x) "{\"on\":" o ",\"speed\":" s ",\"osc\":" x "}"
    EQ(mq("cmd/set", "{\"dev\":15,\"on\":true}"), STATE(15, FAN("true", "1", "false")));
    OK(air() == 9 && drain() == 1);
    EQ(mq("cmd/set", "{\"dev\":15,\"on\":true}"), STATE(15, FAN("true", "1", "false")));
    OK(drain() == 0);
    EQ(mq("cmd/set", "{\"dev\":15,\"speed\":3,\"osc\":true}"), STATE(15, FAN("true", "3", "true")));
    OK(air() == 11 && s_air.n == 2 && s_air.timings[1] == -40000); // pause before the next code
    ir_core_tx_done();
    OK(air() == 12 && s_air.n == 2 && drain() == 1);
    EQ(mq("cmd/set", "{\"dev\":15,\"speed\":0}"), STATE(15, FAN("false", "3", "true")));
    OK(air() == 8 && drain() == 1);
    EQ(mq("cmd/set", "{\"dev\":15,\"speed\":4}"), err("set", "badValue"));
    EQ(mq("cmd/press", "{\"dev\":15,\"k\":\"s2\"}"), STATE(15, FAN("true", "2", "true")));
    EQ(mq("cmd/press", "{\"dev\":15,\"k\":\"s2\"}"), "{\"event\":\"sending\",\"dev\":15,\"k\":\"s2\"}");
    EQ(mq("cmd/press", "{\"dev\":15,\"k\":\"osc\"}"), STATE(15, FAN("true", "2", "false")));
    EQ(mq("cmd/press", "{\"dev\":15,\"k\":\"off\"}"), STATE(15, FAN("false", "2", "false")));
    EQ(mq("cmd/set", "{\"dev\":15,\"on\":true,\"osc\":true}"), err("set", "busy")); // 4 of 5 places used: all or nothing
    EQ(dev_state(15), FAN("false", "2", "false"));
    OK(drain() == 4);
    EQ(mq("cmd/set", "{\"dev\":15,\"speed\":3,\"sync\":true}"), STATE(15, FAN("true", "3", "false"))); // the state only
    OK(!ir_core_sending());
    // "toggle" flips the assumed state; bool stays valid
    drain();
    EQ(mq("cmd/set", "{\"dev\":15,\"on\":\"toggle\"}"), STATE(15, FAN("false", "3", "false")));
    OK(air() == 8 && drain() == 1);
    EQ(mq("cmd/set", "{\"dev\":15,\"on\":\"toggle\",\"osc\":\"toggle\"}"), STATE(15, FAN("true", "3", "true")));
    OK(drain() == 2);
    EQ(mq("cmd/set", "{\"dev\":15,\"osc\":\"toggle\",\"sync\":true}"), STATE(15, FAN("true", "3", "false"))); // the state only
    OK(!ir_core_sending());
    EQ(mq("cmd/set", "{\"dev\":15,\"on\":\"bogus\"}"), err("set", "badValue"));
    EQ(mq("cmd/set", "{\"dev\":15,\"on\":false}"), STATE(15, FAN("false", "3", "false")));
    drain();
    // fan with a power toggle, no osc
    mq("cmd/dev_save", "{\"kind\":\"fan\",\"name\":\"p\",\"keys\":[{\"k\":\"power\",\"preset\":1},{\"k\":\"s1\",\"preset\":2},{\"k\":\"s2\",\"preset\":3}]}"); // 17
    EQ(mq("cmd/set", "{\"dev\":17,\"speed\":2}"), STATE(17, FAN("true", "2", "false")));
    OK(air() == 1 && drain() == 2 && air() == 3);
    EQ(mq("cmd/set", "{\"dev\":17,\"on\":false}"), STATE(17, FAN("false", "2", "false")));
    OK(air() == 1 && drain() == 1);
    EQ(mq("cmd/press", "{\"dev\":17,\"k\":\"power\"}"), STATE(17, FAN("true", "2", "false")));
    EQ(mq("cmd/set", "{\"dev\":17,\"osc\":true}"), err("set", "notLearned"));
    // changed device: the state stays as far as it fits
    mq("cmd/dev_save", "{\"id\":17,\"kind\":\"fan\",\"name\":\"q\",\"keys\":[{\"k\":\"power\",\"preset\":1},{\"k\":\"s1\",\"preset\":2}]}");
    EQ(dev_state(17), FAN("true", "1", "false"));
    EQ(ir_dev_id(17)->name, "q");
    EQ(mq("cmd/dev_delete", "{\"id\":17}"), "{\"event\":\"dev_deleted\",\"id\":17}");
    EQ(mq("cmd/dev_delete", "{\"id\":17}"), err("dev_delete", "notFound"));
    EQ(mq("cmd/dev_delete", "x"), err("dev_delete", "badJson"));
    OK(ir_store_count() == 11);
    drain();
    boot(false, true);
    ir_mqtt_on_connect();
    EQ(mq("cmd/press", "{\"dev\":13,\"k\":\"power\"}"), err("press", "noTx"));
}

static void t_dev_files(void)
{
    char p[128];
    fresh();
    ir_mqtt_on_connect();
    presets(12);
    mq("cmd/dev_save", DEV_AC); // 13
    // one write 5 s after the last change, not while sending
    run(10000); // discovery
    int r = s_renames;
    mq("cmd/set", "{\"dev\":13,\"mode\":\"cool\"}");
    run(3000);
    mq("cmd/set", "{\"dev\":13,\"temp\":26}");
    run(4000);
    OK(s_renames == r);
    run(5000);
    OK(s_renames == r && ir_core_sending());
    drain();
    run(100);
    OK(s_renames == r + 1);
    run(20000);
    OK(s_renames == r + 1);
    boot(true, true);
    EQ(dev_state(13), AC_ST("cool", "cool", "26", "auto"));
    // damaged states: defaults; damaged device: skipped, its id is not used again
    snprintf(p, sizeof(p), "%s/devices.json", s_root_);
    FILE *f = fopen(p, "w"); fputs("{\"clear\":[],\"states\":[{\"dev\":13,\"mode\":\"heat\",\"last\":\"dry\",\"temp\":99}", f); fclose(f);
    boot(true, true);
    EQ(dev_state(13), AC_ST("heat", "cool", "22", "auto"));
    snprintf(p, sizeof(p), "%s/index.json", s_root_);
    unlink(p);
    snprintf(p, sizeof(p), "%s/d13.json", s_root_);
    f = fopen(p, "w"); fputs("{\"id\":13,\"ki", f); fclose(f);
    boot(true, true);
    OK(ir_dev_count() == 0 && ir_store_count() == 12 && ir_store_next_id() == 14 && ir_store_disc() == 3);
    // unknown model: listed, cannot be used
    f = fopen(p, "w"); fputs("{\"id\":13,\"kind\":\"ac\",\"name\":\"M\",\"model\":\"Future\"}", f); fclose(f);
    boot(true, true);
    ir_mqtt_on_connect();
    ir_dev_full_t d;
    OK(ir_dev_count() == 1 && !ir_dev_load(13, &d) && d.no_model && !d.model);
    ir_dev_free(&d);
    EQ(mq("cmd/set", "{\"dev\":13,\"mode\":\"off\"}"), err("set", "noModel"));
    // removed ids wait for the discovery, also after a restart; at most 32
    mq("cmd/dev_delete", "13");
    boot(true, true);
    OK(ir_dev_clear_id() == 13 && !ir_dev_count());
    ir_dev_cleared(13);
    boot(true, true);
    OK(!ir_dev_clear_id());
    for (int i = 0; i < 40; i++) { int id = 0; OK(!ir_dev_save(DEV_REMOTE, strlen(DEV_REMOTE), &id) && !ir_dev_remove(id)); }
    OK(ir_dev_clear_id() == 14 + 8);
    // full flash
    s_fsfree = 32768;
    EQ(dev_new(DEV_FAN), "noSpace");
    s_fsfree = 1 << 20;
    s_enospc = 1;
    EQ(dev_new(DEV_FAN), "noSpace");
    s_enospc = 0;
    OK(!ir_dev_count());
    // power cut at every step of create, change, delete
    for (int op = 0; op < 3; op++)
        for (int cut = 1;; cut++)
        {
            fresh();
            int id = 0, ws, k = 0;
            OK(!ir_dev_save(DEV_FAN, strlen(DEV_FAN), &id) && id == 1);
            fflush(NULL);
            const pid_t pid = fork();
            if (!pid)
            {
                static const char CH[] = "{\"id\":1,\"kind\":\"remote\",\"name\":\"new\"}";
                s_cut = cut;
                _exit((op == 2 ? ir_dev_remove(1) : op ? ir_dev_save(CH, strlen(CH), &id) : ir_dev_save(DEV_AC, strlen(DEV_AC), &id)) ? 1 : 0);
            }
            waitpid(pid, &ws, 0);
            boot(true, true);
            const bool done = WEXITSTATUS(ws) == 0;
            for (int i = 0; i < ir_dev_count(); i++, k++) { OK(!ir_dev_load(ir_dev_at(i)->id, &d)); ir_dev_free(&d); }
            if (op == 0) OK(ir_dev_id(1) && k <= 2 && ir_store_next_id() > ir_dev_at(k - 1)->id && (!done || k == 2));
            if (op == 1) OK(k == 1 && (!done || ir_dev_at(0)->kind == IR_DEV_REMOTE));
            if (op == 2) OK(k + (ir_dev_clear_id() == 1) == 1 && (!done || !k) && (k || !dev_file(1)[0]));
            if (done) { OK(cut > 3); break; }
            OK(WEXITSTATUS(ws) == 7);
        }
}

static void t_dev_codes(void) // protocol codes and models
{
    fresh();
    ir_mqtt_on_connect();
#if ON
    static const char TV[] = "{\"kind\":\"remote\",\"name\":\"TV\",\"keys\":[{\"k\":\"power\",\"code\":{\"protocol\":\"NEC\",\"address\":4,\"command\":8}},{\"k\":\"s\",\"code\":{\"times\":2,\"protocol\":\"Sony\",\"address\":1,\"command\":2,\"name\":\"z\"}}]}";
    EQ(mq("cmd/dev_save", TV), "{\"event\":\"dev_saved\",\"id\":1}");
    EQ(dev_file(1), "{\"id\":1,\"kind\":\"remote\",\"name\":\"TV\",\"keys\":[{\"k\":\"power\",\"code\":{\"protocol\":\"NEC\",\"address\":4,\"command\":8}},{\"k\":\"s\",\"code\":{\"protocol\":\"Sony\",\"address\":1,\"command\":2,\"times\":2}}]}");
    EQ(mq("cmd/press", "{\"dev\":1,\"k\":\"power\"}"), "{\"event\":\"sending\",\"dev\":1,\"k\":\"power\"}");
    OK(s_air.n >= 67 && s_air.proto && s_air.proto->command == 8 && s_air.times == 1 && drain() == 1);
    mq("cmd/press", "{\"dev\":1,\"k\":\"s\"}");
    OK(s_air.times == 2 && s_air.modulation == 40000 && drain() == 1);
#else
    char p[128];
    mq("cmd/dev_save", "{\"kind\":\"remote\",\"name\":\"TV\"}");
    snprintf(p, sizeof(p), "%s/d1.json", s_root_); // file of a build with protocols
    FILE *f = fopen(p, "w"); fputs("{\"id\":1,\"kind\":\"remote\",\"name\":\"TV\",\"keys\":[{\"k\":\"power\",\"code\":{\"protocol\":\"NEC\",\"address\":4,\"command\":8}}]}", f); fclose(f);
    boot(true, true);
    ir_mqtt_on_connect();
    OK(ir_dev_count() == 1);
    EQ(mq("cmd/press", "{\"dev\":1,\"k\":\"power\"}"), err("press", "noProtocols"));
#endif
#if CONFIG_XZG_IR_CLIMATE
    const int m = ir_ac_find("Coolix", 6);
    ir_ac_caps_t caps;
    ir_ac_caps(m, &caps);
    const ir_ac_state_t want = {IR_AC_COOL, IR_AC_COOL, caps.tmin * 2 + 4, __builtin_ctz(caps.fans), 0};
    ir_proto_t fr;
    OK(!ir_ac_pack(m, &want, NULL, &fr));
    ir_out_t o = {0};
    ir_out_raw(&o, "{\"kind\":\"ac\",\"name\":\"B\",\"model\":\"Coolix\",\"base\":");
    const size_t at = o.n;
    ir_out_proto(&o, &fr);
    o.p[at] = '{';
    ir_out_raw(&o, "}}");
    EQ(mq("cmd/dev_save", o.p), "{\"event\":\"dev_saved\",\"id\":2}");
    OK(!memcmp(&ir_dev_id(2)->st.ac, &want, sizeof(want))); // starts with the scanned state
    const char *js = dev_file(2);
    ir_dev_full_t d;
    OK(strstr(js, "\"model\":\"Coolix\",\"base\":{\"protocol\":") && !ir_dev_load(2, &d) && d.model == m && d.caps.modes == caps.modes);
    ir_dev_free(&d);
    EQ(dev_new("{\"kind\":\"ac\",\"name\":\"B\",\"model\":\"Coolix\",\"base\":{\"protocol\":\"NEC\",\"address\":4,\"command\":8}}"), "badCode");
    // set: the frame in the air has the new state
    ir_ac_state_t got = {0};
    char b[128];
    snprintf(b, sizeof(b), "{\"dev\":2,\"mode\":\"heat\",\"temp\":%d}", caps.tmax);
    mq("cmd/set", b);
    OK(s_air.proto && ir_ac_unpack(m, s_air.proto, &got) && got.mode == IR_AC_HEAT && got.t2 == caps.tmax * 2 && got.fan == want.fan && drain() == 1);
    mq("cmd/set", "{\"dev\":2,\"on\":false}");
    OK(ir_ac_unpack(m, s_air.proto, &got) && got.mode == IR_AC_OFF && ir_dev_id(2)->st.ac.last == IR_AC_HEAT && drain() == 1);
    snprintf(b, sizeof(b), "{\"dev\":2,\"temp\":%d}", caps.tmax + 1);
    EQ(mq("cmd/set", b), err("set", "badValue"));
    // the remote of the unit was used
    ir_code_t c = {0};
    OK(ir_code_copy(&c, &(ir_code_t){.proto = &fr}) && !ir_code_encode(&c));
    run(200);
    setp(&s_event, "", 0);
    frame_at(c.timings, (c.n - 1) | 1, ir_now_us());
    OK(STARTS(s_event, "{\"event\":\"state\",\"dev\":2,\"state\":{\"mode\":\"cool\"") && !memcmp(&ir_dev_id(2)->st.ac, &want, sizeof(want)));
    setp(&s_event, "", 0);
    run(200);
    frame_at(c.timings, (c.n - 1) | 1, ir_now_us());
    EQ(s_event, ""); // no change
    // identify
    const char *id = mq("cmd/ac_identify", "{\"last\":true}");
    OK(STARTS(id, "{\"event\":\"identified\",\"models\":[{\"model\":\"Coolix\",\"state\":{\"mode\":\"cool\""));
    // not while learning
    mq("cmd/set", "{\"dev\":2,\"mode\":\"heat\"}");
    drain();
    run(200);
    learn(c.timings, (c.n - 1) | 1);
    OK(ir_dev_id(2)->st.ac.mode == IR_AC_HEAT && s_received && strstr(s_received, "Coolix"));
    ir_code_free(&c);
    ir_out_free(&o);
#endif
    EQ(mq("cmd/ac_identify", "{\"timings\":[1]}"), err("ac_identify", "badCode"));
    EQ(mq("cmd/ac_identify", "5"), err("ac_identify", "badJson"));
    EQ(mq("cmd/ac_identify", "{\"protocol\":\"NEC\",\"address\":4,\"command\":8}"), ON ? "{\"event\":\"identified\",\"models\":[]}" : err("ac_identify", "noProtocols"));
}

static void t_dev_lamp(void)
{
#define LAMP(o, b, c) "{\"on\":" o ",\"br\":" b ",\"ct\":" c "}"
#define K(k, p) "{\"k\":\"" k "\",\"preset\":" #p "}"
    fresh();
    ir_mqtt_on_connect();
    presets(9); // power on off br br_up br_down ct ct_up ct_down
    // one brightness key, 4 steps, down; two colour temperature keys, 3 steps
    EQ(dev_new("{\"kind\":\"lamp\",\"name\":\"L\",\"br\":4,\"brDir\":\"down\",\"ct\":3,\"ctDir\":\"up\",\"keys\":[" K("power", 1) "," K("br", 4) "," K("ct_up", 8) "," K("ct_down", 9) "]}"), "ok"); // 10
    EQ(dev_file(10), "{\"id\":10,\"kind\":\"lamp\",\"name\":\"L\",\"br\":4,\"brDir\":\"down\",\"ct\":3,\"keys\":[{\"k\":\"power\",\"preset\":1},{\"k\":\"br\",\"preset\":4},"
                     "{\"k\":\"ct_up\",\"preset\":8},{\"k\":\"ct_down\",\"preset\":9}]}"); // no direction for two keys
    EQ(dev_state(10), LAMP("false", "4", "1"));
    EQ(mq("cmd/set", "{\"dev\":10,\"on\":true}"), STATE(10, LAMP("true", "4", "1")));
    OK(air() == 1 && drain() == 1);
    EQ(mq("cmd/set", "{\"dev\":10,\"br\":2}"), STATE(10, LAMP("true", "2", "1"))); // 4 -> 3 -> 2
    OK(air() == 4 && s_air.n == 2 && s_air.timings[1] == -300000 && drain() == 2);
    EQ(mq("cmd/set", "{\"dev\":10,\"br\":3}"), STATE(10, LAMP("true", "3", "1"))); // 2 -> 1 -> 4 -> 3
    OK(drain() == 3);
    EQ(mq("cmd/set", "{\"dev\":10,\"ct\":3}"), STATE(10, LAMP("true", "3", "3")));
    OK(air() == 8 && drain() == 2);
    EQ(mq("cmd/set", "{\"dev\":10,\"br\":4,\"ct\":1}"), STATE(10, LAMP("true", "4", "1")));
    OK(air() == 4 && drain() == 3 + 2);
    EQ(mq("cmd/set", "{\"dev\":10,\"on\":false,\"br\":2}"), err("set", "badValue"));
    EQ(mq("cmd/set", "{\"dev\":10,\"br\":5}"), err("set", "badValue"));
    EQ(mq("cmd/set", "{\"dev\":10,\"ct\":0}"), err("set", "badValue"));
    EQ(mq("cmd/set", "{\"dev\":10,\"on\":false}"), STATE(10, LAMP("false", "4", "1")));
    OK(air() == 1 && drain() == 1);
    EQ(mq("cmd/set", "{\"dev\":10,\"br\":1}"), STATE(10, LAMP("true", "1", "1"))); // a level turns it on first
    OK(air() == 1 && drain() == 1 + 3);
    EQ(mq("cmd/press", "{\"dev\":10,\"k\":\"br\"}"), STATE(10, LAMP("true", "4", "1"))); // past the end
    EQ(mq("cmd/press", "{\"dev\":10,\"k\":\"ct_up\"}"), STATE(10, LAMP("true", "4", "2")));
    EQ(mq("cmd/press", "{\"dev\":10,\"k\":\"ct_down\"}"), STATE(10, LAMP("true", "4", "1")));
    OK(drain() == 3);
    EQ(mq("cmd/press", "{\"dev\":10,\"k\":\"ct_down\"}"), "{\"event\":\"sending\",\"dev\":10,\"k\":\"ct_down\"}"); // stops at 1
    EQ(mq("cmd/press", "{\"dev\":10,\"k\":\"power\"}"), STATE(10, LAMP("false", "4", "1")));
    EQ(mq("cmd/press", "{\"dev\":10,\"k\":\"br\"}"), "{\"event\":\"sending\",\"dev\":10,\"k\":\"br\"}"); // off: no change
    OK(drain() == 3);
    // sync: the state only
    const int a0 = s_air_n;
    EQ(mq("cmd/set", "{\"dev\":10,\"on\":true,\"br\":2,\"ct\":3,\"sync\":true}"), STATE(10, LAMP("true", "2", "3")));
    EQ(mq("cmd/set", "{\"dev\":10,\"sync\":false,\"br\":2}"), STATE(10, LAMP("true", "2", "3")));
    OK(s_air_n == a0 && !ir_core_sending());
        // toggle on a lamp
    EQ(mq("cmd/set", "{\"dev\":10,\"on\":\"toggle\"}"), STATE(10, LAMP("false", "2", "3")));
    OK(air() == 1 && drain() == 1);
    EQ(mq("cmd/set", "{\"dev\":10,\"on\":\"toggle\"}"), STATE(10, LAMP("true", "2", "3")));
    OK(air() == 1 && drain() == 1);
// on and off keys, one brightness key with 2 steps: no direction needed; power only
    EQ(dev_new("{\"kind\":\"lamp\",\"name\":\"M\",\"br\":2,\"keys\":[" K("on", 2) "," K("off", 3) "," K("br", 4) "," K("x", 5) "]}"), "ok"); // 11
    EQ(mq("cmd/set", "{\"dev\":11,\"br\":1}"), STATE(11, "{\"on\":true,\"br\":1}"));
    OK(air() == 2 && drain() == 1 + 1);
    EQ(mq("cmd/set", "{\"dev\":11,\"on\":false}"), STATE(11, "{\"on\":false,\"br\":1}"));
    OK(air() == 3 && drain() == 1);
    EQ(dev_new("{\"kind\":\"lamp\",\"name\":\"N\",\"keys\":[" K("power", 1) "]}"), "ok"); // 12
    EQ(dev_state(12), "{\"on\":false}");
    // per-device press gap
    EQ(dev_new("{\"kind\":\"lamp\",\"name\":\"G\",\"gap\":800,\"br\":4,\"brDir\":\"up\",\"keys\":[" K("power", 1) "," K("br", 4) "]}"), "ok"); // 13
    EQ(dev_file(13), "{\"id\":13,\"kind\":\"lamp\",\"name\":\"G\",\"gap\":800,\"br\":4,\"brDir\":\"up\",\"keys\":[{\"k\":\"power\",\"preset\":1},{\"k\":\"br\",\"preset\":4}]}");
    EQ(mq("cmd/set", "{\"dev\":13,\"on\":true}"), STATE(13, "{\"on\":true,\"br\":4}"));
    drain();
    EQ(mq("cmd/set", "{\"dev\":13,\"br\":2}"), STATE(13, "{\"on\":true,\"br\":2}"));
    OK(air() == 4 && s_air.n == 2 && s_air.timings[1] == -800000 && drain() == 2);
    EQ(dev_new("{\"kind\":\"lamp\",\"name\":\"G\",\"gap\":50,\"keys\":[" K("power", 1) "]}"), "ok"); // 14
    EQ(dev_new("{\"kind\":\"lamp\",\"name\":\"G\",\"gap\":5000,\"keys\":[" K("power", 1) "]}"), "ok"); // 15
    EQ(dev_new("{\"kind\":\"lamp\",\"name\":\"G\",\"gap\":0,\"keys\":[" K("power", 1) "]}"), "ok"); // 16: default
    EQ(dev_new("{\"kind\":\"lamp\",\"name\":\"G\",\"gap\":49,\"keys\":[" K("power", 1) "]}"), "badValue");
    EQ(dev_new("{\"kind\":\"lamp\",\"name\":\"G\",\"gap\":5001,\"keys\":[" K("power", 1) "]}"), "badValue");
    // the state survives a restart; a smaller N keeps it in range
    run(6000);
    boot(true, true);
    EQ(dev_state(10), LAMP("true", "2", "3"));
    mq("cmd/dev_save", "{\"id\":10,\"kind\":\"lamp\",\"name\":\"L\",\"br\":4,\"brDir\":\"up\",\"ct\":2,\"keys\":[" K("power", 1) "," K("br", 4) "," K("ct", 7) "]}");
    EQ(dev_state(10), LAMP("true", "2", "2"));
    // bad devices
    static const char *const BAD[] = {
        "{\"kind\":\"lamp\",\"name\":\"B\",\"br\":4,\"keys\":[" K("power", 1) "," K("br", 4) "]}",                         // one key, N > 2: direction
        "{\"kind\":\"lamp\",\"name\":\"B\",\"br\":4,\"brDir\":\"left\",\"keys\":[" K("power", 1) "," K("br", 4) "]}",     // bad direction
        "{\"kind\":\"lamp\",\"name\":\"B\",\"br\":17,\"keys\":[" K("power", 1) "," K("br_up", 5) "," K("br_down", 6) "]}", // N 2..16
        "{\"kind\":\"lamp\",\"name\":\"B\",\"ct\":1,\"keys\":[" K("power", 1) "," K("ct_up", 8) "," K("ct_down", 9) "]}",
        "{\"kind\":\"lamp\",\"name\":\"B\",\"br\":3,\"keys\":[" K("power", 1) "]}",                                        // steps, no keys
        "{\"kind\":\"lamp\",\"name\":\"B\",\"keys\":[" K("power", 1) "," K("ct", 7) "]}",                                  // keys, no steps
        "{\"kind\":\"lamp\",\"name\":\"B\",\"ct\":3,\"keys\":[" K("power", 1) "," K("ct_up", 8) "]}",                      // one of two keys
        "{\"kind\":\"lamp\",\"name\":\"B\",\"keys\":[" K("on", 2) "]}",                                                    // no way to turn it off
    };
    for (int i = 0; i < (int)(sizeof(BAD) / sizeof(*BAD)); i++) EQ(dev_new(BAD[i]), "badValue");
#undef LAMP
#undef K
}
