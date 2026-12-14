#!/bin/bash
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d /tmp/dvr-roomvis-detached.XXXXXX)
trap 'rm -rf "$tmp"' EXIT
src=decomp/src/ghidra_fallback/ghidra_analyzed5_v4
${CC:-clang-19} -m32 -std=gnu11 -O2 -pthread -fno-strict-aliasing -ftrivial-auto-var-init=zero \
    -Wno-int-conversion -Wno-incompatible-pointer-types -Wno-deprecated-non-prototype \
    -Inative/include -Idecomp/include tools/tests/dvr_roomvis_detached_test.c \
    native/compilefix/func_0023328C.c native/compilefix/func_00233370.c \
    native/compilefix/func_001300D4.c native/compilefix/func_004CEF4C.c \
    "$src/004/func_004CE0BC.c" "$src/004/func_004D0A60.c" \
    -Wl,--wrap=func_00233370 -o "$tmp/detached_test"
ulimit -c 0
"$tmp/detached_test" > "$tmp/result.log" 2>&1 || { tail -30 "$tmp/result.log"; exit 1; }
test "$(grep -c '^DVR_ROOMVIS_SPHERE_DETACHED:' "$tmp/result.log")" = 2250
test "$(grep -c '^DVR_ROOMVIS_SPHERE_ADMISSION:' "$tmp/result.log")" = 1
tail -2 "$tmp/result.log"
