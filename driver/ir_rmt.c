// RMT send and receive, 1 us ticks. The receiver is armed again in the interrupt, so that the next frame of a multi-frame
// code (pause 10 ms and more) is not missed. Based on the idea of the ESP-IDF example ir_nec_transceiver (CC0).
#include <string.h>
#include "driver/gpio.h"
#include "driver/rmt_rx.h"
#include "driver/rmt_tx.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "soc/soc_caps.h"
#include "ir_rmt.h"

static const char *TAG = "ir_rmt";
#if CONFIG_RMT_TX_ISR_CACHE_SAFE || CONFIG_RMT_TX_ISR_HANDLER_IN_IRAM
#define TX_ATTR IRAM_ATTR
#else
#define TX_ATTR
#endif
#if CONFIG_RMT_RX_ISR_CACHE_SAFE || CONFIG_RMT_RX_ISR_HANDLER_IN_IRAM
#define RX_ATTR IRAM_ATTR
#else
#define RX_ATTR
#endif

#define BLK SOC_RMT_MEM_WORDS_PER_CHANNEL
#if SOC_RMT_SUPPORT_RX_PINGPONG
#define RX_BUFS 2
#define RX_SYMBOLS (IR_TIMINGS_MAX / 2)
#else
#define RX_BUFS 3 // the frame must fit into the RMT memory of the channel
#endif

// ---- send ----
static rmt_channel_handle_t s_txc;
static rmt_encoder_handle_t s_enc;
static ir_code_t s_code;   // timings belong to the send queue
static ir_gen_t s_gen;
static volatile bool s_done;
static void listen(bool on);

TX_ATTR static size_t encode(const void *data, size_t size, size_t written, size_t room, rmt_symbol_word_t *sym, bool *done, void *arg)
{
    size_t n = 0;
    if (!written) ir_gen_init(&s_gen, &s_code);
    while (n < room)
    {
        uint32_t a, b;
        if (!ir_gen_half(&s_gen, &a)) { *done = true; break; }
        if (!ir_gen_half(&s_gen, &b)) { sym[n++].val = a; *done = true; break; } // length 0 = end
        sym[n++].val = a | b << 16;
    }
    return n;
}

TX_ATTR static bool on_sent(rmt_channel_handle_t ch, const rmt_tx_done_event_data_t *ev, void *arg)
{
    BaseType_t woken = pdFALSE;
    s_done = true;
    ir_task_wake_isr(&woken);
    return woken == pdTRUE;
}

static esp_err_t tx_start(const xzg_ir_config_t *cfg)
{
    rmt_tx_channel_config_t c = {
        .gpio_num = cfg->tx_pin, .clk_src = RMT_CLK_SRC_DEFAULT, .resolution_hz = 1000000,
        .mem_block_symbols = 2 * BLK, .trans_queue_depth = 1, .flags.invert_out = cfg->tx_inverted,
    };
    esp_err_t e = rmt_new_tx_channel(&c, &s_txc);
    if (e == ESP_ERR_NOT_FOUND) { c.mem_block_symbols = BLK; e = rmt_new_tx_channel(&c, &s_txc); }
    if (e) return e;
    const rmt_simple_encoder_config_t ec = {.callback = encode, .min_chunk_size = 1};
    const rmt_tx_event_callbacks_t cb = {.on_trans_done = on_sent};
    if ((e = rmt_new_simple_encoder(&ec, &s_enc)) || (e = rmt_tx_register_event_callbacks(s_txc, &cb, NULL)) || (e = rmt_enable(s_txc)))
    {
        if (s_enc) rmt_del_encoder(s_enc);
        rmt_del_channel(s_txc);
        s_enc = NULL;
        s_txc = NULL;
    }
    else ESP_LOGI(TAG, "send: GPIO%d%s, %u symbols", cfg->tx_pin, cfg->tx_inverted ? " inverted" : "", (unsigned)c.mem_block_symbols);
    return e;
}

bool ir_drv_send(const ir_code_t *code, uint8_t duty)
{
    static const uint8_t dummy = 0;
    if (!s_txc) return false;
    const rmt_carrier_config_t car = {.frequency_hz = code->modulation, .duty_cycle = duty / 100.0f};
    const rmt_transmit_config_t tc = {.loop_count = 0, .flags.eot_level = 0};
    listen(ir_core_listen()); // off before the first pulse, unless irMute is 0
    s_code = *code;
    s_done = false;
    esp_err_t e = rmt_apply_carrier(s_txc, code->modulation ? &car : NULL);
    if (!e) e = rmt_encoder_reset(s_enc);
    if (!e) e = rmt_transmit(s_txc, s_enc, &dummy, 1, &tc);
    if (e) ESP_LOGE(TAG, "send: %s", esp_err_to_name(e));
    return !e;
}

// ---- receive ----
enum { FREE, ARMED, FULL };
typedef struct { rmt_symbol_word_t *sym; uint16_t n; uint8_t idle; volatile uint8_t st; int64_t end; } rx_buf_t;
static rmt_channel_handle_t s_rxc;
static rx_buf_t s_buf[RX_BUFS];
static int s_cap;          // symbols per buffer
static int s_read;         // next buffer to read, frames stay in order
static volatile int s_armed = -1;
static volatile bool s_on; // channel enabled: listening
static int64_t s_since;    // us, enabled
static volatile uint8_t s_idle = 10;
static int32_t *s_t;

RX_ATTR static bool arm(int i)
{
    rx_buf_t *b = &s_buf[i];
    if (!s_on || b->st != FREE) return false;
    const rmt_receive_config_t rc = {.signal_range_min_ns = 2000, .signal_range_max_ns = s_idle * 1000000u};
    b->idle = s_idle;
    b->st = ARMED;
    s_armed = i;
    if (rmt_receive(s_rxc, b->sym, s_cap * sizeof(*b->sym), &rc) == ESP_OK) return true;
    b->st = FREE;
    s_armed = -1;
    return false;
}

RX_ATTR static bool on_received(rmt_channel_handle_t ch, const rmt_rx_done_event_data_t *ev, void *arg)
{
    BaseType_t woken = pdFALSE;
    const int i = s_armed;
    if (i < 0) return false;
    rx_buf_t *b = &s_buf[i];
    b->end = esp_timer_get_time();
    b->n = ev->num_symbols;
    s_armed = -1;
    // noise: use the same buffer again, do not wake anybody. A long mark can be a NEC repeat frame or the start of an AC code
    if (b->n < 3 && (!b->n || !b->sym[0].level0 || b->sym[0].duration0 < IR_LEAD_US))
    {
        b->st = FREE;
        arm(i);
        return false;
    }
    b->st = FULL;
    arm((i + 1) % RX_BUFS); // all full: ir_rmt_poll() arms again
    ir_task_wake_isr(&woken);
    return woken == pdTRUE;
}

static esp_err_t rx_start(const xzg_ir_config_t *cfg)
{
    rmt_rx_channel_config_t c = {
        .gpio_num = cfg->rx_pin, .clk_src = RMT_CLK_SRC_DEFAULT, .resolution_hz = 1000000,
        .mem_block_symbols = 3 * BLK, .flags.invert_in = !cfg->rx_inverted, // mark = 1
    };
    esp_err_t e = rmt_new_rx_channel(&c, &s_rxc);
    while (e == ESP_ERR_NOT_FOUND && c.mem_block_symbols > BLK)
    {
        c.mem_block_symbols -= BLK;
        e = rmt_new_rx_channel(&c, &s_rxc);
    }
    if (e) return e;
    if (!cfg->rx_inverted && GPIO_IS_VALID_OUTPUT_GPIO(cfg->rx_pin)) gpio_pullup_en(cfg->rx_pin); // input-only pins have none
#if SOC_RMT_SUPPORT_RX_PINGPONG
    s_cap = RX_SYMBOLS;
#else
    s_cap = c.mem_block_symbols;
#endif
    const rmt_rx_event_callbacks_t cb = {.on_recv_done = on_received};
    e = rmt_rx_register_event_callbacks(s_rxc, &cb, NULL);
    if (e)
    {
        rmt_del_channel(s_rxc);
        s_rxc = NULL;
    }
    else ESP_LOGI(TAG, "receive: GPIO%d%s, %u symbols", cfg->rx_pin, cfg->rx_inverted ? " active high" : "", (unsigned)c.mem_block_symbols);
    return e;
}

static void rx_free(void) // the receiver is stopped
{
    for (int i = 0; i < RX_BUFS; i++) { free(s_buf[i].sym); s_buf[i].sym = NULL; }
    free(s_t);
    s_t = NULL;
}

static bool rx_alloc(void) // only while reception is wanted, kept over the pauses for sending
{
    if (s_t) return true;
    bool ok = (s_t = malloc(s_cap * 2 * sizeof(*s_t))) != NULL;
    for (int i = 0; i < RX_BUFS; i++) ok &= (s_buf[i].sym = heap_caps_malloc(s_cap * sizeof(rmt_symbol_word_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)) != NULL;
    if (!ok) rx_free();
    return ok;
}

bool ir_rmt_off(void) { return !s_on && !s_t; }

// Runs the receiver only while it is needed. Off: channel disabled, no interrupts, frames not read yet are dropped.
static void listen(bool on)
{
    if (!s_rxc || on == s_on) return;
    if (on)
    {
        if (!rx_alloc()) { ir_core_rx_no_mem(); return; }
        esp_err_t e = rmt_enable(s_rxc);
        if (e) // the interrupt was just finishing a frame during the last rmt_disable()
        {
            rmt_disable(s_rxc);
            e = rmt_enable(s_rxc);
        }
        if (e) return; // next poll
        s_since = esp_timer_get_time();
        s_on = true;
    }
    else
    {
        s_on = false; // the interrupt does not arm any more
        for (int i = 0; i < 5 && rmt_disable(s_rxc) != ESP_OK; i++) vTaskDelay(1); // refused while the interrupt is arming
        vTaskDelay(1); // an interrupt on the other core has ended
        for (int i = 0; i < RX_BUFS; i++) s_buf[i].st = FREE;
        s_armed = -1;
        s_read = 0;
    }
    ESP_LOGD(TAG, "receiver %s", on ? "listening" : "stopped");
}

esp_err_t ir_rmt_start(const xzg_ir_config_t *cfg, bool *tx, bool *rx)
{
    esp_err_t e = ESP_OK, r = ESP_OK;
    if (cfg->rx_pin >= 0) r = rx_start(cfg); // first: it needs the larger block of RMT memory
    if (cfg->tx_pin >= 0) e = tx_start(cfg);
    *tx = s_txc != NULL;
    *rx = s_rxc != NULL;
    if (r) ESP_LOGE(TAG, "receiver GPIO%d: %s", cfg->rx_pin, esp_err_to_name(r));
    if (e) ESP_LOGE(TAG, "transmitter GPIO%d: %s", cfg->tx_pin, esp_err_to_name(e));
    return r ? r : e;
}

void ir_rmt_poll(void)
{
    if (s_done) { s_done = false; ir_core_tx_done(); }
    if (!s_rxc) return;
    ir_settings_t s;
    ir_core_settings(&s);
    s_idle = s.idle; // from the next arming on
    while (s_buf[s_read].st == FULL)
    {
        rx_buf_t *b = &s_buf[s_read];
        const int n = ir_symbols_to_timings((const uint32_t *)b->sym, b->n, s_t, s_cap * 2);
        // the interrupt comes one idle time after the last edge
        const int64_t start = b->end - b->idle * 1000 - ir_timings_us(s_t, n);
        const bool cut = b->n >= s_cap && b->sym[b->n - 1].duration0 && b->sym[b->n - 1].duration1;
        b->st = FREE;
        s_read = (s_read + 1) % RX_BUFS;
        // no silence seen before it: the rest of a code that began while the receiver was off
        if (start < s_since + b->idle * 1000) continue;
        ir_core_frame(s_t, n, start, cut);
    }
    listen(ir_core_listen());
    if (!s_on && s_t && !ir_core_wanted()) rx_free();
    if (s_on && s_armed < 0) arm(s_read); // first time, or every buffer was full
}
