#!/usr/bin/env python3
"""Numerical parity against the actual pinned RT64 math and HLSL++.

Temporary test-only sources, no runtime dependency, no game/GPU/benchmark.
RT64 source blobs are checked against the pinned repository tree.
"""
import hashlib
import io
from pathlib import Path
import subprocess
import tarfile
import tempfile
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
RT64 = "d9817c68ffd7328cd0af383af124971489366e18"
HLSLPP = "6f5274c66132e8f951c400103d897582b8f21491"
BLOBS = {
    "rt64_math.cpp": "c20fb512183d37e0f11867186c573e779002187d",
    "rt64_math.h": "f55504865f3f82174ac7e4b914993160088431c5",
    "rt64_hlslpp.h": "1450565f17ca2edfaefd5904af750e81d98cf2de",
    # The common header only provides the upstream includes/types.
    "rt64_common.h": "f79adbf6ab28222f5f53290a86ef774f7afbfc8d",
}


def get(url):
    with urllib.request.urlopen(url, timeout=40) as response:
        return response.read()


def blob(data):
    return hashlib.sha1(b"blob " + str(len(data)).encode() + b"\0" + data).hexdigest()


def main():
    with tempfile.TemporaryDirectory(prefix="dvr-rt64-reference-") as name:
        d = Path(name)
        for file, expected in BLOBS.items():
            data = get(f"https://raw.githubusercontent.com/rt64/rt64/{RT64}/src/common/{file}")
            actual = blob(data)
            if expected is not None and actual != expected:
                raise RuntimeError(f"{file}: wrong source blob {actual}")
            (d / file).write_bytes(data)
            print(f"rt64 {file} blob={actual}", flush=True)
        archive = get(f"https://codeload.github.com/redorav/hlslpp/tar.gz/{HLSLPP}")
        # Only the pinned header tree is necessary for this reference build.
        archive_sha256 = hashlib.sha256(archive).hexdigest()
        if archive_sha256 != "b6f42de9ff25f24bffe8722a5667d4cde59563887196381ab5e2be10c399a566":
            raise RuntimeError(f"HLSL++ archive changed: {archive_sha256}")
        with tarfile.open(fileobj=io.BytesIO(archive), mode="r:gz") as tar:
            prefix = f"hlslpp-{HLSLPP}/"
            members = [m for m in tar.getmembers() if m.name.startswith(prefix+"include/")]
            tar.extractall(d, members=members, filter="data")
        include = d / f"hlslpp-{HLSLPP}" / "include"
        expected_headers = {
            "hlsl++.h": "28aed5ad7ea799dd0a2197e265524a67012cb0a1",
            "hlsl++/matrix_float.h": "b0bc1061ee5dae42c740398294b0d1f4448937d1",
        }
        # Header archive itself is addressed by the submodule commit.
        for file, expected in expected_headers.items():
            assert blob((include / file).read_bytes()) == expected, file
        print(f"hlslpp={HLSLPP} archive_sha256={hashlib.sha256(archive).hexdigest()}", flush=True)
        exe = d / "reference"
        subprocess.run(["clang++-19", "-m32", "-std=c++17", "-O2", "-msse2", "-DHLSLPP_SCALAR",
                        "-I" + str(d), "-I" + str(include), "-I" + str(ROOT / "native/render"),
                        str(d / "rt64_math.cpp"), str(ROOT / "tools/dvr_rt64_reference_probe.cpp"),
                        "-o", str(exe)], cwd=ROOT, check=True, timeout=120)
        subprocess.run([str(exe)], cwd=ROOT, check=True, timeout=60)


if __name__ == "__main__":
    main()
