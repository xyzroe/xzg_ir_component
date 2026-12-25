#pragma once
#include "freertos/FreeRTOS.h"
#include "../core/ir_int.h"
esp_err_t ir_rmt_start(const xzg_ir_config_t *cfg, bool *tx, bool *rx); // first error; the other direction may still work
void ir_rmt_poll(void);   // worker task: finished sends and received frames -> ir_core_*
void ir_task_wake_isr(BaseType_t *woken);
