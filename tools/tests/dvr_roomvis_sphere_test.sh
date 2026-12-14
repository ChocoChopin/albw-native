#!/bin/bash
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d /tmp/dvr-roomvis-sphere.XXXXXX)
trap 'rm -rf "$tmp"' EXIT
${CC:-clang-19} -m32 -std=gnu11 -O2 -Wall -Wextra -Werror -pthread \
    -fno-strict-aliasing -Inative/include -Idecomp/include \
    tools/tests/dvr_roomvis_sphere_test.c \
    native/compilefix/func_0023328C.c native/compilefix/func_00233370.c \
    native/compilefix/func_002333F4.c native/compilefix/func_00233450.c \
    native/compilefix/func_00232F40.c native/compilefix/func_004CEF4C.c \
    native/compilefix/func_004CF600.c -lm -o "$tmp/sphere_test"
"$tmp/sphere_test"
