#!/bin/bash
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d /tmp/dvr-roomvis-capacity.XXXXXX)
trap 'rm -rf "$tmp"' EXIT
orig=decomp/src/ghidra_fallback/ghidra_analyzed5_v4
${CC:-clang-19} -m32 -std=gnu11 -O2 -pthread -fno-pie -no-pie -fno-strict-aliasing \
    -Wno-int-conversion -Wno-deprecated-non-prototype -Inative/include -Idecomp/include \
    tools/tests/dvr_roomvis_capacity_test.c native/runtime/pmem.c \
    native/compilefix/func_002330F8.c native/compilefix/func_00233214.c \
    native/compilefix/func_002335E0.c native/compilefix/func_00232C04.c \
    native/compilefix/func_001B8048.c native/compilefix/func_001B7D64.c native/compilefix/func_001B7E40.c \
    "$orig"/002/func_002334E0.c "$orig"/002/func_002335B8.c "$orig"/002/func_00232D34.c \
    "$orig"/001/func_00100118.c "$orig"/001/func_00100950.c "$orig"/001/func_001B80C0.c "$orig"/001/func_001B8100.c \
    -Wl,--wrap=pmem_try_alloc -Wl,--wrap=pmem_free -o "$tmp/capacity_test"
"$tmp/capacity_test"
