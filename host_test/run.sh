#!/bin/sh
# Host tests with address and undefined behaviour sanitizers, all builds: protocols + climate, protocols, neither (BUILDS="11": only that one)
set -e
cd "$(dirname "$0")"
mkdir -p build
part() { [ -f "../core/$1.c" ] && echo "../core/$1.c" || echo "stub/$1_stub.c"; } # stand-in until the real file is there
for B in ${BUILDS:-11 10 00}; do
    P=${B%?} C=${B#?}
    F="-std=gnu11 -g -O1 -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Wno-missing-field-initializers -fsanitize=address,undefined -DIR_HOST_TEST -DCONFIG_XZG_IR_PROTOCOLS=$P -DCONFIG_XZG_IR_CLIMATE=$C -Istub -I../include -I../core"
    CODEC=
    [ "$P" = 1 ] && CODEC=../core/ir_proto.c
    [ "$C" = 1 ] && CODEC="$CODEC $(part ir_ac)"
    echo "protocols $P, climate $C: $CODEC $(part ir_dev)"
    ${CC:-cc} $F -include fault.h -c ../core/ir_store.c -o build/ir_store.o
    ${CC:-cc} $F -o build/test_ir test_ir.c build/ir_store.o $CODEC ../core/ir_code.c ../core/ir_json.c ../core/ir_cmd.c $(part ir_dev) ../mqtt/*.c ../api/ir_http.c
    ./build/test_ir
    python3 -c '
import glob, json
for f in glob.glob("golden/*.json") + ["build/export.json"]: json.load(open(f))
print("golden files and export are valid JSON")'
done
