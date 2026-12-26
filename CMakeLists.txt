# xzg_ir_component: IR transmitter / receiver (raw timings, protocols) with presets, MQTT, discovery (Home Assistant, HOMEd) and REST API.
# Sources are compiled only when CONFIG_XZG_IR is set; the headers in include/ are always exported.
set(ir_srcs)
if(CONFIG_XZG_IR)
    list(APPEND ir_srcs
        "driver/ir_rmt.c" "driver/ir_task.c"
        "core/ir_code.c" "core/ir_json.c" "core/ir_store.c" "core/ir_cmd.c" "core/ir_dev.c"
        "mqtt/ir_mqtt.c" "mqtt/ir_disc.c" "mqtt/ir_disc_ha.c" "mqtt/ir_disc_homed.c"
        "api/ir_http.c")
    if(CONFIG_XZG_IR_PROTOCOLS)
        list(APPEND ir_srcs "core/ir_proto.c")
    endif()
    if(CONFIG_XZG_IR_CLIMATE)
        list(APPEND ir_srcs "core/ir_ac.c")
    endif()
endif()
idf_component_register(
    SRCS ${ir_srcs}
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "core" "driver" "mqtt"
    REQUIRES esp_common esp_http_server
    PRIV_REQUIRES esp_driver_rmt esp_driver_gpio esp_timer)
