"""Host-only positive and negative tests for native camera trace evidence."""
import math
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from dvr_camera_receipt import camera_receipt


def row(f, dialogue=False, action=0, user=-30, authored=45, field=45,
        applied=None, pivot=.000003, player=1, roll=0):
    a,b,u=map(math.radians,(authored,field,user))
    if applied is None:
        applied=u
        if dialogue and not roll:
            applied*=a/b if a<=b else (math.pi/2-a)/(math.pi/2-b)
    return (f"DVR_CAMERA_ADAPT: f={f} player={player} y=3.0 anchor_y=4.2 "
            f"action={action} follow=1 active={2 if dialogue else 1} blend=0 "
            f"dialogue={int(dialogue)} authored={a:.6f} field={b:.6f} "
            f"user={u:.6f} applied={applied:.6f} roll={roll:.6f} pivot_error_m={pivot:.8f}")


class CameraReceiptTests(unittest.TestCase):
    def receipt(self, *lines, **opts):
        return camera_receipt("\n".join(lines), opts.get("user",-30), 100, 300,
                              opts.get("require_dialogue",False))

    def test_dialogue_entry_return_and_pivot(self):
        r=self.receipt(row(100),row(150,True,0x91,authored=25),
                       row(200,True,0,authored=40),row(300),require_dialogue=True)
        self.assertEqual(r["failures"],[])
        self.assertEqual(r["adapted_dialogue_frames"],2)
        self.assertTrue(r["dialogue_entered"] and r["dialogue_exited"])
        self.assertLess(r["max_pivot_error_m"],.0001)
        self.assertEqual(r["capture_camera_nearby"]["dialogue"],0)

    def test_default_dialogue_identity(self):
        r=self.receipt(row(100,user=0),row(300,True,0x91,user=0,authored=25),
                       user=0,require_dialogue=True)
        self.assertEqual(r["failures"],[])
        self.assertEqual(r["adapted_dialogue_frames"],0)
        self.assertEqual(r["capture_camera_nearby"]["action"],0x91)

    def test_pitch_pivot_and_dialogue_missing(self):
        r=self.receipt(row(100),row(300,True,0x91,authored=25,
                       applied=math.radians(-30),pivot=.01),require_dialogue=True)
        self.assertIn("dialogue_pitch_mismatch",r["failures"])
        self.assertIn("player_height_pivot_drift",r["failures"])
        r=self.receipt(row(100),row(300),require_dialogue=True)
        self.assertIn("actual_authored_talk_camera_not_observed",r["failures"])
        self.assertIn("nondefault_dialogue_adaptation_not_observed",r["failures"])

    def test_invalid_missing_and_stale(self):
        r=self.receipt(row(100,player=0),row(300,player=0))
        self.assertIn("player_camera_not_observed_at_capture",r["failures"])
        self.assertIn("native_follow_camera_unverified",r["failures"])
        self.assertIn("player_camera_not_observed_at_capture",self.receipt(row(100))["failures"])
        self.assertIsNone(self.receipt(row(100))["capture_camera_nearby"])
        r=self.receipt(row(300,pivot=float("nan")),row(300))
        self.assertIn("nonmonotonic_camera_trace",r["failures"])
        self.assertIn("nonfinite_player_camera",r["failures"])
        self.assertIn("malformed_camera_trace",self.receipt("DVR_CAMERA_ADAPT: f=300")["failures"])

    def test_unrelated_and_rolled_cameras_preserve_offset(self):
        r=self.receipt(row(100,authored=25),row(300,True,0x91,authored=25,roll=.02))
        self.assertEqual(r["failures"],[])


if __name__ == "__main__":
    unittest.main()
