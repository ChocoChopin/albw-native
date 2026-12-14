#!/bin/bash
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d /tmp/dvr-roomvis-original.XXXXXX)
trap 'rm -rf "$tmp"' EXIT
src=decomp/src/ghidra_fallback/ghidra_analyzed5_v4
old=c3b0f1befb376c7d08247dd7f5b720ea0ea054a9:native/compilefix/func_001B7E40.c
if git rev-parse --is-inside-work-tree >/dev/null 2>&1; then
    git show "$old" > "$tmp/original_worker.c"
else
    # Windows worktree .git files contain native drive-letter paths.
    git.exe -C "$(wslpath -w "$PWD")" show "$old" > "$tmp/original_worker.c"
fi
${CC:-clang-19} -m32 -std=gnu11 -O2 -fno-strict-aliasing -fwrapv \
    -Idecomp/include -Inative/compilefix -Dfunc_001B7E40=original_roomvis_update \
    -c "$tmp/original_worker.c" -o "$tmp/original_worker.o"
${CC:-clang-19} -m32 -std=gnu11 -O2 -fno-strict-aliasing -fwrapv \
    -Wno-deprecated-non-prototype -Wno-int-conversion -Wno-incompatible-pointer-types \
    -Inative/include -Idecomp/include tools/tests/dvr_roomvis_original_alloc_test.c \
    native/compilefix/func_002335E0.c native/compilefix/func_00232C04.c \
    native/compilefix/func_001B8048.c native/compilefix/func_001B7E40.c \
    native/compilefix/func_001B7D64.c native/compilefix/func_001B7F54.c \
    native/compilefix/func_001710CC.c \
    "$src/003/func_003FB500.c" "$src/005/func_00522FA4.c" \
    "$src/005/func_00566D08.c" "$src/005/func_00566E28.c" \
    "$src/005/func_005688C0.c" "$src/005/func_00567198.c" "$src/004/func_004CFA28.c" \
    "$tmp/original_worker.o" -lm -o "$tmp/original_alloc_test"
"$tmp/original_alloc_test"
