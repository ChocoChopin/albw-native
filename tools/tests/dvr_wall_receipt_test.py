"""Controls for the exact native wall source receipt gate; no game launch."""
import sys
import unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from dvr_wall_receipt import CASES, recognize

FRAME = 4199

def rows(case):
    s = CASES[case]
    return [
        f"DVR_WALL_ARCHIVE observed=1 path=Archive/{s['scene']}.szs archive=41000000 generation=3",
        f"DVR_WALL_SOURCE verified=1 attached=0 candidate={s['scene']} member={s['member']} placement={s['placement']} sha256={s['sha']} resource=20000000 resfile=20001000 model=100002ec mesh=10000fa0 material=10000e24 bytes={s['size']} epoch=1 generation=6 planes={s['planes']} triangles={s['triangles']}",
        f"DVR_WALL_MEMBER verified=1 resource=20000000 archive=41000000 archive_generation=3 source_generation=6 member={s['member']} path=World/MapActor/{s['model']}.bch",
        f"DVR_SWEEP_DRAW: f={FRAME} model={s['model']} mesh={s['mesh']} material={s['material']} instance=0x40000000 pos=0,0,0",
    ]

class WallReceipt(unittest.TestCase):
    def test_both_original_identities_and_rejections(self):
        for case in CASES:
            a, s, m, d = rows(case)
            def check(data):
                return recognize("\n".join(data), case, FRAME)
            good = check([a, s, m, d, d])
            self.assertEqual(good["status"], "pass")
            self.assertFalse(good["live_placement_verified"])
            self.assertFalse(good["primitive_verified"])
            for label, lines in (
                ("missing_archive", [s, m, d]),
                ("digest_only", [a, s, d]),
                ("wrong_digest", [a, s.replace(CASES[case]["sha"], "0"*64), m, d]),
                ("wrong_archive", [a, s, m.replace("archive=41000000", "archive=41000001"), d]),
                ("wrong_resource", [a, s, m.replace("resource=20000000", "resource=20000001"), d]),
                ("wrong_member", [a, s, m.replace("member="+CASES[case]["member"], "member=00000000"), d]),
                ("wrong_generation", [a, s, m.replace("source_generation=6", "source_generation=7"), d]),
                ("wrong_order", [s, a, m, d]),
                ("remount", [a, s, a.replace("generation=3", "generation=7"), m, d]),
                ("duplicate_source", [a, s, s, m, d]),
                ("missing_draw", [a, s, m]),
                ("wrong_draw_frame", [a, s, m, d.replace("f=4199", "f=4198")]),
                ("wrong_draw_mesh", [a, s, m, d.replace("mesh="+str(CASES[case]["mesh"]), "mesh=99")]),
                ("ambiguous_draw", [a, s, m, d, d.replace("40000000", "40000001")]),
            ):
                with self.subTest(case=case, label=label):
                    self.assertEqual(check(lines)["status"], "fail")

if __name__ == "__main__":
    unittest.main()
