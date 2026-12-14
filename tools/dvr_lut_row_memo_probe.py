#!/usr/bin/env python3
"""Exact GL-free fragment-light snapshot/keyed-arena A/B; no timing."""
import hashlib
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def segment(s, start, end):
    lo = s.index(start)
    return s[lo:s.index(end, lo)]


def main():
    fl = (ROOT / "native/render/fraglight.c").read_text(encoding="utf-8")
    ip = (ROOT / "native/render/interp.c").read_text(encoding="utf-8")
    fcode = "\n".join([
        segment(fl, "typedef struct { uintptr_t blob;", "/* ================================================================== execution state"),
        segment(fl, "typedef struct {\n    uint8_t diffuse[3]", "const FLEnv *fraglight_env("),
        segment(fl, "void fraglight_exec(", "/* ================================================================== uniforms"),
        segment(fl, "size_t fraglight_snapshot_size(", "static __attribute__((noinline)) void fl_state_set("),
    ])
    icode = "\n".join([
        segment(ip, "enum { REC_ENTRY", "static unsigned g_out_tex;"),
        segment(ip, "static Frame *ip_building(", "/* ================================================================== fence timeline"),
        segment(ip, "__attribute__((noinline)) void interp_cap_fail(", "__attribute__((noinline)) void interp_cap_chunk("),
        segment(ip, "__attribute__((noinline)) uint32_t interp_cap_keyed(", "const uint8_t *interp_cap_arena("),
    ])
    print("fl_snapshot_source_sha256=" + hashlib.sha256((fcode + "\n" + icode).encode()).hexdigest(), flush=True)
    with tempfile.TemporaryDirectory(prefix="dvr-fl-row-memo-") as tmp:
        d = Path(tmp)
        (d / "fl_exact.inc").write_text(fcode, encoding="utf-8")
        # Wrapper only counts actual calls; extracted keyed body is unchanged.
        (d / "ip_exact.inc").write_text(icode.replace("uint32_t interp_cap_keyed(", "uint32_t fixture_keyed("), encoding="utf-8")
        exe = d / "probe"
        subprocess.run(["clang-19", "-m32", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-Wno-unused-function", "-Wno-unused-variable", "-I" + str(d),
                        "-Inative/render", "tools/dvr_lut_row_memo_probe.c", "-pthread", "-lm", "-o", str(exe)],
                       cwd=ROOT, check=True, timeout=60)
        subprocess.run([str(exe)], cwd=ROOT, check=True, timeout=60)


if __name__ == "__main__":
    main()
