#!/usr/bin/env python3
"""GL-free A/B of raw provenance omission using exact current capture/closure code.

This is an integration experiment, not a renderer patch or pixel test. It
fails on changed extraction anchors so it cannot silently test obsolete code.
"""
import hashlib
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def segment(s, start, end):
    lo = s.index(start)
    return s[lo:s.index(end, lo)]


def production():
    interp = (ROOT / "native/render/interp.c").read_text(encoding="utf-8")
    render = (ROOT / "native/render/render.c").read_text(encoding="utf-8")
    integrated = "int interp_cap_raw_enabled(void)" in interp
    eye_masks = "static int ip_temporal_eye(" in interp
    parts = [
        "#define DVR_PROBE_RAW_SWITCH " + str(int(integrated)),
        "#define DVR_PROBE_EYE_MASKS " + str(int(eye_masks)),
        segment(interp, "static void *xrealloc(", "static const char *const FB_NAME"),
        segment(interp, "enum { REC_ENTRY", "static unsigned g_out_tex;"),
        "#define DVR_PROBE_TEMPORAL 1\n" + segment(interp, "static DvrTemporalTag g_temporal_exec;", "typedef struct { uintptr_t address;"),
        "static InterpPerf g_perf;\nstatic size_t g_arena_max, g_stage_max;\nstatic int g_seed_on = 1;\n",
        segment(interp, "static void ip_tref_add(", "/* ================================================================== fence timeline"),
        segment(interp, "__attribute__((noinline)) int interp_capturing(", "/* ================================================================== submissions"),
        segment(interp, "static __attribute__((noinline)) void ip_closure(", "static __attribute__((noinline)) int ip_submission_seal("),
        segment(render, "#define OP_LEN(m)", "/* hash_bytes multiplies"),
        segment(render, "typedef struct {\n    int32_t vp[4], sc[4];", "static void rcap_state("),
        segment(render, "typedef struct {\n    uintptr_t ptr;\n    int32_t type, count, stride, array;", "/* Never waits: the render lock"),
    ]
    if integrated:
        parts.insert(5, "static int g_raw_on,g_range_on=1; static void ip_cfg_load(void) {}")
    if eye_masks:
        parts.append(segment(interp, "static int ip_temporal_eye(", "int interp_replay_temporal_pair("))
    return "\n".join(parts)


def main():
    code = production()
    print("capture_source_sha256=" + hashlib.sha256(code.encode()).hexdigest(), flush=True)
    with tempfile.TemporaryDirectory(prefix="dvr-replay-provenance-") as tmp:
        d = Path(tmp)
        (d / "dvr_capture_exact.inc").write_text(code, encoding="utf-8")
        exe = d / "probe"
        subprocess.run(["clang-19", "-m32", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-Wno-unused-function", "-Wno-unused-variable", "-I" + str(d),
                        "-Inative/render", "tools/dvr_replay_provenance_probe.c", "-o", str(exe)],
                       cwd=ROOT, check=True, timeout=60)
        subprocess.run([str(exe)], cwd=ROOT, check=True, timeout=60)


if __name__ == "__main__":
    main()
