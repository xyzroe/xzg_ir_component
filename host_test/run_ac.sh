#!/bin/sh
# Host tests of the air conditioner models with address and undefined behaviour sanitizers, then their size for the build machine
# (the ESP32 size too when xtensa-esp32-elf-gcc is on the PATH)
set -e
cd "$(dirname "$0")"
mkdir -p build
W="-std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Werror=missing-field-initializers -DCONFIG_XZG_IR_PROTOCOLS=1 -DCONFIG_XZG_IR_CLIMATE=1 -Istub -I../include -I../core"
${CC:-cc} $W -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -DIR_HOST_TEST -o build/test_ac test_ac.c ../core/ir_ac.c ../core/ir_proto.c ../core/ir_json.c ../core/ir_code.c
./build/test_ac
${CC:-cc} $W -Os -c ../core/ir_ac.c -o build/ir_ac.o
size build/ir_ac.o
if command -v xtensa-esp32-elf-gcc >/dev/null; then
    xtensa-esp32-elf-gcc $W -Os -mlongcalls -ffunction-sections -fdata-sections -c ../core/ir_ac.c -o build/ir_ac_esp32.o
    xtensa-esp32-elf-size build/ir_ac_esp32.o
fi
