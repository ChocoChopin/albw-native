#!/usr/bin/env python3
"""Build and run a bounded, GL-free asset preparation experiment in WSL.

Extract the exact production hash and index kernels from this checkout.
No game objects, stage files, save data or live processes are accessed.
Run --bench only in a coordinated noncompeting CPU window.
"""
import argparse
import hashlib
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def kernels():
    s = (ROOT / "native/render/render.c").read_text(encoding="utf-8")
    lo = s.index("#if UINTPTR_MAX > 0xFFFFFFFFu\n#define TH_LANES")
    hi = s.index("static uint64_t tex_bytes_hash", lo)
    il = s.index("static void idx_scan(")
    ih = s.index("/* Frame interpolation:", il)
    return s[lo:hi] + "\n" + s[il:ih]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--compiler", default="clang-19")
    p.add_argument("--arch", choices=("32", "64"), default="32")
    p.add_argument("--rom", type=Path)
    p.add_argument("--bench", action="store_true")
    p.add_argument("--sanitize", action="store_true")
    a = p.parse_args()
    if a.bench and not a.rom:
        p.error("--bench requires --rom")
    if a.bench and a.sanitize:
        p.error("do not benchmark instrumented code")
    code = kernels()
    print("production_kernel_sha256=" + hashlib.sha256(code.encode()).hexdigest(), flush=True)
    with tempfile.TemporaryDirectory(prefix="dvr-cpu-prep-") as tmp:
        d = Path(tmp)
        (d / "dvr_cpu_prep_kernels.inc").write_text(code, encoding="utf-8")
        sources = ["tools/dvr_cpu_prep_probe.c", "native/render/texdecode.c"]
        sources += ["native/assets/" + n + ".c" for n in ("romfs", "sarc", "yaz0", "bch", "texture")]
        flags = ["-m" + a.arch, "-std=gnu11", "-O2", "-Wall", "-Wextra",
                 "-Wno-unused-parameter", "-msse2", "-mfpmath=sse", "-ffp-contract=off",
                 "-fno-strict-aliasing", "-D_FILE_OFFSET_BITS=64", "-pthread"]
        if a.sanitize:
            flags += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
        exe = d / "probe"
        subprocess.run([a.compiler, *flags, "-I" + str(d), "-Inative/assets",
                        "-Inative/render", *sources, "-lm", "-o", str(exe)],
                       cwd=ROOT, check=True, timeout=60)
        args = [str(exe)]
        if a.rom:
            args += ["--bench" if a.bench else "--check", str(a.rom)]
        subprocess.run(args, cwd=ROOT, check=True, timeout=60)


if __name__ == "__main__":
    main()
