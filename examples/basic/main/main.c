// Sends a NEC code every 10 s and prints what the component would publish. The MQTT "client" is a log line and there is no
// filesystem (presets off): replace fake_pub / fake_sub with esp_mqtt_client_* and set .root to a mounted directory.
#include <stdio.h>
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ir_http.h"
#include "ir_mqtt.h"
#include "xzg_ir.h"

static const char *TAG = "example";

static int fake_pub(const char *topic, const char *data, int len, int qos, int retain)
{
    ESP_LOGI(TAG, "%s%s %.*s", topic, retain ? " (retained)" : "", len, data);
    return 0;
}
static int fake_sub(const char *topic, int qos) { ESP_LOGI(TAG, "subscribe %s", topic); return 0; }
static const char *base(void) { return "XZG"; }
static bool yes(void) { return true; }
static const char *ha_prefix(void) { return "homeassistant"; }
static const char *homed_prefix(void) { return "homed"; }
static const char *device_id(void) { return "XZG-IR"; }
static const ir_mqtt_io_t s_io = {.pub = fake_pub, .sub = fake_sub, .base = base};
static const ir_disc_io_t s_disc = {.ha_enabled = yes, .ha_prefix = ha_prefix, .homed_enabled = yes, .homed_prefix = homed_prefix, .device_id = device_id};

void app_main(void)
{
    const xzg_ir_config_t cfg = {.tx_pin = CONFIG_EXAMPLE_IR_TX, .rx_pin = CONFIG_EXAMPLE_IR_RX, .settings = IR_SETTINGS_DEFAULT};
    ir_mqtt_set_io(&s_io);
    ir_disc_set_io(&s_disc);
    ESP_ERROR_CHECK_WITHOUT_ABORT(xzg_ir_start(&cfg));
    ir_mqtt_on_connect();

    // REST API; reachable once a network interface is up
    httpd_handle_t srv = NULL;
    httpd_config_t hc = HTTPD_DEFAULT_CONFIG();
    hc.uri_match_fn = httpd_uri_match_wildcard;
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    if (httpd_start(&srv, &hc) == ESP_OK) ir_http_register(srv, NULL);

    int32_t t[67] = {9000, -4500}; // NEC, address 0x04, command 0x08
    const uint32_t nec = 0xF708FB04;
    for (int i = 0; i < 32; i++)
    {
        t[2 + 2 * i] = 562;
        t[3 + 2 * i] = nec >> i & 1 ? -1687 : -562;
    }
    t[66] = 562;
    const ir_code_t code = {.timings = t, .n = 67, .modulation = 38000, .times = 1};
    for (;;)
    {
        ESP_LOGI(TAG, "send: %s", esp_err_to_name(xzg_ir_send(&code)));
        vTaskDelay(pdMS_TO_TICKS(10000));
    }
}
