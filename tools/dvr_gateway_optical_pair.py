#!/usr/bin/env python3
"""Read-only matched arch evidence; no runner, stage or guest manipulation.

Supply a fixed FieldLight9 authored/paired-dynamic pair and a FieldLight16
pair with the same inspection target/pose. Archive each full guest log as
gateway-full-trace.txt alongside result.json and the native eye PNGs.
Require positive selected high-detail producer evidence in each context;
do not treat absence of the intentionally suppressible low LOD as failure.
"""
import argparse
import hashlib
import json
import math
import re
import struct
import zlib
from pathlib import Path

from dvr_zelda_optical_pair import CAM, PAIR, finite, near, png_pixels, require, vec

FRAME = 4199
TARGET = (-77., 2.17, -36.88)
WORLD = (-80., 0., -48.)
MODE = "ALBW_DVR_GATEWAY_MODE"
HIGH = "fld_o_11"
LOW = "fld_o_11_low"
MATERIAL = {HIGH: 12, LOW: 10}
DRAW = re.compile(r"^DVR_SWEEP_DRAW: f=(\d+) model=(\S+) mesh=(\d+) material=(\d+) "
                  r"instance=0x([0-9a-f]+) pos=(\S+) up=(\S+)$", re.M)


def rows(log, prefix):
    out = []
    for line in log.splitlines():
        if not line.startswith(prefix+": "):
            continue
        row = dict(v.split("=", 1) for v in line.split()[1:] if "=" in v)
        if row.get("f") == str(FRAME):
            out.append(row)
    return out


def submission(log, scene, instance):
    expected = ("native_submit", HIGH) if scene == "FieldLight9" else ("resident_submit", "FieldLight9")
    observed = [r for r in rows(log, "DVR_WORLD_VISUAL_MODEL") if int(r["model"],16) == instance
                and r["phase"] in ("native_submit","resident_submit") and int(r["added"])>0]
    require(observed and all((r["phase"],r["name"]) == expected for r in observed),
            "missing or ambiguous high-detail submission role")
    require(all(int(r["enabled"]) == 1 and int(r["rejected"]) == 0
                and int(r["passes"],16) and int(r["materials"]) == 15
                and finite(r["alpha"]) >= 1 for r in observed), "invalid selected terrain submission")
    # Repeated eye/pass observations may differ in count but must agree on
    # material/light identity. This is not an actual texture readback.
    identity = {(r["env"],r["tracked"],r["materials"],r["light_first"],
                 r["light_last"],r["light_hash"]) for r in observed}
    require(len(identity)==1,"ambiguous selected lighting")
    return expected[0], sorted(identity)[0]


def draw_and_route(log, scene, active):
    selected = {HIGH:set(),LOW:set()}
    for f,n,m,mat,inst,pos,up in DRAW.findall(log):
        if int(f)!=FRAME or n not in selected or int(m)!=1:
            continue
        require(int(mat)==MATERIAL[n] and near(vec(pos),WORLD,.001)
                and near(vec(up),(0.,1.,0.),.0001),"wrong arch mesh/placement")
        selected[n].add(int(inst,16))
    require(len(selected[HIGH])==1 and len(selected[LOW])<=1,
            "missing high-detail draw or ambiguous duplicate producer")
    high = next(iter(selected[HIGH]))
    role, light = submission(log,scene,high)
    receipts = rows(log,"DVR_GATEWAY_ROUTE")
    require(all(r["model"] in selected for r in receipts),"unrelated arch correction")
    ratios = set()
    for n,instances in selected.items():
        actual = [r for r in receipts if r["model"]==n]
        if not active or not instances:
            require(not actual,"unexpected correction in control/unselected LOD")
            continue
        require(actual and {int(r["instance"],16) for r in actual}==instances,
                "missing exact selected arch correction")
        for r in actual:
            route = int(r["route"])
            before, after = (int(x,16) for x in r["cmd"].split("/"))
            ratio = finite(r["ratio"])
            require(r["capture_probe"]=="1" and int(r["mesh"])==1
                    and int(r["material"])==MATERIAL[n] and route in (0,1,2)
                    and (int(r["positive_ranges"])>0 if route==0 else int(r["positive_ranges"])==0)
                    and after>before and 0<=ratio<=2 and abs(ratio-1)>1e-5
                    and abs(finite(r["pivot"])-11.84)<1e-4
                    and abs(finite(r["pivot_error"]))<.001 and near(vec(r["pos"]),WORLD,.001),
                    "invalid arch command/footing receipt")
            ratios.add(ratio)
    if active:
        require(len(ratios)==1,"inconsistent high/low scoped ratio")
    coverage = [r for r in rows(log,"DVR_WORLD_COVERAGE") if r["area"]=="FieldLight9"
                and int(r["owner"],16)==high]
    return dict(role=role, lighting=light, low_selected=bool(selected[LOW]),
                resident_complete=bool(coverage and all(r["complete"]=="1" for r in coverage)),
                ratio=next(iter(ratios)) if ratios else None)


def load(path,scene,active,guest):
    r=json.loads((path/"result.json").read_text(encoding="utf-8-sig"))
    log=(path/"gateway-full-trace.txt").read_text(encoding="utf-8-sig")
    require(r["scene"]==scene and r["scene_confirmed"] and r["actual"]==r["expected"]==[0,int(scene[10:])-1]
            and r["status"]=="smoke_pass"
            and not r["failures"] and r["exit"]==0 and r["stereo"]==[4200,4200,0]
            and r["build"]["albw"]==guest and r["save_fixture"], "wrong/failed fixture")
    require(r["roomvis_capacity"]["required"]==512 and not r["roomvis_capacity"]["failures"]
            and "paired=512" in log and not any(s in log for s in
            ("DVR_ROOMVIS_ADMISSION:","DVR_ROOMVIS_READ_REJECT:","DVR_ROOMVIS_SPHERE_ADMISSION:")),
            "room visibility admission")
    opts=r["render_options"]
    require(opts[MODE]==("paired-dynamic" if active else "authored")
            and "ALBW_DVR_INCLINE_STRENGTH" not in opts
            and str(FRAME) in r["draw_probe_frames"].split(","),"wrong scoped experiment")
    cam=r["inspection_camera"]
    require(r["inspection_camera_verified"] and near(cam["target"],TARGET,.0001)
            and len(cam["pose"])==3 and all(math.isfinite(x) for x in cam["pose"]),
            "wrong inspection camera")
    cameras=[(int(f),*(finite(s) for s in v[:5]),int(v[5])) for f,*v in CAM.findall(log)]
    require(cameras and any(3900<=c[0]<=FRAME for c in cameras)
            and all(near(c[1:4],cam["pose"],.0011) for c in cameras),
            "missing actual optical camera")
    targets=[(int(f),vec(xyz),finite(distance)) for f,xyz,distance in re.findall(
        r"(?m)^DVR_SWEEP_TARGET: f=(\d+) xyz=(\S+) distance=(\S+)$",log)]
    require(targets and any(3900<=t[0]<=FRAME for t in targets)
            and all(near(t[1],TARGET,.0001) and abs(t[2]-cam["pose"][2])<.0011 for t in targets),
            "missing actual matched target")
    selected=draw_and_route(log,scene,active)
    if active:
        require(any(c[-1]==1 and abs(c[-2]-selected["ratio"])<1e-5
                    for c in cameras if 3900<=c[0]<=FRAME),"correction not tied to scoped camera")
    caps=PAIR.findall(log)
    require(len(caps)==1 and caps[0][0]!=caps[0][1] and caps[0][2]!=caps[0][3]
            and caps[0][4]!=caps[0][5] and "DVR_NATIVE_STEREO: diagnostic dump 1/1" in log,
            "missing unique binocular capture")
    images={}
    for eye in ("left","right"):
        w,h,d,p=png_pixels(path/f"dvr-native-{eye}.png")
        info=r["images"][f"dvr-native-{eye}.pam"]
        require((w,h)==tuple(map(int,caps[0][6:]))==(info["width"],info["height"])
                and hashlib.sha256(p).hexdigest()==info["sha256"],"capture hash/dimension mismatch")
        require(len(set(p[i:i+3] for i in range(0,len(p),d)))>1,"blank capture")
        images[eye]=(w,h,d,p)
    return r,selected,cameras,images


def compare(a,b,scene,guest):
    ra,sa,ca,ia=load(a,scene,False,guest)
    rb,sb,cb,ib=load(b,scene,True,guest)
    require(ra["key"]!=rb["key"] and all(ra[k]==rb[k] for k in
            ("build","save_fixture","point","inspection_camera","actors","route_scene_receipts")),
            "unmatched camera/build/save/route")
    require(ca==cb and {k:v for k,v in ra["render_options"].items() if k!=MODE}
            =={k:v for k,v in rb["render_options"].items() if k!=MODE},
            "unmatched actual camera or options")
    require(all(sa[k]==sb[k] for k in ("role","lighting","low_selected","resident_complete")),
            "ownership/lighting changed")
    delta={}
    for eye in ia:
        w,h,d,p=ia[eye]
        ww,hh,dd,q=ib[eye]
        require((w,h,d)==(ww,hh,dd),"unmatched raster dimensions")
        changed=[i//d for i in range(0,len(p),d) if p[i:i+3]!=q[i:i+3]]
        require(changed,"no candidate RGB change in "+eye)
        delta[eye]=dict(changed=len(changed),total=w*h,
                        bbox=[min(i%w for i in changed),min(i//w for i in changed),
                              max(i%w for i in changed),max(i//w for i in changed)])
    return dict(selection=sb,eyes=delta,inspection_camera=rb["inspection_camera"],
                build=rb["build"],save_fixture=rb["save_fixture"])


def main():
    p=argparse.ArgumentParser(description=__doc__)
    for n in ("native_control","native_candidate","resident_control","resident_candidate"):
        p.add_argument(n,type=Path)
    p.add_argument("--guest",required=True)
    a=p.parse_args()
    try:
        require(re.fullmatch("[0-9a-f]{64}",a.guest),"expected exact guest SHA256")
        n=compare(a.native_control,a.native_candidate,"FieldLight9",a.guest)
        r=compare(a.resident_control,a.resident_candidate,"FieldLight16",a.guest)
        require(n["inspection_camera"]==r["inspection_camera"],"unmatched cross-context target")
        require(n["build"]==r["build"] and n["save_fixture"]==r["save_fixture"],
                "unmatched cross-context build/save")
        result=dict(matched_producer_and_capture=True,native=n,resident=r,
                    semantic_raster_acceptance=False,
                    note="Inspect both matched A/B crops; cross-scene pixels need not be equal.")
    except (ValueError,KeyError,TypeError,OSError,struct.error,zlib.error) as e:
        result=dict(matched_producer_and_capture=False,error=str(e))
    print(json.dumps(result,indent=2))
    return 0 if result["matched_producer_and_capture"] else 1


if __name__=="__main__":
    raise SystemExit(main())
