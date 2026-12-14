"""Synthetic negative and positive controls; no claim of real arch raster."""
import json
import tempfile
import unittest
from pathlib import Path

import dvr_gateway_optical_pair as v
from test_dvr_zelda_optical_pair import GUEST, make


def fixture(path,scene,active,low=False):
    make(path,active)
    file=path/"result.json"
    r=json.loads(file.read_text())
    r.update(scene=scene,point=1,actual=[0,int(scene[10:])-1],expected=[0,int(scene[10:])-1],
             draw_probe_frames="4199",inspection_camera_verified=True,
             inspection_camera=dict(pose=[-30,0,1.35],target=list(v.TARGET)))
    r["render_options"].pop("ALBW_DVR_INCLINE_STRENGTH",None)
    r["render_options"][v.MODE]="paired-dynamic" if active else "authored"
    file.write_text(json.dumps(r))
    phase,name=("native_submit",v.HIGH) if scene=="FieldLight9" else ("resident_submit","FieldLight9")
    log=["DVR_ROOMVIS_CAPACITY: manager=123 paired=512 bytes=114704",
         "DVR_SWEEP_CAMERA: f=4080 pitch=-30 yaw=0 distance=1.35 convergence=8 ratio=0.50000 zelda_only=1",
         "DVR_SWEEP_TARGET: f=4080 xyz=-77,2.17,-36.88 distance=1.35",
         "DVR_SWEEP_DRAW: f=4199 model=fld_o_11 mesh=1 material=12 instance=0x123 pos=-80,0,-48 up=0,1,0",
         f"DVR_WORLD_VISUAL_MODEL: f=4199 phase={phase} name={name} model=00000123 owner=00000099 enabled=1 flags=2209003e passes=41 base=1 alpha=1 env=15 tracked=15 table=00000777 materials=15 light_first=15 light_last=15 light_hash=abcdef12 added=30 rejected=0 covered=1",
         "DVR_NATIVE_STEREO: frame=4200 pairs=4200 missing=0 ids=1/4 serial=10/11 tex=6/7 size=2x2",
         "DVR_NATIVE_STEREO: diagnostic dump 1/1"]
    if scene=="FieldLight16":
        log.append("DVR_WORLD_COVERAGE: f=4199 area=FieldLight9 owner=00000123 added=30 expected=30 passes=41 flags=2209003e complete=1")
    if low:
        log.append("DVR_SWEEP_DRAW: f=4199 model=fld_o_11_low mesh=1 material=10 instance=0x456 pos=-80,0,-48 up=0,1,0")
    if active:
        for n,mat,inst in [(v.HIGH,12,"00000123")]+([(v.LOW,10,"00000456")] if low else []):
            log.append(f"DVR_GATEWAY_ROUTE: f=4199 capture_probe=1 model={n} mesh=1 material={mat} route=0 instance={inst} mesh_ptr=00000432 cmd=00000010/00000020 positive_ranges=2 ratio=0.50000 pivot=11.84000 pivot_error=0.0000000 pos=-80,0,-48")
    (path/"gateway-full-trace.txt").write_text("\n".join(log)+"\n")


class GatewayTest(unittest.TestCase):
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory()
        self.a=Path(self.tmp.name)/"a"
        self.b=Path(self.tmp.name)/"b"
        fixture(self.a,"FieldLight16",False)
        fixture(self.b,"FieldLight16",True)

    def tearDown(self):
        self.tmp.cleanup()

    def edit(self,old,new,path=None):
        p=(path or self.b)/"gateway-full-trace.txt"
        s=p.read_text()
        self.assertIn(old,s)
        p.write_text(s.replace(old,new))

    def rejected(self,reason):
        with self.assertRaisesRegex(ValueError,reason):
            v.compare(self.a,self.b,"FieldLight16",GUEST)

    def test_resident_high_without_low(self):
        result=v.compare(self.a,self.b,"FieldLight16",GUEST)
        self.assertEqual(result["selection"]["role"],"resident_submit")
        self.assertFalse(result["selection"]["low_selected"])
        self.assertTrue(result["selection"]["resident_complete"])
        self.assertEqual(result["eyes"]["right"]["changed"],1)

    def test_native_high_with_low(self):
        a=Path(self.tmp.name)/"c";b=Path(self.tmp.name)/"d"
        fixture(a,"FieldLight9",False,True);fixture(b,"FieldLight9",True,True)
        result=v.compare(a,b,"FieldLight9",GUEST)
        self.assertEqual(result["selection"]["role"],"native_submit")
        self.assertTrue(result["selection"]["low_selected"])

    def test_duplicate(self):
        line="DVR_SWEEP_DRAW: f=4199 model=fld_o_11 mesh=1 material=12 instance=0x123 pos=-80,0,-48 up=0,1,0"
        self.edit(line,line+"\n"+line.replace("0x123","0x124"))
        self.rejected("ambiguous duplicate")

    def test_wrong_role(self):
        self.edit("phase=resident_submit name=FieldLight9","phase=native_submit name=fld_o_11")
        self.rejected("submission role")

    def test_wrong_owner(self):
        self.edit("model=00000123 owner=","model=00000124 owner=")
        self.rejected("submission role")

    def test_bad_range(self):
        self.edit("positive_ranges=2","positive_ranges=0")
        self.rejected("command/footing")

    def test_wrong_pivot(self):
        self.edit("pivot=11.84000","pivot=28.42000")
        self.rejected("command/footing")

    def test_wrong_scope(self):
        self.edit("zelda_only=1","zelda_only=0")
        self.rejected("scoped camera")

    def test_wrong_target(self):
        self.edit("xyz=-77,2.17,-36.88","xyz=-76,2.17,-36.88")
        self.rejected("matched target")

    def test_lighting_change(self):
        self.edit("light_hash=abcdef12","light_hash=abcdef13")
        self.rejected("ownership/lighting changed")

    def test_wrong_placement(self):
        self.edit("pos=-80,0,-48 up=0,1,0","pos=-80,0,-47 up=0,1,0")
        self.rejected("mesh/placement")

    def test_wrong_image(self):
        (self.b/"dvr-native-left.png").write_bytes((self.a/"dvr-native-left.png").read_bytes())
        self.rejected("capture hash")


if __name__=="__main__":
    unittest.main()
