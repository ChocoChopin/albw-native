"""Verify observer-cost receipts without starting a game or touching saves."""
import ast
from pathlib import Path
import re
import unittest

source=Path(__file__).resolve().parents[1]/"dvr_scene_sweep.py"
tree=ast.parse(source.read_text(encoding="utf-8"))
fn=next(node for node in tree.body if isinstance(node,ast.FunctionDef) and node.name=="command_cost_receipt")
ns={"re":re,"MEASURE_START":3720,"MEASURE_END":4440}
exec(compile(ast.Module(body=[fn],type_ignores=[]),str(source),"exec"),ns)
parse=ns["command_cost_receipt"]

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
    def test_matched_off_and_on(self):
        self.assertFalse(parse("native output only","off")["failures"])
        result=parse(receipt(),"on")
        self.assertFalse(result["failures"])
        self.assertEqual(len(result["profiles"]),7)
        self.assertEqual(result["end"]["lost"],22)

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

if __name__=="__main__":
    unittest.main()
