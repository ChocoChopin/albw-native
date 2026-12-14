#!/usr/bin/env bash
# Headless production-linked capture tests. No game/ROM/GPU.
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/SDL3"
# Use the same SDL declaration stub as the existing standalone host suite.
sed -n '/^#ifndef ALBW_CI_SDL_STUB_H$/,/^#endif$/p' tools/run_host_tests.sh > "$tmp/SDL3/SDL.h"
printf '\ntypedef void *SDL_GLContext;\n' >> "$tmp/SDL3/SDL.h"
sed -n '/ALBW_PROGBIN_BLOCK_BEGIN/,/ALBW_PROGBIN_BLOCK_END/p' native/platform/platform.c > "$tmp/progbin_block.inc"
cc=${CC:-clang}
if ! command -v "$cc" >/dev/null; then cc=gcc; fi
warnings=()
if [[ $(basename "$cc") == gcc ]]; then
    # These diagnostics predate this producer on the native baseline;
    # keep all other diagnostics fatal when using the local GCC fallback.
    warnings=(-Wno-error=misleading-indentation -Wno-error=maybe-uninitialized -Wno-error=sign-compare)
fi
for m in 64 32; do
    if ! printf '#include <stdint.h>\nint main(void){return 0;}\n' | "$cc" -m"$m" -x c - -o "$tmp/probe$m" 2>/dev/null; then
        echo "producer test: no $m-bit toolchain"
        continue
    fi
    "$cc" -m"$m" -std=gnu11 -O1 -Wall -Wextra -Werror "${warnings[@]}" -Wno-unused-parameter -fno-strict-aliasing -fms-extensions \
        -DALBW_TEST_HOOKS -Inative/include -I"$tmp" \
        native/render/render.c native/render/interp.c native/render/spec_key.c native/render/prog_cache.c \
        native/render/fraglight.c native/render/prim.c native/render/effects.c native/render/font.c native/render/texdecode.c \
        native/render/h3d.c native/render/test/interp_sandbox_test.c -lm -lpthread -o "$tmp/interp_sandbox_test$m"
    "$tmp/interp_sandbox_test$m"
done
