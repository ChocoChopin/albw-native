#!/usr/bin/env python3
"""Compile actual native transfer/fill/lookup code against a GL event fixture.

No game, GPU, or performance measurement. The fixture observes calls,
resource identities, and logical side effects, not rendered pixels.
"""
import hashlib
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def segment(s, start, end):
    lo = s.index(start)
    return s[lo:s.index(end, lo)]


def function(s, start):
    lo = s.index(start)
    return s[lo:s.index("\n}", lo) + 2]


def main():
    r = (ROOT / "native/render/render.c").read_text(encoding="utf-8")
    types = "\n".join([
        segment(r, "#define VEC_PUSH(", "/* ================================================================== widescreen"),
        segment(r, "typedef struct {\n    uintptr_t mem;\n    size_t bytes;", "typedef struct { uintptr_t start, end; uint32_t value; int bits; } PendingFill;")
        + "typedef struct { uintptr_t start, end; uint32_t value; int bits; } PendingFill;",
        r[r.index("static int surf_wide_shape("):].splitlines()[0],
        r[r.index("static int sph("):].splitlines()[0],
    ])
    functions = "\n".join([
        segment(r, "static Surface *surface_at(", "static GLuint fbo_for("),
        segment(r, "static void clear_surface(Surface *s, uint32_t value, int bits) {", "/* ================================================================== display images"),
        function(r, "static Display *display_at("),
        function(r, "static Surface *display_image("),
        function(r, "int render_transfer("),
        function(r, "void render_block_copy("),
        function(r, "int render_display_shown("),
        function(r, "int render_dvr_display_image("),
        function(r, "int render_read_surface("),
    ])
    # fill_color is outside the clear_surface segment. Extract its real body too.
    if "fill_color(s->fmt" in functions:
        functions = function(r, "static void fill_color(") + "\n" + functions
    print("native_observer_source_sha256=" + hashlib.sha256((types+functions).encode()).hexdigest(), flush=True)
    with tempfile.TemporaryDirectory(prefix="dvr-native-observer-") as tmp:
        d = Path(tmp)
        (d / "observer_types.inc").write_text(types, encoding="utf-8")
        (d / "observer_functions.inc").write_text(functions, encoding="utf-8")
        exe = d / "probe"
        subprocess.run(["clang-19", "-m32", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-Wno-unused-function", "-I" + str(d), "-Inative/render",
                        "tools/dvr_native_observer_probe.c", "-o", str(exe)], cwd=ROOT, check=True, timeout=60)
        subprocess.run([str(exe)], cwd=ROOT, check=True, timeout=60)


if __name__ == "__main__":
    main()
