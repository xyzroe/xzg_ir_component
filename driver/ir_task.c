// Worker task and public API. The task is created for a request and ends when there is nothing left to do. It stays while the
// receiver is wanted (irRxPub, learning) or a code is being sent.
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "ir_dev.h"
#include "ir_rmt.h"

static const char *TAG = "ir";
#define QLEN 12
#define LINGER_MS 3000      // the task ends after this without work
#define LINGER_MAX_MS 30000 // ... also when something could not be published

typedef enum { M_WAKE, M_CMD, M_SEND, M_CONNECT, M_BIRTH } kind_t;
typedef struct {
    kind_t kind;
    char name[16];
    char *js;            // malloc'd copy, or the caller's text when reply is set
    int len;
    const char *reject;
    ir_code_t code;
    ir_reply_t *reply;
    SemaphoreHandle_t sem;
} msg_t;

static QueueHandle_t s_q;
static SemaphoreHandle_t s_mx; // task start / end
static TaskHandle_t s_task;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

uint32_t ir_now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
int64_t ir_now_us(void) { return esp_timer_get_time(); }
void ir_lock(void) { portENTER_CRITICAL(&s_mux); }
void ir_unlock(void) { portEXIT_CRITICAL(&s_mux); }

#if CONFIG_RMT_TX_ISR_CACHE_SAFE || CONFIG_RMT_TX_ISR_HANDLER_IN_IRAM || CONFIG_RMT_RX_ISR_CACHE_SAFE || CONFIG_RMT_RX_ISR_HANDLER_IN_IRAM
IRAM_ATTR
#endif
void ir_task_wake_isr(BaseType_t *woken)
{
    if (s_task) vTaskNotifyGiveFromISR(s_task, woken);
}

static void handle(msg_t *m)
{
    switch (m->kind)
    {
    case M_CMD:
        if (m->reject) { ir_core_reject(m->name, m->reject); break; }
        {
            ir_out_t o = {0};
            const char *e = ir_core_exec(m->name, m->js, m->len, !m->reply, &o);
            if (m->reply)
            {
                if (o.fail) ir_out_free(&o);
                *m->reply = (ir_reply_t){.json = o.p, .reason = o.p ? e : "noMem"};
                xSemaphoreGive(m->sem);
            }
            else
            {
                ir_out_free(&o);
                free(m->js);
            }
        }
        break;
    case M_SEND:
        ir_core_send(&m->code);
        ir_code_free(&m->code); // empty when the queue took it
        break;
    case M_CONNECT: ir_pub_connect(); break;
    case M_BIRTH: ir_pub_birth(); break;
    default: break;
    }
}

static void worker(void *arg)
{
    uint32_t idle_since = ir_now_ms();
    for (;;)
    {
        msg_t m;
        const bool busy = ir_pub_busy() || ir_core_busy();
        // everything that needs the task sends a notification, the queue holds the data
        uint32_t wait = busy ? 50 : 1000;
        const uint32_t mute = ir_core_wanted() ? ir_core_mute_ms() : 0; // then the receiver starts again
        if (mute && mute < wait) wait = mute;
        if (!uxQueueMessagesWaiting(s_q)) ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait) + 1);
        ir_rmt_poll();
        while (xQueueReceive(s_q, &m, 0) == pdTRUE)
        {
            handle(&m);
            ir_rmt_poll();
            idle_since = ir_now_ms();
        }
        ir_core_tick();
        ir_rmt_poll(); // learning timed out or finished, mute over: stop or start the receiver
        const uint32_t idle = ir_now_ms() - idle_since;
        if (ir_core_wanted() || ir_core_sending() || ir_dev_unsaved() || !ir_rmt_off() || idle < LINGER_MS || (ir_pub_busy() && idle < LINGER_MAX_MS)) continue;
        xSemaphoreTake(s_mx, portMAX_DELAY);
        const bool end = !uxQueueMessagesWaiting(s_q);
        if (end) s_task = NULL;
        xSemaphoreGive(s_mx);
        if (end) vTaskDelete(NULL);
    }
}

static bool post(const msg_t *m, TickType_t wait)
{
    if (!s_q) return false;
    // the space check outside of the mutex: a waiting caller must not block the MQTT task
    const TickType_t t0 = xTaskGetTickCount();
    for (;;)
    {
        xSemaphoreTake(s_mx, portMAX_DELAY);
        bool ok = s_task || xTaskCreate(worker, "xzg_ir", CONFIG_XZG_IR_TASK_STACK, NULL, CONFIG_XZG_IR_TASK_PRIO, &s_task) == pdPASS;
        if (ok) ok = xQueueSend(s_q, m, 0) == pdTRUE;
        if (ok) xTaskNotifyGive(s_task);
        xSemaphoreGive(s_mx);
        if (ok) return true;
        if (xTaskGetTickCount() - t0 >= wait) return false;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

bool ir_post_cmd(const char *name, const char *js, int len, const char *reject)
{
    msg_t m = {.kind = M_CMD, .len = len, .reject = reject};
    strlcpy(m.name, name, sizeof(m.name));
    if (!reject)
    {
        if (!s_q || uxQueueMessagesWaiting(s_q) >= QLEN - 4) return false; // room for the error events
        if (!(m.js = malloc(len + 1))) return false;
        if (len) memcpy(m.js, js, len);
        m.js[len] = 0;
    }
    if (post(&m, 0)) return true;
    free(m.js);
    return false;
}

void ir_post_connect(bool birth)
{
    const msg_t m = {.kind = birth ? M_BIRTH : M_CONNECT};
    if (!post(&m, pdMS_TO_TICKS(1000)) && s_q) ESP_LOGW(TAG, "connect event lost");
}

// ---- public API ----
esp_err_t xzg_ir_start(const xzg_ir_config_t *cfg)
{
    static const ir_settings_t def = IR_SETTINGS_DEFAULT;
    if (!cfg) return ESP_ERR_INVALID_ARG;
    if (s_q) return ESP_ERR_INVALID_STATE;
    esp_err_t e = ESP_OK;
    bool tx = false, rx = false;
    xzg_ir_config_t c = *cfg;
    if (!ir_settings_ok(&c.settings)) c.settings = def;
    const bool pins = c.tx_pin >= 0 || c.rx_pin >= 0;
    if (pins && heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) < CONFIG_XZG_IR_MIN_FREE_HEAP)
    {
        ESP_LOGE(TAG, "not started: free heap below %d", CONFIG_XZG_IR_MIN_FREE_HEAP);
        e = ESP_ERR_NO_MEM;
    }
    s_mx = xSemaphoreCreateMutex();
    QueueHandle_t q = xQueueCreate(QLEN, sizeof(msg_t));
    if (!s_mx || !q)
    {
        if (s_mx) vSemaphoreDelete(s_mx);
        if (q) vQueueDelete(q);
        return ESP_ERR_NO_MEM;
    }
    if (pins && !e) e = ir_rmt_start(&c, &tx, &rx);
    ir_core_init(&c, tx, rx);
    s_q = q;
    if (ir_core_wanted())
    {
        const msg_t m = {.kind = M_WAKE}; // creates the task, which starts the receiver
        if (!post(&m, 0)) return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "transmitter %s, receiver %s, %d presets", tx ? "on" : "off", rx ? "on" : "off", ir_store_count());
    return e;
}

esp_err_t xzg_ir_send(const ir_code_t *code)
{
    msg_t m = {.kind = M_SEND};
    if (!code || (!code->proto && ir_code_check(code))) return ESP_ERR_INVALID_ARG;
    if (!s_q || !ir_core_tx()) return ESP_ERR_INVALID_STATE;
    ir_code_t c = *code;
    if (c.proto) c.timings = NULL; // made from the protocol
    if (!ir_code_copy(&m.code, &c)) return ESP_ERR_NO_MEM;
    const char *e = ir_code_encode(&m.code);
    if (!e) e = ir_code_check(&m.code);
    if (!e && post(&m, 0)) return ESP_OK;
    ir_code_free(&m.code);
    return e && strcmp(e, "noMem") ? ESP_ERR_INVALID_ARG : ESP_ERR_NO_MEM;
}

void xzg_ir_get_settings(ir_settings_t *out) { ir_core_settings(out); }
esp_err_t xzg_ir_set_settings(const ir_settings_t *s)
{
    if (!s || !ir_core_set_settings(s)) return ESP_ERR_INVALID_ARG;
    const msg_t m = {.kind = M_WAKE}; // listening may start or stop, and the status changes
    if (!post(&m, pdMS_TO_TICKS(1000)) && s_q) ESP_LOGW(TAG, "settings: no memory for the task, they apply with the next request");
    return ESP_OK;
}

esp_err_t xzg_ir_command(const char *name, const char *json, int len, ir_reply_t *reply)
{
    if (reply) *reply = (ir_reply_t){0};
    if (!s_q || !name || len < 0) return ESP_ERR_INVALID_STATE;
    if (!json) len = 0;
    if (!reply) return ir_post_cmd(name, json, len, len > IR_JSON_MAX ? "tooLong" : NULL) ? ESP_OK : ESP_ERR_NO_MEM;
    if (s_task && xTaskGetCurrentTaskHandle() == s_task) return ESP_ERR_INVALID_STATE; // would wait for itself
    msg_t m = {.kind = M_CMD, .js = (char *)json, .len = len, .reply = reply, .sem = xSemaphoreCreateBinary()};
    if (!m.sem) return ESP_ERR_NO_MEM;
    strlcpy(m.name, name, sizeof(m.name));
    const bool ok = post(&m, pdMS_TO_TICKS(2000));
    if (ok) xSemaphoreTake(m.sem, portMAX_DELAY);
    vSemaphoreDelete(m.sem);
    return ok ? ESP_OK : ESP_ERR_NO_MEM;
}
void xzg_ir_reply_free(ir_reply_t *reply)
{
    free(reply->json);
    reply->json = NULL;
}
