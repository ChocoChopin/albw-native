import sys
import unittest
from pathlib import Path

sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from dvr_crossing_receipt import CASES, recognize, capacity_receipt
from dvr_stall_receipt import analyze


class CrossingReceipt(unittest.TestCase):
    def test_paired_capacity_is_positive_evidence(self):
        good="DVR_ROOMVIS_CAPACITY: manager=46001234 paired=512 bytes=114704"
        self.assertEqual(capacity_receipt(good)["failures"],[])
        for bad in ("",good.replace("512","48"),good.replace("114704","114688"),good.replace("46001234","00000000"),good+"\nDVR_ROOMVIS_CAPACITY: manager=46001234 inline=48 allocation_failed"):
            self.assertEqual(capacity_receipt(bad)["failures"],["roomvis_paired_capacity_unconfirmed"])

    def test_stall_profile_is_counter_association_not_pc_timing(self):
        def frame(f,ms,game):
            p=["F",str(f),"1000","16","16","0","16666667"]+["0"]*32
            p[7]=str(ms);p[21]=str(game)
            return "\t".join(p)
        frames=[frame(5690,16,3),frame(5691,400,390),frame(5692,16,3)]
        samples=["# header","# qpc_hz=10000000 samples=3 dropped=0 raced=1",
                 "5690\t100000\t08101234\t900000\t1\talbw\t08101234",
                 "5690\t200000\t08101234\t1000\t1\talbw\t08101234",
                 "5691\t300000\t08101235\t900000\t1\talbw\t08101235"]
        r=analyze(frames,samples)
        self.assertEqual(r["failures"],[])
        self.assertEqual(r["status"],"observed")
        self.assertEqual(r["observed_stalls"][0]["same_counter_cycle_intervals"],1)
        self.assertEqual(r["observed_stalls"][0]["cycle_delta_sum"],1000)
        self.assertEqual(analyze([frame(5691,16,3)],samples)["status"],"not_observed")
        self.assertEqual(analyze(frames,samples[:-1])["failures"],["crossing_profile_incomplete"])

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

    def test_transition_profile_joins_exact_native_edge(self):
        def frame(f,prev,scene,ms,game):
            p=["F",str(f),"1000",str(scene),str(prev),"8","16666667"]+["0"]*32
            p[7]=str(ms);p[21]=str(game)
            return "\t".join(p)
        frames=[frame(4790,25,17,201,185),frame(4791,17,20,16,3)]
        samples=["# header","# qpc_hz=10000000 samples=3 dropped=0 raced=0",
                 "4789\t100000\t08101234\t900000\t1\talbw\t08101234",
                 "4789\t200000\t08101235\t1000\t1\talbw\t08101235",
                 "4790\t300000\t08101236\t900000\t1\talbw\t08101236"]
        edges=[(4790,0,25,0,17),(4791,0,17,0,20)]
        result=analyze(frames,samples,capture=4800,edges=edges)
        self.assertEqual(result["failures"],[])
        self.assertEqual([r["frame"] for r in result["edge_samples"]],[4790,4791])
        self.assertEqual([r["frame"] for r in result["observed_stalls"]],[4790])
        self.assertIn("crossing_profile_edge_mismatch",analyze(frames,samples,capture=4800,edges=[(4790,0,17,0,25)])["failures"])
        partial=[samples[0],samples[1].replace("samples=3","samples=2"),*samples[2:4]]
        self.assertIn("crossing_profile_coverage_incomplete",analyze(frames,partial,capture=4800,edges=edges)["failures"])
        self.assertIn("crossing_profile_edge_mismatch",analyze(frames,samples,capture=4800,edges=edges+[edges[0]])["failures"])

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
                self.assertIn('roomvis_admission_rejected',recognize(log+'\nDVR_ROOMVIS_ADMISSION: model=4685f454 count=48/48 cap=48/48 unavailable',name,[capture,capture,0],0)['failures'])
                self.assertIn('roomvis_sphere_admission_rejected',recognize(log+'\nDVR_ROOMVIS_SPHERE_ADMISSION: model=4685f454',name,[capture,capture,0],0)['failures'])
                self.assertIn('roomvis_read_rejected',recognize(log+'\nDVR_ROOMVIS_READ_REJECT: f=3916 model=4685f454 mesh=123 idx=48 shape=1',name,[capture,capture,0],0)['failures'])

    def test_owner_crash_archive_is_not_pass(self):
        root=Path(__file__).resolve().parents[3]
        path=root/'local-development-notes/acceptance-76fd24c9-20261213-203025-crash/albw.log'
        if not path.is_file():self.skipTest('local owner archive absent')
        for name in CASES:
            self.assertIn('crossing_clean_exit_missing',recognize(path.read_text(errors='replace'),name,None,1)['failures'])


if __name__=='__main__':unittest.main()
