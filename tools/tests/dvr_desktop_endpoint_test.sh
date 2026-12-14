#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/SDL3"
sed -n '/^#ifndef ALBW_CI_SDL_STUB_H$/,/^#endif$/p' tools/run_host_tests.sh > "$tmp/SDL3/SDL.h"
printf '\ntypedef void *SDL_GLContext;\n' >> "$tmp/SDL3/SDL.h"
sed -n '/ALBW_PROGBIN_BLOCK_BEGIN/,/ALBW_PROGBIN_BLOCK_END/p' native/platform/platform.c > "$tmp/progbin_block.inc"
"${CC:-cc}" -std=gnu11 -O1 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-error=misleading-indentation -Wno-error=sign-compare -fno-strict-aliasing -fms-extensions \
    -ffunction-sections -fdata-sections -DALBW_TEST_HOOKS -Inative/include -I"$tmp" \
    native/render/render.c native/render/fraglight.c native/render/prim.c native/render/effects.c native/render/font.c native/render/texdecode.c native/render/h3d.c \
    native/render/dvr_command_journal.c native/render/dvr_command_native.c native/render/dvr_command_source.c native/render/dvr_stream_commands.c native/render/dvr_stream_journal.c native/render/dvr_stream_state.c native/render/dvr_stream_transforms.c native/render/dvr_stream_semantics.c native/render/dvr_stream_gl.c \
    native/platform/dvr_desktop_composite.c native/platform/dvr_desktop_endpoint.c native/platform/layout.c native/platform/test/dvr_desktop_endpoint_egl_test.c -Wl,--gc-sections -lEGL -lm -lpthread -o "$tmp/test"
LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=llvmpipe LP_NUM_THREADS=1 EGL_PLATFORM=surfaceless "$tmp/test"
