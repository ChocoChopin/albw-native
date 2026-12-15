#!/usr/bin/env bash
# Production-linked CPU-only mock-GL gate. No ROM, GPU, stage or headset.
set -euo pipefail
cd "$(dirname "$0")/.."
TMP=$(mktemp -d /tmp/dvr-command-native.XXXXXX)
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/sdl_stub/SDL3" "$TMP/progbin"
# The mock implements the actual SDL calls. Reuse the existing CI header.
sed -n '/^#ifndef ALBW_CI_SDL_STUB_H$/,/^#endif$/p' tools/run_host_tests.sh > "$TMP/sdl_stub/SDL3/SDL.h"
printf '\ntypedef void *SDL_GLContext;\n' >> "$TMP/sdl_stub/SDL3/SDL.h"
sed -n '/ALBW_PROGBIN_BLOCK_BEGIN/,/ALBW_PROGBIN_BLOCK_END/p' native/platform/platform.c > "$TMP/progbin/progbin_block.inc"
CC=${CC:-gcc}
if [[ ${DVR_NATIVE_STRICT_EGL:-0} == 1 ]]; then
    "$CC" -m64 -std=gnu11 -O1 -Wall -Wextra -Wno-unused-parameter -fno-strict-aliasing -fms-extensions \
        -DALBW_TEST_HOOKS -DDVR_NATIVE_STRICT_EGL -Inative/include -I"$TMP/progbin" -I"$TMP/sdl_stub" \
        native/render/render.c native/render/interp.c native/render/spec_key.c native/render/prog_cache.c \
        native/render/dvr_command_native.c native/render/dvr_command_source.c native/render/dvr_command_journal.c \
        native/render/fraglight.c native/render/prim.c native/render/effects.c native/render/font.c \
        native/render/texdecode.c native/render/h3d.c native/sdk/gr.c native/render/test/interp_sandbox_test.c \
        native/render/dvr_stream_commands.c native/render/dvr_stream_journal.c native/render/dvr_stream_state.c \
        native/render/dvr_stream_transforms.c native/render/dvr_stream_semantics.c native/render/dvr_stream_gl.c \
        -lEGL -lm -lpthread -o "$TMP/native_strict_egl"
    LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=llvmpipe LP_NUM_THREADS=1 EGL_PLATFORM=surfaceless "$TMP/native_strict_egl"
    exit
fi
for arch in ${DVR_TEST_ARCHES:-32 64}; do
    # gfx overlays 4-byte guest pointers. GCC's 64-bit ABI cannot express
    # ALBW_GP; the native low-4GB build uses clang -fms-extensions instead.
    if [[ "$arch" == 32 ]]; then
        "$CC" -m32 -std=gnu11 -fsyntax-only -Inative/include -I"$TMP/sdl_stub" native/sdk/gfx.c native/sdk/h3d.c
    elif command -v clang >/dev/null; then
        clang -m64 -std=gnu11 -fms-extensions -fsyntax-only -Inative/include -I"$TMP/sdl_stub" native/sdk/gfx.c native/sdk/h3d.c
    else
        echo 'gfx.c 64-bit syntax check unavailable: clang required (mock renderer still tested with GCC)' >&2
    fi
    "$CC" -m"$arch" -std=gnu11 -Wall -Wextra -Werror -fsyntax-only -Inative/include -I"$TMP/sdl_stub" native/render/dvr_command_native.c native/render/dvr_command_journal.c native/render/dvr_command_source.c
    "$CC" -m"$arch" -std=gnu11 -O1 -Wall -Wextra -Wno-unused-parameter -fno-strict-aliasing -fms-extensions \
        -DALBW_TEST_HOOKS -Inative/include -I"$TMP/progbin" -I"$TMP/sdl_stub" \
        native/render/render.c native/render/interp.c native/render/spec_key.c native/render/prog_cache.c \
        native/render/dvr_command_native.c native/render/dvr_command_source.c native/render/dvr_command_journal.c \
        native/render/fraglight.c native/render/prim.c native/render/effects.c native/render/font.c \
        native/render/texdecode.c native/render/h3d.c native/sdk/gr.c native/render/test/interp_sandbox_test.c \
        -lm -lpthread -o "$TMP/interp_sandbox_test$arch"
    "$TMP/interp_sandbox_test$arch"
done
