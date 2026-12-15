"""Verify observer-cost receipts without starting a game or touching saves."""
import ast
import hashlib
from pathlib import Path
import re
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch
import zlib

source=Path(__file__).resolve().parents[1]/"dvr_scene_sweep.py"
tree=ast.parse(source.read_text(encoding="utf-8"))
fn=next(node for node in tree.body if isinstance(node,ast.FunctionDef) and node.name=="command_cost_receipt")
ns={"re":re,"MEASURE_START":3720,"MEASURE_END":4440}
exec(compile(ast.Module(body=[fn],type_ignores=[]),str(source),"exec"),ns)
parse=ns["command_cost_receipt"]
sys.path.insert(0,str(source.parent))
import dvr_command_cost as analysis

def receipt():
    lines=["DVR_COMMAND: source observer enabled range=3719-4440 profile_every=120 init_ns=100; candidates only"]
    for i,f in enumerate(range(3719,4441,120)):
        lines.append(f"DVR_COMMAND_PROFILE: frame={f} tick={i*120+1} observer_ns=1500 hooks=30 bytes=400 version_bytes=500 adopted_bytes=0 candidate=1")
    lines.append("DVR_COMMAND: kind=end frame=4440 tick=722 candidates=700 lost=22 incomplete=22 requests=1000 markers=40000 peak_bytes=200000")
    return "\n".join(lines)

def typed_receipt(bootstrap=False):
    log=receipt().replace("peak_bytes=200000","peak_bytes=200000 selected_missing=12")
    startup=(7,2048,1) if bootstrap else (0,0,0)
    log+="\nDVR_COMMAND_RESOURCE: kind=end frame=4440 bootstrap=%d startup_uploads=%d startup_bytes=%d startup_cuts=%d copy_failures=0 missing_other=0 missing_layout=0 missing_vertex=2 missing_index=1 missing_stream=0 missing_instance=0 missing_texture=9 missing_program=0 missing_fog=0 missing_light=0" % (int(bootstrap),*startup)
    if bootstrap:
        log="DVR_COMMAND_BOOTSTRAP: enabled init_ns=100; persistent uploads only before range=3719-4440\nDVR_COMMAND_BOOTSTRAP: window_start uploads=7 bytes=2048 retained_bytes=1024 peak_bytes=2048 cuts=1 copy_failures=0\n"+log
    return log

class CommandCostReceipt(unittest.TestCase):
    def test_archived_pixels_are_independently_verified(self):
        def chunk(tag,payload):
            return struct.pack(">I",len(payload))+tag+payload+struct.pack(">I",zlib.crc32(tag+payload)&0xffffffff)
        def png(scan):
            return (b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",struct.pack(">2I5B",1,2,8,2,0,0,0))+
                    chunk(b"IDAT",zlib.compress(scan))+chunk(b"IEND",b""))
        rgb=b"\x11\x22\x33\x44\x55\x66"
        scan=b"\0"+rgb[:3]+b"\0"+rgb[3:]
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp)/"lcd.png";meta={"width":1,"height":2}
            path.write_bytes(png(scan))
            self.assertEqual(analysis.archived_lcd_digest(path,meta),hashlib.sha256(rgb).hexdigest())
            with self.assertRaisesRegex(ValueError,"shape mismatch"):
                analysis.archived_lcd_digest(path,{"width":2,"height":1})
            broken=bytearray(path.read_bytes());broken[-1]^=1;path.write_bytes(broken)
            with self.assertRaisesRegex(ValueError,"CRC mismatch"):analysis.archived_lcd_digest(path,meta)
            path.write_bytes(png(b"\1"+scan[1:]))
            with self.assertRaisesRegex(ValueError,"scanline mismatch"):analysis.archived_lcd_digest(path,meta)
            path.write_bytes(png(scan+b"extra"))
            with self.assertRaisesRegex(ValueError,"scanline mismatch"):analysis.archived_lcd_digest(path,meta)

    def test_matched_off_and_on(self):
        self.assertFalse(parse("native output only","off")["failures"])
        result=parse(receipt(),"on")
        self.assertFalse(result["failures"])
        self.assertEqual(len(result["profiles"]),7)
        self.assertEqual(result["end"]["lost"],22)

    def test_unprofiled_window_is_explicit(self):
        log="\n".join(line for line in typed_receipt(True).splitlines() if not line.startswith("DVR_COMMAND_PROFILE:")).replace("profile_every=120","profile_every=0")
        r=parse(log,"on",True,True,require_phases=True,profile_every=0)
        self.assertFalse(r["failures"])
        self.assertEqual(r["profile_every"],0)
        self.assertEqual(r["profiles"],[])
        self.assertEqual(r["end"]["tick"],722)
        self.assertIn("command_observer_enable_unproved",parse(log,"on",True,True)["failures"])
        self.assertIn("command_observer_enable_unproved",parse(log.replace("profile_every=0","profile_every=120"),"on",True,True,profile_every=0)["failures"])
        for extra in (receipt().splitlines()[1],"DVR_COMMAND_PHASE: frame=3719 tick=1","DVR_COMMAND_PHASE_END: receipts=0"):
            self.assertIn("command_profile_unexpected",parse(log+"\n"+extra,"on",True,True,profile_every=0)["failures"])
        self.assertIn("command_observer_end_unproved",parse(log.replace("kind=end frame=4440 tick=722","kind=end frame=4439 tick=721"),"on",True,True,profile_every=0)["failures"])

    def test_unprofiled_comparison_does_not_mix_controls(self):
        def cell(mode,profile_every):
            log=typed_receipt(False) if mode=="on" else "native output only"
            if not profile_every:
                log="\n".join(line for line in log.splitlines() if not line.startswith("DVR_COMMAND_PROFILE:")).replace("profile_every=120","profile_every=0")
            cost=parse(log,mode,require_typed=True,profile_every=profile_every)
            cost.update(input_env={"fixture":"same"},observer_env={"ALBW_DVR_COMMAND_OBSERVE":"1" if mode=="on" else None,
                "ALBW_DVR_COMMAND_OBSERVE_RANGE":"3719-4440" if mode=="on" else None,
                "ALBW_DVR_COMMAND_OBSERVE_PROFILE":str(profile_every) if mode=="on" else None})
            result={k:"same" for k in ("build","save_fixture","actual","expected","scene","point","mode","view","render_options")}
            result.update(command_cost=cost,images={"top":{"sha256":"a"},"bottom":{"sha256":"b"}},benchmark={"layout_sha256":"same","frames":[3720,4440],"repeat":1,"configuration_env":{},"fps":60})
            rows={f:{"identity":(25,0,0),"values":{k:1. for k in (*analysis.FIELDS,"pad_to_submit_ms","pad_to_swap_return_ms")}} for f in (3720,3721)}
            return result,rows
        cells={"off":cell("off",0),"on":cell("on",0)}
        with patch.object(analysis,"read_cell",side_effect=lambda p:cells[p.name]):
            r=analysis.compare("off","on",unprofiled=True)
            self.assertEqual(r["profile_every"],0)
            self.assertIsNone(r["observer"]["profiled_ms"])
            with self.assertRaisesRegex(ValueError,"unmatched profiler control"):analysis.compare("off","on")
            cells["on"]=cell("on",120)
            with self.assertRaisesRegex(ValueError,"unmatched profiler control"):analysis.compare("off","on",unprofiled=True)

    def test_unavailable_is_not_enabled(self):
        self.assertIn("command_observer_enable_unproved",parse(receipt().replace("observer enabled","observer unavailable"),"on")["failures"])

    def test_incomplete_window_is_not_valid(self):
        self.assertIn("command_observer_profile_incomplete",parse("\n".join(receipt().splitlines()[:3]),"on")["failures"])
        self.assertIn("command_observer_end_unproved",parse(receipt().replace("kind=end frame=4440","kind=end frame=4320"),"on")["failures"])

    def test_off_does_not_accept_observer(self):
        self.assertIn("command_observer_unexpected_when_off",parse(receipt(),"off")["failures"])

    def test_typed_plain_and_bootstrap(self):
        self.assertFalse(parse(typed_receipt(),"on",False,True)["failures"])
        boot=parse(typed_receipt(True),"on",True,True)
        self.assertFalse(boot["failures"])
        self.assertEqual(boot["resource_end"]["missing_texture"],9)
        self.assertEqual(boot["bootstrap_start"]["retained_bytes"],1024)

    def test_bootstrap_cannot_be_silent(self):
        self.assertIn("command_bootstrap_start_unproved",parse(typed_receipt(),"on",True,True)["failures"])
        self.assertIn("command_bootstrap_unexpected",parse(typed_receipt(True),"on",False,True)["failures"])
        self.assertIn("command_observer_unexpected_when_off",parse(typed_receipt(True),"off")["failures"])

    def test_resource_typed_sum_and_startup_lineage(self):
        self.assertIn("command_resource_end_unproved",parse(typed_receipt().replace("missing_texture=9","missing_texture=8"),"on",False,True)["failures"])
        self.assertIn("command_resource_end_unproved",parse(receipt(),"on",False,True)["failures"])
        self.assertIn("command_bootstrap_start_unproved",parse(typed_receipt(True).replace("retained_bytes=1024","retained_bytes=3000"),"on",True,True)["failures"])
        self.assertIn("command_bootstrap_start_unproved",parse(typed_receipt(True).replace("startup_uploads=7","startup_uploads=8"),"on",True,True)["failures"])

    def test_gap_receipt_is_diagnostic_and_preserves_hex_masks(self):
        gap="\nDVR_COMMAND_GAP: kind=end frame=4440 checks=721 clean=700 blocked=21 mutations=10a0 last_mutations=0 previous=721 current=722 previous_seal_ns=12000 epoch=22 prior_structure=1 last_clean=1; diagnostic_only"
        valid=typed_receipt(True)+gap
        result=parse(valid,"on",True,True,True)
        self.assertFalse(result["failures"])
        self.assertEqual(result["gap_end"]["mutations"],0x10a0)
        self.assertIn("command_observer_unexpected_when_off",parse(gap,"off")["failures"])
        for broken in (typed_receipt(True),valid.replace("clean=700","clean=699"),
                       valid.replace("diagnostic_only","complete"),valid.replace("last_mutations=0","last_mutations=1"),
                       valid.replace("prior_structure=1","prior_structure=0")):
            self.assertIn("command_gap_end_unproved",parse(broken,"on",True,True,True)["failures"])

    def test_closure_is_explicit_and_does_not_infer_publication(self):
        root="\nDVR_COMMAND_ROOT: kind=end frame=4440 source_complete=3 blocked=719 last_blockers=1a0 last_ops=100 last_draw_ops=8 last_issued=8 last_reset=0 last_source_complete=0; consumer_read_proof_required"
        valid=typed_receipt(True).replace("candidates only","strict native closure enabled").replace("candidates=700","published=3 candidates=697")+root
        result=parse(valid,"on",True,True,False,True)
        self.assertFalse(result["failures"])
        self.assertEqual(result["root_end"]["last_blockers"],0x1a0)
        self.assertIn("command_closure_mode_mismatch",parse(valid,"on",True,True)["failures"])
        self.assertIn("command_root_end_unproved",parse(valid.replace("published=3","published=4"),"on",True,True,False,True)["failures"])
        self.assertIn("command_root_end_unproved",parse(valid.replace("last_source_complete=0","last_source_complete=1"),"on",True,True,False,True)["failures"])
        self.assertIn("command_observer_unexpected_when_off",parse(root,"off")["failures"])
        # A measured window with no complete native publication is useful
        # performance/failure evidence, never a successful endpoint claim.
        zero=valid.replace("published=3","published=0").replace("source_complete=3","source_complete=0")
        result=parse(zero,"on",True,True,False,True)
        self.assertFalse(result["failures"])
        self.assertEqual(result["end"]["published"],0)

    def test_three_cell_comparison(self):
        def cell(mode,boot,value):
            cost=parse("native output only" if mode=="off" else typed_receipt(boot),mode,boot,True)
            cost.update(input_env={"fixture":"same"},bootstrap_env="1" if boot else None,
                        observer_env={"ALBW_DVR_COMMAND_OBSERVE":None if mode=="off" else "1",
                                      "ALBW_DVR_COMMAND_OBSERVE_RANGE":None if mode=="off" else "3719-4440",
                                      "ALBW_DVR_COMMAND_OBSERVE_PROFILE":None if mode=="off" else "120"})
            if boot:
                cost["end"]["selected_missing"]=3
                cost["resource_end"]["missing_texture"]=0
            result={k:"same" for k in ("build","save_fixture","actual","expected","scene","point","mode","view","render_options")}
            result.update(command_cost=cost,images={},benchmark={"layout_sha256":"same","frames":[3720,4440],"repeat":1,"configuration_env":{},"fps":60})
            rows={f:{"identity":(25,0,0),"values":{k:value for k in (*analysis.FIELDS,"pad_to_submit_ms","pad_to_swap_return_ms")}} for f in (3720,3721)}
            return result,rows
        cells={"off":cell("off",False,1.),"plain":cell("on",False,2.),"boot":cell("on",True,1.5)}
        with patch.object(analysis,"read_cell",side_effect=lambda p:cells[p.name]):
            result=analysis.compare_bootstrap("off","plain","boot")
            self.assertEqual(result["matched_frames"],2)
            self.assertEqual(result["selected_misses"]["missing_texture"],{"plain":9,"bootstrap":0,"delta":-9})
            self.assertEqual(result["bootstrap_minus_plain_ms"]["busy"]["p50"],-.5)
            self.assertEqual(result["bootstrap"]["tails"]["on"]["first_frame"]["frame_id"],3720)
            cells["boot"][1][3721]["identity"]=(26,0,0)
            with self.assertRaises(ValueError):analysis.compare_bootstrap("off","plain","boot")

    def test_closure_accounting_and_phase_identity(self):
        root="\nDVR_COMMAND_ROOT: kind=end frame=4440 source_complete=3 blocked=719 last_blockers=40 last_ops=100 last_draw_ops=8 last_issued=8 last_reset=0 last_source_complete=0; consumer_read_proof_required"
        c="\nDVR_COMMAND_CLOSURE: kind=end frame=4440 normal_roots=1 normal_deltas=2 rejected_roots=718 rejected_deltas=1 longest_chain=3 current_chain=0 last_tick=722 last_base=0 last_seal_ns=1000 first_blocker=40 blocker_union=40 first_state=3 first_detail=8"
        c+="".join(f" first_b{i}={719 if i==6 else 0}" for i in range(13))
        log=typed_receipt(True).replace("candidates only","strict native closure enabled").replace("candidates=700","published=3 candidates=697")+root+c
        for i,f in enumerate(range(3719,4441,120)):
            log+=f"\nDVR_COMMAND_PHASE: frame={f} tick={i*120+1} begin_ns=100 alloc_ns=10 sync_ns=20 start_log_ns=30 source_begin_ns=40 seal_work_ns=50 profile_log_ns=60 report_log_ns=70 closure_read_ns=80 closure_reads=9 writer_ops=10"
        log+="\nDVR_COMMAND_PHASE_END: receipts=7 bootstrap_log_ns=30 init_ns=40"
        def check(s):return parse(s,"on",True,True,False,True,True,True)
        r=check(log)
        self.assertFalse(r["failures"])
        self.assertEqual(r["closure_end"]["unaccounted_ticks"],0)
        self.assertEqual(r["closure_end"]["first_b6"],719)
        self.assertEqual(r["phases"][0]["begin_ns"],100)
        # A rejected final attempt can be discarded before a real seal.
        self.assertFalse(check(log.replace("last_seal_ns=1000","last_seal_ns=0"))["failures"])
        for broken in (log.replace("normal_deltas=2","normal_deltas=3"),log.replace("first_b6=719","first_b6=718"),log.replace("longest_chain=3","longest_chain=4"),log.replace("first_blocker=40","first_blocker=80"),log.replace("last_tick=722","last_tick=723")):
            self.assertIn("command_closure_accounting_unproved",check(broken)["failures"])
        for broken in (log.replace("receipts=7","receipts=6"),log.replace("begin_ns=100","begin_ns=99"),log.replace("DVR_COMMAND_PHASE: frame=3719 tick=1","DVR_COMMAND_PHASE: frame=3719 tick=2")):
            self.assertIn("command_phase_accounting_unproved",check(broken)["failures"])
        self.assertIn("command_closure_accounting_unproved",check(log.replace(c,""))["failures"])

    def test_native_revision_and_causal_midpoint(self):
        def cell(build,offset):
            cost=parse("native output only","off")
            cost.update(input_env={"fixture":"same"},observer_env={"ALBW_DVR_COMMAND_OBSERVE":None})
            result={k:"same" for k in ("save_fixture","actual","expected","scene","point","mode","view","render_options")}
            result.update(build=build,command_cost=cost,images={"top":{"sha256":"a"},"bottom":{"sha256":"b"}},
                benchmark={"layout_sha256":"same","frames":[3720,4440],"repeat":1,"configuration_env":{},"fps":60})
            rows={}
            for i,f in enumerate((3720,3721)):
                submit=10**18+i*16000000
                rows[f]={"identity":(25,0,0),"values":{k:1.+offset for k in (*analysis.FIELDS,"pad_to_submit_ms","pad_to_swap_return_ms")},
                    "lineage":{"pad_seq":i+1,"pad_ns":submit-1000000,"submit_ns":submit,"return_ns":submit+100000}}
            return result,rows
        cells={"old":cell("old hash",0.),"new":cell("new hash",.25)}
        with patch.object(analysis,"read_cell",side_effect=lambda p:cells[p.name]):
            r=analysis.compare_native_revision("old","new")
            self.assertEqual(r["matched_frames"],2)
            self.assertEqual(r["metrics"]["frame"]["paired_delta_ms"]["p50"],.25)
            self.assertEqual(r["midpoint_causality"]["current"]["next_input_after_midpoint"],1)
            self.assertEqual(r["midpoint_causality"]["current"]["next_input_minus_midpoint_ms"]["p50"],7.)
            subdivisions=r["midpoint_causality"]["current"]["subdivision_bounds"]["controls"]
            self.assertEqual([subdivisions[str(m)]["next_input_after_slot"] for m in (2,3,4)],[1,2,3])
            self.assertEqual(subdivisions["4"]["next_input_minus_slot_ms"]["p50"],7.)
            self.assertEqual(r["tails"]["current"]["worst_frames"][0]["frame_id"],3720)
            cells["new"][0]["images"]["bottom"]["sha256"]="changed"
            with self.assertRaisesRegex(ValueError,"LCD mismatch"):analysis.compare_native_revision("old","new")
            cells["new"][0]["images"]["bottom"]["sha256"]="b"
            cells["new"][0]["command_cost"]["bootstrap_env"]="1"
            with self.assertRaisesRegex(ValueError,"native control"):analysis.compare_native_revision("old","new")

if __name__=="__main__":
    unittest.main()
