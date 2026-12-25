#!/bin/sh
# Host tests with address and undefined behaviour sanitizers
set -e
cd "$(dirname "$0")"
mkdir -p build
F="-std=gnu11 -g -O1 -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Wno-missing-field-initializers -fsanitize=address,undefined -DIR_HOST_TEST -Istub -I../include -I../core"
${CC:-cc} $F -include fault.h -c ../core/ir_store.c -o build/ir_store.o
${CC:-cc} $F -o build/test_ir test_ir.c build/ir_store.o ../core/ir_code.c ../core/ir_json.c ../core/ir_cmd.c ../mqtt/*.c ../api/ir_http.c
./build/test_ir
python3 -c '
import glob, json
for f in glob.glob("golden/*.json") + ["build/export.json"]: json.load(open(f))
print("golden files and export are valid JSON")'
