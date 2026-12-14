"""Host-only synthetic receipt controls; never substitute for a real A/B."""
import hashlib
import json
import math
from pathlib import Path
import struct
import tempfile
import unittest
import zlib

import dvr_zelda_optical_pair as v

GUEST="a"*64
UP=(0.,.8386887,-.5445763)
ORIGIN=(0.,6.,-54.5)
ROOT=(.0091277,6.5337291,-54.8465614)
SPINE=(.0091277,6.5899196,-54.883049)


def png(path,raw):
    def chunk(tag,data):
        return struct.pack(">I",len(data))+tag+data+struct.pack(">I",zlib.crc32(tag+data)&0xffffffff)
    path.write_bytes(b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",struct.pack(">2I5B",2,2,8,6,0,0,0))+
                     chunk(b"IDAT",zlib.compress(b"\0"+raw[:8]+b"\0"+raw[8:]))+chunk(b"IEND",b""))


def vec(t):
    return ",".join(f"{x:.7f}" for x in t)


def make(path,candidate):
    path.mkdir()
    rows,draws=[],[]
    for f,name in v.FRAMES.items():
        tilt=name=="Zelda"
        up=UP if tilt else (0.,1.,0.)
        ratio=.5 if candidate and tilt else 1.
        correct=int(candidate and tilt)
        # Independent analytic rotation about X for the archived (0,y,-z)
        # instance. Do not generate the test oracle with the verifier.
        theta=math.atan2(-up[2],up[1])*(1-ratio) if correct else 0.
        c,s=math.cos(theta),math.sin(theta)
        def rotate(x):return (x[0],c*x[1]-s*x[2],s*x[1]+c*x[2])
        for mesh in range(4):
            draws.append(f"DVR_SWEEP_DRAW: f={f} model={name} mesh={mesh} material={mesh} instance=0x123 pos={vec(ORIGIN)} up={vec(up)}")
            for part,pos in zip(v.PARTS,(ORIGIN,ROOT,SPINE)):
                native_up=(.0093913,.838592,-.5445135) if tilt and part=="spine" else up
                gpu_pos=v.add(ORIGIN,rotate(v.sub(pos,ORIGIN)))
                rows.append(f"DVR_ZELDA_POSE: f={f} name={name} instance=00000123 skel=00000456 mesh={mesh} route=1 part={part} ratio={ratio} corrected={correct} native_up={vec(native_up)} native_pos={vec(pos)} gpu_up={vec(rotate(native_up))} gpu_pos={vec(gpu_pos)}")
    log=["DVR_ROOMVIS_CAPACITY: manager=123 paired=512 bytes=114704",
         f"DVR_SWEEP_CAMERA: f=4080 pitch=-30 yaw=0 distance=1.35 convergence=8 ratio={.5 if candidate else 1.} zelda_only={int(candidate)}",
         *draws,*rows,
         "DVR_NATIVE_STEREO: frame=4200 pairs=4200 missing=0 ids=1/4 serial=10/11 tex=6/7 size=2x2",
         "DVR_NATIVE_STEREO: diagnostic dump 1/1"]
    r=dict(key=path.name,scene="IndoorLight12",point=8,mode="neighbours",view="low",
           zelda_fixture="branch224",scene_confirmed=True,actual=[2,11],expected=[2,11],
           status="smoke_pass",exit=0,failures=[],stereo=[4200,4200,0],
           roomvis_capacity=dict(required=512,failures=[]),draw_probe_frames="3480,3600,3900,4199",
           build={"albw":GUEST,"ALBW.exe":"b"*64},save_fixture={"Save_0.bin":"c"*64},
           zelda_pose_receipts=rows,actors=[dict(name="PlayerObject",position=[0.,6.,-52.])],
           route_scene_receipts=["route: f=4197 course 2 scene 11 (file 12)"],
           render_options={v.CAMERA:"-30,0,1.35","ALBW_DVR_SWEEP_FROM":"3900"},images={})
    if not candidate:r["render_options"][v.STRENGTH]="0"
    for i,eye in enumerate(("left","right")):
        raw=bytes([2+int(candidate),3+i,4,255,5,6,7,255,8,9,10,255,11,12,13,255])
        png(path/f"dvr-native-{eye}.png",raw)
        r["images"][f"dvr-native-{eye}.pam"]=dict(width=2,height=2,sha256=hashlib.sha256(raw).hexdigest())
    (path/"zelda-full-trace.txt").write_text("\n".join(log)+"\n")
    (path/"result.json").write_text(json.dumps(r))


class PairTest(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory()
        self.a=Path(self.temp.name)/"control"
        self.b=Path(self.temp.name)/"candidate"
        make(self.a,False);make(self.b,True)

    def tearDown(self):
        self.temp.cleanup()

    def change_result(self,key,value):
        p=self.b/"result.json"
        r=json.loads(p.read_text())
        r[key]=value
        p.write_text(json.dumps(r))

    def change_log(self,old,new):
        p=self.b/"zelda-full-trace.txt"
        log=p.read_text().replace(old,new,1)
        p.write_text(log)
        self.change_result("zelda_pose_receipts",[x for x in log.splitlines() if x.startswith("DVR_ZELDA_POSE:")])

    def rejected(self,reason):
        with self.assertRaisesRegex(ValueError,reason):
            v.compare(self.a,self.b,GUEST)

    def test_valid(self):
        r=v.compare(self.a,self.b,GUEST)
        self.assertTrue(r["matched_pose_and_capture"])
        self.assertFalse(r["semantic_raster_acceptance"])
        self.assertAlmostEqual(r["pose"]["target_degrees"],16.5,places=1)
        self.assertEqual(r["eyes"]["left"]["rgb_changed_pixels"],1)

    def test_guest(self):
        with self.assertRaisesRegex(ValueError,"build/save"):v.compare(self.a,self.b,"f"*64)

    def test_fixture(self):
        self.change_result("save_fixture",{"wrong":"input"})
        self.rejected("build/save")

    def test_camera(self):
        self.change_log("pitch=-30","pitch=-29")
        self.rejected("camera/projection")

    def test_strength(self):
        self.change_result("render_options",{v.CAMERA:"-30,0,1.35",v.STRENGTH:"1"})
        self.rejected("optical policy")

    def test_nan(self):
        self.change_log("ratio=1.0 corrected=0","ratio=nan corrected=0")
        self.rejected("nonfinite")

    def test_route(self):
        self.change_log("route=1 part=instance","route=2 part=instance")
        self.rejected("producer changed")

    def test_mesh_missing(self):
        self.change_log("f=4199 name=Zelda instance=00000123 skel=00000456 mesh=3 route=1 part=root",
                        "f=4199 name=Zelda instance=00000123 skel=00000456 mesh=3 route=1 part=spine")
        self.rejected("ambiguous repeated|missing selected")

    def test_demo(self):
        self.change_log("gpu_up=0.0000000,1.0000000,0.0000000","gpu_up=0.0000000,0.9000000,0.1000000")
        self.rejected("inconsistent mesh|upright control")

    def test_wrong_rotation_all_meshes(self):
        p=self.b/"zelda-full-trace.txt"
        lines=[]
        for l in p.read_text().splitlines():
            if l.startswith("DVR_ZELDA_POSE: f=4199 ") and "part=root " in l:
                l=l[:l.index(" gpu_pos=")]+" gpu_pos=0.0091277,6.5337291,-54.8465614"
            lines.append(l)
        p.write_text("\n".join(lines)+"\n")
        self.change_result("zelda_pose_receipts",[l for l in lines if l.startswith("DVR_ZELDA_POSE:")])
        self.rejected("rigid instance-origin rotation")

    def test_image_corrupt(self):
        p=self.b/"dvr-native-left.png"
        raw=bytearray(p.read_bytes());raw[-1]^=1;p.write_bytes(raw)
        self.rejected("CRC")

    def test_image_stale(self):
        (self.b/"dvr-native-right.png").write_bytes((self.a/"dvr-native-right.png").read_bytes())
        self.rejected("capture hash")

    def test_capture(self):
        self.change_log("serial=10/11","serial=10/10")
        self.rejected("binocular capture")


if __name__=="__main__":
    unittest.main()
