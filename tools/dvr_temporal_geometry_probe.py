#!/usr/bin/env python3
"""Exact old geometry predicate vs checked interval-union integration."""
import hashlib
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def segment(s, start, end):
    lo = s.index(start)
    return s[lo:s.index(end, lo)]


def main():
    src = (ROOT / "native/render/interp.c").read_text(encoding="utf-8")
    start = src.index("static int ip_temporal_geometry(")
    # Extract just the complete predicate (not later pass/eye helpers).
    end = src.index("\n}", start) + 2
    predicate = src[start:end]
    reported = "InterpTemporalReport *report" in predicate.split("{", 1)[0]
    code = "\n".join([
        "#define DVR_GEOMETRY_REPORT " + str(int(reported)),
        segment(src, "enum { REC_ENTRY", "static Frame g_fr[3]"),
        predicate,
    ])
    print("temporal_geometry_source_sha256=" + hashlib.sha256(code.encode()).hexdigest(), flush=True)
    with tempfile.TemporaryDirectory(prefix="dvr-temporal-geometry-") as tmp:
        d = Path(tmp)
        (d / "geometry_exact.inc").write_text(code, encoding="utf-8")
        exe = d / "probe"
        subprocess.run(["clang-19", "-m32", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-I" + str(d), "-Inative/render", "tools/dvr_temporal_geometry_probe.c", "-o", str(exe)],
                       cwd=ROOT, check=True, timeout=60)
        subprocess.run([str(exe)], cwd=ROOT, check=True, timeout=60)


if __name__ == "__main__":
    main()
