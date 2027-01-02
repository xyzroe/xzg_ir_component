#pragma once
// Internal interfaces. Everything here except ir_out / ir_json / ir_code runs in one task (the worker): no locks.
#include "xzg_ir.h"
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif

// ---- protocols: the only place that knows the build switch; without it the calls below disappear ----
#if CONFIG_XZG_IR_PROTOCOLS
#include "ir_proto.h"
#else
static inline int ir_proto_find(const char *name, int len) { return 0; }
static inline const char *ir_proto_name(int id) { return NULL; }
static inline bool ir_proto_has_data(int id) { return false; }
static inline const char *ir_proto_check(const ir_proto_t *p) { return "noProtocols"; }
static inline const char *ir_proto_encode(const ir_proto_t *p, ir_code_t *out) { return "noProtocols"; }
static inline bool ir_proto_decode(const int32_t *t, int n, ir_proto_t *out) { return false; }
static inline uint32_t ir_proto_hash(const ir_proto_t *p) { return 0; }
#endif

// ---- growing text buffer ----
typedef struct { char *p; size_t n, cap; bool fail; } ir_out_t;
void ir_out_raw(ir_out_t *o, const char *s);
void ir_out_mem(ir_out_t *o, const char *s, size_t n);
void ir_out_str(ir_out_t *o, const char *s);              // quoted + escaped
void ir_out_fmt(ir_out_t *o, const char *fmt, ...) __attribute__((format(printf, 2, 3))); // < 128 bytes
// received: all that is known, "timings":[..],"modulation":..[,"protocol":..]; else the stored form with "times", timings only when raw
void ir_out_code(ir_out_t *o, const ir_code_t *c, bool received);
void ir_out_proto(ir_out_t *o, const ir_proto_t *p);      // ,"protocol":..,"address":..,"command":.. or "data":".."
void ir_out_words(ir_out_t *o, const char *const *words, unsigned mask); // ["cool","dry"]: word n for bit n
void ir_out_free(ir_out_t *o);

// ---- codes: inside the component every code has timings; proto says what they mean ----
const char *ir_code_check(const ir_code_t *c);            // NULL = good, else reason
int64_t ir_code_air_us(const ir_code_t *c);               // with repeats and pauses
int64_t ir_timings_us(const int32_t *t, int n);
bool ir_code_copy(ir_code_t *dst, const ir_code_t *src);  // frees dst first
void ir_code_free(ir_code_t *c);
const char *ir_code_encode(ir_code_t *c);                 // proto -> timings, n, modulation, times when 0; no proto: nothing
bool ir_code_repeats(const ir_code_t *c, const int32_t *t, int n); // the code is this frame, once or repeated
uint32_t ir_frame_hash(const int32_t *t, int n);          // first frame, only shorter / same / longer: hardly depends on the tolerance
bool ir_frames_equal(const int32_t *a, int na, const int32_t *b, int nb);
// RMT words (level bit 15/31, 15 bit us) -> timings: starts and ends with a mark. Returns the count, capped at max.
int ir_symbols_to_timings(const uint32_t *sym, int nsym, int32_t *out, int max);
// timings -> RMT words, piece by piece, used by the encoder callback
#define IR_PIECE_US 32767
#define IR_LEAD_US 500                                     // a frame of one or two marks is only noise when it starts shorter
typedef struct { const ir_code_t *c; int i, rep; int32_t rem; bool on, gap; } ir_gen_t;
void ir_gen_init(ir_gen_t *g, const ir_code_t *c);
bool ir_gen_half(ir_gen_t *g, uint32_t *half);            // false = finished

// ---- requests ----
enum { IR_H_TIMINGS = 1, IR_H_MOD = 2, IR_H_TIMES = 4, IR_H_ID = 8, IR_H_NAME = 16, IR_H_LAST = 32,
       IR_H_PROTO = 64, IR_H_ADDR = 128, IR_H_CMD = 256, IR_H_DATA = 512 }; // PROTO + TIMINGS: a received code, timings are used
typedef struct { // the irXxx settings are read by ir_json_settings()
    unsigned has;
    ir_code_t code;
    ir_proto_t proto;
    int id;
    bool last, raw;
    char name[IR_NAME_BYTES + 1];
} ir_req_t;
const char *ir_json_req(const char *js, int len, ir_req_t *r); // JSON object -> request, NULL = good; ir_req_free() always
void ir_req_free(ir_req_t *r);
const char *ir_json_settings(const char *js, int len, ir_settings_t *s);
bool ir_json_is_object(const char *js, int len);
bool ir_json_int(const char *js, int len, int *v);         // the whole text is one whole number
bool ir_json_text(const char *js, int len, char *out, size_t cap); // JSON string or plain text; false = too long
bool ir_name_clean(char *name);                            // trims; false = not 1-32 characters of valid UTF-8
bool ir_text_clean(char *s, int max);                      // the same with another number of characters
bool ir_settings_ok(const ir_settings_t *s);
// reader for the files of the devices
typedef struct { const char *p, *e; } ir_rd_t;
typedef const char *(*ir_field_fn)(ir_rd_t *r, const char *key, void *arg); // must read the value; NULL = good, else reason
const char *ir_rd_object(const char *js, int len, ir_field_fn fn, void *arg); // the whole text is one object
bool ir_rd_ch(ir_rd_t *r, char c);
bool ir_rd_word(ir_rd_t *r, const char *w);
int ir_rd_str(ir_rd_t *r, char *out, size_t cap);          // 1 = read, 0 = too long, -1 = bad; out may be the text itself
bool ir_rd_num(ir_rd_t *r, long *v, int mul);
bool ir_rd_skip(ir_rd_t *r);
int ir_word(const char *const *words, const char *s, int len); // -1 = unknown
// payload of press and set, also the saved states
enum { IR_S_ON = 1, IR_S_OSC = 2, IR_S_SPEED = 4, IR_S_MODE = 8, IR_S_LAST = 16, IR_S_TEMP = 32, IR_S_FAN = 64, IR_S_SWING = 128,
       IR_S_BR = 256, IR_S_CT = 512, IR_S_SYNC = 1024, IR_S_ON_TGL = 2048, IR_S_OSC_TGL = 4096 }; // BR << i: lv[i]; SYNC: take the state, send nothing; *_TGL: "toggle" (resolved by ir_dev_plan)
typedef struct {
    unsigned has;
    int dev;                                               // 0 = missing
    char k[20];
    bool on, osc;
    uint8_t speed, mode, last, t2, fan, swing, lv[2];
} ir_devset_t;
const char *ir_json_devset(const char *js, int len, ir_devset_t *q);

// ---- presets ----
#define IR_PROTO_OFF 255 // protocol preset in a build without protocols: listed, cannot be used
typedef struct {
    uint16_t id, n;
    uint32_t modulation, size;
    uint32_t hash, address, command; // hash: of the protocol code, else ir_frame_hash()
    uint8_t times, proto;            // proto 0 = raw
    bool ha;                         // config to send
    char *name;
} ir_preset_t;
enum { IR_DISC_HA = 1, IR_DISC_HOMED = 2, IR_DISC_CLEAN = 4 }; // CLEAN: no configs of version 0.2 and older are left
void ir_store_open(const char *root, int max, uint32_t max_bytes, size_t (*fs_free)(void));
void ir_store_close(void);                                 // host tests: forget everything
bool ir_store_ready(void);
int ir_store_count(void);
ir_preset_t *ir_store_at(int i);                           // ascending ids, NULL = end
ir_preset_t *ir_store_id(int id);
ir_preset_t *ir_store_name(const char *name);
uint32_t ir_store_bytes(void);
int ir_store_next_id(void);
const char *ir_store_load(int id, ir_code_t *c);
const char *ir_store_put(int *id, const char *name, const ir_code_t *c); // *id 0 = create, returns the new id
const char *ir_store_remove(int id);
int ir_store_clear_id(void);                               // deleted preset whose HA config must be cleared, 0 = none
void ir_store_cleared(int id);
unsigned ir_store_disc(void);                              // discovery that was announced (IR_DISC_*)
void ir_store_set_disc(unsigned bits);
// other files in the same directory
char *ir_store_read(const char *file, size_t head, size_t *len); // malloc'd: head free bytes, text, zero; NULL = none
const char *ir_store_write(const char *file, const char *data, size_t len);
void ir_store_unlink(const char *file);
uint32_t ir_store_cost(uint32_t size);                     // bytes in max_bytes; 0 = no file
bool ir_store_room(uint32_t size, uint32_t was);           // a file may grow from was (0 = new) to size
const char *ir_store_new_id(void);                         // ir_store_next_id() is used up

// ---- virtual devices: what core/ir_dev.h does not need to show ----
#define IR_DEV_CODES 3                                     // most codes of one set: fan power, speed, osc
uint32_t ir_dev_bytes(void);
int ir_dev_gap_ms(int id); // the press gap of a device file, 0 = default
const char *ir_dev_plan(const ir_devset_t *q, bool press, ir_code_t c[IR_DEV_CODES], uint8_t times[IR_DEV_CODES], int *n); // the codes to send, each times[i] presses; free them always
bool ir_dev_commit(int id);                                // the planned state is true now; false = it is the old one
bool ir_dev_received(int id, const ir_proto_t *p);         // true = the state changed
void ir_dev_models(ir_out_t *o);                           // answer of ac_models
void ir_dev_identify(ir_out_t *o, const ir_proto_t *p);    // [{"model":..,"state":{..}}], NULL = none
bool ir_core_sending(void);

// ---- command layer ----
void ir_core_init(const xzg_ir_config_t *cfg, bool tx, bool rx);
const char *ir_core_exec(const char *name, const char *js, int len, bool async, ir_out_t *out); // reason or NULL
const char *ir_core_send(ir_code_t *c);                   // xzg_ir_send(): takes the memory
void ir_core_reject(const char *cmd, const char *reason);
void ir_core_frame(const int32_t *t, int n, int64_t start_us, bool cut);
void ir_core_tx_done(void);
void ir_core_tick(void);
void ir_core_rx_no_mem(void);                              // no memory for the receiver: learning ends with an error
bool ir_core_busy(void);                                   // short ticks wanted
bool ir_core_tx(void);
bool ir_core_rx(void);
bool ir_core_continuous(void);                             // receiver fitted and irRxPub on
bool ir_core_wanted(void);                                 // reception wanted: continuous or learning
bool ir_core_listen(void);                                 // the receiver has to run now: wanted and not muted by a sending
uint32_t ir_core_mute_ms(void);                            // time until the mute ends, 0 = not muted, UINT32_MAX = sending
void ir_core_status(ir_out_t *o, bool lists);               // lists: with the names of the protocols (2 KB, only for GET)
void ir_core_presets(ir_out_t *o);
void ir_core_notify(const char *event, const char *json);
void ir_core_settings(ir_settings_t *s);                   // any task
bool ir_core_set_settings(const ir_settings_t *s);         // any task

// ---- MQTT side ----
void ir_pub_connect(void);
void ir_pub_birth(void);
void ir_pub_event(const char *json, size_t n);
void ir_pub_received(const char *json, size_t n);
void ir_pub_status(void);                                  // changed: sent by the tick, also to the browser
void ir_pub_presets(int id);                               // list changed; id = preset whose name changed or 0
void ir_pub_dev(int id, bool removed);                     // device list changed; id = saved device or 0; removed: it lost keys or changed its kind
void ir_pub_dev_state(int id);
void ir_pub_tick(void);
bool ir_pub_busy(void);

// ---- provided by the platform (driver/ir_task.c, host tests: stubs) ----
uint32_t ir_now_ms(void);
int64_t ir_now_us(void);
bool ir_drv_send(const ir_code_t *c, uint8_t duty);        // c stays valid until ir_core_tx_done()
void ir_lock(void);
void ir_unlock(void);
// queues for the worker, any task
bool ir_post_cmd(const char *name, const char *js, int len, const char *reject);
void ir_post_connect(bool birth);
