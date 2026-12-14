#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Werror \
    native/platform/dvr_desktop_composite.c native/platform/layout.c \
    native/platform/test/dvr_desktop_composite_egl_test.c -lEGL -lm -o "$tmp/test"
LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=llvmpipe LP_NUM_THREADS=1 EGL_PLATFORM=surfaceless "$tmp/test"
