#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"${CC:-cc}" -m32 -std=gnu11 -O1 -fno-strict-aliasing -ffunction-sections -fdata-sections \
    -DALBW_TEST_HOOKS -Inative/include -c native/sdk/h3d.c -o "$tmp/h3d.o"
"${CC:-cc}" -m32 -std=gnu11 -O1 -fno-strict-aliasing -ffunction-sections -fdata-sections \
    -DALBW_TEST_HOOKS -Inative/include "$tmp/h3d.o" native/render/dvr_h3d_lifetime.c native/sdk/test/dvr_rigid_author_test.c \
    -Wl,--gc-sections -lm -lpthread -o "$tmp/test"
"$tmp/test"
"${CC:-cc}" -m32 -std=gnu11 -O1 -fno-strict-aliasing -Idecomp/include -Inative/include -include native/include/gptr.h \
    native/game/func_00330B40.c native/game/func_003308E0.c native/game/func_00170328.c \
    native/sdk/test/dvr_draw_origin_test.c -lm -o "$tmp/origin"
"$tmp/origin"
"${CC:-cc}" -m32 -std=gnu11 -O1 -fno-strict-aliasing -Idecomp/include \
    -Dfunc_0012FC20=func_0012FC20__decomp -c \
    decomp/src/ghidra_fallback/ghidra_analyzed5_v4/001/func_0012FC20.c -o "$tmp/layer_original.o"
for addr in 001321B8 001326D8 00132784; do
    "${CC:-cc}" -m32 -std=gnu11 -O1 -fno-strict-aliasing -Idecomp/include \
        -Dfunc_$addr=func_${addr}__decomp -c \
        "decomp/src/ghidra_fallback/ghidra_analyzed5_v4/001/func_$addr.c" -o "$tmp/$addr.o"
done
"${CC:-cc}" -m32 -std=gnu11 -O1 -fno-strict-aliasing -ffunction-sections -fdata-sections \
    -DALBW_TEST_HOOKS -Inative/include "$tmp/h3d.o" native/render/dvr_h3d_lifetime.c native/sdk/test/dvr_layer_author_test.c \
    "$tmp/layer_original.o" "$tmp/001321B8.o" "$tmp/001326D8.o" "$tmp/00132784.o" \
    -Wl,--gc-sections -lm -lpthread -o "$tmp/layer"
"$tmp/layer"
"${CC:-cc}" -m32 -std=gnu11 -O1 -fno-strict-aliasing -Idecomp/include \
    -Dfunc_0026EC7C=func_0026EC7C__decomp -c \
    decomp/src/ghidra_fallback/ghidra_analyzed5_v4/002/func_0026EC7C.c -o "$tmp/camera_reset.o"
"${CC:-cc}" -m32 -std=gnu11 -O1 -fno-strict-aliasing -Inative/include \
    native/render/dvr_h3d_lifetime.c native/sdk/dvr_h3d_lifecycle.c native/sdk/test/dvr_h3d_lifecycle_test.c \
    "$tmp/camera_reset.o" -lpthread -o "$tmp/lifecycle"
"$tmp/lifecycle"
