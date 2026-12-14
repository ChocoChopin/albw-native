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

if __name__=="__main__":
    unittest.main()
