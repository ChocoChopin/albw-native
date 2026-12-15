"""Synthetic labelled evidence only; these tests never launch a game."""
from pathlib import Path
import json
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import dvr_desktop120_acceptance as a

LO, HI = 2, 8
P = 8_333_333


def line(tag, **values):
    return "DVR120_" + tag + ": " + " ".join(f"{k}={v}" for k, v in values.items())


def evidence(mode="on", split=True):
    enabled = mode == "on"
    log = [line("RUN", v=1, enabled=int(enabled), refresh_millihz=120000, interval=2, joined=1, pace_locked=1)]
    perf = ["# SYNTHETIC LABELLED TEST ONLY"]
    seq = 0
    for f in range(LO - 1, HI):
        prev = 100_000_000 + 2*P*(f-1)
        t, seal, offer = prev + 1_000_000, prev + 3_000_000, prev + 4_000_000
        input_ns, ret = t, prev + 2*P
        tick = f if enabled else 0
        deadline = prev + P - 1_000_000 if f > 1 and enabled else 0
        base = f-1 if f>1 else 0
        do_mid = enabled and f > 1 and split
        if enabled:
            log.append(line("OFFER", frame=f, tick=tick, scene=25, cut=1, base_tick=base,
                            time_ns=t, seal_ns=seal, offer_ns=offer, deadline_ns=deadline, accepted=1))
            log.append(line("NORMAL", frame=f, tick=tick, scene=25, cut=1, base_tick=base,
                            time_ns=t, seal_ns=seal, kind="delta" if base else "root", prev_tick=base,
                            result="executed", ready_ns=prev+5_000_000))
            if f > 1:
                log.append(line("SAMPLE", frame=f, tick=tick, seal_ns=seal, prev_tick=f-1,
                                alpha_q16=32768, ready_ns=prev+6_000_000, deadline_ns=deadline, result="ready"))
        if do_mid:
            seq += 1
            log.append(line("SWAP", seq=seq, frame=f, kind="midpoint", tick=tick, seal_ns=seal,
                            prev_tick=f-1, alpha_q16=32768, input_ns=input_ns, submit_ns=prev+7_000_000,
                            return_ns=prev+P, deadline_ns=deadline, interval=1, ok=1))
        seq += 1
        submit = prev+P+200_000 if do_mid else prev+6_000_000
        log.append(line("SWAP", seq=seq, frame=f, kind="native", tick=tick, seal_ns=seal if enabled else 0,
                        prev_tick=0, alpha_q16=0, input_ns=input_ns, submit_ns=submit,
                        return_ns=ret, deadline_ns=0, interval=1 if do_mid else 2, ok=1))
        perf += [f"I\t{f}\t{f-1}\t{t}\t{1 if f==4 else 0}\t0\t0",
                 f"V\t{f}\t{f}\t{f-1}\t{t}\t{submit}\t{ret}",
                 f"F\t{f}\t{submit}\t25\t25\t0\t{2*P}\t16.666666\t2.0"]
    if mode != "off":
        log.append("DVR_COMMAND_CLOSURE: kind=end frame=8 normal_roots=1 normal_deltas=6 rejected_roots=0 rejected_deltas=0 longest_chain=7")
    if enabled:
        log.append("DVR_DESKTOP120: worker_exit=0 swap_fail=0 restore_fail=0 missed_deadline=0")
    log.append(line("RASTER_STATUS", requested=0, owner_pairs=0, worker_pairs=0,
                    owner_errors=0, worker_errors=0))
    log.append(line("END", v=1, owner_overflow=0, worker_overflow=0))
    return "\n".join(log), "\n".join(perf)


def alter(log, kind, frame, **fields):
    rows = log.splitlines()
    for i, row in enumerate(rows):
        if row.startswith("DVR120_"+kind+": ") and a.kv(row.split(": ", 1)[1]).get("frame") == str(frame):
            if "kind" in fields and "kind" not in a.kv(row.split(": ", 1)[1]):
                continue
            d = a.kv(row.split(": ", 1)[1])
            d.update(fields)
            rows[i] = line(kind, **d)
            return "\n".join(rows)
    raise AssertionError("synthetic row missing")


class Timing(unittest.TestCase):
    def parse(self, log=None, perf=None, mode="on", split=True):
        l, p = evidence(mode, split)
        return a.analyze_timing(l if log is None else log, p if perf is None else perf, mode, LO, HI)

    def test_proved_split_and_matched_native(self):
        on = self.parse()
        off = self.parse(mode="off")
        self.assertEqual(on["midpoint_presented"], HI-LO)
        self.assertEqual(on["fractional_ready"], HI-LO)
        self.assertEqual(on["early_opportunities"], HI-LO)
        self.assertEqual(on["independent_execution"], {"delta": HI-LO})
        self.assertEqual(on["independent_execution_total"], {"root": 1, "delta": HI-LO})
        self.assertEqual(on["producer_closure"]["normal_roots"], 1)
        self.assertAlmostEqual(on["native_hz"], 60, places=3)
        self.assertAlmostEqual(on["cpu_swap_return_hz"], 120, places=3)
        self.assertTrue(a.compare_timing(off, on, 0)["cpu_cadence_target_met"])
        self.assertTrue(a.compare_timing(off, on, 0)["latency_target_met"])
        self.assertIsNone(a.compare_timing(off, on)["latency_target_met"])

    def test_ready_is_not_presented(self):
        on = self.parse(split=False)
        self.assertEqual(on["fractional_ready"], HI-LO)
        self.assertEqual(on["midpoint_presented"], 0)
        self.assertFalse(on["cpu_120_cadence"])
        self.assertTrue(on["native_60_cpu_cadence"])

    def test_producer_totals_are_not_independent_execution(self):
        l, p = evidence("on", split=False)
        l = "\n".join(row for row in l.splitlines() if not row.startswith(("DVR120_NORMAL:", "DVR120_SAMPLE:")))
        on = self.parse(l, p)
        self.assertEqual(on["producer_closure"]["normal_roots"], 1)
        self.assertEqual(on["independent_execution"], {})
        self.assertFalse(on["cpu_120_cadence"])

    def test_missing_delta_and_scene_cut(self):
        l, p = evidence()
        no_root = "\n".join(row for row in l.splitlines() if not (row.startswith("DVR120_NORMAL:") and "frame=1 " in row))
        with self.assertRaisesRegex(ValueError, "orphan"):
            self.parse(no_root, p)
        with self.assertRaisesRegex(ValueError, "orphan"):
            self.parse(alter(l, "NORMAL", 4, cut=2), p)

    def test_wrong_offer_ticket(self):
        l, p = evidence()
        with self.assertRaisesRegex(ValueError, "ticket/offer"):
            self.parse(alter(l, "NORMAL", 3, seal_ns=136333333), p)

    def test_late_and_duplicate_fraction(self):
        l, p = evidence()
        row = next(a.kv(x.split(": ", 1)[1]) for x in l.splitlines()
                   if x.startswith("DVR120_SAMPLE:") and "frame=3 " in x)
        with self.assertRaisesRegex(ValueError, "late fractional"):
            self.parse(alter(l, "SAMPLE", 3, ready_ns=row["deadline_ns"]), p)
        with self.assertRaisesRegex(ValueError, "duplicate"):
            self.parse(l+"\n"+line("SAMPLE", **row), p)

    def test_swap_missing_or_wrong_timestamp(self):
        l, p = evidence()
        bad = "\n".join(row for row in l.splitlines() if not
                        (row.startswith("DVR120_SWAP:") and "frame=4 " in row and "kind=native " in row))
        with self.assertRaisesRegex(ValueError, "sequence/time gap|missing native swap"):
            self.parse(bad, p)
        with self.assertRaisesRegex(ValueError, "midpoint swap lineage"):
            self.parse(alter(l, "SWAP", 4, alpha_q16=0), p)
        p = p.replace("V\t4\t4\t3\t151000000", "V\t4\t4\t3\t151000001")
        # Explicitly change the sample time rather than assume the decimal grid.
        rows = p.splitlines()
        for i, row in enumerate(rows):
            if row.startswith("V\t4\t"):
                fields = row.split("\t")
                fields[4] = str(int(fields[4]) + 1)
                rows[i] = "\t".join(fields)
        with self.assertRaisesRegex(ValueError, "lineage"):
            self.parse(l, "\n".join(rows))

    def test_off_requires_native_only_and_matched_inputs(self):
        l, p = evidence()
        with self.assertRaisesRegex(ValueError, "configuration"):
            self.parse(l, p, mode="off")
        off, on = self.parse(mode="off"), self.parse()
        on["input_identity"][2][0] = 99
        with self.assertRaisesRegex(ValueError, "input/route"):
            a.compare_timing(off, on)

    def test_aggregate_only_and_missing_terminal_refused(self):
        l, p = evidence()
        with self.assertRaisesRegex(ValueError, "per-swap"):
            self.parse("\n".join(x for x in l.splitlines() if not x.startswith("DVR120_SWAP:")), p)
        with self.assertRaisesRegex(ValueError, "terminal producer"):
            self.parse("\n".join(x for x in l.splitlines() if not x.startswith("DVR_COMMAND_CLOSURE:")), p)
        with self.assertRaisesRegex(ValueError, "overflowed"):
            self.parse(l.replace("owner_overflow=0", "owner_overflow=1"), p)
        with self.assertRaisesRegex(ValueError, "terminal independent"):
            self.parse("\n".join(x for x in l.splitlines() if not x.startswith("DVR_DESKTOP120:")), p)

    def test_restore_failure_prevents_target_claim(self):
        l, p = evidence()
        self.assertFalse(self.parse(l.replace("restore_fail=0", "restore_fail=1"), p)["cpu_120_cadence"])

    def test_producer_and_consumer_counters_not_interchangeable(self):
        l, p = evidence()
        with self.assertRaisesRegex(ValueError, "exceeds sealed"):
            self.parse(l.replace("normal_roots=1", "normal_roots=0"), p)

    def test_wrong_area_cannot_pass_matched_timing(self):
        l, p = evidence()
        with self.assertRaisesRegex(ValueError, "FieldLight26"):
            self.parse(l, p.replace("\t25\t25\t", "\t26\t26\t"))


class Provenance(unittest.TestCase):
    def test_original_route_and_checkpoints(self):
        log = "\n".join(("route: scene: course 0 (FieldLight) scene 26 point 0 transition 0: requested",
                         "route: f=3541 course 0 scene 25 (file 26)",
                         "route: f=3541 pos 1.0 2.0 3.0",
                         "route: f=4557 course 0 scene 25 (file 26)",
                         "route: f=4557 pos 1.0 2.0 3.0", "route: quit at f=4621"))
        a.verify_route(log)
        for altered in (log.replace("point 0", "point 1"), log.replace("file 26", "file 27"),
                        log.replace("pos 1.0", "pos nan"), log.replace("4621", "4620")):
            with self.assertRaises(ValueError):
                a.verify_route(altered)

    def test_private_desktop_receipt_required(self):
        a.verify_isolation(dict(pid=42, session=0, isolation="session-0"))
        valid = dict(pid=42, session=1, station="WinSta0", desktop="DVR-Compat-42-123456abcdef",
                     receiving_input=False)
        a.verify_isolation(valid)
        for altered in ({}, dict(valid, receiving_input=True), dict(valid, desktop="Default")):
            with self.assertRaises(ValueError):
                a.verify_isolation(altered)


class Camera(unittest.TestCase):
    def trace(self):
        state = dict(pitch=0., distance=1.35, scale=1., pan_x=0., pan_y=0.)
        neutral = state.copy()
        rows = ["# SYNTHETIC LABELLED CAMERA CONTROL ONLY"]
        for f in range(3799, 3873):
            action = a.CAMERA_ACTIONS.get(f)
            if action == "tilt_zoom":
                state["pitch"] += .01
                state["distance"] -= .005
            elif action == "wheel":
                state["scale"] = 1.2
            elif action == "pan":
                state["pan_x"] = .036
                state["pan_y"] = .024
            elif action == "reset":
                state = neutral.copy()
            if action:
                rows.append(line("CAMERA", frame=f, action=action, **state))
            rows.append(line("CAMERA_APPLIED", frame=f, view_z=state["distance"]*5., **state))
        return "\n".join(rows)

    def test_actions_and_renderer_lifetime(self):
        self.assertTrue(a.analyze_camera(self.trace())["camera_target_met"])

    def test_action_without_renderer_application(self):
        s = "\n".join(x for x in self.trace().splitlines() if not x.startswith("DVR120_CAMERA_APPLIED: frame=3830 "))
        with self.assertRaisesRegex(ValueError, "not applied"):
            a.analyze_camera(s)

    def test_wrong_reset_or_missing_action_rejected(self):
        s = self.trace()
        with self.assertRaisesRegex(ValueError, "reset"):
            a.analyze_camera(alter(s, "CAMERA", 3870, pan_x=.036))
        with self.assertRaisesRegex(ValueError, "action receipts"):
            a.analyze_camera("\n".join(x for x in s.splitlines() if not x.startswith("DVR120_CAMERA: frame=3850 ")))


class Raster(unittest.TestCase):
    def write(self, folder, endpoint_equal=True, mid_distinct=True):
        log, _ = evidence()
        log = log.replace("DVR120_RASTER_STATUS: requested=0 owner_pairs=0 worker_pairs=0",
                          "DVR120_RASTER_STATUS: requested=2 owner_pairs=2 worker_pairs=3")
        for f in (1, 2):
            endpoint = bytes([20*f, 3, 4, 40*f, 5, 6])
            for kind in ("reference", "normal") + (("midpoint",) if f == 2 else ()):
                for lcd in ("top", "bottom"):
                    raw = endpoint
                    if kind == "normal" and not endpoint_equal and f == 2:
                        raw = b"\xff" * 6
                    if kind == "midpoint" and mid_distinct:
                        raw = bytes([30, 3, 4, 60, 5, 6])
                    n = f"{f}-{kind}-{lcd}.ppm"
                    (folder/n).write_bytes(b"P6\n2 1\n255\n"+raw)
                    log += "\n"+line("RASTER", frame=f, tick=f, seal_ns=100_000_000+2*P*(f-1)+3_000_000,
                                      kind=kind, prev_tick=f-1 if kind=="midpoint" else 0,
                                      alpha_q16=32768 if kind=="midpoint" else 65536, lcd=lcd,
                                      width=2, height=1, sha256=a.hash_bytes(raw), file=n)
        return log

    def test_exact_endpoints_distinct_fraction(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d)
            log = self.write(p)
            r = a.analyze_raster(log, p)
            self.assertEqual(r["exact_endpoint_frames"], [1,2])
            self.assertEqual(r["distinct_top_samples"], 1)
            self.assertTrue(r["raster_target_met"])

    def test_duplicate_endpoint_not_distinct(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d)
            self.assertFalse(a.analyze_raster(self.write(p, mid_distinct=False), p)["raster_target_met"])

    def test_actual_bytes_not_hash_assertion(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d)
            with self.assertRaisesRegex(ValueError, "endpoint RGB differs"):
                a.analyze_raster(self.write(p, endpoint_equal=False), p)
            log = self.write(p)
            (p/"2-midpoint-top.ppm").write_bytes(b"P6\n2 1\n255\n"+b"\x00"*6)
            with self.assertRaisesRegex(ValueError, "RGB digest differs"):
                a.analyze_raster(log, p)

    def test_external_rgb_digest_without_native_sha(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d)
            log = self.write(p)
            rows = [" ".join(t for t in x.split() if not t.startswith("sha256=")) for x in log.splitlines()]
            r = a.analyze_raster("\n".join(rows), p)
            self.assertTrue(r["raster_target_met"])
            self.assertEqual(len(r["decoded_rgb_sha256"]), 10)

    def test_raster_terminal_error_missing_frame_or_overflow(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d)
            log = self.write(p)
            for old, new in (("owner_errors=0", "owner_errors=1"),
                             ("worker_errors=0", "worker_errors=1"),
                             ("worker_overflow=0", "worker_overflow=1"),
                             ("worker_pairs=3", "worker_pairs=2")):
                with self.subTest(old=old):
                    with self.assertRaises(ValueError):
                        a.analyze_raster(log.replace(old, new), p, [1,2])
            with self.assertRaisesRegex(ValueError, "requested raster frames"):
                a.analyze_raster(log, p, [1,2,3])
            with self.assertRaisesRegex(ValueError, "terminal raster status"):
                a.analyze_raster("\n".join(x for x in log.splitlines()
                                 if not x.startswith("DVR120_RASTER_STATUS:")), p)

    def test_raster_offer_and_fence_lineage(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d)
            log = self.write(p)
            with self.assertRaisesRegex(ValueError, "exact executed offer"):
                a.analyze_raster(alter(log, "OFFER", 2, accepted=0), p, [1,2])
            with self.assertRaisesRegex(ValueError, "fractional raster lacks ready"):
                a.analyze_raster(alter(log, "SAMPLE", 2, ready_ns=1), p, [1,2])

    def test_timing_requires_no_raster_attempt(self):
        log, perf = evidence()
        for old, new in (("requested=0", "requested=1"), ("owner_errors=0", "owner_errors=1")):
            with self.subTest(old=old):
                with self.assertRaisesRegex(ValueError, "raster capture attempted"):
                    a.analyze_timing(log.replace(old, new), perf, "on", LO, HI)


class Fixture(unittest.TestCase):
    def test_only_disposable_layout_settings(self):
        original = "windows joined\nvsync off\nshow_fps overlay\nsingle_screen 0\nvolume 100\n"
        self.assertEqual(a.private_layout(original),
                         "windows joined\nvsync auto\nshow_fps off\nsingle_screen 0\nvolume 100\n")
        self.assertIn("vsync off", original)
        with self.assertRaisesRegex(ValueError, "duplicate"):
            a.private_layout(original+"vsync on\n")

    def test_pinned_matched_modes(self):
        incoming = {"ALBW_DVR_COMMAND_INSPECT":"1", "ALBW_DVR_VR":"1",
                    "SDL_VIDEO_DRIVER":"unapproved", "DVR_SWEEP_ISOLATED_DRIVER":"windows", "PATH":"ok"}
        off = a.environment(incoming, Path("private"), "off")
        on = a.environment(incoming, Path("private"), "on")
        self.assertNotIn("ALBW_DVR_COMMAND_INSPECT", on)
        self.assertNotIn("ALBW_DVR_VR", on)
        self.assertEqual(on["SDL_VIDEO_DRIVER"], "windows")
        self.assertEqual(off["ALBW_ROUTE"], on["ALBW_ROUTE"])
        self.assertEqual(off["ALBW_PRESS"], on["ALBW_PRESS"])
        self.assertEqual(on["ALBW_DVR_COMMAND_OBSERVE_PROFILE"], "0")
        self.assertNotIn("ALBW_DVR_DESKTOP120_RASTER_AT", on)
        self.assertNotIn("ALBW_DVR_COMMAND_SURFACE_PROBE", on)
        self.assertEqual(a.environment({}, Path("p"), "on", surface_probe=True)["ALBW_DVR_COMMAND_SURFACE_PROBE"], "1")
        with self.assertRaises(ValueError):
            a.environment({}, Path("p"), "raster", surface_probe=True)
        self.assertIn("ALBW_DVR_DESKTOP120_RASTER_AT", a.environment({}, Path("p"), "raster"))
        self.assertEqual(a.environment({}, Path("p"), "on", camera=True)["ALBW_DVR_CAMERA"], "1")

    def test_synthetic_not_archive_acceptance(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d)
            (p/"run.json").write_text(json.dumps({"schema":1, "source_kind":"synthetic"}))
            with self.assertRaisesRegex(ValueError, "not complete actual"):
                a.read_cell(p)


if __name__ == "__main__":
    unittest.main()
