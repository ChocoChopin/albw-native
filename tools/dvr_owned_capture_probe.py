#!/usr/bin/env python3
"""Test production owned H3D upload/capture/arena paths without GL or game."""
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
    i = (ROOT / "native/render/interp.c").read_text(encoding="utf-8")
    r = (ROOT / "native/render/render.c").read_text(encoding="utf-8")
    h = (ROOT / "native/render/h3d.c").read_text(encoding="utf-8")
    # GL calls, resource retirement and final draw publication are fixture
    # boundaries. Upload shadows, generations, invalidation, range append,
    # capture normalization and submission begin/abort are actual source.
    interp = "\n".join([
        function(i, "static void *xrealloc("),
        segment(i, "static uint32_t g_interp_inval_gen", "/* ================================================================== frames */"),
        segment(i, "enum { REC_ENTRY", "static unsigned g_out_tex"),
        "static int g_enabled=1,g_range_on=1; static size_t g_stage_max=8u<<20; static InterpPerf g_perf;",
        i[i.index("static Frame *ip_building("):].splitlines()[0],
        function(i, "static void ip_frame_clear("),
        function(i, "__attribute__((noinline)) void interp_cap_fail("),
        segment(i, "static __attribute__((noinline)) int64_t ip_stage_put(", "static Node *ip_node_new("),
        function(i, "static void ip_perf_fallback("),
        segment(i, "__attribute__((noinline)) void interp_submission_abort(", "/* exact dependency closure"),
        function(i, "static __attribute__((noinline)) int ip_submission_seal("),
    ])
    h3d = "\n".join([
        segment(h, "typedef struct {\n    uintptr_t addr;\n    uint32_t bytes;", "static void *xrealloc("),
        segment(h, "static void vsh_drop(const H3dVtx *v);", "/* ================================================================== GL side */"),
        segment(h, "static size_t vsh_hash(", "/* Index buffer address of a draw:"),
        function(h, "static __attribute__((noinline)) void h3d_interp_capture("),
    ])
    render = "\n".join([
        function(r, "static void rcap_finish(void) {"),
        function(r, "__attribute__((noinline)) void render_cap_ext_draw_owned("),
    ])
    code = interp + "\n" + h3d + "\n" + render
    print("owned_capture_source_sha256=" + hashlib.sha256(code.encode()).hexdigest(), flush=True)
    with tempfile.TemporaryDirectory(prefix="dvr-owned-capture-") as tmp:
        d = Path(tmp)
        for name, part in [("owned_interp.inc", interp), ("owned_h3d.inc", h3d), ("owned_render.inc", render)]:
            (d / name).write_text(part, encoding="utf-8")
        exe = d / "probe"
        subprocess.run(["clang-19", "-m32", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-Wno-unused-variable", "-Wno-unused-function", "-pthread", "-I" + str(d), "-Inative/render",
                        "tools/dvr_owned_capture_probe.c", "-o", str(exe)], cwd=ROOT, check=True, timeout=60)
        subprocess.run([str(exe)], cwd=ROOT, check=True, timeout=60)


if __name__ == "__main__":
    main()
