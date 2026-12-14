#!/usr/bin/env bash
# CPU-only, tiny surfaceless Mesa fixture. Do not use the live GPU/headset.
set -euo pipefail
cd "$(dirname "$0")/.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
# The pure fragment-lighting decoder lives in fraglight.c. Its canonical
# SDL-dependent functions are not linked into this fixture. Supply only the
# declaration needed to parse that unused function if SDL3 is unavailable.
mkdir -p "$out/SDL3"
printf '%s\n' 'typedef void (*SDL_FunctionPointer)(void);' 'extern SDL_FunctionPointer SDL_GL_GetProcAddress(const char *);' > "$out/SDL3/SDL.h"
${CC:-cc} -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -ffunction-sections -fdata-sections \
    -I"$out" tools/dvr_scene_executor_egl_test.c native/render/dvr_scene_executor.c native/render/dvr_scene_gl.c \
    native/render/fraglight.c -Wl,--gc-sections -lEGL -lm -pthread -o "$out/test"
LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=llvmpipe LP_NUM_THREADS=1 EGL_PLATFORM=surfaceless "$out/test"
DVR_TEST_H3D_VARIANT=1 LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=llvmpipe LP_NUM_THREADS=1 EGL_PLATFORM=surfaceless "$out/test"
