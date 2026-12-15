#!/bin/bash
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d /tmp/dvr-actor-gate.XXXXXX)
trap 'rm -rf "$tmp"' EXIT
ulimit -c 0
${CC:-clang-19} -m32 -std=gnu11 -O2 -Wno-int-conversion -ffunction-sections -fdata-sections \
    -Inative/include -Idecomp/include -Inative/compilefix \
    tools/dvr_indoor_actor_gate_test.c native/hot/func_00151148.c \
    native/hot/func_004BC7BC.c native/hot/func_004CF478.c \
    native/compilefix/func_002C3980.c native/compilefix/func_002C3B08.c \
    decomp/src/ghidra_fallback/ghidra_analyzed5_v4/004/func_004BCAD8.c \
    -Xlinker --gc-sections -pthread -lm -o "$tmp/actor"
"$tmp/actor"
