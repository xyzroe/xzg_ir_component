// Part of test_ir.c: MQTT topics and discovery
#define HA "homeassistant/"
#define HOMED "homed/custom/ir_xzg-1a2b"
static const char *const OLD[] = {"select/XZG-1A2B/ir_preset", "text/XZG-1A2B/ir_name", "button/XZG-1A2B/ir_learn", "button/XZG-1A2B/ir_save",
                                  "button/XZG-1A2B/ir_delete", "button/XZG-1A2B/ir_p1", "button/XZG-1A2B/ir_p2"};
static void add_devices(void)
{
    static const char *const D[] = {DEV_REMOTE, DEV_AC, DEV_FAN};
    int id;
    for (int i = 0; i < 3; i++) OK(!ir_dev_save(D[i], strlen(D[i]), &id));
}

static void t_topics(void)
{
    static const struct { const char *t, *d, *want; } V[] = {
        {"dev/31/press", "vol_up", "press {\"dev\":31,\"k\":\"vol_up\"}"},
        {"dev/31/press", "1", "press {\"dev\":31,\"k\":\"1\"}"},
        {"dev/31/press", "a\"b", "press {\"dev\":31,\"k\":\"a\\\"b\"}"},
        {"dev/31/press", "", "press {\"dev\":31,\"k\":\"\"}"},
        {"dev/32/set", "{\"mode\":\"cool\",\"temp\":23}", "set {\"dev\":32,\"mode\":\"cool\",\"temp\":23}"},
        {"dev/32/set", " {\n\"on\":true}", "set {\"dev\":32,\n\"on\":true}"},
        {"dev/32/set", "{ }", "set {\"dev\":32 }"},
        {"dev/32/set", "{", "set {\"dev\":32,"},
        {"dev/32/set", "cool", "set cool"},
        {"dev/32/set", "", "set "},
        {"dev/32/set/mode", "cool", "set {\"dev\":32,\"mode\":\"cool\"}"},
        {"dev/32/set/temp", "23.5", "set {\"dev\":32,\"temp\":23.5}"},
        {"dev/40/set/br", "3", "set {\"dev\":40,\"br\":3}"},
        {"dev/32/set/temp", "-1", "set {\"dev\":32,\"temp\":-1}"},
        {"dev/32/set/temp", "", "set {\"dev\":32,\"temp\":\"\"}"},
        {"dev/32/set/on", "true", "set {\"dev\":32,\"on\":true}"}, // power topic of climate
        {"dev/34/set/on", "true", "set {\"dev\":34,\"on\":true}"},
        {"dev/34/set/osc", "false", "set {\"dev\":34,\"osc\":false}"},
        {"dev/34/set/x\"y", "ON", "set {\"dev\":34,\"x\\\"y\":\"ON\"}"},
        {"cmd/run", "3", "run 3"},
        {"cmd/press", "{\"dev\":31,\"k\":\"power\"}", "press {\"dev\":31,\"k\":\"power\"}"},
        {"cmd/save", "PRESS", "save !webOnly"},
        {"cmd/rename", "{}", "rename !webOnly"},
        {"cmd/delete", "3", "delete !webOnly"},
        {"cmd/dev_save", "{}", "dev_save !webOnly"},
        {"cmd/dev_delete", "{}", "dev_delete !webOnly"},
    };
    static const char *const NOT[] = {"dev/32/state", "dev/x/press", "dev//press", "dev/-1/press", "dev/32", "dev/32/", "dev/32/set/", "dev/32/press/x", "cmd/", "devices", "status"};
    char t[80];
    fresh();
    for (size_t i = 0; i < sizeof(V) / sizeof(V[0]); i++)
    {
        const int n = snprintf(t, sizeof(t), "XZG/ir/%s", V[i].t);
        char *d = malloc(strlen(V[i].d) + 1); // exact size and no final zero: seen by the sanitizer
        memcpy(d, V[i].d, strlen(V[i].d));
        s_posted[0] = 0;
        OK(ir_mqtt_is_topic(t, n) && ir_mqtt_on_data(t, n, d, strlen(V[i].d), true) && !s_posted[0]); // retained
        OK(ir_mqtt_on_data(t, n, d, strlen(V[i].d), false));
        EQ(s_posted, V[i].want);
        free(d);
    }
    for (size_t i = 0; i < sizeof(NOT) / sizeof(NOT[0]); i++)
    {
        const int n = snprintf(t, sizeof(t), "XZG/ir/%s", NOT[i]);
        OK(!ir_mqtt_is_topic(t, n) && !ir_mqtt_on_data(t, n, "x", 1, false));
    }
    static char big[IR_JSON_MAX + 1];
    memset(big, 'a', sizeof(big));
    ir_mqtt_on_data("XZG/ir/dev/1/set", 16, big, sizeof(big), false);
    EQ(s_posted, "set !tooLong");
    ir_mqtt_on_data("XZG/ir/dev/1/press", 18, big, IR_JSON_MAX, false);
    OK(strlen(s_posted) < 100 && !strncmp(s_posted, "press {\"dev\":1,\"k\":\"aaa", 23));
    ir_mqtt_reject("XZG/ir/dev/1/set/mode", 21, "busy");
    EQ(s_posted, "set !busy");
}

static void t_discovery_lamp(void)
{
    static const char LAMP[] = "{\"kind\":\"lamp\",\"name\":\"Lamp\",\"br\":5,\"brDir\":\"up\",\"ct\":3,\"keys\":[{\"k\":\"power\",\"preset\":1},"
                               "{\"k\":\"br\",\"preset\":2},{\"k\":\"ct_up\",\"preset\":3},{\"k\":\"ct_down\",\"preset\":4},{\"k\":\"night\",\"preset\":5}]}";
    int id;
    fresh();
    OK(!ir_dev_save(LAMP, strlen(LAMP), &id) && id == 1);
    ir_mqtt_on_connect();
    run(5000);
    golden("ha_dev_lamp.json", ret(HA "device/XZG-1A2B-ir_d1/config"));
    golden("homed_dev_lamp.json", ret(HOMED "_d1"));
    EQ(ret("XZG/ir/dev/1/state"), "{\"on\":false,\"br\":5,\"ct\":1}");
}

static void t_discovery_dev(void)
{
    ir_out_t o = {0};
    fresh();
    add_devices();
    OK(live("") == 0);
    const int subs = s_subs;
    ir_mqtt_on_connect();
    OK(s_subs == subs + 5);
    run(5000);
    OK(live(HA) == 3 + 3 && live("homed/") == 1 + 3 && !ir_pub_busy());
    golden("ha_dev_remote.json", ret(HA "device/XZG-1A2B-ir_d1/config"));
    golden("ha_dev_ac.json", ret(HA "device/XZG-1A2B-ir_d2/config"));
    golden("ha_dev_fan.json", ret(HA "device/XZG-1A2B-ir_d3/config"));
    golden("homed_dev_remote.json", ret(HOMED "_d1"));
    golden("homed_dev_ac.json", ret(HOMED "_d2"));
    golden("homed_dev_fan.json", ret(HOMED "_d3"));
    EQ(ret("XZG/ir/devices"), DEV_LIST);
    OK(!ret("XZG/ir/dev/1/state"));
    EQ(ret("XZG/ir/dev/2/state"), DEV_AC_STATE);
    EQ(ret("XZG/ir/dev/3/state"), DEV_FAN_STATE);
    // a new state: only this one
    int n = s_pubs;
    ir_dev_id(3)->st.fan.on = true;
    ir_pub_dev_state(3);
    run(1000);
    OK(s_pubs == n + 1 && strstr(ret("XZG/ir/dev/3/state"), "\"on\":true"));
    // saved again, then with fewer keys: an empty config first
    n = s_pubs;
    ir_pub_dev(1, false);
    run(2000);
    OK(s_pubs == n + 3); // list, Home Assistant, HOMEd
    n = s_pubs;
    ir_pub_dev(1, true);
    run(50);
    if (*ret(HA "device/XZG-1A2B-ir_d1/config")) run(200);
    EQ(ret(HA "device/XZG-1A2B-ir_d1/config"), "");
    run(2000);
    OK(s_pubs == n + 4 && live(HA) == 6);
    // deleted while the broker is away
    s_online = false;
    OK(!ir_dev_remove(2));
    run(3000);
    OK(ir_dev_clear_id() == 2 && ir_pub_busy());
    s_online = true;
    run(5000);
    OK(!ir_dev_clear_id() && !ir_pub_busy() && live(HA) == 5 && live(HOMED) == 3);
    EQ(ret(HA "device/XZG-1A2B-ir_d2/config"), "");
    EQ(ret(HOMED "_d2"), "");
    EQ(ret("XZG/ir/dev/2/state"), "");
    OK(!strstr(ret("XZG/ir/devices"), "Bedroom"));
    // everything again after a birth message; both switches off, a device deleted meanwhile: nothing goes to the prefixes
    broker_wipe();
    ir_mqtt_on_ha_birth();
    run(3000);
    OK(live(HA) == 5 && live("homed/") == 0);
    ir_mqtt_on_connect();
    run(3000);
    OK(live(HA) == 5 && live("homed/") == 3 && live("XZG/ir/dev/") == 1);
    s_ha = s_homed = false;
    run(5000);
    OK(live(HA) == 0 && live("homed/") == 0 && ir_store_disc() == 0);
    broker_wipe();
    OK(!ir_dev_remove(3));
    run(3000);
    OK(!ir_dev_clear_id() && !ir_pub_busy() && !ret(HA "device/XZG-1A2B-ir_d3/config") && !ret(HOMED "_d3"));
    EQ(ret("XZG/ir/dev/3/state"), "");
    // no transmitter: no devices
    s_ha = s_homed = true;
    run(4000);
    OK(live(HA) == 4 && live("homed/") == 2);
    fresh();
    boot(false, true);
    add_devices();
    ir_mqtt_on_connect();
    run(5000);
    OK(live(HA) == 2 && live("homed/") == 1 && live("XZG/ir/dev/") == 2);
    // the host has no discovery: the state of a deleted device goes all the same
    fresh();
    ir_disc_set_io(NULL);
    add_devices();
    ir_mqtt_on_connect();
    run(1000);
    OK(!ir_dev_remove(2));
    run(1000);
    EQ(ret("XZG/ir/dev/2/state"), "");
    OK(!ir_dev_clear_id() && !ir_pub_busy() && live(HA) == 0);

    // the builders with what the devices of devices.h do not have
    const ir_disc_ctx_t c = {.base = "XZG", .id = "XZG-1A2B", .tx = true};
    ir_key_t k[] = {{.k = "power", .preset = 1}, {.k = "s1", .preset = 2}, {.k = "fan", .preset = 3}, {.k = "s2_x", .preset = 4}, {.k = "s2", .preset = 5}};
    ir_dev_full_t d = {.kind = IR_DEV_FAN, .name = "F", .speeds = 1, .nkeys = 5, .keys = k};
    ir_ha_dev(&o, 7, &d, &c);
    OK(!o.fail && !strstr(o.p, "pct_cmd_t") && !strstr(o.p, "osc_") && !strstr(o.p, "\"power\"") && strstr(o.p, "\"S2 x\"") && strstr(o.p, "\"s2\":{")); // s2: not a speed here
    OK(strstr(o.p, "\"fan\":{\"p\":\"button\"") < strstr(o.p, "\"fan\":{\"p\":\"fan\""));
    ir_out_free(&o);
    ir_homed_dev(&o, 7, &d, &c);
    OK(!o.fail && !strstr(o.p, "\"speed\"") && strstr(o.p, "[\"switch\",\"irKey-fan\",\"irKey-s2-x\",\"irKey-s2\"]"));
    ir_out_free(&o);
    d = (ir_dev_full_t){.kind = IR_DEV_AC, .name = "A", .caps = {.modes = 0x3F, .swings = 0xF, .tmin = 16, .tmax = 30, .half = true}};
    ir_ha_dev(&o, 7, &d, &c);
    OK(!o.fail && strstr(o.p, "\"fan_only\"") && strstr(o.p, "\"temp_step\":0.5") && strstr(o.p, "\"swing_modes\":[\"off\",\"vertical\",\"horizontal\",\"both\"]") &&
       !strstr(o.p, "\"fan_mode") && !strstr(o.p, "curr_temp"));
    ir_out_free(&o);
    ir_homed_dev(&o, 7, &d, &c);
    OK(!o.fail && strstr(o.p, "\"dry\",\"fan\"]") && strstr(o.p, "\"swingMode\":{\"type\"") && !strstr(o.p, "fanMode"));
    ir_out_free(&o);
    d.caps = (ir_ac_caps_t){.modes = 5};
    ir_ha_dev(&o, 7, &d, &c);
    OK(!o.fail && !strstr(o.p, "temp") && !strstr(o.p, "swing"));
    ir_out_free(&o);
#if CONFIG_XZG_IR_CLIMATE
    if (ir_ac_name(1)) // a real model, its caps as they are
    {
        d.model = 1;
        ir_ac_caps(1, &d.caps);
        ir_ha_dev(&o, 7, &d, &c);
        OK(!o.fail && strstr(o.p, "\"p\":\"climate\"") && strstr(o.p, "\"modes\":[\"off\","));
        ir_out_free(&o);
    }
#endif
}

static void t_discovery(void)
{
    char t[96];
    t_topics();
    fresh();
    OK(live("") == 0);
    ir_mqtt_on_connect();
    mq("cmd/save", "{\"name\":\"TV power\",\"timings\":[9000,-4500,562]}");
    mq("cmd/save", "{\"name\":\"Fan \\\"1\\\"\",\"timings\":[9000,-4500,562]}");
    const int before = s_pubs;
    run(1000);
    OK(s_pubs - before <= 5 + 4); // 5 configs per second + status / lists
    run(4000);
    golden("ha_ir_tx.json", ret(HA "infrared/XZG-1A2B/ir_tx/config"));
    golden("ha_ir_rx.json", ret(HA "infrared/XZG-1A2B/ir_rx/config"));
    golden("ha_ir_state.json", ret(HA "sensor/XZG-1A2B/ir_state/config"));
    golden("homed.json", ret(HOMED));
    golden("status.json", ret("XZG/ir/status")); // without the lists of protocols
    golden("presets.json", ret("XZG/ir/presets"));
    OK(live(HA) == 3 && ir_store_disc() == (IR_DISC_HA | IR_DISC_HOMED | IR_DISC_CLEAN));
    for (int i = 0; i < 7; i++) // a new installation: the old entities are not even cleared
    {
        snprintf(t, sizeof(t), HA "%s/config", OLD[i]);
        OK(!ret(t));
    }
    // presets are not announced
    int n = s_pubs;
    mq("cmd/delete", "1");
    run(2000);
    OK(!ir_store_clear_id() && !ir_pub_busy() && live(HA) == 3 && s_pubs - n <= 4);
    mq("cmd/save", "{\"name\":\"TV power\",\"timings\":[9000,-4500,562]}"); // id 3

    // update from version 0.2 with these entities, preset 3 deleted before the first connection
    ir_store_set_disc(IR_DISC_HA | IR_DISC_HOMED);
    for (int i = 0; i < 7; i++)
    {
        snprintf(t, sizeof(t), HA "%s/config", OLD[i]);
        if (i == 5) strcpy(t, HA "button/XZG-1A2B/ir_p3/config"); // presets 2 and 3
        b_pub(t, "{}", 2, 0, 1);
    }
    OK(live(HA) == 3 + 7);
    boot(true, true);
    mq("cmd/delete", "3");
    OK(ir_store_clear_id() == 3);
    ir_mqtt_on_connect();
    run(700);
    boot(true, true); // restart in the middle
    OK(!(ir_store_disc() & IR_DISC_CLEAN));
    ir_mqtt_on_connect();
    run(5000);
    OK(live(HA) == 3 && !ir_store_clear_id() && ir_store_disc() == (IR_DISC_HA | IR_DISC_HOMED | IR_DISC_CLEAN));
    boot(true, true);
    broker_wipe();
    ir_mqtt_on_connect();
    run(5000);
    OK(live(HA) == 3 && !ret(HA "select/XZG-1A2B/ir_preset/config") && !ret(HA "button/XZG-1A2B/ir_p2/config")); // only once
    // the same with Home Assistant switched off after the update
    ir_store_set_disc(IR_DISC_HA | IR_DISC_HOMED);
    b_pub(HA "button/XZG-1A2B/ir_p2/config", "{}", 2, 0, 1);
    s_ha = false;
    boot(true, true);
    ir_mqtt_on_connect();
    run(5000);
    OK(live(HA) == 0 && ir_store_disc() == IR_DISC_HOMED);
    s_ha = true;
    run(3000);

    // birth message after a wiped broker
    broker_wipe();
    ir_mqtt_on_ha_birth();
    run(3000);
    OK(live(HA) == 3);
    // other prefix, then switched off
    add_devices();
    run(3000);
    OK(live(HA) == 6);
    s_hap = "ha2";
    run(8000);
    OK(live(HA) == 0 && live("ha2/") == 6);
    s_ha = s_homed = false;
    run(5000);
    OK(live("ha2/") == 0 && live("homed/") == 0 && ir_store_disc() == 0);
    s_ha = s_homed = true;
    run(5000);
    OK(live("ha2/") == 6 && live("homed/") == 4);
    // receiver removed, then both pins
    s_hap = "homeassistant";
    fresh();
    ir_mqtt_on_connect(); run(4000);
    boot(true, false); ir_mqtt_on_connect(); run(4000);
    OK(live(HA) == 2 && !*ret(HA "infrared/XZG-1A2B/ir_rx/config") && !strstr(ret(HOMED), "\"learn\":"));
    boot(false, false); ir_mqtt_on_connect(); run(4000);
    OK(live(HA) == 0 && live("homed/") == 0 && ir_store_disc() == 0 && !ir_pub_busy());
    // never used: nothing is published and no directory is made
    fresh();
    boot(false, false);
    n = s_pubs;
    ir_mqtt_on_connect();
    run(3000);
    struct stat sb;
    OK(s_pubs == n && !ir_pub_busy() && stat(s_root_, &sb) != 0);
    t_discovery_dev();
    t_discovery_lamp();
    fresh(); // the discovery io back
}
