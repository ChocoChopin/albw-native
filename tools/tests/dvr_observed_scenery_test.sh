#!/bin/bash
# Original-ROM production registry test; no game/GL or canonical build.
set -eu
rom=${1:?usage: dvr_observed_scenery_test.sh ORIGINAL_ROM}
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d /tmp/dvr-observed-scenery.XXXXXX)
trap 'rm -rf "$tmp"' EXIT
${CC:-clang-19} -m32 -std=gnu11 -O2 -ffunction-sections -fdata-sections \
    -Wno-pointer-sign -Inative/include -Idecomp/include -Inative/runtime -Inative/assets \
    tools/dvr_observed_scenery_test.c native/assets/romfs.c native/assets/yaz0.c \
    native/assets/sarc.c native/assets/bch.c native/assets/texture.c \
    -Xlinker --gc-sections -lm -pthread -o "$tmp/scenery"
"$tmp/scenery" "$rom"
