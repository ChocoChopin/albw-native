#!/bin/bash
# Original-ROM host regression. No game process or graphics context.
set -eu
rom=${1:?usage: dvr_sign_bound_test.sh ORIGINAL_ROM}
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d /tmp/dvr-sign-bound.XXXXXX)
trap 'rm -rf "$tmp"' EXIT
for test in registry schedule resource; do
    extra=()
    if [ "$test" = resource ]; then
        extra=(-DDVR_TEST_NATIVE_BINDER native/game/func_003FC460.c
            decomp/src/ghidra_fallback/ghidra_analyzed5_v4/005/func_00564ABC.c)
    fi
    ${CC:-clang-19} -m32 -std=gnu11 -O2 -ffunction-sections -fdata-sections \
        -Wno-pointer-sign -Wno-deprecated-non-prototype \
        -Inative/include -Idecomp/include -Inative/runtime -Inative/assets \
        "tools/dvr_sign_${test}_test.c" native/assets/romfs.c native/assets/yaz0.c \
        native/assets/sarc.c native/assets/bch.c native/assets/texture.c \
        "${extra[@]}" -Xlinker --gc-sections -lm -pthread -o "$tmp/$test"
    "$tmp/$test" "$rom"
done
