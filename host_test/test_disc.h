// Part of test_ir.c: MQTT topics and discovery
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
