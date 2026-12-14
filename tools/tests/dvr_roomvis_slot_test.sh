#!/bin/bash
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d /tmp/dvr-roomvis-test.XXXXXX)
trap 'rm -rf "$tmp"' EXIT
${CC:-clang-19} -m32 -std=gnu11 -O2 -Wall -Wextra -Werror -pthread \
    -fno-strict-aliasing -Inative/include \
    tools/tests/dvr_roomvis_slot_test.c \
    native/compilefix/func_002335E0.c native/compilefix/func_00232C04.c \
    native/compilefix/func_001B8048.c native/compilefix/func_001B7E40.c \
    native/compilefix/func_001B7D64.c native/compilefix/func_001B7F54.c -o "$tmp/roomvis_test"
"$tmp/roomvis_test"
