#!/usr/bin/env python3
"""Sealed, matched desktop120 acceptance. Main owns all actual game launches.

The normal producer closure, independent execution, fractional readiness,
successful CPU swap calls and actual raster comparisons are separate evidence.
No physical scanout or input-to-photon claim follows from SwapWindow returns.
The run command uses the existing non-input desktop guard and disposable
fixture; analyze is read-only and never invokes the game or a GPU.
"""
import argparse
from collections import Counter
import hashlib
import json
import math
import os
from pathlib import Path
import re
import shutil
import statistics
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
STAGE = ROOT / "native-dev-builds/staged"
FIXTURE = ROOT / "native-resident-acceptance-data"
WORK = ROOT / "native-dev-builds/desktop120-evidence"
ROM = Path(r"C:\Emulation\ROMs\3DS\00040000000EC400 The Legend of Zelda - A Link Between Worlds (Europe).cci")
GAME = {"ALBW.exe", "albw", "albw.ssmap", "SDL3.dll"}
SEALED = GAME | {"diorama_native_game.exe", "dvr_gl_ring.dll", "openxr_loader.dll"}
LO, HI = 3720, 4440
PRESS = "1800:A,2200:A,2700:A,3820:CRIGHT:6,3880:CLEFT:6,4100:CUP:6,4160:CDOWN:6"
ROUTE = "at 3300;scene 0 26 0 0;at 3540;log;at 4556;log;at 4620;quit"
LAYOUT = {"windows": "joined", "vsync": "auto", "show_fps": "off", "single_screen": "0"}
RASTER_AT = "3819,3820,3821,3822,3879,3880,3881,3882"
CAMERA_RASTER_AT = "3799,3800,3801,3802,3829,3830,3849,3850"
TRACE_LIMIT = 64 * 1024 * 1024
EVIDENCE_LIMIT = 256 * 1024 * 1024
HASH = re.compile(r"[0-9a-f]{64}")
TICKET = ("tick", "scene", "cut", "base_tick", "time_ns", "seal_ns")
FIELDS = {
    "RUN": ("v", "enabled", "refresh_millihz", "interval", "joined", "pace_locked"),
    "END": ("v", "owner_overflow", "worker_overflow"),
    "OFFER": ("frame", *TICKET, "offer_ns", "deadline_ns", "accepted"),
    "NORMAL": ("frame", *TICKET, "kind", "prev_tick", "result", "ready_ns"),
    "ADVANCE": ("frame", *TICKET, "result", "begin_ns", "end_ns"),
    "SOURCE": (*TICKET, "first_ns", "complete_ns", "cpu_ns", "prefixes", "open_events", "total_events"),
    "SAMPLE": ("frame", "tick", "seal_ns", "prev_tick", "alpha_q16", "ready_ns", "deadline_ns", "result"),
    "SWAP": ("seq", "frame", "kind", "tick", "seal_ns", "prev_tick", "alpha_q16",
             "input_ns", "submit_ns", "return_ns", "deadline_ns", "interval", "ok"),
    "RASTER": ("frame", "tick", "seal_ns", "kind", "prev_tick", "alpha_q16",
               "lcd", "width", "height", "file"),
    "RASTER_STATUS": ("requested", "owner_pairs", "worker_pairs", "owner_errors", "worker_errors"),
    "CAMERA": ("frame", "action", "pitch", "distance", "scale", "pan_x", "pan_y"),
    "CAMERA_APPLIED": ("frame", "pitch", "distance", "scale", "pan_x", "pan_y", "view_z"),
}
TEXT = {"kind", "result", "lcd", "sha256", "file", "action"}
FLOAT = {"pitch", "distance", "scale", "pan_x", "pan_y", "view_z"}


def require(ok, message):
    if not ok:
        raise ValueError(message)


def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as f:
        for block in iter(lambda: f.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def hash_bytes(data):
    return hashlib.sha256(data).hexdigest()


def uint(value, key):
    require(re.fullmatch(r"-?[0-9]+", value) is not None, "invalid numeric " + key)
    n = int(value)
    require(-2 <= n <= 2**64 - 1 and (n >= 0 or key == "interval"), "range " + key)
    return n


def kv(line):
    result = {}
    for token in line.split():
        if "=" not in token:
            continue
        key, value = token.split("=", 1)
        require(key and value and key not in result, "duplicate/empty receipt field " + key)
        result[key] = value.rstrip(";")
    return result


def records(log):
    result = {k: [] for k in FIELDS}
    closure = []
    for line in log.splitlines():
        if line.startswith("DVR_COMMAND_CLOSURE: "):
            closure.append(kv(line.split(": ", 1)[1]))
            continue
        if not line.startswith("DVR120_"):
            continue
        tag, sep, body = line.partition(": ")
        kind = tag.removeprefix("DVR120_")
        if kind not in FIELDS:
            continue
        require(sep, "malformed " + tag)
        row = kv(body)
        require(set(FIELDS[kind]) <= row.keys(), "missing fields " + tag)
        parsed = {k: row[k] if k in TEXT else float(row[k]) if k in FLOAT else uint(row[k], k)
                  for k in FIELDS[kind]}
        require(all(math.isfinite(parsed[k]) for k in parsed.keys() & FLOAT), "nonfinite camera receipt")
        if kind == "RASTER" and "sha256" in row:
            parsed["sha256"] = row["sha256"]
        result[kind].append(parsed)
    return result, closure


def unique(rows, key):
    out = {}
    for row in rows:
        k = key(row)
        require(k not in out, "duplicate receipt " + str(k))
        out[k] = row
    return out


def ticket(row):
    return tuple(row[k] for k in TICKET)


def read_perf(text, lo, hi):
    frames, inputs, presents = {}, {}, {}
    for line in text.splitlines():
        p = line.split("\t")
        if p[0] == "I":
            require(len(p) == 7, "bad I row")
            seq, prior, t, held, x, y = map(int, p[1:])
            require(seq not in inputs and seq > 0 and t > 0, "duplicate/invalid I")
            inputs[seq] = (prior, t, held, x, y)
        elif p[0] in ("V", "F"):
            require(len(p) >= 7, "short perf row")
            f = int(p[1])
            # Include prior exact return for the first measured native interval.
            if not lo - 1 <= f < hi:
                continue
            if p[0] == "V":
                require(len(p) == 7 and f not in presents, "duplicate/invalid V")
                presents[f] = tuple(map(int, p[2:]))
            else:
                require(len(p) >= 9 and f not in frames, "duplicate/invalid F")
                stamp, area, prev, flags, period = map(int, p[2:7])
                dur, busy = map(float, p[7:9])
                require(not flags & 1 and period > 0 and all(math.isfinite(x) and x >= 0 for x in (dur, busy)),
                        "discontinuous/invalid F")
                frames[f] = (stamp, area, prev, flags, period, dur, busy)
    require(set(frames) == set(presents) == set(range(lo - 1, hi)), "missing full native F/V interval")
    result = {}
    prev_seq = 0
    for f in range(lo - 1, hi):
        seq, prior, stamp, submit, ret = presents[f]
        fr = frames[f]
        require(seq in inputs and inputs[seq][:2] == (prior, stamp) and seq > prev_seq and
                prior == f - 1 and 0 < stamp <= submit <= ret and fr[0] == submit, "bad I/V/F lineage")
        if f > lo - 1:
            require(result[f - 1]["return_ns"] <= stamp, "input precedes prior native return")
        prev_seq = seq
        result[f] = dict(input_ns=stamp, submit_ns=submit, return_ns=ret,
                         input_identity=inputs[seq][2:], area=fr[1], previous_area=fr[2],
                         flags=fr[3], period_ns=fr[4], frame_ms=fr[5], busy_ms=fr[6])
    return result


def stats(values):
    v = sorted(values)
    if not v:
        return {"n": 0}
    return dict(n=len(v), mean=statistics.mean(v), p50=statistics.median(v),
                p95=v[math.ceil(.95 * len(v)) - 1], p99=v[math.ceil(.99 * len(v)) - 1], max=v[-1])


def analyze_timing(log, perf, mode, lo=LO, hi=HI):
    """Analyze CPU timing only. No fabricated output from aggregate counters."""
    require(mode in ("off", "closure", "on"), "timing mode")
    r, closure = records(log)
    p = read_perf(perf, lo, hi)
    require(all(x["area"] == 25 and x["previous_area"] == 25 for x in p.values()),
            "native timing outside original FieldLight26 fixture")
    require(len(r["RUN"]) == 1, "missing or duplicate DVR120_RUN")
    require(len(r["END"]) == 1 and r["END"][0] == dict(v=1, owner_overflow=0, worker_overflow=0),
            "missing terminal or overflowed desktop120 receipt buffer")
    require(not r["RASTER"] and r["RASTER_STATUS"] == [
        dict(requested=0, owner_pairs=0, worker_pairs=0, owner_errors=0, worker_errors=0)],
        "raster capture attempted in timing cell or missing terminal raster status")
    run = r["RUN"][0]
    require(run["v"] == 1 and run["enabled"] == int(mode == "on") and run["joined"] == 1,
            "run configuration differs")
    hz = run["refresh_millihz"] / 1000
    locked = 119 < hz < 121 and abs(run["interval"]) == 2 and run["pace_locked"] == 1
    require(hz > 0, "missing refresh")
    period = 1e9 / hz
    all_offers = unique(r["OFFER"], lambda x: x["frame"])
    offers = {f: x for f, x in all_offers.items() if lo - 1 <= f < hi}
    source = unique(r["SOURCE"], lambda x: x["tick"])
    source_by_frame = {}
    if source:
        original = unique((x for x in all_offers.values() if x["tick"]), lambda x: x["tick"])
        last = None
        for x in r["SOURCE"]:
            o = original.get(x["tick"])
            require(o and ticket(o) == ticket(x) and x["tick"] and
                    0 < x["time_ns"] <= x["first_ns"] <= x["complete_ns"] and
                    x["seal_ns"] <= x["complete_ns"] and
                    0 <= x["cpu_ns"] <= x["complete_ns"] - x["first_ns"] and
                    0 <= x["open_events"] <= x["total_events"] and x["total_events"] > 0 and
                    bool(x["prefixes"]) == bool(x["open_events"]), "invalid original source execution receipt")
            require(not last or x["tick"] > last["tick"], "duplicate/reordered source execution")
            if x["base_tick"]:
                require(last and x["base_tick"] == last["tick"] and x["tick"] == last["tick"] + 1 and
                        x["scene"] == last["scene"] and x["cut"] == last["cut"], "orphan source delta")
            source_by_frame[o["frame"]] = x
            last = x
    normal = unique((x for x in r["NORMAL"] if x["result"] == "executed"), lambda x: x["frame"])
    advance = unique((x for x in r["ADVANCE"] if x["result"] == "executed"), lambda x: x["frame"])
    require(not (r["NORMAL"] and r["ADVANCE"]), "mixed production and exact validation execution")
    require(all(x["result"] in ("executed", "pending", "rejected", "needs_root", "duplicate",
                                "ready", "stale", "unavailable") for x in r["ADVANCE"]), "unknown resident result")
    for f, a in advance.items():
        o = all_offers.get(f)
        require(o and o["accepted"] == 1 and ticket(a) == ticket(o) and
                0 < a["time_ns"] <= a["seal_ns"] <= o["offer_ns"] <= a["begin_ns"] <= a["end_ns"],
                "resident advance differs from original offer")
        if source:
            s = source_by_frame.get(f)
            require(s and ticket(s) == ticket(a) and s["complete_ns"] <= a["end_ns"],
                    "presentation authorization lacks actual source execution")
    samples = unique((x for x in r["SAMPLE"] if x["result"] == "ready"), lambda x: x["frame"])
    require(all(x["result"] in ("executed", "pending", "rejected", "needs_root", "duplicate",
                                "ready", "stale", "unavailable") for x in r["NORMAL"]), "unknown normal result")
    require(all(x["result"] in ("ready", "pending", "expired", "rejected", "dropped", "unavailable", "stale")
                for x in r["SAMPLE"]), "unknown sample result")
    swaps = [x for x in r["SWAP"] if lo - 1 <= x["frame"] < hi]
    require(swaps and all(x["kind"] in ("native", "midpoint") and x["ok"] in (0, 1) for x in swaps),
            "missing/invalid per-swap receipt")
    swaps.sort(key=lambda x: x["seq"])
    require(all(b["seq"] == a["seq"] + 1 and b["submit_ns"] >= a["return_ns"] and
                b["frame"] >= a["frame"] for a, b in zip(swaps, swaps[1:])), "swap sequence/time gap")
    require(all(0 < x["submit_ns"] <= x["return_ns"] for x in swaps), "invalid swap timestamp")
    exact = unique((x for x in swaps if x["kind"] == "native"), lambda x: x["frame"])
    mids = unique((x for x in swaps if x["kind"] == "midpoint"), lambda x: x["frame"])
    require(set(exact) == set(range(lo - 1, hi)), "missing native swap")
    require(all(x["ok"] for x in exact.values()), "native swap failed")
    if mode != "on":
        require(not mids and not normal and not advance and not source and not samples, "disabled control executed independent presentation")
    else:
        require(set(offers) == set(range(lo - 1, hi)), "missing complete offer ledger")
    # Producer totals are intentionally kept separate from actual independent execution.
    producer = None
    if mode != "off":
        ends = [x for x in closure if x.get("kind") == "end"]
        require(len(ends) == 1, "missing terminal producer closure")
        producer = {k: int(ends[0][k]) for k in ("normal_roots", "normal_deltas", "rejected_roots",
                                               "rejected_deltas", "longest_chain")}
        require(all(v >= 0 for v in producer.values()), "bad closure totals")
    # Normal execution may occur asynchronously; only actual unique successes
    # establish its own chain. READY/PENDING status alone never increments it.
    counts, total_counts = Counter(), Counter()
    last = None
    for f, x in sorted(normal.items()):
        require(x["tick"] and 0 < x["time_ns"] <= x["seal_ns"] <= x["ready_ns"],
                "normal execution has invalid ticket/time")
        if x["kind"] == "root":
            require(x["base_tick"] == x["prev_tick"] == 0, "root has predecessor")
        else:
            require(x["kind"] == "delta" and last and x["tick"] == last["tick"] + 1 and
                    x["base_tick"] == x["prev_tick"] == last["tick"] and x["scene"] == last["scene"] and
                    x["cut"] == last["cut"] and x["time_ns"] > last["time_ns"], "orphan/cut normal delta")
        require(f in all_offers and ticket(x) == ticket(all_offers[f]) and all_offers[f]["accepted"] == 1,
                "normal ticket/offer differs")
        last = x
        total_counts[x["kind"]] += 1
        if lo <= f < hi:
            counts[x["kind"]] += 1
    if producer:
        require(total_counts["root"] <= producer["normal_roots"] and
                total_counts["delta"] <= producer["normal_deltas"], "independent execution exceeds sealed producer closure")
    for f, x in samples.items():
        if not lo <= f < hi:
            continue
        execution = advance if r["ADVANCE"] else normal
        n, o = execution.get(f), offers.get(f)
        prev = execution.get(f - 1)
        require(n and prev and o and x["tick"] == n["tick"] and x["seal_ns"] == n["seal_ns"] and
                x["prev_tick"] == prev["tick"] and n["tick"] == prev["tick"] + 1 and
                n["scene"] == prev["scene"] and n["cut"] == prev["cut"] and
                x["alpha_q16"] == 32768 and x["deadline_ns"] == o["deadline_ns"] and
                (n["begin_ns"] <= x["ready_ns"] <= n["end_ns"] and n["base_tick"] == prev["tick"]
                 if r["ADVANCE"] else n["ready_ns"] <= x["ready_ns"]) and
                x["ready_ns"] < x["deadline_ns"], "unproved/late fractional output")
    native_gaps, all_gaps, pad_submit, pad_return = [], [], [], []
    split_gaps, opportunity_ms, seal_age_ms, ready_slack_ms, midpoint_pad_ms = [], [], [], [], []
    actual_midpoints = []
    early, accepted = 0, 0
    for f in range(lo - 1, hi):
        n, v = exact[f], p[f]
        require(n["input_ns"] == v["input_ns"] and n["submit_ns"] == v["submit_ns"] and
                n["return_ns"] == v["return_ns"] and n["alpha_q16"] in (0, 65536),
                "native swap does not match perf V")
        if f == lo - 1:
            continue
        prior = exact[f - 1]
        native_gaps.append((n["return_ns"] - prior["return_ns"]) / 1e6)
        pad_submit.append((n["submit_ns"] - v["input_ns"]) / 1e6)
        pad_return.append((n["return_ns"] - v["input_ns"]) / 1e6)
        o = offers.get(f)
        if o:
            require(o["accepted"] in (0, 1), "bad offer admission")
            require((o["tick"], o["seal_ns"]) == (n["tick"], n["seal_ns"]), "native ticket differs from offer")
            if o["tick"]:
                require(0 < o["time_ns"] <= o["seal_ns"] <= o["offer_ns"] <= n["submit_ns"], "invalid offer time")
                seal_age_ms.append((o["seal_ns"]-prior["return_ns"])/1e6)
            else:
                require(not o["accepted"] and not o["deadline_ns"], "unavailable ticket admitted")
            if o["deadline_ns"]:
                previous_offer = offers.get(f - 1)
                require(previous_offer and previous_offer["tick"] and o["tick"] == previous_offer["tick"] + 1 and
                        o["scene"] == previous_offer["scene"] and o["cut"] == previous_offer["cut"] and
                        o["base_tick"] in (0, previous_offer["tick"]) and
                        o["offer_ns"] < o["deadline_ns"] and
                        abs(o["deadline_ns"] - (prior["return_ns"] + period - 1_000_000)) <= 1000,
                        "offer crossed cut or deadline")
                early += 1
                accepted += o["accepted"]
                opportunity_ms.append((o["deadline_ns"]-o["offer_ns"])/1e6)
                if f in samples:
                    ready_slack_ms.append((o["deadline_ns"]-samples[f]["ready_ns"])/1e6)
        m = mids.get(f)
        if m:
            require(mode == "on" and m["ok"] in (0, 1) and o and m["tick"] == n["tick"] and
                    m["seal_ns"] == n["seal_ns"] and m["prev_tick"] == prior["tick"] and
                    m["alpha_q16"] == 32768 and m["interval"] == 1 and m["input_ns"] == v["input_ns"],
                    "midpoint swap lineage")
            s = samples.get(f)
            require(s and m["deadline_ns"] == s["deadline_ns"] and s["ready_ns"] <= m["submit_ns"] < m["deadline_ns"] and
                    prior["return_ns"] <= m["submit_ns"] and m["return_ns"] <= n["submit_ns"],
                    "unready/late/reordered midpoint swap")
            if m["ok"]:
                require(n["interval"] == 1, "split native interval differs")
                actual_midpoints.append(f)
                pair = ((m["return_ns"] - prior["return_ns"]) / 1e6,
                        (n["return_ns"] - m["return_ns"]) / 1e6)
                split_gaps.extend(pair)
                all_gaps.extend(pair)
                midpoint_pad_ms.append((m["return_ns"]-v["input_ns"])/1e6)
            else:
                all_gaps.append(native_gaps[-1])
        else:
            all_gaps.append(native_gaps[-1])
        if locked and not (m and m["ok"]):
            require(abs(n["interval"]) == 2, "native fallback did not retain two-refresh interval")
    elapsed = (exact[hi - 1]["return_ns"] - exact[lo - 1]["return_ns"]) / 1e9
    require(elapsed > 0, "invalid measured duration")
    native_hz = (hi - lo) / elapsed
    present_hz = (hi - lo + len(actual_midpoints)) / elapsed
    native_misses = sum(x > 2.5 * period / 1e6 for x in native_gaps)
    native_early = sum(x < 1.5 * period / 1e6 for x in native_gaps)
    split_irregular = sum(not .5 * period / 1e6 <= x <= 1.5 * period / 1e6 for x in split_gaps)
    worker = None
    if mode == "on":
        summaries = [kv(s.split(": ", 1)[1]) for s in log.splitlines()
                     if s.startswith("DVR_DESKTOP120: worker_exit=")]
        require(len(summaries) == 1, "missing terminal independent worker status")
        worker = {k: int(summaries[0][k]) for k in ("worker_exit", "swap_fail", "restore_fail", "missed_deadline")}
        require(all(v >= 0 for v in worker.values()), "invalid worker summary")
    submission_rows = [kv(s.split(": ", 1)[1]) for s in log.splitlines()
                       if s.startswith("DVR_COMMAND_SUBMISSION: ")]
    require(len(submission_rows) <= 1, "duplicate producer submission audit")
    submission = {k: int(v) for k, v in submission_rows[0].items()} if submission_rows else None
    if submission:
        require(0 <= submission["root_requests"] <= submission["published_at_completion"] <=
                submission["completions"] <= submission["dispatches"], "invalid producer submission audit")
    return dict(mode=mode, frames=[lo, hi], native_hz=native_hz, cpu_swap_return_hz=present_hz,
                locked_120=locked, native_missed_refresh_intervals=native_misses,
                native_early_intervals=native_early,
                native_over_33ms=sum(x > 1000 / 30 for x in native_gaps),
                native_return_ms=stats(native_gaps), all_return_ms=stats(all_gaps),
                pad_to_native_submit_ms=stats(pad_submit), pad_to_native_return_ms=stats(pad_return),
                busy_ms=stats([p[f]["busy_ms"] for f in range(lo, hi)]),
                producer_closure=producer, independent_execution=dict(counts),
                independent_execution_total=dict(total_counts), worker=worker,
                resident_advances=len(source) if source else len(advance),
                resident_execution_ms=stats([x["cpu_ns"]/1e6 for f,x in source_by_frame.items() if lo <= f < hi]) if source else
                    stats([(x["end_ns"]-x["begin_ns"])/1e6 for f,x in advance.items() if lo <= f < hi]),
                source_before_seal=sum(x["first_ns"]<x["seal_ns"] for x in source.values()) if source else None,
                source_open_frames=sum(bool(x["prefixes"]) for x in source.values()) if source else None,
                source_open_events=sum(x["open_events"] for x in source.values()) if source else None,
                source_total_events=sum(x["total_events"] for x in source.values()) if source else None,
                source_finalization_after_seal_ms=stats([(x["complete_ns"]-x["seal_ns"])/1e6 for f,x in source_by_frame.items() if lo <= f < hi]),
                resident_authorization_ms=stats([(x["end_ns"]-x["begin_ns"])/1e6 for f,x in advance.items() if lo <= f < hi]) if source else None,
                producer_submission=submission,
                normal_statuses=dict(Counter(x["result"] for x in r["NORMAL"] if lo <= x["frame"] < hi)),
                early_opportunities=early, admitted_early_offers=accepted,
                fractional_ready=sum(lo <= f < hi for f in samples),
                fractional_statuses=dict(Counter(x["result"] for x in r["SAMPLE"] if lo <= x["frame"] < hi)),
                midpoint_presented=len(actual_midpoints), midpoint_frames=actual_midpoints,
                midpoint_failed=sum(not x["ok"] for f, x in mids.items() if lo <= f < hi),
                split_irregular_intervals=split_irregular, split_return_ms=stats(split_gaps),
                seal_after_previous_return_ms=stats(seal_age_ms),
                offer_deadline_budget_ms=stats(opportunity_ms), sample_deadline_slack_ms=stats(ready_slack_ms),
                pad_to_midpoint_return_ms=stats(midpoint_pad_ms),
                split_fraction=len(actual_midpoints)/(hi-lo),
                native_60_cpu_cadence=locked and 59 <= native_hz <= 61 and not native_misses and not native_early,
                cpu_120_cadence=locked and 119 <= present_hz <= 121 and len(actual_midpoints)/(hi-lo) >= .99 and
                    not split_irregular and worker is not None and not worker["worker_exit"] and
                    not worker["restore_fail"] and not worker["missed_deadline"],
                input_identity=[list(p[f]["input_identity"]) for f in range(lo, hi)],
                area_identity=[[p[f]["area"], p[f]["previous_area"]] for f in range(lo, hi)],
                scope="CPU swap returns; physical scanout and input-to-photon unproved")


def compare_timing(a, b, max_added_p99_ms=None):
    require(a["mode"] in ("off", "closure") and b["mode"] == "on", "control order")
    require(a["frames"] == b["frames"] and a["input_identity"] == b["input_identity"] and
            a["area_identity"] == b["area_identity"], "matched native input/route differs")
    metrics = ("native_return_ms", "pad_to_native_submit_ms", "pad_to_native_return_ms", "busy_ms")
    changes = {k: {q: b[k][q] - a[k][q] for q in ("p50", "p95", "p99", "max")} for k in metrics}
    latency = changes["pad_to_native_return_ms"]["p99"]
    return dict(control=a["mode"], added_ms=changes,
                native_miss_delta=b["native_missed_refresh_intervals"]-a["native_missed_refresh_intervals"],
                max_added_p99_ms=max_added_p99_ms,
                latency_target_met=None if max_added_p99_ms is None else latency <= max_added_p99_ms,
                cpu_cadence_target_met=a["native_60_cpu_cadence"] and b["native_60_cpu_cadence"] and
                b["cpu_120_cadence"] and b["native_missed_refresh_intervals"] <= a["native_missed_refresh_intervals"],
                scope="matched CPU timing only; raster and display acceptance separate")


CAMERA_KEYS = ("pitch", "distance", "scale", "pan_x", "pan_y")
CAMERA_ACTIONS = {**{f: "tilt_zoom" for f in range(3800, 3812)}, 3830: "wheel", 3850: "pan", 3870: "reset"}


def analyze_camera(log):
    """Verify actual deterministic control path and renderer application.

    The neutral fast path returns the original view; its renderer receipt
    must still confirm the reset. Camera exercise runs are diagnostics,
    never clean timing cells.
    """
    r, _ = records(log)
    actions = unique(r["CAMERA"], lambda x: x["frame"])
    applied = unique(r["CAMERA_APPLIED"], lambda x: x["frame"])
    require({f: x["action"] for f, x in actions.items()} == CAMERA_ACTIONS,
            "missing/extra camera action receipts")
    close = lambda a, b: abs(a-b) <= 2e-5
    neutral = dict(pitch=0., distance=1.35, scale=1., pan_x=0., pan_y=0.)
    prior = neutral
    for f in sorted(actions):
        row = actions[f]
        action = row["action"]
        if action == "tilt_zoom":
            require(row["pitch"] > prior["pitch"] and row["distance"] < prior["distance"] and
                    all(close(row[k], prior[k]) for k in ("scale", "pan_x", "pan_y")),
                    "tilt/zoom did not change native camera state")
        elif action == "wheel":
            require(not close(row["scale"], prior["scale"]) and
                    all(close(row[k], prior[k]) for k in ("pitch", "distance", "pan_x", "pan_y")),
                    "wheel did not change world scale only")
        elif action == "pan":
            require(not close(row["pan_x"], prior["pan_x"]) and not close(row["pan_y"], prior["pan_y"]) and
                    all(close(row[k], prior[k]) for k in ("pitch", "distance", "scale")),
                    "middle pan did not change native camera state")
        else:
            require(all(close(row[k], neutral[k]) for k in CAMERA_KEYS), "reset did not restore neutral state")
        actual = applied.get(f)
        require(actual and all(close(actual[k], row[k]) for k in CAMERA_KEYS),
                "camera action not applied to native view")
        prior = row
    # Require each state to survive to subsequent actual renderer calls,
    # including the neutral path before and after the deterministic reset.
    expected = dict(neutral)
    for f in range(3799, 3873):
        if f in actions:
            expected = actions[f]
        actual = applied.get(f)
        require(actual and all(close(actual[k], expected[k]) for k in CAMERA_KEYS),
                "missing or inconsistent applied camera lifetime")
    require(len({round(applied[f]["view_z"], 6) for f in range(3800, 3812)}) > 1,
            "tilt/zoom had no applied view change")
    require(set(applied) <= set(range(3799, 3873)), "unexpected applied camera frame")
    return dict(actions=[actions[f] for f in sorted(actions)],
                applied=[applied[f] for f in sorted(applied)], camera_target_met=True,
                scope="deterministic native camera actions and applied view; actual raster separate")


def ppm_rgb(path, width, height):
    require(path.is_file() and not path.is_symlink() and 0 < width <= 8192 and 0 < height <= 8192,
            "invalid raster file")
    size = width * height * 3
    require(path.stat().st_size <= size + 4096, "oversized raster")
    with path.open("rb") as f:
        require(f.readline(64).strip() == b"P6", "not RGB8 PPM")
        require(f.readline(64).split() == [str(width).encode(), str(height).encode()] and
                f.readline(64).strip() == b"255", "raster dimensions/format")
        raw = f.read(size + 1)
    require(len(raw) == size, "raster length differs")
    return raw


def analyze_raster(log, folder, expected_frames=None):
    r, _ = records(log)
    require(r["END"] == [dict(v=1, owner_overflow=0, worker_overflow=0)],
            "missing terminal or overflowed raster receipt buffer")
    require(len(r["RUN"]) == 1 and r["RUN"][0]["v"] == 1 and r["RUN"][0]["enabled"] == 1,
            "missing enabled raster run receipt")
    require(len(r["RASTER_STATUS"]) == 1, "missing terminal raster status")
    status = r["RASTER_STATUS"][0]
    require(not status["owner_errors"] and not status["worker_errors"], "raster capture error")
    rows = unique(r["RASTER"], lambda x: (x["frame"], x["kind"], x["lcd"]))
    require(rows, "no raster evidence")
    normal = unique((x for x in r["NORMAL"] if x["result"] == "executed"), lambda x: x["frame"])
    samples = unique((x for x in r["SAMPLE"] if x["result"] == "ready"), lambda x: x["frame"])
    offers = unique(r["OFFER"], lambda x: x["frame"])
    frames = sorted({f for f, k, lcd in rows})
    if expected_frames is not None:
        require(frames == sorted(set(expected_frames)), "requested raster frames missing or unexpected")
    require(status["requested"] == status["owner_pairs"] == len(frames) and
            status["worker_pairs"] * 2 == sum(k != "reference" for f, k, lcd in rows) and
            len(rows) >= 4 * len(frames), "incomplete terminal raster pairs")
    images = {}
    used = set()
    for key, x in rows.items():
        require(x["kind"] in ("reference", "normal", "midpoint") and x["lcd"] in ("top", "bottom") and
                Path(x["file"]).name == x["file"] and x["file"] not in used,
                "invalid raster receipt")
        used.add(x["file"])
        raw = ppm_rgb(folder / x["file"], x["width"], x["height"])
        if "sha256" in x:
            require(HASH.fullmatch(x["sha256"]) and hash_bytes(raw) == x["sha256"], "raster RGB digest differs")
        n = normal.get(x["frame"])
        require(n and n["tick"] == x["tick"] and n["seal_ns"] == x["seal_ns"], "raster ticket differs")
        o = offers.get(x["frame"])
        require(o and o["accepted"] == 1 and ticket(o) == ticket(n) and
                0 < n["time_ns"] <= n["seal_ns"] <= o["offer_ns"] <= n["ready_ns"],
                "raster lacks exact executed offer")
        if x["kind"] == "midpoint":
            s = samples.get(x["frame"])
            require(s and s["tick"] == x["tick"] and s["seal_ns"] == x["seal_ns"] and
                    s["prev_tick"] == x["prev_tick"] and x["alpha_q16"] == s["alpha_q16"] == 32768 and
                    n["ready_ns"] <= s["ready_ns"] < s["deadline_ns"] == o["deadline_ns"],
                    "fractional raster lacks ready receipt")
        else:
            require(x["alpha_q16"] == 65536 and x["prev_tick"] == 0, "endpoint raster alpha")
        images[key] = raw
    endpoints, fractional = [], []
    for f in frames:
        for lcd in ("top", "bottom"):
            a = (f, "reference", lcd)
            b = (f, "normal", lcd)
            require(a in rows and b in rows and
                    (rows[a]["width"], rows[a]["height"]) == (rows[b]["width"], rows[b]["height"]),
                    "unpaired endpoint raster")
            require(images[a] == images[b], "independent endpoint RGB differs")
        endpoints.append(f)
        if (f, "midpoint", "top") not in rows and (f, "midpoint", "bottom") not in rows:
            continue
        detail = {}
        for lcd in ("top", "bottom"):
            a, b, m = (f - 1, "normal", lcd), (f, "normal", lcd), (f, "midpoint", lcd)
            require(a in rows and b in rows and m in rows and
                    rows[m]["prev_tick"] == rows[a]["tick"] and rows[b]["tick"] == rows[a]["tick"] + 1 and
                    (rows[a]["width"], rows[a]["height"]) == (rows[b]["width"], rows[b]["height"]) ==
                    (rows[m]["width"], rows[m]["height"]), "fractional raster predecessor/dimensions")
            n, prev = normal[f], normal[f - 1]
            require(n["scene"] == prev["scene"] and n["cut"] == prev["cut"], "fractional raster crossed cut")
            def differences(v, w):
                return sum(v[i:i+3] != w[i:i+3] for i in range(0, len(v), 3))
            detail[lcd] = dict(endpoint_delta=differences(images[a], images[b]),
                               from_previous=differences(images[a], images[m]),
                               from_current=differences(images[b], images[m]))
        fractional.append(dict(frame=f, **detail))
    moving = [x for x in fractional if x["top"]["endpoint_delta"] > 0]
    distinct = [x for x in moving if x["top"]["from_previous"] > 0 and x["top"]["from_current"] > 0]
    return dict(exact_endpoint_frames=endpoints, fractional_rasters=fractional,
                decoded_rgb_sha256={rows[k]["file"]: hash_bytes(raw) for k, raw in images.items()},
                moving_top_samples=len(moving), distinct_top_samples=len(distinct),
                raster_target_met=bool(moving) and len(distinct) == len(moving),
                scope="actual RGB8 endpoint equality and distinct fraction, not physical presentation or full visual review")


def fixture_hash(root):
    save = root / "share/albw-port/save"
    layout = root / "config/albw-port/layout.cfg"
    require(layout.is_file() and (save / "savedata.format").is_file() and
            (save / "savedata/SaveCommon.bin").is_file(), "incomplete private fixture")
    return dict(layout=digest(layout),
                saves={p.relative_to(save).as_posix(): digest(p) for p in sorted(save.rglob("*")) if p.is_file()})


def private_layout(text):
    for key, value in LAYOUT.items():
        text, n = re.subn(r"(?m)^" + key + r"[ \t]+[^\r\n]+", key + " " + value, text)
        require(n == 1, "missing/duplicate fixture layout key " + key)
    return text


def verify_route(log):
    warps = [s for s in log.splitlines() if s.startswith("route: scene")]
    require(len(warps) == 1 and re.fullmatch(
        r"route: scene: course 0 \([^\n]+\) scene 26 point 0 transition 0: requested", warps[0]),
        "original entry warp missing or differs")
    where = re.findall(r"(?m)^route: f=(\d+) course (-?\d+) scene (-?\d+) \(file (-?\d+)\)$", log)
    require(len(where) == 2 and all((int(c), int(s), int(n)) == (0,25,26) for _,c,s,n in where),
            "original scene checkpoints missing or differ")
    frames = [int(row[0]) for row in where]
    require(3540 <= frames[0] < LO and HI <= frames[1] <= 4566, "route checkpoint timing differs")
    for f in frames:
        pos = re.findall(r"(?m)^route: f=" + str(f) + r" pos (\S+) (\S+) (\S+)$", log)
        require(len(pos) == 1 and all(math.isfinite(float(v)) for v in pos[0]), "missing finite player checkpoint")
    # The original route interpreter executes one step per input frame:
    # `at 4620` advances to `quit`, executed on the following frame.
    require(re.findall(r"(?m)^route: quit at f=(\d+)$", log) == ["4621"], "terminal route receipt missing")


def verify_isolation(info):
    require(isinstance(info, dict) and isinstance(info.get("pid"), int) and info["pid"] > 0,
            "missing desktop isolation receipt")
    if info.get("session") == 0 and info.get("isolation") == "session-0":
        return
    require(isinstance(info.get("session"), int) and info["session"] > 0 and
            str(info.get("station", "")).casefold() == "winsta0" and
            re.fullmatch(r"DVR-Compat-\d+-[0-9a-f]{12}", str(info.get("desktop", "")), re.I) and
            info.get("receiving_input") is False, "unverified archived private desktop")


def environment(inherited, profile, mode, camera=False, surface_probe=False):
    require(mode in ("off", "closure", "on", "raster"), "unknown cell")
    require(not surface_probe or mode == "on", "surface probe requires separate on diagnostic")
    env = {k: v for k, v in inherited.items() if not k.upper().startswith(("ALBW_", "DVR_", "SDL_"))}
    env.update(ALBW_DATA_DIR=str(profile), ALBW_NO_UPDATE_CHECK="1", ALBW_AUDIO="0", ALBW_INTERP="0",
               ALBW_RENDER_SCALE="1", ALBW_WINDOWS="joined", ALBW_SPEED="0:3600",
               ALBW_ROUTE=ROUTE, ALBW_PRESS=PRESS, ALBW_PERF="2", ALBW_PERF_INTERVAL="2",
               ALBW_DVR_FRAME_TRACE="1", ALBW_DVR_NATIVE_LATENCY_TRACE="1", ALBW_DVR_DESKTOP120_TRACE="1",
               ALBW_DVR_CAMERA=str(int(camera)), ALBW_DVR_DESKTOP120=str(int(mode in ("on", "raster"))))
    if mode != "off":
        env.update(ALBW_DVR_COMMAND_OBSERVE="1", ALBW_DVR_COMMAND_OBSERVE_RANGE="3719-4440",
                   ALBW_DVR_COMMAND_OBSERVE_PROFILE="0", ALBW_DVR_COMMAND_RESOURCE_BOOTSTRAP="1",
                   ALBW_DVR_COMMAND_CLOSURE="1")
    if mode == "raster":
        env["ALBW_DVR_DESKTOP120_RASTER_AT"] = CAMERA_RASTER_AT if camera else RASTER_AT
        env["ALBW_DVR_DESKTOP120_VALIDATE_EXACT"] = "1"
    if surface_probe:
        env["ALBW_DVR_COMMAND_SURFACE_PROBE"] = "1"
    if camera:
        env["ALBW_DVR_DESKTOP120_CAMERA_TEST"] = "1"
    for hint in ("SDL_JOYSTICK_HIDAPI", "SDL_JOYSTICK_RAWINPUT", "SDL_JOYSTICK_DIRECTINPUT",
                 "SDL_JOYSTICK_GAMEINPUT", "SDL_JOYSTICK_WGI", "SDL_XINPUT_ENABLED",
                 "SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS"):
        env[hint] = "0"
    if inherited.get("DVR_SWEEP_ISOLATED_DRIVER"):
        env["SDL_VIDEO_DRIVER"] = inherited["DVR_SWEEP_ISOLATED_DRIVER"]
    return env


def verify_seal(receipt, guest):
    require(re.fullmatch(r"[0-9]{1,24}", receipt) and HASH.fullmatch(guest), "exact receipt and guest required")
    path = STAGE / "build-provenance.json"
    raw = path.read_bytes()
    data = json.loads(raw)
    package = data.get("package", {})
    require(data.get("state") == "compiled" and data.get("receipt") == receipt and
            set(package) == SEALED and package["albw"] == guest, "sealed package identity differs")
    require(all(HASH.fullmatch(h) and digest(STAGE/n) == h for n, h in package.items()), "sealed file hash differs")
    require(path.read_bytes() == raw, "provenance changed during verification")
    return data, raw


def bounded_logs(folder):
    paths = [p for p in (folder/"albw.log.1", folder/"albw.log") if p.is_file()]
    require(paths and sum(p.stat().st_size for p in paths) <= TRACE_LIMIT, "missing/oversize game logs")
    return "\n".join(p.read_text(errors="strict", encoding="utf-8") for p in paths)


def run_cell(args):
    """Main-only explicit runtime path; no alternative desktop or display manipulation."""
    require(os.environ.get("DVR_SWEEP_ACCEPTANCE") == "1", "explicit existing acceptance route required")
    from dvr_tree_sweep import require_private_isolation
    isolation = require_private_isolation()
    # Main alone serializes canonical game/CPU/GPU. The existing private
    # launcher owns its lock/job/desktop; never start another launcher here.
    seal, raw = verify_seal(args.receipt, args.guest)
    marker = (STAGE/"albw").read_bytes()
    require(all(x in marker for x in (b"ALBW_DVR_DESKTOP120", b"DVR120_RUN:", b"DVR120_SWAP:")),
            "sealed guest lacks required desktop120 timing receipts")
    if args.mode == "raster":
        require(b"DVR120_RASTER:" in marker, "sealed guest lacks raster receipts")
    if args.camera:
        require(b"DVR120_CAMERA:" in marker, "sealed guest lacks deterministic camera receipts")
    if args.surface_probe:
        require(b"DVR_COMMAND_SURFACE_PROBE:" in marker, "sealed guest lacks surface probe")
    del marker
    original = fixture_hash(FIXTURE)
    from dvr_scene_sweep import catalog
    matches = [e for e in catalog(ROM)["scenes"] if e["scene"] == "FieldLight26" and e["course_id"] == 0]
    require(len(matches) == 1 and any(e["point"] == 0 and not any(e["flags"]) for e in matches[0]["entries"]),
            "unverified original fixture entry")
    WORK.mkdir(parents=True, exist_ok=True)
    require(sum(p.stat().st_size for p in WORK.rglob("*") if p.is_file()) < EVIDENCE_LIMIT - TRACE_LIMIT,
            "archive existing desktop120 evidence first")
    name = f"{args.mode}-{args.receipt}-{args.guest[:12]}-r{args.repeat}-cam{int(args.camera)}"
    if args.surface_probe:
        name += "-surface-probe"
    evidence = WORK / name
    evidence.mkdir()
    (evidence/"build-provenance.json").write_bytes(raw)
    with tempfile.TemporaryDirectory(prefix="desktop120-", dir=WORK) as tmp:
        scratch = Path(tmp)
        private = scratch/"package"
        private.mkdir()
        for n in sorted(GAME):
            shutil.copy2(STAGE/n, private/n)
            require(digest(private/n) == seal["package"][n], "private package differs")
        profile = scratch/"profile"
        shutil.copytree(FIXTURE/"share/albw-port/save", profile/"share/albw-port/save")
        layout = profile/"config/albw-port/layout.cfg"
        layout.parent.mkdir(parents=True)
        shutil.copy2(FIXTURE/"config/albw-port/layout.cfg", layout)
        require(fixture_hash(profile) == original and fixture_hash(FIXTURE) == original, "fixture copy changed")
        layout.write_text(private_layout(layout.read_text(encoding="utf-8")), encoding="utf-8")
        private_before = fixture_hash(profile)
        (evidence/"layout.cfg").write_bytes(layout.read_bytes())
        env = environment(os.environ, profile, args.mode, args.camera, args.surface_probe)
        options = {k: v for k, v in env.items() if k.startswith(("ALBW_", "SDL_")) and k != "ALBW_DATA_DIR"}
        manifest = dict(schema=1, source_kind="actual", mode=args.mode, camera=args.camera, repeat=args.repeat,
                        receipt=args.receipt, guest=args.guest, package=seal["package"], provenance_sha256=hash_bytes(raw),
                        fixture=original, private_fixture=private_before, options=options,
                        isolation=isolation, measurement=[LO, HI], surface_probe=args.surface_probe)
        (evidence/"run.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
        with (scratch/"launch.log").open("wb") as out:
            proc = subprocess.Popen([str(private/"ALBW.exe"), "--system-gl", "--rom", str(ROM)],
                                    cwd=scratch, env=env, stdout=out, stderr=subprocess.STDOUT,
                                    creationflags=getattr(subprocess, "BELOW_NORMAL_PRIORITY_CLASS", 0))
            try:
                rc = proc.wait(timeout=140)
            except subprocess.TimeoutExpired:
                # Existing private job is the enclosing lifetime boundary;
                # target only the process tree belonging to this exact run.
                subprocess.run(["taskkill", "/PID", str(proc.pid), "/T", "/F"], stdout=out,
                               stderr=subprocess.STDOUT, check=False)
                rc = 124
                proc.wait(timeout=10)
        manifest.update(exit_code=rc, complete=False)
        (evidence/"run.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
        # Native logs may be in the working directory, profile or package.
        # Preserve each stream and reject contradictory complete ones.
        candidates = []
        total = 0
        for label, folder in (("scratch", scratch), ("profile", profile), ("package", private)):
            for n in ("albw.log.1", "albw.log", "dvr-guest-frames.tsv.1", "dvr-guest-frames.tsv"):
                p = folder/n
                if p.is_file():
                    total += p.stat().st_size
                    require(total <= TRACE_LIMIT, "trace budget exceeded")
                    shutil.copy2(p, evidence/(label+"-"+n))
            if (folder/"albw.log").is_file():
                candidates.append((label, bounded_logs(folder)))
        launch = scratch/"launch.log"
        total += launch.stat().st_size
        require(total <= TRACE_LIMIT, "trace budget exceeded")
        shutil.copy2(launch, evidence/"launch.log")
        candidates.append(("launch", launch.read_text(encoding="utf-8", errors="strict")))
        candidates = [(label, log) for label, log in candidates if "route: quit at f=" in log]
        require(candidates, "no terminal native log")
        candidates.sort(key=lambda x: len(x[1]), reverse=True)
        label, log = candidates[0]
        relevant = lambda s: [line for line in s.splitlines() if line.startswith(("DVR120_", "DVR_COMMAND_CLOSURE:", "route:"))]
        require(all(relevant(log) == relevant(x[1]) for x in candidates[1:]), "contradictory terminal logs")
        require(rc == 0, "game did not complete fixed route")
        verify_route(log)
        (evidence/"trace.txt").write_text(log, encoding="utf-8")
        perf_paths = [p for p in (scratch/"dvr-guest-frames.tsv.1", scratch/"dvr-guest-frames.tsv") if p.is_file()]
        require(perf_paths, "native perf trace absent")
        perf = "\n".join(p.read_text(encoding="ascii") for p in perf_paths)
        (evidence/"perf.tsv").write_text(perf, encoding="ascii")
        if args.mode == "raster":
            rows, _ = records(log)
            for x in rows["RASTER"]:
                n = x["file"]
                require(Path(n).name == n and n not in ("layout.cfg", "run.json", "trace.txt", "perf.tsv"),
                        "invalid raster filename")
                p = scratch/n
                require(p.is_file() and not p.is_symlink(), "raster absent")
                total += p.stat().st_size
                require(total <= TRACE_LIMIT, "raster budget exceeded")
                shutil.copy2(p, evidence/n)
        require(fixture_hash(FIXTURE) == original and verify_seal(args.receipt, args.guest)[1] == raw and
                all(digest(private/n) == seal["package"][n] for n in GAME), "seal or source fixture changed")
    manifest.update(exit_code=rc, selected_log=label, complete=True,
                    archive_sha256={p.name: digest(p) for p in evidence.iterdir() if p.is_file() and p.name != "run.json"})
    (evidence/"run.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    print(evidence, flush=True)


def read_cell(folder):
    m = json.loads((folder/"run.json").read_text(encoding="utf-8"))
    require(m.get("schema") == 1 and m.get("source_kind") == "actual" and m.get("complete") is True and
            m.get("exit_code") == 0 and m.get("measurement") == [LO, HI], "not complete actual acceptance evidence")
    require(not m.get("surface_probe"), "surface probe is diagnostic, not timing acceptance")
    verify_isolation(m.get("isolation"))
    require(set(m["package"]) == SEALED and m["package"]["albw"] == m["guest"], "invalid package identity")
    require(all(Path(n).name == n and HASH.fullmatch(h) and digest(folder/n) == h
                for n, h in m["archive_sha256"].items()), "archive bytes differ")
    require({"build-provenance.json", "layout.cfg", "trace.txt", "perf.tsv"} <= m["archive_sha256"].keys(),
            "missing archived source evidence")
    seal = json.loads((folder/"build-provenance.json").read_text(encoding="utf-8"))
    require(seal.get("state") == "compiled" and seal.get("receipt") == m["receipt"] and seal.get("package") == m["package"] and
            digest(folder/"build-provenance.json") == m["provenance_sha256"] and
            digest(folder/"layout.cfg") == m["private_fixture"]["layout"] and
            m["private_fixture"]["saves"] == m["fixture"]["saves"], "archived provenance/fixture differs")
    layout = (folder/"layout.cfg").read_text(encoding="utf-8")
    require(private_layout(layout) == layout, "archived private layout differs")
    expected = environment({}, Path("profile"), m["mode"], m["camera"])
    expected.pop("ALBW_DATA_DIR")
    options = m["options"]
    require(all(options.get(k) == v for k, v in expected.items()) and
            set(options) <= set(expected) | {"SDL_VIDEO_DRIVER"}, "unexpected acceptance environment")
    log = (folder/"trace.txt").read_text(encoding="utf-8")
    verify_route(log)
    r, _ = records(log)
    if m["mode"] == "raster":
        require(all(x["file"] in m["archive_sha256"] for x in r["RASTER"]),
                "unsealed raster archive member")
    else:
        require(not r["RASTER"], "raster readback in timing cell")
    if not m["camera"]:
        require(not r["CAMERA"] and not r["CAMERA_APPLIED"], "camera diagnostics in ordinary timing cell")
    return m, log, (folder/"perf.tsv").read_text(encoding="ascii")


def match_cells(a, b):
    for key in ("receipt", "guest", "package", "provenance_sha256", "fixture", "private_fixture", "camera", "measurement"):
        require(a[key] == b[key], "matched cell identity differs: " + key)
    require(a["options"].get("SDL_VIDEO_DRIVER") == b["options"].get("SDL_VIDEO_DRIVER"), "driver selection differs")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    sub = ap.add_subparsers(dest="command", required=True)
    plan = sub.add_parser("plan", help="print pinned options without launch or file changes")
    run = sub.add_parser("run", help="explicit Main-owned isolated runtime cell")
    for p in (plan, run):
        p.add_argument("--mode", choices=("off", "closure", "on", "raster"), required=True)
        p.add_argument("--camera", action="store_true")
        p.add_argument("--surface-probe", action="store_true")
    run.add_argument("--receipt", required=True)
    run.add_argument("--guest", required=True)
    run.add_argument("--repeat", type=int, choices=range(1, 5), required=True)
    a = sub.add_parser("analyze", help="verify actual archived matched timing, separate raster evidence")
    a.add_argument("--control", type=Path, required=True)
    a.add_argument("--enabled", type=Path, required=True)
    a.add_argument("--raster", type=Path)
    a.add_argument("--max-added-p99-ms", type=float)
    args = ap.parse_args()
    if args.command == "plan":
        print(json.dumps(dict(measurement=[LO, HI], private_layout=LAYOUT,
                              options=environment({}, Path("private-profile"), args.mode, args.camera, args.surface_probe)), indent=2))
        return 0
    if args.command == "run":
        run_cell(args)
        return 0
    if args.max_added_p99_ms is not None:
        require(math.isfinite(args.max_added_p99_ms) and args.max_added_p99_ms >= 0, "invalid explicit latency budget")
    cm, cl, cp = read_cell(args.control)
    em, el, ep = read_cell(args.enabled)
    match_cells(cm, em)
    control = analyze_timing(cl, cp, cm["mode"])
    enabled = analyze_timing(el, ep, em["mode"])
    comparison = compare_timing(control, enabled, args.max_added_p99_ms)
    raster = None
    camera = None
    if em["camera"]:
        ca, cb = analyze_camera(cl), analyze_camera(el)
        # Commands are deterministic at fixed dt. Applied view_z can depend
        # on the native actor motion; report it, but don't substitute a
        # renderer-independent command for the renderer application proof.
        require(ca["actions"] == cb["actions"], "matched camera command sequence differs")
        camera = dict(control=ca, enabled=cb)
    if args.raster:
        rm, rl, _ = read_cell(args.raster)
        match_cells(em, rm)
        require(rm["mode"] == "raster", "raster mode required")
        raster = analyze_raster(rl, args.raster,
            [int(f) for f in (CAMERA_RASTER_AT if rm["camera"] else RASTER_AT).split(",")])
    # No automated physical acceptance. A missing separate raster or explicit
    # native latency decision cannot be interpreted as a successful demo.
    print(json.dumps(dict(control=control, enabled=enabled, comparison=comparison, raster=raster,
                          camera=camera, timing_scope="camera diagnostic" if em["camera"] else "ordinary timing",
                          physical_display_acceptance="unmeasured"), indent=2))
    return 0 if comparison["cpu_cadence_target_met"] and comparison["latency_target_met"] is True and raster and raster["raster_target_met"] else 2


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, ValueError, KeyError, TypeError) as e:
        raise SystemExit("desktop120 evidence incomplete or invalid: " + str(e))
