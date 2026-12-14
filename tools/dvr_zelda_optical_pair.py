#!/usr/bin/env python3
"""Verify the fixed IndoorLight12 branch224 optical A/B, without launching a game.

Inputs are two independently archived runner evidence directories. The first
must have ALBW_DVR_INCLINE_STRENGTH=0; the second must leave it absent.
This proves matched producer geometry and captures, not semantic pixel
segmentation, real headset presentation or story progression.
"""
import argparse
import hashlib
import json
import math
from pathlib import Path
import re
import struct
import zlib

FRAMES = {3480: "ZeldaDemo", 3600: "ZeldaDemo", 3900: "ZeldaDemo", 4199: "Zelda"}
PARTS = ("instance", "root", "spine")
STRENGTH = "ALBW_DVR_INCLINE_STRENGTH"
CAMERA = "ALBW_DVR_SWEEP_CAMERA"
POSE = re.compile(
    r"^DVR_ZELDA_POSE: f=(\d+) name=(\w+) instance=([0-9a-f]+) skel=([0-9a-f]+)"
    r" mesh=(\d+) route=(\d+) part=(\w+) ratio=(\S+) corrected=([01])"
    r" native_up=(\S+) native_pos=(\S+) gpu_up=(\S+) gpu_pos=(\S+)$", re.M)
CAM = re.compile(r"^DVR_SWEEP_CAMERA: f=(\d+) pitch=(\S+) yaw=(\S+) distance=(\S+)"
                 r" convergence=(\S+) ratio=(\S+) zelda_only=([01])$", re.M)
DRAW = re.compile(r"^DVR_SWEEP_DRAW: f=(\d+) model=(Zelda(?:Demo)?) mesh=(\d+)"
                  r" material=(\d+) instance=0x([0-9a-f]+) pos=(\S+) up=(\S+)$", re.M)
PAIR = re.compile(r"^DVR_NATIVE_STEREO: frame=4200 pairs=4200 missing=0 ids=(\d+)/(\d+)"
                  r" serial=(\d+)/(\d+) tex=(\d+)/(\d+) size=(\d+)x(\d+)$", re.M)
TOL = 3e-5


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def finite(s):
    v = float(s)
    require(math.isfinite(v), "nonfinite receipt")
    return v


def vec(s):
    v = tuple(map(finite, s.split(",")))
    require(len(v) == 3, "invalid vector")
    return v


def near(a, b, tol=TOL):
    return len(a) == len(b) and all(abs(x-y) <= tol for x, y in zip(a, b))


def sub(a, b):
    return tuple(x-y for x, y in zip(a, b))


def add(a, b):
    return tuple(x+y for x, y in zip(a, b))


def rotation(up, ratio):
    x, y, z = up
    h = math.hypot(x, z)
    require(h > 0 and y > 0, "not the observed positive-up tilted actor")
    angle = math.atan2(h, y)
    target = min(angle*ratio, math.pi/3)
    t = target-angle
    ax, az = z/h, -x/h
    c, s = math.cos(t), math.sin(t)
    v = 1-c
    rows = ((c+ax*ax*v, -az*s, ax*az*v),
            (az*s, c, -ax*s),
            (ax*az*v, ax*s, c+az*az*v))
    return angle, target, lambda p: tuple(sum(a*b for a, b in zip(r, p)) for r in rows)


def pose_rows(log):
    out = {}
    for m in POSE.finditer(log):
        f, name, instance, skel, mesh, route, part, ratio, corrected, *vectors = m.groups()
        f, mesh, route = map(int, (f, mesh, route))
        if f not in FRAMES:
            continue
        require(name == FRAMES[f] and 0 <= mesh < 4 and part in PARTS and route in (0,1,2),
                "unexpected selected pose")
        row = (int(instance,16), int(skel,16), route, finite(ratio), int(corrected),
               *(vec(s) for s in vectors))
        require(row[0] and row[1], "missing instance/skeleton")
        key = (f, mesh, part)
        require(key not in out or out[key] == row, "ambiguous repeated selected pose")
        out[key] = row
    require(set(out) == {(f,m,p) for f in FRAMES for m in range(4) for p in PARTS},
            "missing selected pose/mesh/part")
    return out


def draw_rows(log, poses):
    out = {}
    for m in DRAW.finditer(log):
        f,name,mesh,material,inst,pos,up = m.groups()
        f,mesh,material = map(int,(f,mesh,material))
        if f not in FRAMES:
            continue
        require(name == FRAMES[f] and (f,mesh,"instance") in poses,"unexpected selected draw")
        p = poses[f,mesh,"instance"]
        require(int(inst,16)==p[0] and near(vec(pos),p[6],.00011)
                and near(vec(up),p[5],.000011),"draw and pose identity mismatch")
        require((f,mesh) not in out or out[f,mesh]==material,"ambiguous material")
        out[f,mesh]=material
    require(set(out)=={(f,m) for f in FRAMES for m in range(4)},"missing selected draw")
    return out


def png_pixels(path):
    # Runner's own PNG encoder writes RGB/RGBA, noninterlaced, filter zero.
    # CRC and raw-pixel SHA check catch stale/mismatched captures.
    data = path.read_bytes()
    require(data.startswith(b"\x89PNG\r\n\x1a\n"),"bad PNG signature")
    i, header, compressed, ended = 8, None, [], False
    while i+12 <= len(data):
        n, tag = struct.unpack_from(">I4s",data,i)
        require(n <= len(data)-i-12,"truncated PNG")
        body = data[i+8:i+8+n]
        require(zlib.crc32(tag+body)&0xffffffff == struct.unpack_from(">I",data,i+8+n)[0],
                "PNG CRC mismatch")
        i += n+12
        if tag==b"IHDR":
            require(header is None and n==13,"bad PNG header")
            header=struct.unpack(">2I5B",body)
        elif tag==b"IDAT":
            compressed.append(body)
        elif tag==b"IEND":
            require(n==0,"bad PNG end")
            ended=True
            break
        else:
            raise ValueError("unexpected runner PNG chunk")
    require(ended and i==len(data) and header is not None,"incomplete PNG")
    w,h,bits,color,compression,filt,interlace=header
    require(1<=w<=8192 and 1<=h<=8192 and bits==8 and color in (2,6)
            and (compression,filt,interlace)==(0,0,0),"unsupported PNG")
    d=3 if color==2 else 4
    stride=w*d+1
    obj=zlib.decompressobj()
    scan=obj.decompress(b"".join(compressed),h*stride+1)
    require(len(scan)==h*stride and obj.eof and not obj.unused_data,"bad PNG payload")
    require(all(scan[y*stride]==0 for y in range(h)),"unexpected PNG row filter")
    return w,h,d,b"".join(scan[y*stride+1:(y+1)*stride] for y in range(h))


def load(path):
    r=json.loads((path/"result.json").read_text(encoding="utf-8-sig"))
    log=(path/"zelda-full-trace.txt").read_text(encoding="utf-8-sig")
    require(r["scene"]=="IndoorLight12" and r["point"]==8 and r["mode"]=="neighbours"
            and r["zelda_fixture"]=="branch224" and r["scene_confirmed"]
            and r["actual"]==r["expected"]==[2,11],"wrong story fixture")
    require(r["status"]=="smoke_pass" and r["exit"]==0 and not r["failures"]
            and r["stereo"]==[4200,4200,0],"failed or incomplete runtime")
    require(r["roomvis_capacity"]["required"]==512 and not r["roomvis_capacity"]["failures"]
            and "paired=512" in log and not any(s in log for s in
            ("DVR_ROOMVIS_ADMISSION:","DVR_ROOMVIS_READ_REJECT:","DVR_ROOMVIS_SPHERE_ADMISSION:")),
            "room visibility admission")
    require(r["draw_probe_frames"]=="3480,3600,3900,4199","wrong probe frames")
    require(r["build"] and r["save_fixture"],"missing build/save provenance")
    require(r["zelda_pose_receipts"]==[l for l in log.splitlines() if l.startswith("DVR_ZELDA_POSE:")],
            "pose receipt/archive mismatch")
    require(any(a["name"]=="PlayerObject" and a["position"]==[0.,6.,-52.] for a in r["actors"]),
            "story route did not reach expected player position")
    p=pose_rows(log)
    draws=draw_rows(log,p)
    cameras=[(int(f),*(finite(s) for s in vals[:5]),int(vals[5]))
             for f,*vals in CAM.findall(log)]
    require(cameras and all(c[1]!=0 and c[2]==0 and c[3]>0 for c in cameras)
            and any(3900<=c[0]<=4199 for c in cameras),"missing matched nonzero optical camera")
    cap=PAIR.findall(log)
    require(len(cap)==1 and cap[0][0]!=cap[0][1] and cap[0][2]!=cap[0][3]
            and cap[0][4]!=cap[0][5] and "DVR_NATIVE_STEREO: diagnostic dump 1/1" in log,
            "missing unique binocular capture provenance")
    eyes={}
    for eye in ("left","right"):
        w,h,d,pixels=png_pixels(path/f"dvr-native-{eye}.png")
        info=r["images"][f"dvr-native-{eye}.pam"]
        require((w,h)==tuple(map(int,cap[0][6:]))==(info["width"],info["height"])
                and hashlib.sha256(pixels).hexdigest()==info["sha256"],"capture hash/dimension mismatch")
        require(len(set(pixels[i:i+3] for i in range(0,len(pixels),d)))>1,"blank capture")
        eyes[eye]=(w,h,d,pixels)
    return r,p,draws,cameras,eyes


def compare(control, candidate, guest):
    a,pa,da,ca,ea=load(control)
    b,pb,db,cb,eb=load(candidate)
    require(a["key"]!=b["key"],"same evidence key")
    require(a["build"]==b["build"] and a["build"]["albw"]==guest
            and a["save_fixture"]==b["save_fixture"],"unmatched build/save")
    require(a["actors"]==b["actors"] and a["route_scene_receipts"]==b["route_scene_receipts"]
            and da==db,"unmatched actor/route/material selection")
    oa,ob=dict(a["render_options"]),dict(b["render_options"])
    require(oa.pop(STRENGTH,None)=="0" and STRENGTH not in ob and oa==ob
            and CAMERA in oa and a["view"]==b["view"]!="authored","unmatched optical policy")
    require([c[:5] for c in ca]==[c[:5] for c in cb]
            and all(c[5:]==(1.,0) for c in ca),"unmatched camera/projection parameters")
    # The chosen low camera is required to decrease (not increase) the lean.
    require(any(0<=c[5]<1 and c[6]==1 for c in cb),"candidate never reduced inclination")
    for key,p in pa.items():
        q=pb[key]
        require(p[2]==q[2] and p[3:5]==(1.,0) and p[5:7]==q[5:7]
                and p[5:7]==p[7:9],"native pose or producer changed")
    summary={}
    for f in FRAMES:
        p=pa[f,0,"instance"]
        q=pb[f,0,"instance"]
        for rows in (pa,pb):
            basis=rows[f,0,"instance"]
            for mesh in range(4):
                for part in PARTS:
                    row=rows[f,mesh,part]
                    require(row[:2]==basis[:2] and row[3:5]==basis[3:5]
                            and row[5:]==rows[f,0,part][5:],"inconsistent mesh pose")
        if FRAMES[f]=="ZeldaDemo":
            require(q[3:5]==(1.,0) and all(pb[f,m,t][5:7]==pb[f,m,t][7:9]
                    for m in range(4) for t in PARTS),"upright control altered")
            continue
        require(0<=q[3]<1 and q[4]==1,"ordinary Zelda was not corrected")
        angle,target,rotate=rotation(p[5],q[3])
        require(32<math.degrees(angle)<34,"not the recorded ordinary Zelda lean")
        pivot=p[6]
        for mesh in range(4):
            for part in PARTS:
                row=pb[f,mesh,part]
                require(near(row[7],rotate(row[5])) and near(row[8],add(pivot,rotate(sub(row[6],pivot)))),
                        "GPU pose differs from rigid instance-origin rotation")
        summary={"native_degrees":math.degrees(angle),"target_degrees":math.degrees(target),"ratio":q[3]}
    deltas={}
    for eye in ea:
        w,h,d,x=ea[eye]
        ww,hh,dd,y=eb[eye]
        require((w,h,d)==(ww,hh,dd),"unmatched capture dimensions")
        changed=[i//d for i in range(0,len(x),d) if x[i:i+3]!=y[i:i+3]]
        require(changed,"no optical RGB change in "+eye)
        deltas[eye]={"rgb_changed_pixels":len(changed),"total_pixels":w*h,
                     "bbox":[min(i%w for i in changed),min(i//w for i in changed),
                             max(i%w for i in changed),max(i//w for i in changed)],
                     "max_rgb_delta":max(abs(x[i]-y[i]) for i in range(len(x)) if i%d<3)}
    return {"matched_pose_and_capture":True,"guest":guest,"pose":summary,"eyes":deltas,
            "semantic_raster_acceptance":False,
            "note":"Producer rotation and binocular changes verified; inspect actor-local pixels and unchanged surroundings separately."}


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("control",type=Path)
    p.add_argument("candidate",type=Path)
    p.add_argument("--guest",required=True)
    a=p.parse_args()
    try:
        require(re.fullmatch("[0-9a-f]{64}",a.guest),"expected exact guest SHA256")
        result=compare(a.control,a.candidate,a.guest)
    except (ValueError,KeyError,TypeError,OSError,struct.error,zlib.error) as e:
        print(json.dumps({"matched_pose_and_capture":False,"error":str(e)},indent=2))
        return 1
    print(json.dumps(result,indent=2))
    return 0


if __name__=="__main__":
    raise SystemExit(main())
