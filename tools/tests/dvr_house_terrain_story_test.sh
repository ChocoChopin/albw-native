#!/bin/bash
# Original-ROM host regression; no game or graphics context.
set -eu
rom=${1:?usage: dvr_house_terrain_story_test.sh ORIGINAL_ROM}
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d /tmp/dvr-house-story.XXXXXX)
trap 'rm -rf "$tmp"' EXIT
${CC:-clang-19} -m32 -std=gnu11 -O2 -ffunction-sections -fdata-sections \
    -Wno-pointer-sign -Inative/include -Idecomp/include -Inative/runtime -Inative/assets \
    tools/dvr_house_terrain_story_test.c native/hot/func_004CEA18.c \
    native/assets/romfs.c native/assets/yaz0.c native/assets/sarc.c \
    native/assets/bch.c native/assets/texture.c -Xlinker --gc-sections -lm -pthread \
    -o "$tmp/story"
"$tmp/story" "$rom"
