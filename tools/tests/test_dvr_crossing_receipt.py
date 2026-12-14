import sys
import unittest
from pathlib import Path

sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from dvr_crossing_receipt import CASES, recognize


class CrossingReceipt(unittest.TestCase):
    def fixture(self,name):
        case=CASES[name]
        capture=case.get("capture",4200)
        log=[f'route: scene: course 0 (FieldLight) scene {case["initial_room"]} point {case["initial_point"]} transition 0: requested']
        for i,s in enumerate(case['areas']):
            f=3540+i*150
            if i:log.append(f'perf: area 0:{case["areas"][i-1]}->0:{s} f={f-20}')
            log.append(f'route: f={f} course 0 scene {s} (file {s+1})')
        log.extend([f'route: f={capture-4} course 0 scene {s} (file {s+1})',f'route: quit at f={capture+60}'])
        return '\n'.join(log)

    def test_real_edges_required(self):
        for name in CASES:
            with self.subTest(name=name):
                log=self.fixture(name)
                capture=CASES[name].get("capture",4200)
                self.assertEqual(recognize(log,name,[capture,capture,0],0)['failures'],[])
                missing='\n'.join(l for l in log.splitlines() if not l.startswith('perf: area'))
                self.assertIn('crossing_native_edges_not_confirmed',recognize(missing,name,[4200,4200,0],0)['failures'])
                extra=log+'\nperf: area 0:99->0:98 f=3600'
                self.assertIn('crossing_native_edges_not_confirmed',recognize(extra,name,[4200,4200,0],0)['failures'])
                self.assertIn('crossing_steering_failed',recognize(log+'\nroute: blocked goto 0 0',name,[4200,4200,0],0)['failures'])
                self.assertIn('crossing_clean_exit_missing',recognize(log,name,[4200,4200,0],124)['failures'])
                self.assertIn('crossing_stereo_incomplete',recognize(log,name,[4200,4199,1],0)['failures'])
                self.assertIn('crossing_initial_warp_mismatch',recognize(log+'\n'+log.splitlines()[0],name,[4200,4200,0],0)['failures'])

    def test_owner_crash_archive_is_not_pass(self):
        root=Path(__file__).resolve().parents[3]
        path=root/'local-development-notes/acceptance-76fd24c9-20261213-203025-crash/albw.log'
        if not path.is_file():self.skipTest('local owner archive absent')
        for name in CASES:
            self.assertIn('crossing_clean_exit_missing',recognize(path.read_text(errors='replace'),name,None,1)['failures'])


if __name__=='__main__':unittest.main()
