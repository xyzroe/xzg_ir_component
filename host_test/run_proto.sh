#!/bin/sh
# Host tests of the protocol codec with address and undefined behaviour sanitizers, then its size for the build machine
# (the ESP32 size too when xtensa-esp32-elf-gcc is on the PATH)
set -e
cd "$(dirname "$0")"
mkdir -p build
W="-std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Werror=missing-field-initializers -Istub -I../include -I../core"
${CC:-cc} $W -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -o build/test_proto test_proto.c ../core/ir_proto.c
./build/test_proto
${CC:-cc} $W -Os -c ../core/ir_proto.c -o build/ir_proto.o
size build/ir_proto.o
if command -v xtensa-esp32-elf-gcc >/dev/null; then
    xtensa-esp32-elf-gcc $W -Os -mlongcalls -ffunction-sections -fdata-sections -c ../core/ir_proto.c -o build/ir_proto_esp32.o
    xtensa-esp32-elf-size build/ir_proto_esp32.o
fi
