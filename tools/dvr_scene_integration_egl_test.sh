#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/SDL3"
sed -n '/^#ifndef ALBW_CI_SDL_STUB_H$/,/^#endif$/p' tools/run_host_tests.sh > "$tmp/SDL3/SDL.h"
printf '\ntypedef void *SDL_GLContext;\n' >> "$tmp/SDL3/SDL.h"
sed -n '/ALBW_PROGBIN_BLOCK_BEGIN/,/ALBW_PROGBIN_BLOCK_END/p' native/platform/platform.c > "$tmp/progbin_block.inc"
${CC:-cc} -std=gnu11 -O1 -Wall -Wextra -Wno-unused-parameter -fno-strict-aliasing -fms-extensions \
    -DALBW_TEST_HOOKS -Inative/include -I"$tmp" \
    native/render/render.c native/render/interp.c native/render/spec_key.c native/render/prog_cache.c \
    native/render/fraglight.c native/render/prim.c native/render/effects.c native/render/font.c native/render/texdecode.c \
    native/render/h3d.c native/render/dvr_scene_executor.c native/render/dvr_scene_gl.c \
    tools/dvr_scene_integration_egl_test.c -lEGL -lm -lpthread -o "$tmp/test"
LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=llvmpipe LP_NUM_THREADS=1 EGL_PLATFORM=surfaceless "$tmp/test"
