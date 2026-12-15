#!/usr/bin/env python3
"""DioramaVR regression inventory and bounded native scene runner.

Run from Exarig: python tools/dvr_scene_sweep.py --catalog
Pilot: python tools/dvr_scene_sweep.py --scenes FieldLight26 FieldLight27 --modes reference neighbours
All debug-table scenes: --all --limit 12 --offset N (resume by explicit offset)
All declared entry points: add --all-entries
Optional --views authored low high wide side (requires camera sweep hook for non-authored).
Never runs the live profile; serial processes, fixed binary package, no candidate accumulation.
"""
import argparse
import bisect
import collections
import hashlib
import itertools
import json
import math
import os
from pathlib import Path
import re
import shutil
import struct
import statistics
import subprocess
import sys
import tempfile
import time
import zlib

from event_catalog import romfs_files, byaml
from dvr_camera_receipt import camera_receipt
from dvr_wall_receipt import CASES as WALL_SOURCE_CASES, recognize as wall_source_recognize
from dvr_crossing_receipt import CASES as CROSSING_CASES, recognize as crossing_recognize, capacity_receipt
from dvr_stall_receipt import analyze as stall_analyze

REPO = Path(__file__).resolve().parents[1]
ROOT = REPO.parent
BENCHMARK_MODE = os.environ.get("DVR_SWEEP_BENCHMARK", "")
if BENCHMARK_MODE=="1":BENCHMARK_MODE="stereo-full-side"
BENCHMARK_CONFIGS={"mono-local":("reference","authored"),
                   "desktop-native":("reference","authored"),
                   "stereo-local-authored":("reference","authored"),
                   "stereo-local-side":("reference","side"),
                   "stereo-full-side":("neighbours","side")}
BENCHMARK = bool(BENCHMARK_MODE)
DESKTOP_CONTROL = BENCHMARK_MODE=="desktop-native"
MONO_BENCHMARK = BENCHMARK_MODE in ("mono-local","desktop-native")
PAD_TIMING = DESKTOP_CONTROL and os.environ.get("DVR_SWEEP_LATENCY_TRACE")=="1"
COMMAND_COST = os.environ.get("DVR_SWEEP_COMMAND_COST", "")
if COMMAND_COST and (COMMAND_COST not in ("off","on") or not PAD_TIMING):
    raise SystemExit("Command cost requires desktop-native with the same pad timing in both cells")
COMMAND_INSPECT = os.environ.get("DVR_SWEEP_COMMAND_INSPECT", "") == "1"
if COMMAND_INSPECT and COMMAND_COST!="on":
    raise SystemExit("Live inspection requires its own observer-on diagnostic cell")
COMMAND_UNPROFILED = os.environ.get("DVR_SWEEP_COMMAND_UNPROFILED", "") == "1"
if COMMAND_UNPROFILED and (not COMMAND_COST or COMMAND_INSPECT):
    raise SystemExit("Unprofiled timing requires a separate native command-cost control")
COMMAND_PROFILE_EVERY = 0 if COMMAND_UNPROFILED else 120
COMMAND_BOOTSTRAP = os.environ.get("DVR_SWEEP_COMMAND_BOOTSTRAP", "") == "1"
if COMMAND_BOOTSTRAP and (COMMAND_COST!="on" or COMMAND_INSPECT):
    raise SystemExit("Resource bootstrap requires a separate observer-on cost cell")
COMMAND_CLOSURE = os.environ.get("DVR_SWEEP_COMMAND_CLOSURE", "") == "1"
if COMMAND_CLOSURE and (not COMMAND_BOOTSTRAP or COMMAND_INSPECT):
    raise SystemExit("Native closure requires its own bootstrapped producer-only cost cell")
COMMAND_VISUAL = os.environ.get("DVR_SWEEP_COMMAND_VISUAL", "") == "1"
if COMMAND_VISUAL and (not COMMAND_CLOSURE or COMMAND_INSPECT or not COMMAND_UNPROFILED):
    raise SystemExit("Original writer trace requires its own unprofiled strict producer cell")
if BENCHMARK and BENCHMARK_MODE not in BENCHMARK_CONFIGS:
    raise SystemExit("Unknown DVR_SWEEP_BENCHMARK configuration")
BENCHMARK_PROFILE = os.environ.get("DVR_SWEEP_PROFILE")=="1"
FRAME_TRACE = DESKTOP_CONTROL or os.environ.get("DVR_SWEEP_FRAME_TRACE")=="1"
REPLAY_PAIR = os.environ.get("DVR_SWEEP_REPLAY_PAIR")=="1"
TEMPORAL_PAIR = os.environ.get("DVR_SWEEP_TEMPORAL_PAIR")=="1"
PLAYER_CAMERA = os.environ.get("DVR_SWEEP_PLAYER_CAMERA")=="1"
VISUAL_CASE = os.environ.get("DVR_SWEEP_VISUAL_CASE", "")
CROSSING_CASE = os.environ.get("DVR_SWEEP_CROSSING_CASE", "")
CROSSING_VISUAL = os.environ.get("DVR_SWEEP_CROSSING_VISUAL", "") == "1"
CROSSING_TIMING = os.environ.get("DVR_SWEEP_CROSSING_TIMING", "")
BREAKWALL_MODE = os.environ.get("DVR_SWEEP_BREAKWALL_MODE", "")
ACCEPTED_BASELINE = os.environ.get("DVR_SWEEP_ACCEPTED_BASELINE", "")
ZELDA_FIXTURE = os.environ.get("DVR_SWEEP_ZELDA_FIXTURE", "")
ACCEPTED_RECEIPT = "1797215110110501600"
ACCEPTED_GAME = {
    "ALBW.exe": "307671b2f7d98fb721e86a094357a89966a69665812f8044912550a30823ec93",
    "albw": "1083e264073a521d62833ed190f24f9526816593d319b3d1c691d54176ceb14f",
    "albw.ssmap": "9471c8d053f78d0a1bff15a8f01abe1cef8b6615182fa59fb3bdaedf4e09ad64",
    "SDL3.dll": "3b5ca86bd54fbad150599ba353619ebdc8ebd8a7671d7d6991c9544f1fcc16e2",
}
ROOMVIS_CAPACITY = os.environ.get("DVR_SWEEP_ROOMVIS_CAPACITY", "")
if ZELDA_FIXTURE and (ZELDA_FIXTURE not in ("control","branch224") or CROSSING_CASE or VISUAL_CASE or BENCHMARK or PLAYER_CAMERA or FRAME_TRACE or REPLAY_PAIR or TEMPORAL_PAIR or os.environ.get("DVR_SWEEP_ACCEPTANCE")!="1" or any(k.startswith(("DVR_SWEEP_ALBW_","DVR_SWEEP_TRANSITION_")) for k in os.environ)):
    raise SystemExit("Zelda fixture requires its own fixed isolated acceptance run")
if ACCEPTED_BASELINE and (ACCEPTED_BASELINE!=ACCEPTED_RECEIPT or CROSSING_CASE!="castle-transition" or CROSSING_VISUAL or BREAKWALL_MODE or os.environ.get("DVR_SWEEP_ACCEPTANCE")!="1" or os.environ.get("DVR_SWEEP_CROSSING_GUEST")!=ACCEPTED_GAME["albw"]):
    raise SystemExit("Accepted baseline requires the exact isolated castle fixture and accepted receipt")
if BREAKWALL_MODE not in ("", "0", "1") or (BREAKWALL_MODE and (CROSSING_CASE!="crash-north" or CROSSING_VISUAL)):
    raise SystemExit("Breakwall mode requires the fixed crash-north isolated route")
if ROOMVIS_CAPACITY not in ("", "512"):
    raise SystemExit("Unknown paired room visibility capacity requirement")
if CROSSING_TIMING and (CROSSING_TIMING not in ("1","detail","texture-off","frame-end") or CROSSING_CASE != "castle-transition" or CROSSING_VISUAL or BREAKWALL_MODE or ROOMVIS_CAPACITY != "512" or (ACCEPTED_BASELINE and CROSSING_TIMING!="1")):
    raise SystemExit("Timing-only control requires the exact castle route and paired512 gate")
if CROSSING_VISUAL and (not CROSSING_CASE or not CROSSING_CASES.get(CROSSING_CASE,{}).get("visual_window")):
    raise SystemExit("Crossing visual capture requires the measured Sanctuary crossing case")
if CROSSING_CASE:
    if CROSSING_CASE not in CROSSING_CASES or BENCHMARK or VISUAL_CASE or PLAYER_CAMERA or REPLAY_PAIR or TEMPORAL_PAIR or os.environ.get("DVR_SWEEP_ACCEPTANCE")!="1":
        raise SystemExit("Crossing regression requires its own isolated acceptance case")
    if any(k.startswith("DVR_SWEEP_ALBW_") or k.startswith("DVR_SWEEP_TRANSITION_") for k in os.environ):
        raise SystemExit("Crossing regression pins its route and render settings")
    FRAME_TRACE=True
    PLAYER_CAMERA=True
VISUAL_CASES = ("shadow-candidate", "shadow-legacy", "flash-light", *WALL_SOURCE_CASES)
WALL_SOURCE_CASE = VISUAL_CASE in WALL_SOURCE_CASES
if VISUAL_CASE and (VISUAL_CASE not in VISUAL_CASES or BENCHMARK or PLAYER_CAMERA or FRAME_TRACE or REPLAY_PAIR or TEMPORAL_PAIR):
    raise SystemExit("Visual evidence is a separate bounded diagnostic case")
if VISUAL_CASE and os.environ.get("DVR_SWEEP_ACCEPTANCE")!="1":
    raise SystemExit("Visual case requires Main's isolated smoke worker")
if VISUAL_CASE and any(k.startswith("DVR_SWEEP_ALBW_") or k.startswith("DVR_SWEEP_TRANSITION_") for k in os.environ):
    raise SystemExit("Visual case pins its own render options and route")
if PLAYER_CAMERA and BENCHMARK:
    raise SystemExit("Player-height camera diagnosis is separate from matched performance runs")
if TEMPORAL_PAIR and (REPLAY_PAIR or BENCHMARK or PLAYER_CAMERA or FRAME_TRACE or os.environ.get("DVR_SWEEP_ACCEPTANCE")!="1"):
    raise SystemExit("Temporal pair proof requires its own isolated acceptance case")
if BENCHMARK_PROFILE and BENCHMARK_MODE!="stereo-full-side":
    raise SystemExit("The sampled CPU diagnostic requires stereo-full-side")
# The existing isolated smoke worker can opt into a separate, explicitly
# benchmark-only case without replacing the ordinary acceptance evidence.
WORK = ROOT / ("native-scene-sweep" if BENCHMARK else "native-dev-builds/acceptance-smoke" if os.environ.get("DVR_SWEEP_ACCEPTANCE")=="1" else "native-fog-regression/scene-evidence" if os.environ.get("DVR_SWEEP_WORLD_PROBE")=="1" else "native-scene-sweep")
if VISUAL_CASE:WORK=ROOT/"native-dev-builds/visual-evidence"
if CROSSING_CASE:WORK=ROOT/"native-dev-builds/crossing-evidence"
STAGE = ROOT / "native-dev-builds/staged"
PROFILE = ROOT / "native-viewport-test-data"
ROM = Path(r"C:\Emulation\ROMs\3DS\00040000000EC400 The Legend of Zelda - A Link Between Worlds (Europe).cci")
# pitch delta, azimuth delta, distance in metres; authored means no replacement.
VIEWS = {"authored": None, "low": (-30,0,1.35), "high": (30,0,1.35),
         "wide": (0,0,2.6), "side": (-20,60,1.5), "reverse": (0,180,1.5)}
MODES = {"reference": False, "neighbours": True, "tree-legacy": True,
         "orphan-legacy": True, "orphan-restored": True,
         "foliage-authored": True, "foliage-twosided": True,
         "gap-legacy": True, "gap-restored": True,
         "tree-scenery-legacy": True, "tree-scenery-complete": True,
         "gateway-authored": True, "gateway-upright": True}
RUN_MAX = 24
EVIDENCE_CAP = 96 * 1024 * 1024
BOOT = 3300
CAMERA_START = 3500 if BENCHMARK else 3900
CAPTURE = 4560 if BENCHMARK else 4200
if CROSSING_CASE:CAPTURE=CROSSING_CASES[CROSSING_CASE].get("capture",4200)
# Keep all frames through the original 4800 endpoint. Move only the
# diagnostic readbacks and final actor inventory outside that window.
if CROSSING_TIMING:CAPTURE=4840
END = CAPTURE+60
VISUAL_WINDOW = (3635,3714) if VISUAL_CASE=="flash-light" else (3599,3601)
if CROSSING_VISUAL:VISUAL_WINDOW=CROSSING_CASES[CROSSING_CASE]["visual_window"]
if WALL_SOURCE_CASE:
    VISUAL_WINDOW=(CAPTURE-2,CAPTURE)
elif VISUAL_CASE:
    CAMERA_START=3500
    CAPTURE=3900 if VISUAL_CASE=="flash-light" else 3601
    END=3950 if VISUAL_CASE=="flash-light" else 3660
MEASURE_START, MEASURE_END = 3720, 4440
BENCHMARK_VERSION = 2

def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as f:
        for b in iter(lambda:f.read(1024*1024), b""): h.update(b)
    return h.hexdigest()

def atomic_json(path, data):
    tmp = path.with_suffix(path.suffix + ".tmp")
    tmp.write_text(json.dumps(data, indent=2, ensure_ascii=True), encoding="utf-8")
    os.replace(tmp,path)

def catalog(rom):
    files = dict(romfs_files(str(rom)))
    src = (REPO/"native/platform/debugtools.c").read_text()
    part = src.split("static const DbgCourse dbg_courses[] = {",1)[1].split("#define DBG_COURSES",1)[0]
    courses = [(name,int(n)) for name,n in re.findall(r'\{"([A-Za-z0-9]+)",\s*(?:"[^"]*"|NULL),\s*(\d+)\}',part)]
    cids = {name:(i,n) for i,(name,n) in enumerate(courses)}
    result=[]
    for path in sorted(files):
        m = re.fullmatch(r"World/Byaml/([A-Za-z]+)(\d+)_stage\.byaml",path)
        if not m: continue
        course, room = m.group(1),int(m.group(2))
        cid,count=cids.get(course,(-1,0))
        data=byaml(files[path]())
        points=[]
        for e in data.get("System",[]):
            if e.get("ID")!=7 or not e.get("ARG") or len(e.get("SRT",[]))<9: continue
            points.append({"point":int(e["ARG"][0]),"position":e["SRT"][6:9],"flags":e.get("FLG",[])})
        points.sort(key=lambda x:(any(x["flags"]),x["point"]!=0,x["point"]))
        objs=data.get("Objs",[])
        entry={"scene":course+str(room),"course":course,"course_id":cid,"room":room,
            "stage":path,"debug_warpable":cid>=0 and 1<=room<=count,
            "entries":points,"object_count":len(objs),"rail_count":len(data.get("Rails",[])),
            "archive_present":"Archive/"+course+str(room)+".szs" in files,
            "script_objects":[{"name":o.get("NME"),"id":o.get("ID"),"flags":o.get("FLG"),"position":o.get("SRT",[])[6:9]}
                for o in objs if re.search("BlacksmithKid|BlackSmithKid|Gulley|Gully",str(o.get("NME","")),re.I)]}
        result.append(entry)
    return {"rom":str(rom),"stage_assets":len(result),"debug_warpable":sum(x["debug_warpable"] for x in result),
            "entry_points":sum(len(x["entries"]) for x in result if x["debug_warpable"]),
            "course_counts":dict(courses),"scenes":result}

def stage_package():
    rows={}
    for line in (STAGE/"SHA256SUMS").read_text().splitlines():
        h,n=line.split();rows[n]=h
    assert set(rows)=={"ALBW.exe","albw","albw.ssmap","SDL3.dll"}
    for n,h in rows.items(): assert digest(STAGE/n)==h,n
    return rows


def accepted_package(source):
    # A deliberately narrow, read-only snapshot of the one accepted package.
    # Do not execute from the owner's install, copy any owner logs/profile,
    # or replace the current staged candidate.
    provenance=source/"build-provenance.json"
    manifest=source/"installed-sha256.json"
    p=json.loads(provenance.read_text(encoding="utf-8"))
    m=json.loads(manifest.read_text(encoding="utf-8"))
    if (p.get("receipt")!=ACCEPTED_RECEIPT or p.get("state")!="compiled" or
            p.get("package")!=m or any(m.get(n)!=h or digest(source/n)!=h for n,h in ACCEPTED_GAME.items())):
        raise RuntimeError("Accepted baseline installed provenance or game bytes differ")
    return {"provenance":digest(provenance),"manifest":digest(manifest)}

def fixture(case_dir, source):
    # Complete independent archive. No game process ever opens the live data directory.
    data=case_dir/"profile"
    p=data/"config/albw-port/layout.cfg";p.parent.mkdir(parents=True,exist_ok=True)
    shutil.copy2(source/"config/albw-port/layout.cfg",p)
    # Preserve owner volume in fixture; test process is also explicitly muted.
    assert re.search(r"(?m)^volume\s+\d+",p.read_text())
    shutil.copytree(source/"share/albw-port/save",data/"share/albw-port/save",dirs_exist_ok=True)
    assert (data/"share/albw-port/save/savedata.format").is_file()
    assert (data/"share/albw-port/save/savedata/SaveCommon.bin").is_file()
    return data

def read_image(path):
    # Native raw P7 PAM / P6 PPM, no Pillow dependency.
    with path.open("rb") as f:
        magic=f.readline().strip()
        if magic==b"P7":
            fields={}
            while True:
                line=f.readline()
                if line.strip()==b"ENDHDR":break
                if not line:raise ValueError("bad PAM")
                k,v=line.split(None,1);fields[k]=v
            w,h,d=(int(fields[k]) for k in (b"WIDTH",b"HEIGHT",b"DEPTH"))
        elif magic==b"P6":
            w,h=map(int,f.readline().split());assert f.readline().strip()==b"255";d=3
        else:raise ValueError("bad image magic")
        if not (1<=w<=8192 and 1<=h<=8192 and d in (3,4)):raise ValueError("bad dimensions")
        raw=f.read();assert len(raw)==w*h*d
        return w,h,d,raw

def png(path,w,h,d,raw):
    def chunk(tag,b):
        return struct.pack(">I",len(b))+tag+b+struct.pack(">I",zlib.crc32(tag+b)&0xffffffff)
    scan=b"".join(b"\0"+raw[y*w*d:(y+1)*w*d] for y in range(h))
    path.write_bytes(b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",struct.pack(">2I5B",w,h,8,2 if d==3 else 6,0,0,0))
                     +chunk(b"IDAT",zlib.compress(scan,6))+chunk(b"IEND",b""))

def image_metrics(raw,d,w,h):
    rgb=collections.Counter(raw[i:i+3] for i in range(0,len(raw),d))
    color,count=rgb.most_common(1)[0]
    return {"width":w,"height":h,"unique_rgb":len(rgb),"dominant_rgb":list(color),
        "dominant_fraction":round(count/(w*h),6),"sha256":hashlib.sha256(raw).hexdigest(),
        "alpha_occupied":sum(raw[i]!=0 for i in range(3,len(raw),4)) if d==4 else None}

def parse_log(log, scene, view, rc):
    expected=(scene["course_id"],scene["room"]-1)
    route = list(re.finditer(r"route: f=(\d+) course (-?\d+) scene (-?\d+) \(file (\d+)\)",log))
    last=route[-1] if route else None
    actual=(int(last[2]),int(last[3])) if last else None
    # Use the last actor dump, not a static spawn list or actor pointer identities.
    actors=[{"name":m[1],"position":[float(m[i]) for i in (2,3,4)]}
        for m in re.finditer(r"(?m)^actor 0x[0-9a-f]+\s+(\S+)\s+(-?[\d.]+)\s+(-?[\d.]+)\s+(-?[\d.]+)",log,re.I)]
    models=sorted(set(re.findall(r'h3d-models-bt:.*? name "([^"]+)"',log)))
    stereo=list(re.finditer(r"DVR_NATIVE_STEREO: frame=(\d+) pairs=(\d+) missing=(\d+)",log))
    hud=list(re.finditer(r"DVR_HUD_OFFLINE: frame=(\d+) ok=(\d+) layouts=(\d+)/(\d+) rejected=(\d+)",log))
    last_hud=hud[-1] if hud else None
    camera=list(re.finditer(r"DVR_SWEEP_CAMERA: f=(\d+).*",log))
    vis=re.findall(r"DVR_SWEEP_VISIBILITY: .*",log)
    # Newer draw-only visibility snapshots include their actual frame.
    # Require a snapshot after the requested sweep camera starts.
    modern_vis=re.findall(r"DVR_VIEW_VISIBILITY: f=(\d+).*",log)
    if modern_vis:
        vis=[m[0] for m in re.finditer(r"DVR_VIEW_VISIBILITY: f=(\d+).*",log)
             if int(m[1])>=CAMERA_START]
    draws=re.findall(r"DVR_SWEEP_DRAW: .*",log)
    requested=bool(re.search(r"route: scene: course .*: requested",log))
    failures=[]
    if rc!=0:failures.append("process_exit")
    if actual!=expected or not requested:failures.append("scene_not_confirmed")
    if not stereo or int(stereo[-1][3]):failures.append("stereo_missing")
    if view!="authored" and (not camera or int(camera[-1][1])<CAMERA_START):failures.append("camera_hook_unverified")
    if view!="authored" and not vis:failures.append("visibility_hook_unverified")
    if view!="authored" and not draws:failures.append("draw_inventory_missing")
    if re.search(r"(?im)^.*(?:SIGSEGV|access violation|fatal error|route: FAILED)",log):failures.append("runtime_error")
    # Empty HUD can be correct (cutscene). Keep it an explicit review, not a blanket failure.
    return {"actual":actual,"expected":expected,"scene_confirmed":actual==expected,
        "last_scene_frame":int(last[1]) if last else None,"exit":rc,"actors":actors,
        "named_models_seen":models,"fog_models_seen":[m for m in models if "fog" in m.lower()],
        "camera_trace":camera[-3:] and [m[0] for m in camera[-3:]] or [],
        "visibility_trace":vis[-3:],"draw_inventory_count":len(draws),
        "stereo":list(map(int,stereo[-1].groups())) if stereo else None,
        "hud":list(map(int,last_hud.groups())) if last_hud else None,
        "failures":failures,"status":"fail" if failures else "smoke_pass",
        "visual_review":{"actor_occlusion":"pending","material_seams":"pending","depth":"pending","fog_coverage":"pending","hud_readability":"pending"}}

def inspection_camera(view, target=None, distance=None):
    """Explicit override only; retain the historical camera when absent."""
    if target is None and distance is None:
        return None
    if VIEWS[view] is None:
        raise ValueError("Target/distance override requires a non-authored view")
    pitch,yaw,d=VIEWS[view]
    d=d if distance is None else float(distance)
    if not math.isfinite(d) or not .35<=d<=3.5:
        raise ValueError("Inspection distance must be between 0.35 and 3.5 metres")
    xyz=None if target is None else [float(v) for v in target]
    if xyz is not None and (len(xyz)!=3 or not all(math.isfinite(v) and abs(v)<=512 for v in xyz)):
        raise ValueError("Inspection target must contain three finite native coordinates within 512 units")
    return dict(pose=[pitch,yaw,d],target=xyz)

def inspection_receipt(log, camera):
    if camera is None:
        return True
    def close(a,b,tol):
        return len(a)==len(b) and all(math.isfinite(x) and abs(x-y)<=tol for x,y in zip(a,b))
    poses=[]
    for m in re.finditer(r"(?m)^DVR_SWEEP_CAMERA: f=(\d+) pitch=([^ ]+) yaw=([^ ]+) distance=([^ ]+) ",log):
        if CAMERA_START<=int(m[1])<CAPTURE:
            poses.append([float(m[i]) for i in (2,3,4)])
    if not poses or not all(close(p,camera["pose"],.0011) for p in poses):
        return False
    targets=[]
    for m in re.finditer(r"(?m)^DVR_SWEEP_TARGET: f=(\d+) xyz=([^,]+),([^,]+),([^ ]+) distance=([^\s]+)",log):
        if CAMERA_START<=int(m[1])<CAPTURE:
            targets.append([float(m[i]) for i in (2,3,4,5)])
    xyz=camera["target"]
    target_ok = not targets if xyz is None else bool(targets) and all(
        close(t,xyz+[camera["pose"][2]],.0001) for t in targets)
    if not target_ok:return False
    if camera.get("snapshot_isolation"):
        # The optical packet must exist before the destination's first
        # native submission, not just when the final image is captured.
        first=[int(m[1]) for m in re.finditer(
            r"(?m)^DVR_SWEEP_CAMERA: f=(\d+) pitch=",log)]
        if not first or min(first)<camera["from_frame"] or min(first)>=BOOT:return False
        if not any(camera["from_frame"]<=int(m[1])<BOOT and
                   close([float(m[i]) for i in (2,3,4,5)],xyz+[camera["pose"][2]],.0001)
                   for m in re.finditer(
                     r"(?m)^DVR_SWEEP_TARGET: f=(\d+) xyz=([^,]+),([^,]+),([^ ]+) distance=([^\s]+)",log)):
            return False
    return True

def benchmark_metrics(log, scene):
    """Select only steady windows whose entire possible frame span is in
    the measured interval. The periodic coverage log and capture are not
    representative steady workload; retain exact windows for review."""
    lines=log.splitlines()
    markers=[(i,int(m[1])) for i,l in enumerate(lines)
             if (m:=re.match(r"route: f=(\d+) course ",l))]
    positions=[i for i,_ in markers]
    windows=[]
    for i,l in enumerate(lines):
        m=re.match(r"perf: t=(\d+) n=(\d+) fps=([\d.]+) p50=([\d.]+) p95=([\d.]+) p99=([\d.]+).*work99=([\d.]+)",l)
        if not m:continue
        k=bisect.bisect_right(positions,i)
        if k==0 or k==len(markers):continue
        lo,hi=markers[k-1][1]-int(m[2]),markers[k][1]
        if lo<MEASURE_START or hi>=MEASURE_END or lo//600!=hi//600 or lo%600==0:continue
        windows.append(dict(t=int(m[1]),n=int(m[2]),fps=float(m[3]),p50=float(m[4]),p95=float(m[5]),p99=float(m[6]),work99=float(m[7]),possible_frames=[lo,hi]))
    phases=[]
    for m in re.finditer(r"DVR_WORLD_TIMING: f=(\d+) optical=1 native_ms=([\d.]+) terrain_ms=([\d.]+) batch_ms=([\d.]+) detached_ms=([\d.]+) total_ms=([\d.]+)",log):
        f=int(m[1])
        if MEASURE_START<f<MEASURE_END and f%600:phases.append(dict(frame=f,**dict(zip(("native","terrain","batch","detached","total"),map(float,m.groups()[1:])))))
    residency_all=[(int(m[1]),int(m[2]),int(m[3]),int(m[4]),int(m[5])) for m in re.finditer(r"DVR_WORLD_RESIDENCY: f=(\d+) course=(\d+) scene=(\d+) resident=(\d+) wanted=(\d+)",log)]
    prior=[r for r in residency_all if r[0]<=MEASURE_START]
    residency=prior[-1:]+[r for r in residency_all if MEASURE_START<r[0]<MEASURE_END]
    optical=[(int(m[1]),int(m[2]),int(m[3])) for m in re.finditer(r"DVR_VIEW_VISIBILITY: f=(\d+) optical=(\d+) age=\d+ matched=(\d+)",log) if MEASURE_START<=int(m[1])<MEASURE_END]
    routes=[(int(m[1]),int(m[2]),int(m[3])) for m in re.finditer(r"route: f=(\d+) course (-?\d+) scene (-?\d+)",log)]
    expected=(scene["course_id"],scene["room"]-1)
    boundaries=all(any(abs(f-bound)<=2 and (c,s)==expected for f,c,s in routes) for bound in (MEASURE_START,MEASURE_END))
    failures=[]
    if not boundaries:failures.append("benchmark_scene_boundaries_unverified")
    if BENCHMARK_MODE=="stereo-full-side" and (len(residency)<2 or any((c,s)!=expected or n!=37 or w!=37 for _,c,s,n,w in residency)):failures.append("benchmark_full_residency_unverified")
    if BENCHMARK_MODE.endswith("-side") and (len(optical)<4 or any(not v or not matched for _,v,matched in optical)):failures.append("benchmark_optical_packet_unverified")
    if len(windows)<3 or (BENCHMARK_MODE=="stereo-full-side" and len(phases)<4):failures.append("benchmark_insufficient_steady_samples")
    if any((c,s)!=expected for f,c,s in routes if MEASURE_START<=f<=MEASURE_END+2):failures.append("benchmark_scene_changed")
    # Existing native perf accounting: render components are inclusive;
    # do not add their child causes again, and never add async GPU time to
    # the CPU-side wall clock. Slow-frame sampling is explicitly selective.
    frame_samples=[]
    for m in re.finditer(r"(?m)^frame-ms: f=(\d+) ([\d.]+) ms: busy ([\d.]+) \(render ([\d.]+):([^;]+); blocked ([\d.]+).*?; game ([\d.]+)\) wait ([\d.]+) \(swap ([\d.]+) pace ([\d.]+).*?\| top (\S+) ([\d.]+) \|",log):
        f=int(m[1])
        if not MEASURE_START<=f<MEASURE_END or f%600==0:continue
        row=dict(frame=f,frame_ms=float(m[2]),busy=float(m[3]),render=float(m[4]),blocked=float(m[6]),game=float(m[7]),wait=float(m[8]),swap=float(m[9]),pace=float(m[10]),top=m[11],top_ms=float(m[12]))
        row.update({name:float(value) for name,value in re.findall(r"(exec|scanout|composite|frame_end) ([\d.]+)",m[5])})
        frame_samples.append(row)
    frame_keys=("frame_ms","busy","render","blocked","game","wait","swap","pace","exec","scanout","composite","frame_end")
    attribution=dict(threshold_ms=25,sampled_frames=len(frame_samples),limit_hit="frame-ms: further lines suppressed" in log,
                     selected_slow_frames=True,mean_ms={k:statistics.mean(r[k] for r in frame_samples) for k in frame_keys if frame_samples and all(k in r for r in frame_samples)},
                     top_causes=dict(collections.Counter(r["top"] for r in frame_samples)))
    return dict(version=BENCHMARK_VERSION,configuration=BENCHMARK_MODE,frames=[MEASURE_START,MEASURE_END],mode="paced VR-free desktop control on isolated desktop; no physical scanout/latency claim" if DESKTOP_CONTROL else "unpaced offline; not live XR or an original stock executable",windows=windows,phase_ms=phases,residency=residency,optical=optical,scene_boundaries=boundaries,failures=failures,
        fps=sum(w["n"] for w in windows)/sum(w["n"]/w["fps"] for w in windows) if windows else None,
        window_p95_median=statistics.median(w["p95"] for w in windows) if windows else None,
        phase_medians={k:statistics.median(p[k] for p in phases) for k in ("native","terrain","batch","detached","total")} if phases else {},frame_attribution=attribution)

def command_cost_receipt(log, mode, bootstrap=False, require_typed=False, require_gap=False, closure=False,
                         require_closure_stats=False, require_phases=False, profile_every=120):
    """An enabled observer, not merely a diagnostic message, is required."""
    receipts=[line for line in log.splitlines() if line.startswith(("DVR_COMMAND:","DVR_COMMAND_PROFILE:",
              "DVR_COMMAND_RESOURCE:","DVR_COMMAND_BOOTSTRAP:","DVR_COMMAND_GAP:","DVR_COMMAND_ROOT:",
              "DVR_COMMAND_CLOSURE:","DVR_COMMAND_PHASE:","DVR_COMMAND_PHASE_END:"))]
    failures=[]
    def fields(line):
        return {key:int(value) for key,value in re.findall(r"\b(\w+)=(\d+)\b",line)}
    profiles=[fields(line) for line in receipts if line.startswith("DVR_COMMAND_PROFILE:")]
    ends=[fields(line) for line in receipts if line.startswith("DVR_COMMAND: kind=end ")]
    resource_ends=[fields(line) for line in receipts if line.startswith("DVR_COMMAND_RESOURCE: kind=end ")]
    root_ends=[]
    for line in receipts:
        if not line.startswith("DVR_COMMAND_ROOT: kind=end "):continue
        row=fields(line)
        row.pop("last_blockers",None)
        m=re.search(r"\blast_blockers=([0-9a-f]+)\b",line)
        if m:row["last_blockers"]=int(m[1],16)
        row["consumer_read_proof_required"]=line.endswith("; consumer_read_proof_required")
        root_ends.append(row)
    gap_ends=[]
    for line in receipts:
        if not line.startswith("DVR_COMMAND_GAP: kind=end "):continue
        row=fields(line)
        for key in ("mutations","last_mutations"):
            row.pop(key,None)
            m=re.search(r"\b"+key+r"=([0-9a-f]+)\b",line)
            if m:row[key]=int(m[1],16)
        row["diagnostic_only"]=line.endswith("; diagnostic_only")
        gap_ends.append(row)
    starts=[fields(line) for line in receipts if line.startswith("DVR_COMMAND_BOOTSTRAP: window_start ")]
    init=[line for line in receipts if line.startswith("DVR_COMMAND_BOOTSTRAP: enabled ")]
    closure_ends=[]
    for line in receipts:
        if not line.startswith("DVR_COMMAND_CLOSURE: kind=end "):continue
        row=fields(line)
        for key in ("first_blocker","blocker_union"):
            row.pop(key,None)
            m=re.search(r"\b"+key+r"=([0-9a-f]+)\b",line)
            if m:row[key]=int(m[1],16)
        closure_ends.append(row)
    phases=[fields(line) for line in receipts if line.startswith("DVR_COMMAND_PHASE: ")]
    phase_ends=[fields(line) for line in receipts if line.startswith("DVR_COMMAND_PHASE_END: ")]
    if mode=="off":
        if receipts:failures.append("command_observer_unexpected_when_off")
    else:
        enabled=[line for line in receipts if line.startswith("DVR_COMMAND: source observer enabled ")]
        if len(enabled)!=1 or f"range=3719-4440 profile_every={profile_every} " not in enabled[0]:
            failures.append("command_observer_enable_unproved")
        elif ("strict native closure enabled" in enabled[0])!=closure:
            failures.append("command_closure_mode_mismatch")
        frames=[row.get("frame",-1) for row in profiles]
        if profile_every==0:
            if profiles or phases or phase_ends:failures.append("command_profile_unexpected")
        elif (profile_every!=120 or len(frames)<6 or not frames or frames[0]>MEASURE_START or frames[-1]<MEASURE_END-120
                or frames!=sorted(set(frames)) or any(not 3719<=f<=4440 for f in frames)
                or any(not {"observer_ns","hooks","bytes","version_bytes","adopted_bytes","candidate"}<=row.keys() for row in profiles)):
            failures.append("command_observer_profile_incomplete")
        if len(ends)!=1 or ends[0].get("frame")!=4440 or not {"candidates","lost","incomplete","requests","markers","peak_bytes"}<=ends[0].keys():
            failures.append("command_observer_end_unproved")
        if closure or root_ends:
            valid=len(root_ends)==1 and len(ends)==1
            if valid:
                r=root_ends[0]
                valid={"frame","source_complete","blocked","last_blockers","last_ops","last_draw_ops","last_issued","last_reset","last_source_complete","consumer_read_proof_required"}<=r.keys()
                valid=valid and r["frame"]==4440 and r["consumer_read_proof_required"] and r["last_source_complete"] in (0,1) and r["last_reset"] in (0,1)
                if valid and r["last_source_complete"]:
                    valid=not r["last_blockers"] and r["last_draw_ops"]==r["last_issued"] and r["source_complete"]>0
                if valid and closure:
                    published=ends[0].get("published")
                    valid=published is not None and published<=r["source_complete"]
                if valid and not closure:valid=ends[0].get("published",0)==0
            if not valid:failures.append("command_root_end_unproved")
        if closure and (require_closure_stats or closure_ends):
            valid=len(closure_ends)==1 and len(ends)==1
            if valid:
                c=closure_ends[0];e=ends[0]
                hist={"first_b"+str(i) for i in range(13)}
                valid=({"frame","normal_roots","normal_deltas","rejected_roots","rejected_deltas",
                        "longest_chain","current_chain","last_tick","last_base","last_seal_ns",
                        "first_blocker","blocker_union","first_state","first_detail"}|hist)<=c.keys()
                if valid:
                    normal=c["normal_roots"]+c["normal_deltas"]
                    rejected=c["rejected_roots"]+c["rejected_deltas"]
                    attempts=normal+rejected
                    valid=(c["frame"]==4440 and normal==e.get("published") and
                           0<=c["last_tick"]<=e.get("tick",-1) and attempts<=e.get("tick",-1) and
                           c["current_chain"]<=c["longest_chain"]<=normal and
                           (not normal or c["normal_roots"]>0 and c["longest_chain"]>0) and
                           c["longest_chain"]<=c["normal_deltas"]+bool(normal) and
                           sum(c[k] for k in hist)==rejected and
                           not (c["first_blocker"]&~c["blocker_union"]) and
                           not (c["blocker_union"]&~((1<<13)-1)) and
                           (not c["first_blocker"] or c["first_blocker"]&(c["first_blocker"]-1)==0) and
                           (not attempts or c["last_tick"]>c["last_base"]) and
                           (not c["current_chain"] or not c["first_blocker"] and c["last_seal_ns"]>0))
                    if valid:c["unaccounted_ticks"]=e["tick"]-attempts
            if not valid:failures.append("command_closure_accounting_unproved")
        elif not closure and any(line.startswith("DVR_COMMAND_CLOSURE:") for line in receipts):
            failures.append("command_closure_accounting_unexpected")
        if profile_every and (require_phases or phases or phase_ends):
            keys={"frame","tick","begin_ns","alloc_ns","sync_ns","start_log_ns","source_begin_ns",
                  "seal_work_ns","profile_log_ns","report_log_ns","closure_read_ns","closure_reads","writer_ops"}
            valid=(len(phase_ends)==1 and phase_ends[0].get("receipts")==len(phases) and
                   {"bootstrap_log_ns","init_ns"}<=phase_ends[0].keys() and
                   all(keys<=p.keys() for p in phases) and len(phases)==len(profiles))
            if valid:
                valid=all((p["frame"],p["tick"])==(q.get("frame"),q.get("tick")) and
                          p["alloc_ns"]+p["sync_ns"]+p["start_log_ns"]+p["source_begin_ns"]<=p["begin_ns"]
                          for p,q in zip(phases,profiles))
            if not valid:failures.append("command_phase_accounting_unproved")
        if require_gap or gap_ends:
            valid=len(gap_ends)==1
            if valid:
                g=gap_ends[0]
                valid={"frame","checks","clean","blocked","mutations","last_mutations","previous","current",
                       "previous_seal_ns","epoch","prior_structure","last_clean","diagnostic_only"}<=g.keys()
                valid=valid and g["frame"]==4440 and g["diagnostic_only"] and g["checks"]==g["clean"]+g["blocked"]
                valid=valid and g["prior_structure"] in (0,1) and g["last_clean"] in (0,1) and not (g["last_mutations"]&~g["mutations"])
                if valid and g["last_clean"]:valid=bool(g["prior_structure"] and not g["last_mutations"] and g["clean"] and g["current"]==g["previous"]+1)
            if not valid:failures.append("command_gap_end_unproved")
        if require_typed or bootstrap or resource_ends:
            types={"missing_"+k for k in ("other","layout","vertex","index","stream","instance","texture","program","fog","light")}
            valid=len(resource_ends)==1 and len(ends)==1
            if valid:
                r=resource_ends[0]
                valid=({"frame","bootstrap","startup_uploads","startup_bytes","startup_cuts","copy_failures"}|types)<=r.keys()
                valid=valid and r["frame"]==4440 and r["bootstrap"]==int(bootstrap) and sum(r[k] for k in types)==ends[0].get("selected_missing")
                if valid and not bootstrap:
                    valid=not any(r[k] for k in ("startup_uploads","startup_bytes","startup_cuts"))
            if not valid:failures.append("command_resource_end_unproved")
        if bootstrap:
            valid=len(init)==1 and "before range=3719-4440" in init[0] and "init_ns" in fields(init[0]) and len(starts)==1
            if valid:
                s=starts[0]
                valid={"uploads","bytes","retained_bytes","peak_bytes","cuts","copy_failures"}<=s.keys()
                valid=valid and s["uploads"]>0 and s["bytes"]>0 and 0<s["retained_bytes"]<=s["peak_bytes"]<=128*(1<<20)
                if valid and len(resource_ends)==1:
                    r=resource_ends[0]
                    valid=(r.get("startup_uploads"),r.get("startup_bytes"),r.get("startup_cuts"))==(s["uploads"],s["bytes"],s["cuts"])
            if not valid:failures.append("command_bootstrap_start_unproved")
        elif any(line.startswith("DVR_COMMAND_BOOTSTRAP:") for line in receipts):
            failures.append("command_bootstrap_unexpected")
    return {"mode":mode,"profile_every":profile_every,"observer_receipts":receipts,"profiles":profiles,
            "end":ends[0] if len(ends)==1 else None,"failures":failures,
            "bootstrap":bootstrap,"bootstrap_start":starts[0] if len(starts)==1 else None,
            "resource_end":resource_ends[0] if len(resource_ends)==1 else None,
            "gap_end":gap_ends[0] if len(gap_ends)==1 else None,
            "closure":closure,"root_end":root_ends[0] if len(root_ends)==1 else None,
            "closure_end":closure_ends[0] if len(closure_ends)==1 else None,
            "phases":phases,"phase_end":phase_ends[0] if len(phase_ends)==1 else None}

def run_case(scene, point, mode, view, rom, build, save_hash, fixture_source, story, camera=None, benchmark_repeat=0):
    key=scene["scene"]+"-p"+str(point)+"-"+mode+"-"+view+("-"+story if story else "")
    if camera is not None:
        key+="-inspect-"+hashlib.sha256(json.dumps(camera,sort_keys=True).encode()).hexdigest()[:12]
    if benchmark_repeat:key+="-bench-"+build["albw"][:12]+"-v"+str(BENCHMARK_VERSION)+"-"+BENCHMARK_MODE+"-r"+str(benchmark_repeat)
    if BENCHMARK_PROFILE and benchmark_repeat:key+="-cpu-profile"
    if FRAME_TRACE:key+="-frame-trace"
    if PAD_TIMING:key+="-pad-timing"
    if COMMAND_COST:
        key+="-command-cost-"+COMMAND_COST
        if COMMAND_BOOTSTRAP:key+="-bootstrap"
        if COMMAND_CLOSURE:key+="-closure"
        if COMMAND_UNPROFILED:key+="-unprofiled"
        if COMMAND_VISUAL:key+="-original-writers-3719-3722"
        if COMMAND_INSPECT:key+="-live-inspect"
        if (WORK/"evidence"/key).exists():raise SystemExit("Command cost evidence already exists; archive explicitly before rerun")
    if REPLAY_PAIR:key+="-replay-pair-"+build["albw"][:12]
    if TEMPORAL_PAIR:key+="-temporal-pair-"+build["albw"][:12]
    if ZELDA_FIXTURE:
        key+="-zelda-"+ZELDA_FIXTURE+"-"+build["albw"][:12]
        if (WORK/"evidence"/key).exists():raise SystemExit("Zelda evidence already exists; archive it before rerun")
    if PLAYER_CAMERA:
        key+="-player-camera-"+build["albw"][:12]
        if not story and os.environ.get("DVR_SWEEP_CAMERA_REQUIRE_DIALOGUE")=="1":key+="-talk"
        if os.environ.get("DVR_SWEEP_TRANSITION_ROUTE"):
            key+="-route-"+hashlib.sha256(os.environ["DVR_SWEEP_TRANSITION_ROUTE"].encode()).hexdigest()[:12]
    if VISUAL_CASE:
        key+="-visual-"+VISUAL_CASE+"-"+build["albw"][:12]
        if (WORK/"evidence"/key).exists():raise SystemExit("Visual evidence already exists; archive it explicitly before rerun")
    if CROSSING_CASE:
        key+="-crossing-"+CROSSING_CASE+"-"+build["albw"][:12]
        if CROSSING_VISUAL:key+="-visual"
        if CROSSING_TIMING:key+="-timing-"+("only" if CROSSING_TIMING=="1" else CROSSING_TIMING)
        if BREAKWALL_MODE:key+="-breakwall-"+BREAKWALL_MODE
        if (WORK/"evidence"/key).exists():raise SystemExit("Crossing evidence already exists; archive it explicitly before rerun")
    # Replace only artifacts owned by this harness under this case key.
    evidence=WORK/"evidence"/key;evidence.mkdir(parents=True,exist_ok=True)
    scratch=WORK/"scratch";scratch.mkdir(exist_ok=True)
    if VISUAL_CASE or CROSSING_VISUAL:
        for frame in range(VISUAL_WINDOW[0],VISUAL_WINDOW[1]+1):
            for eye in ("left","right"):(scratch/f"dvr-visual-{frame:08d}-{eye}.pam").unlink(missing_ok=True)
    for n in ("dvr-guest-frames.tsv","dvr-guest-frames.tsv.1"):
        (scratch/n).unlink(missing_ok=True)
    temporal_names=tuple(f"dvr-temporal-{phase}-{eye}.pam" for phase in ("prev","curr","identity","mid") for eye in ("left","right"))
    if TEMPORAL_PAIR:
        for n in temporal_names:(scratch/n).unlink(missing_ok=True)
    for n in ("albw.log","albw.log.1","dvr-native-left.pam","dvr-native-right.pam","dvr-replay-left.pam","dvr-replay-right.pam","dvr-hud-probe-0.pam","dvr-hud-probe-1.pam","dvr-hud-probe-2.pam","dvr-hud-probe-3.pam","shot_"+str(CAPTURE)+"_top.ppm","shot_"+str(CAPTURE)+"_bottom.ppm"):
        (scratch/n).unlink(missing_ok=True)
    temp_profile=tempfile.TemporaryDirectory(prefix="case-",dir=scratch)
    data=fixture(Path(temp_profile.name),fixture_source)
    env={k:v for k,v in os.environ.items() if not k.startswith(("ALBW_","DVR_"))}
    env.update(ALBW_DATA_DIR=str(data),ALBW_NO_UPDATE_CHECK="1",ALBW_AUDIO="0",
        ALBW_INTERP="0",ALBW_SPEED="0",ALBW_RENDER_SCALE="1",ALBW_DVR_NATIVE_STEREO="1",
        ALBW_DVR_VR="1",ALBW_DVR_CAMERA="1",ALBW_DVR_HUD_OFFLINE_PROBE="1",
        ALBW_DVR_HUD_TRACE="1",ALBW_DVR_FOG_PROBE="1",ALBW_H3D_MODELS="1",ALBW_H3D_MODELS_BT="1",
        ALBW_DVR_FOG_COVERAGE="0",
        ALBW_DVR_FOG_WORLD="1",ALBW_DVR_FULL_COURSE="1",
        ALBW_DVR_NEIGHBOUR="1" if MODES[mode] else "0",
        ALBW_NEIGHBOURS="1" if MODES[mode] else "0",ALBW_NEIGHBOUR_LOG="0",
        ALBW_DVR_NEIGHBOUR_REACH="128",ALBW_NEIGHBOUR_MAX="12",
        ALBW_PRESS="1800:A,2200:A,2700:A",
        ALBW_ROUTE=f"at {BOOT};scene {scene['course_id']} {scene['room']} {point} 0;at {CAMERA_START-60};log;at {CAPTURE-4};log;actors;at {END};quit",
        ALBW_DVR_SWEEP_DRAW_AT=str(CAPTURE-1),
        ALBW_DVR_FOG_COLOR_AT=str(CAPTURE-1),
        ALBW_DVR_SHADOW_PROBE_AT=str(CAPTURE-1),
        ALBW_DVR_NATIVE_DUMP_AT=str(CAPTURE),ALBW_SHOT=str(CAPTURE),
        ALBW_SHOT_DIR=str(scratch),ALBW_PERF="2",ALBW_PERF_INTERVAL="2")
    # Ordinary visual/compatibility runs retain the full periodic evidence.
    # Timing-only and benchmark runs use the production default; the same
    # guest can explicitly restore detailed reports for a causal control.
    if (not CROSSING_TIMING and not benchmark_repeat) or CROSSING_TIMING=="detail":
        env["ALBW_DVR_PERIODIC_DETAIL"]="1"
    if CROSSING_TIMING=="texture-off":env["ALBW_NO_TEXUPLOAD_REUSE"]="1"
    if CROSSING_TIMING=="frame-end":env["ALBW_DVR_FRAME_END_TRACE"]="1"
    if ZELDA_FIXTURE:
        env.update(ALBW_ROUTE="at 3300;scene 2 12 8 0;at 3479;log;at 3599;log;at 3899;log;at 4196;log;actors;at 4260;quit",
                   ALBW_DVR_SWEEP_DRAW_AT="3480,3600,3900,4199",ALBW_DVR_ACTOR_PROBE="1")
    if FRAME_TRACE:env["ALBW_DVR_FRAME_TRACE"]="1"
    if REPLAY_PAIR:
        env["ALBW_DVR_REPLAY_PAIR_AT"]=str(CAPTURE)
        # Avoid unrelated synchronous probes inside the capture window.
        for name in ("ALBW_DVR_FOG_PROBE","ALBW_DVR_FOG_COLOR_AT","ALBW_DVR_SHADOW_PROBE_AT"):
            env.pop(name,None)
    if TEMPORAL_PAIR:
        env["ALBW_DVR_TEMPORAL_AT"]=str(CAPTURE)
        # Short normal circle-pad movement in the isolated field fixture;
        # no teleport, forced animation or changed simulation clock.
        env["ALBW_PRESS"]+=f",{CAPTURE-12}:CRIGHT:16"
        for name in ("ALBW_DVR_FOG_PROBE","ALBW_DVR_FOG_COLOR_AT","ALBW_DVR_SHADOW_PROBE_AT"):
            env.pop(name,None)
    if benchmark_repeat:
        # Expensive debug output and the single-frame raster probes must
        # not dominate the steady window. Ordinary smoke defaults remain.
        for name in ("ALBW_H3D_MODELS","ALBW_H3D_MODELS_BT","ALBW_DVR_HUD_TRACE","ALBW_DVR_FOG_PROBE","ALBW_DVR_FOG_COLOR_AT","ALBW_DVR_SHADOW_PROBE_AT"):
            env.pop(name,None)
        env["ALBW_PERF_INTERVAL"]="1"
        env["ALBW_FRAME_MS"]="25"
        env["ALBW_DVR_FOG_TIMING"]="1"
        if BENCHMARK_PROFILE:
            # Existing loader-owned CPU sampler; this is a separate run,
            # not a timing-equivalent member of the repeated benchmark.
            env.pop("ALBW_FRAME_MS",None)
            env.pop("ALBW_DVR_FOG_TIMING",None)
            env["ALBW_PROFILE"]=str(evidence/"profile-current.txt")
            env["ALBW_PROFILE_HZ"]="100"
        # Exact route frame markers are available even with native stereo off.
        markers=";".join(f"at {f};log" for f in range(MEASURE_START,MEASURE_END+1,120))
        env["ALBW_ROUTE"]=f"at {BOOT};scene {scene['course_id']} {scene['room']} {point} 0;{markers};at {CAPTURE-4};log;actors;at {END};quit"
    # Tree A/B control: both cases enable the same terrain system.
    env["ALBW_DVR_TREE_LEGACY"]="1" if mode=="tree-legacy" else "0"
    # Isolate orphan recovery from the original whole-component repair.
    env["ALBW_DVR_TREE_ORPHAN_LEGACY"]="1" if mode=="orphan-legacy" else "0"
    env["ALBW_DVR_TREE_GAP_LEGACY"]="1" if mode=="gap-legacy" else "0"
    env["ALBW_DVR_TREE_SCENERY_LEGACY"]="1" if mode=="tree-scenery-legacy" else "0"
    env["ALBW_DVR_TREE_TWOSIDED"]="1" if mode=="foliage-twosided" else "0"
    env["ALBW_DVR_TREE_TWOSIDED_AT"]=str(CAPTURE-1) if mode.startswith("foliage-") else "-1"
    env["ALBW_DVR_GATEWAY_MODE"]={"gateway-authored":"authored","gateway-upright":"upright"}.get(mode,"dynamic")
    env["ALBW_DVR_GATEWAY_PROBE_AT"]=str(CAPTURE-1) if mode.startswith("gateway-") else "-1"
    # Experiments have an explicit allowlist and per-case evidence, never
    # implicitly inherit the owner's runtime environment.
    for name in ("ALBW_DVR_NEIGHBOUR_REACH","ALBW_NEIGHBOUR_MAX","ALBW_NEIGHBOUR_DEPTH",
                 "ALBW_NEIGHBOUR_CUT","ALBW_DVR_VISIBILITY","ALBW_DVR_FOG_COVERAGE","ALBW_DVR_FOG_WORLD","ALBW_DVR_FULL_COURSE",
                 "ALBW_DVR_KEEP_PREVIOUS","ALBW_DVR_SCENERY","ALBW_DVR_ACTOR_VIEW","ALBW_DVR_TREE_SCENERY_LEGACY",
                 "ALBW_DVR_AUTHORED_SCENERY","ALBW_DVR_SHADOW_LEGACY","ALBW_DVR_SCENERY_BATCH",
                 "ALBW_DVR_SWEEP_CAMERA","ALBW_DVR_SWEEP_FROM",
                 "ALBW_DVR_SHADOW_RECEIVER","ALBW_DVR_SHADOW_PROBE_AT","ALBW_DVR_TREE_BIND_TRACE"):
        value=os.environ.get("DVR_SWEEP_"+name)
        if value is not None:env[name]=value
    if os.environ.get("DVR_SWEEP_TRANSITION_ROUTE"):
        env["ALBW_ROUTE"]=os.environ["DVR_SWEEP_TRANSITION_ROUTE"]
        env["ALBW_DVR_SWEEP_DRAW_AT"]=os.environ["DVR_SWEEP_TRANSITION_FRAMES"]
    if CROSSING_CASE:
        env["ALBW_ROUTE"]=CROSSING_CASES[CROSSING_CASE]["route"]
        env["ALBW_FRAME_MS"]="25"
        if BREAKWALL_MODE:
            env["ALBW_DVR_BREAKWALL"]=BREAKWALL_MODE
            env["ALBW_DVR_SWEEP_DRAW_AT"]="3540,3587,3589,3590,3600,3740,3742,3750,3916,3918,4199"
        if CROSSING_VISUAL:
            env["ALBW_DVR_VISUAL_FRAMES"]="%d:%d"%VISUAL_WINDOW
            # Measured 9->16 transition at f3593. The native draw probe
            # is separate from the consecutive pixel capture receipts.
            env["ALBW_DVR_SWEEP_DRAW_AT"]="3593"
            env.pop("ALBW_DVR_SHADOW_PROBE_AT",None)
        if CROSSING_CASES[CROSSING_CASE].get("profile"):
            env.update(ALBW_SPEED="100",ALBW_PROFILE=str(evidence/"profile-current.txt"),
                       ALBW_PROFILE_HZ="100",ALBW_PROFILE_THREADS="main",ALBW_PROFILE_WALL="1",
                       ALBW_PROFILE_FRAME_TRACE="1")
            if CROSSING_CASES[CROSSING_CASE].get("profile_edges"):
                env["ALBW_DVR_TRANSITION_PROFILE"]="1"
            for name in ("ALBW_H3D_MODELS","ALBW_H3D_MODELS_BT","ALBW_DVR_HUD_TRACE","ALBW_DVR_FOG_PROBE","ALBW_DVR_FOG_COLOR_AT","ALBW_DVR_SHADOW_PROBE_AT"):
                env.pop(name,None)
        if CROSSING_TIMING:
            old="at 4796;log;actors;at 4860;quit"
            if env["ALBW_ROUTE"].count(old)!=1:raise RuntimeError("Castle terminal route changed")
            env["ALBW_ROUTE"]=env["ALBW_ROUTE"].replace(old,"at 4796;log;at 4820;actors;at 4860;quit")
            # Offline panel probes and slow-frame text are diagnostic work.
            # Native stereo, raw F rows and all prior edge samples remain.
            env.pop("ALBW_DVR_HUD_OFFLINE_PROBE",None)
            env.pop("ALBW_FRAME_MS",None)
    if story=="gulley-lead":
        event="FieldLight_2B_BlackSmithKid_Lead_00"
        env["ALBW_ROUTE"]=f"at {BOOT};scene {scene['course_id']} {scene['room']} {point} 0;at {CAMERA_START-60};log;event {event};at {CAPTURE-4};log;actors;at {END};quit"
    if VIEWS[view] is not None:
        pose=camera["pose"] if camera is not None else VIEWS[view]
        env["ALBW_DVR_SWEEP_CAMERA"]=",".join(map(str,pose))
        env["ALBW_DVR_SWEEP_FROM"]=str(camera.get("from_frame",CAMERA_START) if camera else CAMERA_START)
    if camera is not None and camera.get("snapshot_isolation"):
        if not mode.startswith("tree-scenery-") or camera["target"] is None:
            raise ValueError("Snapshot isolation requires a targeted scenery pair")
        # Private diagnostic only. Both A/B members retain identical
        # terrain/actor policy; authored pre-seeding cannot mask the path.
        env["ALBW_DVR_AUTHORED_SCENERY"]="0"
    if camera is not None and camera["target"] is not None:
        env["ALBW_DVR_SWEEP_TARGET"]=",".join(map(str,camera["target"]))
    if VISUAL_CASE:
        env["ALBW_DVR_VISUAL_FRAMES"]="%d:%d"%VISUAL_WINDOW
        env["ALBW_DVR_SHADOW_RANGE_LEGACY"]="1" if VISUAL_CASE=="shadow-legacy" else "0"
        if WALL_SOURCE_CASE:env["ALBW_DVR_WALL_SOURCE"]="1"
        if VISUAL_CASE=="flash-light":
            # Previously observed natural crossing, not a second debug warp.
            env["ALBW_ROUTE"]="at 3300;scene 0 11 1 0;at 3600;log;at 3640;goto -36 -47;at 3800;log;at 3850;log;at 3896;log;actors;at 3950;quit"
            env.pop("ALBW_DVR_SHADOW_PROBE_AT",None)
    if PLAYER_CAMERA:
        # Keep the old inspection poses untouched. This diagnostic follows
        # the tracked-camera transform, including physical pan and distance.
        pose=VIEWS[view] or (0,0,1.35)
        if camera is not None or pose[1]!=0:
            raise ValueError("Player camera requires no fixed target and yaw=0")
        env["ALBW_DVR_SWEEP_PLAYER_CAMERA"]="1"
        env["ALBW_DVR_SWEEP_CAMERA"]=",".join(map(str,pose))
        env["ALBW_DVR_SWEEP_FROM"]=str(BOOT+60)
    if benchmark_repeat:
        # Pin all comparison cells. These are diagnostic modes on the same
        # modified guest, never proposed live visual reductions.
        full=BENCHMARK_MODE=="stereo-full-side"
        stereo=not MONO_BENCHMARK
        env.update(ALBW_DVR_FULL_COURSE=str(int(full)),ALBW_DVR_NEIGHBOUR=str(int(full)),
                   ALBW_NEIGHBOURS=str(int(full)),ALBW_DVR_FOG_WORLD=str(int(full)),
                   ALBW_DVR_VR=str(int(stereo)),ALBW_DVR_CAMERA=str(int(stereo)))
        env.pop("ALBW_DVR_HUD_OFFLINE_PROBE",None)
        if stereo:env["ALBW_DVR_NATIVE_STEREO"]="1"
        else:env.pop("ALBW_DVR_NATIVE_STEREO",None)
        if DESKTOP_CONTROL:
            # Boot fast, then use the native 100% pacer well before the
            # measured interval. No stereo, replacement camera or resident
            # world. Preserve the fixture's normal display/swap settings.
            env["ALBW_SPEED"]="0:3600"
            for name in ("ALBW_FRAME_MS","ALBW_DVR_FOG_TIMING","ALBW_DVR_NATIVE_DUMP_AT",
                         "ALBW_DVR_HUD_OFFLINE_PROBE","ALBW_DVR_SWEEP_DRAW_AT"):
                env.pop(name,None)
            for name in ("ALBW_DVR_VR","ALBW_DVR_CAMERA","ALBW_DVR_FULL_COURSE",
                         "ALBW_DVR_NEIGHBOUR","ALBW_NEIGHBOURS","ALBW_DVR_FOG_WORLD"):
                env.pop(name,None)
            if PAD_TIMING:
                env["ALBW_DVR_NATIVE_LATENCY_TRACE"]="1"
                env["ALBW_PRESS"]+=",3820:CRIGHT:6,3880:CLEFT:6,4100:CUP:6,4160:CDOWN:6"
            if COMMAND_COST=="on":
                # Include the prior-present frame at the start of the measured
                # interval. Actual source entry and presentation IDs are logged.
                env.update(ALBW_DVR_COMMAND_OBSERVE="1",ALBW_DVR_COMMAND_OBSERVE_RANGE="3719-4440",
                           ALBW_DVR_COMMAND_OBSERVE_PROFILE=str(COMMAND_PROFILE_EVERY))
                if COMMAND_INSPECT:env["ALBW_DVR_COMMAND_INSPECT"]="1"
                if COMMAND_BOOTSTRAP:env["ALBW_DVR_COMMAND_RESOURCE_BOOTSTRAP"]="1"
                if COMMAND_CLOSURE:env["ALBW_DVR_COMMAND_CLOSURE"]="1"
                if COMMAND_VISUAL:env["ALBW_DVR_VISUAL_FRAMES"]="3719:3722"
    # Regression processes must not acquire the owner's physical gamepad.
    for hint in ("SDL_JOYSTICK_HIDAPI","SDL_JOYSTICK_RAWINPUT","SDL_JOYSTICK_DIRECTINPUT",
                 "SDL_JOYSTICK_GAMEINPUT","SDL_JOYSTICK_WGI","SDL_XINPUT_ENABLED",
                 "SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS"):
        env[hint]="0"
    # Keep driver selection explicit when running on a separate desktop.
    if os.environ.get("DVR_SWEEP_ISOLATED_DRIVER"):
        env["SDL_VIDEO_DRIVER"]=os.environ["DVR_SWEEP_ISOLATED_DRIVER"]
    start=time.monotonic(); started_ns=time.time_ns()
    profile_snapshots={}
    with (scratch/"launch.log").open("wb") as out:
        proc=subprocess.Popen([str(STAGE/"ALBW.exe"),"--system-gl","--rom",str(rom)],cwd=scratch,env=env,stdout=out,stderr=subprocess.STDOUT,creationflags=getattr(subprocess,"BELOW_NORMAL_PRIORITY_CLASS",0))
        # Two dense repeats must fit within the enclosing 180s isolated worker.
        # The initial 75s/5340-frame attempt timed out at approximately 4740.
        try:
            if BENCHMARK_PROFILE and benchmark_repeat:
                deadline=start+100
                while proc.poll() is None:
                    if time.monotonic()>=deadline:raise subprocess.TimeoutExpired(proc.args,100)
                    try:
                        data_bytes=(evidence/"profile-current.txt").read_bytes()
                        m=re.search(rb"\bframes (\d+)\b",data_bytes.split(b"\n",1)[0])
                        if m:
                            f=int(m[1])
                            for bound in (3600,4200):
                                if bound<=f<bound+120 and bound not in profile_snapshots:
                                    (evidence/f"profile-{bound}.txt").write_bytes(data_bytes)
                                    profile_snapshots[bound]=f
                    except OSError:pass # the sampler atomically replaces its file
                    time.sleep(.35)
                rc=proc.returncode
            # Consecutive binocular readback and diagnostic tracing add
            # real work. The observed Sanctuary visual run reached all
            # native edges but hit 75s at f4759 before its final capture.
            # Keep this one bounded worker under the outer 180s limit.
            else:rc=proc.wait(timeout=140 if CROSSING_VISUAL or (CROSSING_CASE and CROSSING_CASES[CROSSING_CASE].get("profile")) else 82 if benchmark_repeat else 75)
        except subprocess.TimeoutExpired:
            subprocess.run(["taskkill","/PID",str(proc.pid),"/T","/F"],stdout=out,stderr=subprocess.STDOUT,check=False)
            rc=124
            proc.wait(timeout=10)
    # The Windows GUI loader can log beside its executable; always use the most
    # recent log from this run. The runner owns the staged launch, not active.
    logs=[p for p in (scratch/"albw.log",data/"albw.log",STAGE/"albw.log",scratch/"launch.log") if p.exists() and p.stat().st_mtime_ns>=started_ns-2000000000]
    logpath=max(logs,key=lambda p:p.stat().st_mtime) if logs else None
    log=logpath.read_text(errors="replace") if logpath else ""
    if "DVR_NATIVE_STEREO" not in log:
        for p in logs:
            candidate=p.read_text(errors="replace")
            if "DVR_NATIVE_STEREO" in candidate:log=candidate;break
    res=parse_log(log,scene,view,rc)
    if COMMAND_COST:
        guest_bytes=(STAGE/"albw").read_bytes()
        cost=command_cost_receipt(log,COMMAND_COST,COMMAND_BOOTSTRAP,
                                  b"DVR_COMMAND_RESOURCE:" in guest_bytes,b"DVR_COMMAND_GAP:" in guest_bytes,COMMAND_CLOSURE,
                                  b"DVR_COMMAND_CLOSURE:" in guest_bytes,b"DVR_COMMAND_PHASE_END:" in guest_bytes,COMMAND_PROFILE_EVERY)
        cost.update(input_env={n:env[n] for n in ("ALBW_PRESS","ALBW_ROUTE","ALBW_DVR_NATIVE_LATENCY_TRACE")},
                    observer_env={n:env.get(n) for n in ("ALBW_DVR_COMMAND_OBSERVE","ALBW_DVR_COMMAND_OBSERVE_RANGE","ALBW_DVR_COMMAND_OBSERVE_PROFILE")})
        res["command_cost"]=cost
        cost["live_inspect"]=COMMAND_INSPECT
        cost["bootstrap_env"]=env.get("ALBW_DVR_COMMAND_RESOURCE_BOOTSTRAP")
        cost["closure_env"]=env.get("ALBW_DVR_COMMAND_CLOSURE")
        (evidence/"command-observer.txt").write_text("\n".join(cost["observer_receipts"]),encoding="utf-8")
        if COMMAND_VISUAL:
            writer_lines=[line for line in log.splitlines() if line.startswith(("DVR_VISUAL_", "DVR_COMMAND_"))]
            (evidence/"original-writer-trace.txt").write_text("\n".join(writer_lines),encoding="utf-8")
            res["original_writer_trace"]={"range":env["ALBW_DVR_VISUAL_FRAMES"],"lines":len(writer_lines),"timing_comparable":False}
            if not any(line.startswith("DVR_VISUAL_") for line in writer_lines):
                res["failures"].append("original_writer_trace_missing");res["status"]="fail"
        res["failures"].extend(cost["failures"])
        if cost["failures"]:res["status"]="fail"
        if COMMAND_INSPECT:
            lines=[line for line in log.splitlines() if line.startswith("DVR_LIVE_INSPECT:")]
            res["live_inspection"]={"receipts":lines,"admission":"none"}
            (evidence/"live-inspection.txt").write_text("\n".join(lines),encoding="utf-8")
            if not any(line.startswith("DVR_LIVE_INSPECT: ready context=private ") for line in lines) or not any(line.startswith("DVR_LIVE_INSPECT: tick=") for line in lines):
                res["failures"].append("live_inspection_unproved");res["status"]="fail"
    if ZELDA_FIXTURE:
        res["zelda_fixture"]=ZELDA_FIXTURE
        res["zelda_pose_receipts"]=[l for l in log.splitlines() if l.startswith("DVR_ZELDA_POSE:")]
        (evidence/"zelda-full-trace.txt").write_text(log,encoding="utf-8")
    res["roomvis_admission"]=[l for l in log.splitlines() if l.startswith("DVR_ROOMVIS_ADMISSION:")]
    res["roomvis_sphere_admission"]=[l for l in log.splitlines() if l.startswith("DVR_ROOMVIS_SPHERE_ADMISSION:")]
    res["roomvis_read_reject"]=[l for l in log.splitlines() if l.startswith("DVR_ROOMVIS_READ_REJECT:")]
    if res["roomvis_admission"]:res["failures"].append("roomvis_admission_rejected")
    if res["roomvis_sphere_admission"]:res["failures"].append("roomvis_sphere_admission_rejected")
    if res["roomvis_read_reject"]:res["failures"].append("roomvis_read_rejected")
    if ROOMVIS_CAPACITY:
        res["roomvis_capacity"]=capacity_receipt(log,int(ROOMVIS_CAPACITY))
        res["failures"].extend(res["roomvis_capacity"]["failures"])
    if res["failures"]:res["status"]="fail"
    if CROSSING_CASE:
        res["crossing_case"]=CROSSING_CASE
        if ACCEPTED_BASELINE:res["accepted_baseline_receipt"]=ACCEPTED_RECEIPT
        res["crossing_route"]=env["ALBW_ROUTE"]
        if CROSSING_TIMING:
            res["timing_control"]={"version":1,"capture_frame":CAPTURE,
                "actor_dump_frame":4820,"measure_end_inclusive":4800,
                "offline_hud_probe":False,"slow_frame_text":False,
                "periodic_detail":"explicit_on" if CROSSING_TIMING=="detail" else "guest_default"}
        if BREAKWALL_MODE:
            res["breakwall_mode"]=BREAKWALL_MODE
            res["breakwall_receipts"]=[l for l in log.splitlines() if l.startswith(("DVR_BREAKWALL:","DVR_BREAKWALL_COMMON:","DVR_BREAKWALL_RESOURCE:"))]
        res["crossing_receipt"]=crossing_recognize(log,CROSSING_CASE,res["stereo"],rc)
        res["failures"].extend(res["crossing_receipt"]["failures"])
        if res["failures"]:res["status"]="fail"
        (evidence/"crossing-full-trace.txt").write_text(log,encoding="utf-8")
    if PLAYER_CAMERA:
        res["player_camera"]=camera_receipt(log,pose[0],BOOT+60,CAPTURE,
            bool(story) or os.environ.get("DVR_SWEEP_CAMERA_REQUIRE_DIALOGUE")=="1")
        res["failures"].extend(res["player_camera"]["failures"])
        if res["failures"]:res["status"]="fail"
        (evidence/"camera-adapt.txt").write_text("\n".join(
            l for l in log.splitlines() if l.startswith("DVR_CAMERA_ADAPT:")),encoding="utf-8")
    if benchmark_repeat and MONO_BENCHMARK:
        # Mono intentionally has no stereo pair records. Preserve all other
        # process, scene and image checks.
        if "stereo_missing" in res["failures"]:res["failures"].remove("stereo_missing")
        if res["stereo"] is not None:res["failures"].append("benchmark_unexpected_stereo")
        res["status"]="fail" if res["failures"] else "smoke_pass"
    res["inspection_camera"]=camera
    res["inspection_camera_verified"]=inspection_receipt(log,camera)
    if not res["inspection_camera_verified"]:
        res["failures"].append("inspection_camera_unverified");res["status"]="fail"
    if story:
        res["story"]=story
        res["story_actor_present"]=any(re.search(r"BlacksmithKid|Gulley|Gully",a["name"],re.I) for a in res["actors"])
        if not res["story_actor_present"]:
            res["failures"].append("story_actor_not_observed");res["status"]="fail"
    res.update(key=key,scene=scene["scene"],point=point,mode=mode,view=view,build=build,save_fixture=save_hash,seconds=round(time.monotonic()-start,3),images={})
    if benchmark_repeat:
        res["benchmark"]=benchmark_metrics(log,scene)
        res["benchmark"]["repeat"]=benchmark_repeat
        res["benchmark"]["layout_sha256"]=digest(fixture_source/"config/albw-port/layout.cfg")
        res["benchmark"]["configuration_env"]={k:env.get(k) for k in ("ALBW_DVR_NATIVE_STEREO","ALBW_DVR_VR","ALBW_DVR_CAMERA","ALBW_DVR_FULL_COURSE","ALBW_DVR_NEIGHBOUR","ALBW_NEIGHBOURS","ALBW_DVR_FOG_WORLD","ALBW_DVR_HUD_OFFLINE_PROBE","ALBW_RENDER_SCALE","ALBW_SPEED","ALBW_INTERP")}
        if BENCHMARK_PROFILE:
            res["benchmark"]["cpu_profile"]={"hz":100,"timing_equivalent":False,"snapshots":profile_snapshots}
            if set(profile_snapshots)!={3600,4200}:res["failures"].append("cpu_profile_interval_missing")
        res["failures"].extend(res["benchmark"]["failures"])
        if res["failures"]:res["status"]="fail"
    res["render_options"]={k:v for k,v in env.items() if k in ("ALBW_DVR_NEIGHBOUR_REACH","ALBW_NEIGHBOUR_MAX","ALBW_NEIGHBOUR_DEPTH","ALBW_NEIGHBOUR_CUT","ALBW_DVR_VISIBILITY","ALBW_DVR_FOG_COVERAGE","ALBW_DVR_FOG_WORLD","ALBW_DVR_FULL_COURSE")}
    for name in ("ALBW_DVR_SWEEP_CAMERA","ALBW_DVR_SWEEP_FROM","ALBW_DVR_SWEEP_TARGET","ALBW_DVR_SWEEP_PLAYER_CAMERA",
                 "ALBW_DVR_KEEP_PREVIOUS","ALBW_DVR_SCENERY","ALBW_DVR_ACTOR_VIEW","ALBW_DVR_TREE_SCENERY_LEGACY",
                 "ALBW_DVR_AUTHORED_SCENERY","ALBW_DVR_SCENERY_BATCH","ALBW_DVR_TREE_BIND_TRACE"):
        if name in env:res["render_options"][name]=env[name]
    if CROSSING_TIMING:
        res["render_options"].update(ALBW_DVR_HUD_OFFLINE_PROBE="absent",ALBW_FRAME_MS="absent",
            ALBW_DVR_NATIVE_DUMP_AT=env["ALBW_DVR_NATIVE_DUMP_AT"],ALBW_SHOT=env["ALBW_SHOT"],
            ALBW_DVR_SWEEP_DRAW_AT=env["ALBW_DVR_SWEEP_DRAW_AT"])
    for name in ("ALBW_DVR_PERIODIC_DETAIL","ALBW_NO_TEXUPLOAD_REUSE","ALBW_DVR_FRAME_END_TRACE"):
        if name in env:res["render_options"][name]=env[name]
    res["tree_ownership"]=[l for l in log.splitlines() if l.startswith("DVR_TREE_OWNERSHIP:")]
    res["tree_orphan_restore"]=[l for l in log.splitlines() if l.startswith("DVR_TREE_ORPHAN_RESTORE:")]
    res["tree_gap_restore"]=[l for l in log.splitlines() if l.startswith("DVR_TREE_GAP_RESTORE:")]
    res["tree_resource_fallbacks"]=[l for l in log.splitlines() if l.startswith("DVR_SCENERY_TREE_RESOURCE:")]
    res["tree_resource_rejections"]=[l for l in log.splitlines() if l.startswith("DVR_SCENERY_TREE_RESOURCE_REJECT:")]
    res["tree_instance_receipts"]=[l for l in log.splitlines() if l.startswith("DVR_SCENERY_TREE_INSTANCE:")]
    # Preserve early tree draws even when the bounded text trace drops them.
    res["tree_draw_receipts"]=[l for l in log.splitlines() if re.match(r"^DVR_SWEEP_DRAW: f=\d+ model=Tree\S+ ",l)]
    res["tree_texture_receipts"]=[l for l in log.splitlines() if l.startswith(("DVR_TREE_COMMON:","DVR_TREE_TEX_BIND:","DVR_TREE_TEX_DRAW:"))]
    res["authored_stage_receipts"]=[l for l in log.splitlines() if l.startswith("DVR_AUTHORED_STAGE:")]
    res["route_scene_receipts"]=[l for l in log.splitlines() if re.match(r"^route: f=\d+ course -?\d+ scene -?\d+ \(file \d+\)",l)]
    res["tree_resource_failures"]=[l for l in log.splitlines() if l.startswith(("DVR_SCENERY_MISSING:","DVR_SCENERY_RESOURCE:"))]
    res["draw_probe_frames"]=env.get("ALBW_DVR_SWEEP_DRAW_AT","")
    res["tree_scenery"]=[dict(frame=int(f),course=int(c),scene=int(s),offscreen_records=int(n),total_offscreen_records=int(t),boundary_reuses=int(b))
        for f,c,s,n,t,b in re.findall(r"(?m)^DVR_SCENERY_TREE: f=(\d+) course=(\d+) scene=(\d+) area_offscreen_records=(\d+) total_offscreen_records=(\d+) boundary_reuses=(\d+)$",log)]
    res["render_options"]["ALBW_DVR_TREE_GAP_LEGACY"]=env["ALBW_DVR_TREE_GAP_LEGACY"]
    res["render_options"]["ALBW_DVR_TREE_LEGACY"]=env["ALBW_DVR_TREE_LEGACY"]
    res["render_options"]["ALBW_DVR_TREE_ORPHAN_LEGACY"]=env["ALBW_DVR_TREE_ORPHAN_LEGACY"]
    res["render_options"]["ALBW_DVR_TREE_TWOSIDED"]=env["ALBW_DVR_TREE_TWOSIDED"]
    res["tree_twosided"]=[l for l in log.splitlines() if l.startswith("DVR_TREE_TWOSIDED:")]
    res["render_options"]["ALBW_DVR_GATEWAY_MODE"]=env["ALBW_DVR_GATEWAY_MODE"]
    res["gateway_incline"]=[l for l in log.splitlines() if l.startswith("DVR_GATEWAY_INCLINE:")]
    res["terrain_draw_models"]=dict(collections.Counter(re.findall(r"DVR_SWEEP_DRAW: .*?model=(fld_\S+) ",log)))
    draw_frames={}
    for f,name,mesh,material,instance in re.findall(r"DVR_SWEEP_DRAW: f=(\d+) model=(\S+) mesh=(\d+) material=(\d+) instance=(0x[0-9a-fA-F]+)",log):
        draw_frames.setdefault(f,{}).setdefault(name,set()).add((mesh,material,instance))
    res["draw_models_by_frame"]={f:{n:len(v) for n,v in names.items()} for f,names in draw_frames.items()}
    res["gateway_mesh_submitted"]=any(mesh=="0" and material=="20" for mesh,material,_ in
        draw_frames.get(str(CAPTURE-1),{}).get("fld_o_18",()))

    res["terrain_load_events"]=[l for l in log.splitlines() if l.startswith("neighbours:") and (" load " in l or " unload " in l)]
    res["world_residency"]=[dict(frame=int(f),course=int(c),scene=int(sc),resident=int(n),wanted=int(w),visible=int(v),arena_mib=float(m)) for f,c,sc,n,w,v,m in re.findall(r"DVR_WORLD_RESIDENCY: f=(\d+) course=(\d+) scene=(-?\d+) resident=(\d+) wanted=(\d+) visible_candidates=(\d+) arena_mib=([\d.]+)",log)][-40:]
    res["fog_world"]=[l for l in log.splitlines() if l.startswith("DVR_FOG_WORLD:")]
    res["fog_raster"]=[l for l in log.splitlines() if l.startswith("DVR_FOG_RASTER:")]
    res["fog_contribution"]=[l for l in log.splitlines() if l.startswith(("DVR_FOG_COLOR:","DVR_FOG_EXTENSION_COLOR:"))]
    res["world_submit"]=[l for l in log.splitlines() if l.startswith("DVR_WORLD_SUBMIT:")][-20:]
    res["world_coverage"]=[l for l in log.splitlines() if l.startswith("DVR_WORLD_COVERAGE:")]
    res["world_timing"]=[l for l in log.splitlines() if l.startswith("DVR_WORLD_TIMING:")]
    res["draw_capacity"]=[l for l in log.splitlines() if l.startswith("DVR_DRAW_CAPACITY:")][-20:]
    res["world_assets"]=[l for l in log.splitlines() if l.startswith("DVR_WORLD_ASSET:")]
    res["view_visibility"]=[l for l in log.splitlines() if l.startswith("DVR_VIEW_VISIBILITY:")][-20:]
    res["actor_gate"]=[l for l in log.splitlines() if l.startswith("DVR_ACTOR_GATE:")]
    res["world_fade_hold"]=[l for l in log.splitlines() if l.startswith("DVR_WORLD_FADE_HOLD:")]
    res["shadow_receiver"]=[l for l in log.splitlines() if l.startswith(("DVR_SHADOW_RECEIVER","DVR_SHADOW_RASTER"))]
    for name in ("ALBW_DVR_SHADOW_RECEIVER","ALBW_DVR_SHADOW_PROBE_AT"):
        if name in env:res["render_options"][name]=env[name]


    # Save compact evidence; raw captures and logs are overwritten, not accumulated.
    capture_names=(f"shot_{CAPTURE}_top.ppm",f"shot_{CAPTURE}_bottom.ppm") if benchmark_repeat and MONO_BENCHMARK else ("dvr-native-left.pam","dvr-native-right.pam",f"shot_{CAPTURE}_top.ppm")
    if REPLAY_PAIR:capture_names+=("dvr-replay-left.pam","dvr-replay-right.pam")
    if TEMPORAL_PAIR:capture_names+=temporal_names
    for name in capture_names:
        src=scratch/name
        if not src.exists():continue
        w,h,d,raw=read_image(src)
        dst=evidence/(Path(name).stem+".png")
        png(dst,w,h,d,raw)
        res["images"][name]=image_metrics(raw,d,w,h)
    if len(res["images"])<2:
        res["failures"].append("capture_missing");res["status"]="fail"
    if any(x["unique_rgb"]<8 for x in res["images"].values()):
        res["failures"].append("nearly_blank_capture");res["status"]="fail"
    if VISUAL_CASE or CROSSING_VISUAL:
        from dvr_visual_evidence import analyze
        res["visual_case"]=VISUAL_CASE or CROSSING_CASE
        res["visual_review"]={"actual_raster":"pending manual review"}
        res["fixture_layout_sha256"]=digest(fixture_source/"config/albw-port/layout.cfg")
        res["visual_options"]={k:env[k] for k in ("ALBW_ROUTE","ALBW_DVR_VISUAL_FRAMES","ALBW_DVR_SHADOW_RANGE_LEGACY","ALBW_DVR_SWEEP_DRAW_AT") if k in env}
        visual_lines=[l for l in log.splitlines() if l.startswith(("DVR_VISUAL_","DVR_WORLD_VISUAL_","DVR_WORLD_LIGHT","DVR_WORLD_HANDOFF","DVR_SHADOW_","DVR_WALL_","DVR_SWEEP_DRAW:","DVR_ACTOR_GATE:","route:","actor ","neighbours:"))]
        (evidence/"visual-trace.txt").write_text("\n".join(visual_lines),encoding="utf-8")
        for eye in ("left","right"):
            src=scratch/f"dvr-native-{eye}.pam"
            if src.exists():shutil.copy2(src,evidence/src.name)
        for frame in range(VISUAL_WINDOW[0],VISUAL_WINDOW[1]+1):
            for eye in ("left","right"):
                src=scratch/f"dvr-visual-{frame:08d}-{eye}.pam"
                if src.exists():shutil.move(str(src),str(evidence/src.name))
        # Current sealed shadow fix supports single-pair A/B before the
        # consecutive capture hook is compiled. Never certify flash from it.
        if CROSSING_VISUAL or VISUAL_CASE=="flash-light" or "DVR_VISUAL_PAIR:" in log:
            review=analyze(evidence,log,*VISUAL_WINDOW)
            atomic_json(evidence/"visual-analysis.json",review)
            res["visual_capture"]={k:v for k,v in review.items() if k!="frames"}
            if not review["capture_complete"]:res["failures"].append("visual_pair_sequence_incomplete")
        if CROSSING_VISUAL:
            edges=res["crossing_receipt"]["native_edges"]
            if not any(VISUAL_WINDOW[0]<f<VISUAL_WINDOW[1] and (c,s,nc,ns)==(0,9,0,16) for f,c,s,nc,ns in edges):
                res["failures"].append("visual_window_does_not_bracket_crossing")
            if "DVR_VISUAL_OVERLAY_OVERFLOW:" in log:res["failures"].append("visual_overlay_trace_overflow")
        if VISUAL_CASE=="flash-light":
            rooms=[(int(f),int(c),int(s)) for f,c,s in re.findall(r"DVR_WORLD_VISUAL_FRAME: f=(\d+) course=(-?\d+) scene=(-?\d+)",log) if VISUAL_WINDOW[0]<=int(f)<=VISUAL_WINDOW[1]]
            res["visual_room_frames"]=rooms
            if not rooms or rooms[0][1:]!=(0,10) or rooms[-1][1:]!=(0,9):res["failures"].append("visual_window_does_not_bracket_crossing")
            if "DVR_VISUAL_OVERLAY_OVERFLOW:" in log:res["failures"].append("visual_overlay_trace_overflow")
        if WALL_SOURCE_CASE:
            res["visual_options"]["ALBW_DVR_WALL_SOURCE"]="1"
            res["wall_source_receipt"]=wall_source_recognize(log,VISUAL_CASE,CAPTURE-1)
            res["failures"].extend(res["wall_source_receipt"]["failures"])
            if not res["stereo"] or res["stereo"][0]!=res["stereo"][1]:
                res["failures"].append("wall_stereo_incomplete")
        if res["failures"]:res["status"]="fail"
    if REPLAY_PAIR:
        res["replay_pair"]={"receipt":[l for l in log.splitlines() if l.startswith("DVR_REPLAY_PAIR:")],"eyes":{}}
        for eye in ("left","right"):
            a=scratch/f"dvr-native-{eye}.pam";b=scratch/f"dvr-replay-{eye}.pam"
            if a.exists() and b.exists():
                aw,ah,ad,ar=read_image(a);bw,bh,bd,br=read_image(b)
                same=(aw,ah,ad)==(bw,bh,bd)
                res["replay_pair"]["eyes"][eye]={"same_dimensions":same,"exact_pixels":same and ar==br,
                    "different_channels":sum(x!=y for x,y in zip(ar,br)) if same else None,
                    "max_channel_delta":max((abs(x-y) for x,y in zip(ar,br)),default=0) if same else None}
        if len(res["replay_pair"]["eyes"])!=2 or not all(x["exact_pixels"] for x in res["replay_pair"]["eyes"].values()):
            res["failures"].append("stereo_replay_identity");res["status"]="fail"
    if TEMPORAL_PAIR:
        receipt=[l for l in log.splitlines() if l.startswith(("DVR_TEMPORAL_ENDPOINT:","DVR_TEMPORAL_IDENTITY:","DVR_TEMPORAL_PAIR:","DVR_TEMPORAL_CAPTURE:","DVR_TEMPORAL_COST:"))]
        temporal={"receipt":receipt,"eyes":{}}
        for eye in ("left","right"):
            files=[scratch/f"dvr-temporal-{phase}-{eye}.pam" for phase in ("prev","curr","identity","mid")]
            if not all(f.exists() for f in files):continue
            prev,curr,identity,mid=[read_image(f) for f in files]
            same=prev[:3]==curr[:3]==identity[:3]==mid[:3]
            temporal["eyes"][eye]={"same_dimensions":same,"mid_differs_prev":same and mid[3]!=prev[3],
                "mid_differs_curr":same and mid[3]!=curr[3],"endpoint_differs":same and prev[3]!=curr[3],
                "identity_exact":same and identity[3]==curr[3],
                "mid_vs_curr_channels":sum(a!=b for a,b in zip(mid[3],curr[3])) if same else None}
            for f in files:shutil.copy2(f,evidence/f.name)
        res["temporal_pair"]=temporal
        proof=any(re.search(r"alpha=\.5 replay=1 dump=1/1 .*moving=[1-9]\d*",l) for l in receipt)
        if len(temporal["eyes"])!=2 or not proof or not all(x["identity_exact"] and x["mid_differs_curr"] and x["mid_differs_prev"] and x["endpoint_differs"] for x in temporal["eyes"].values()):
            res["failures"].append("temporal_root_translation_not_proven");res["status"]="fail"
    # Bounded log slice, with exact scene/actor/fog/camera evidence.
    relevant=[l for l in log.splitlines() if l.startswith(("route:","actor ","DVR_HUD_OFFLINE:","DVR_NATIVE_STEREO:","DVR_FOG_","DVR_WORLD_","DVR_SCENERY","DVR_AUTHORED_STAGE:","DVR_SHADOW_","DVR_NATIVE_STAGE:","DVR_ACTOR_GATE:","DVR_ACTOR_VIS:","DVR_VIEW_VISIBILITY:","DVR_DRAW_CAPACITY:","DVR_H3D_BATCH","DVR_SWEEP_CAMERA:","DVR_SWEEP_TARGET:","DVR_SWEEP_TARGET_INVALID:","DVR_SWEEP_VISIBILITY:","DVR_SWEEP_DRAW:","DVR_TREE_OWNERSHIP:","DVR_TREE_ORPHAN_RESTORE:","DVR_TREE_GAP_RESTORE:","DVR_TREE_TWOSIDED:","DVR_GATEWAY_INCLINE:","DVR_INCLINE:","DVR_ACTOR_MODEL:","neighbours:","perf:"))]
    if res["failures"]:
        relevant+=["--- final log tail ---"]+log.splitlines()[-40:]
    if REPLAY_PAIR:relevant += res["replay_pair"]["receipt"]
    if TEMPORAL_PAIR:relevant += res["temporal_pair"]["receipt"]
    relevant += [l for l in log.splitlines() if l.startswith("DVR_SWEEP_PROJECTION:")]
    (evidence/"trace.txt").write_text("\n".join(relevant[-5000:]),encoding="utf-8")
    if benchmark_repeat:
        # Keep selected per-frame breakdowns independently of the bounded
        # scene trace, which may contain many post-capture draw records.
        (evidence/"frame-attribution.txt").write_text("\n".join(l for l in log.splitlines() if l.startswith(("frame-ms:","DVR_FOG_COST:"))),encoding="utf-8")
    if FRAME_TRACE:
        trace=scratch/"dvr-guest-frames.tsv"
        frames={};gpu={};missing={};bad=0
        pad_reads={};present_rows={};frame_times={}
        for src in (trace.with_suffix(".tsv.1"),trace):
            if not src.exists():continue
            shutil.copy2(src,evidence/src.name)
            for line in src.read_text(encoding="ascii",errors="replace").splitlines():
                if line.startswith("#"):continue
                p=line.split("\t")
                try:
                    if p[0]=="F" and len(p)==39:
                        f=int(p[1]);vals=[float(x) for x in p[7:]]
                        if f in frames or not all(math.isfinite(x) and x>=0 for x in vals):bad+=1
                        frames[f]=(int(p[5]),vals)
                        frame_times[f]=int(p[2])
                    elif p[0]=="G" and len(p)==3:gpu[int(p[1])]=int(p[2])/1e6
                    elif p[0]=="M" and len(p)==3:missing[int(p[1])]=int(p[2])
                    elif p[0]=="P" and len(p)==10:pass
                    elif p[0]=="I" and len(p)==7 and PAD_TIMING:
                        seq,frame,stamp,held,x,y=map(int,p[1:])
                        if seq<=0 or seq in pad_reads or stamp<=0:bad+=1
                        pad_reads[seq]=(frame,stamp,held,x,y)
                    elif p[0]=="V" and len(p)==7 and PAD_TIMING:
                        frame,seq,prior,stamp,submit,ret=map(int,p[1:])
                        if frame in present_rows or not 0<stamp<=submit<=ret:bad+=1
                        present_rows[frame]=(seq,prior,stamp,submit,ret)
                    else:bad+=1
                except (ValueError,IndexError):bad+=1
        lo,hi=(MEASURE_START,MEASURE_END) if benchmark_repeat else (CAMERA_START,CAPTURE)
        if CROSSING_TIMING:lo,hi=3541,4801
        chosen=[v for f,(flags,v) in frames.items() if lo<=f<hi and not flags&1]
        gpu_ms=[v for f,v in gpu.items() if lo<=f<hi]
        def stats(v):
            s=sorted(v)
            return {"n":len(s),"mean":statistics.mean(s),"p50":statistics.median(s),
                    "p95":s[max(0,math.ceil(.95*len(s))-1)],"max":s[-1]} if s else {"n":0}
        names=("frame","busy","wait","render","blocked","exec","scanout","composite","frame_end","shader",
               "tex_decode","tex_upload","texpack_sync","texpack_drain","game","gfx_wait","wait_sync","sleep",
               "sched","swap0","romfs_main","swap","pace","core_wait","wait_other")
        res["frame_trace"]={"frames":len(frames),"bad_rows":bad,"gpu_samples":len(gpu),"gpu_missing":len(missing),
            "interval":[lo,hi],"cpu":{name:stats([v[i] for v in chosen]) for i,name in enumerate(names)},
            "gpu_timestamp_span_ms":stats(gpu_ms)}
        if bad or len(chosen)!=hi-lo or (not CROSSING_CASE and len(gpu_ms)!=hi-lo):
            res["failures"].append("frame_trace_incomplete");res["status"]="fail"
        if PAD_TIMING:
            valid=[];errors=0;last_seq=0;fresh=0;states=set()
            for frame,(seq,prior,stamp,submit,ret) in sorted(present_rows.items()):
                if not lo<=frame<hi:continue
                sample=pad_reads.get(seq)
                if not sample or sample[:2]!=(prior,stamp) or frame_times.get(frame)!=submit or seq<last_seq:
                    errors+=1;continue
                if seq>last_seq:
                    fresh+=1
                    states.add(sample[2:])
                    valid.append(((submit-stamp)/1e6,(ret-stamp)/1e6,(ret-submit)/1e6))
                last_seq=seq
            res["pad_timing"]={"scope":"last observed sanitized pad read to primary swap submit/return; not causal pixel response or physical scanout",
                "fresh_sample_presents":fresh,"observed_input_states":len(states),"lineage_errors":errors,
                "sample_to_submit_ms":stats([v[0] for v in valid]),
                "sample_to_swap_return_ms":stats([v[1] for v in valid]),
                "swap_call_ms":stats([v[2] for v in valid])}
            if errors or fresh==0 or len(states)<2 or sum(lo<=f<hi for f in present_rows)!=hi-lo:
                res["failures"].append("pad_timing_incomplete");res["status"]="fail"
        res["render_options"]["ALBW_DVR_FRAME_TRACE"]="1"
        if CROSSING_CASE and CROSSING_CASES[CROSSING_CASE].get("profile"):
            samples=evidence/"profile-current.txt.frames.tsv"
            if not samples.is_file():res["failures"].append("crossing_profile_missing")
            else:
                raw_frames=(l for src in (trace.with_suffix(".tsv.1"),trace) if src.is_file()
                            for l in src.read_text(encoding="ascii",errors="replace").splitlines())
                edges=res["crossing_receipt"]["native_edges"] if CROSSING_CASES[CROSSING_CASE].get("profile_edges") else None
                res["frame_profile"]=stall_analyze(raw_frames,samples.read_text(encoding="utf-8",errors="replace").splitlines(),capture=CAPTURE,edges=edges)
                res["failures"].extend(res["frame_profile"]["failures"])
            if res["failures"]:res["status"]="fail"
    atomic_json(evidence/"result.json",res)
    print(key,res["status"],"actors",len(res["actors"]),"images",len(res["images"]),"failures",res["failures"],flush=True)
    temp_profile.cleanup()
    return res

def report(inventory):
    cases=[json.loads(p.read_text()) for p in sorted((WORK/"evidence").glob("*/result.json"))]
    cases=[r for r in cases if "player_camera" not in r]
    passed={r["scene"] for r in cases if r["status"]=="smoke_pass" and not r.get("story")}
    groups=collections.defaultdict(dict)
    for r in cases:
        identity=(r["scene"],r["point"],r["view"],r.get("story"),
                  json.dumps(r["build"],sort_keys=True),json.dumps(r["save_fixture"],sort_keys=True),
                  json.dumps(r.get("inspection_camera"),sort_keys=True))
        groups[identity][r["mode"]]=r
    pairs=[]
    for key,modes in groups.items():
        if not {"reference","neighbours"}<=set(modes):continue
        a,b=modes["reference"],modes["neighbours"]
        actors=lambda r:collections.Counter((v["name"],tuple(v["position"])) for v in r["actors"])
        aa,bb=actors(a),actors(b)
        im=lambda r:{k:v["sha256"] for k,v in r["images"].items()}
        pairs.append(dict(scene=key[0],point=key[1],view=key[2],story=key[3],
            case_keys=[a["key"],b["key"]],same_actors=aa==bb,same_images=im(a)==im(b),
            actor_only_reference=[dict(name=n,pos=p,count=c) for (n,p),c in (aa-bb).items()],
            actor_only_neighbours=[dict(name=n,pos=p,count=c) for (n,p),c in (bb-aa).items()],
            both_smoke_pass=a["status"]==b["status"]=="smoke_pass",visual_compatibility="not_certified"))
    summary=dict(stage_assets=inventory["stage_assets"],debug_warpable=inventory["debug_warpable"],
        declared_entry_points=inventory["entry_points"],historical_evidence=len(cases),
        smoke_passes=sum(r["status"]=="smoke_pass" for r in cases),
        failed_or_blocked_cases=[dict(key=r["key"],failures=r["failures"]) for r in cases if r["status"]!="smoke_pass"],
        scenes_with_any_smoke_pass=len(passed),
        unexercised_debug_scenes=[x["scene"] for x in inventory["scenes"] if x["debug_warpable"] and x["scene"] not in passed],
        paired_comparisons=pairs,visual_acceptance="pending for every case until reviewed",
        scope="Historical evidence, not a current-build certification. Pairs require identical build and fixture.")
    atomic_json(WORK/"compatibility-matrix.json",summary)
    print("Evidence:",len(cases),"cases;",len(passed),"of",inventory["debug_warpable"],"rooms have a smoke pass;",len(pairs),"paired comparisons")
    for p in pairs:print(p["scene"],p["point"],p["view"],p["story"] or "", "same actors",p["same_actors"],"same images",p["same_images"],"both smoke",p["both_smoke_pass"])
    return summary

def run_main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--rom",type=Path,default=ROM)
    ap.add_argument("--fixture-source",type=Path,default=ROOT/"native-resident-acceptance-data" if BENCHMARK or PLAYER_CAMERA or VISUAL_CASE else PROFILE)
    ap.add_argument("--story",choices=["gulley-lead"])
    ap.add_argument("--catalog",action="store_true")
    ap.add_argument("--report",action="store_true")
    ap.add_argument("--scenes",nargs="+",default=["FieldLight26","FieldLight27"])
    ap.add_argument("--all",action="store_true")
    ap.add_argument("--all-entries",action="store_true")
    ap.add_argument("--modes",nargs="+",choices=MODES,default=["reference","neighbours"])
    ap.add_argument("--views",nargs="+",choices=VIEWS,default=["authored"])
    ap.add_argument("--limit",type=int,default=4)
    ap.add_argument("--offset",type=int,default=0)
    args=ap.parse_args()
    if ZELDA_FIXTURE:
        if args.catalog or args.report or args.story or args.all or args.all_entries or args.offset:
            raise SystemExit("Zelda fixture pins one room and entry")
        args.scenes=["IndoorLight12"];args.modes=["neighbours"];args.views=["authored"];args.limit=1
        args.fixture_source=PROFILE if ZELDA_FIXTURE=="control" else ROOT/"native-scene-sweep/zelda-flag224-private-fixture"
    if PLAYER_CAMERA:
        # The existing non-input smoke launcher pins one scene and view.
        # Explicit diagnostic selectors allow it to run the same isolated
        # camera case without changing the ordinary acceptance defaults.
        if scene:=os.environ.get("DVR_SWEEP_CAMERA_SCENE"):
            if args.all or args.all_entries:raise SystemExit("Camera scene selector requires a single entry")
            args.scenes=[scene]
        if view:=os.environ.get("DVR_SWEEP_CAMERA_VIEW"):
            if view not in VIEWS:raise SystemExit("Unknown camera diagnostic view")
            args.views=[view]
    if CROSSING_CASE:
        if args.catalog or args.report or args.story or args.all or args.all_entries or args.offset:
            raise SystemExit("Crossing diagnostic uses exactly one fixed route")
        case=CROSSING_CASES[CROSSING_CASE]
        args.scenes=[case["scene"]];args.modes=["neighbours"];args.views=[case["view"]];args.limit=1
        args.fixture_source=ROOT/"native-resident-acceptance-data"
    if PLAYER_CAMERA and any(VIEWS[v] and VIEWS[v][1]!=0 for v in args.views):
        raise SystemExit("Player camera diagnostic supports authored, low, high or wide views")
    if BENCHMARK:
        if args.catalog or args.report or args.story or args.all or args.all_entries or args.offset:
            raise SystemExit("Benchmark uses only the fixed FieldLight26 fixture/side view")
        mode,view=BENCHMARK_CONFIGS[BENCHMARK_MODE]
        args.scenes=["FieldLight26"];args.modes=[mode];args.views=[view];args.limit=1
    if VISUAL_CASE:
        if args.catalog or args.report or args.story or args.all or args.all_entries or args.offset:
            raise SystemExit("Visual diagnostic uses exactly one fixed route")
        args.scenes=[WALL_SOURCE_CASES[VISUAL_CASE]["scene"] if WALL_SOURCE_CASE else "FieldLight10" if VISUAL_CASE=="flash-light" else "FieldLight11"]
        args.views=["authored" if WALL_SOURCE_CASE or VISUAL_CASE=="flash-light" else "wide"]
        args.modes=["neighbours"];args.limit=1
    WORK.mkdir(exist_ok=True)
    inventory=catalog(args.rom);atomic_json(WORK/"catalog.json",inventory)
    print("Inventory",inventory["stage_assets"],"stage assets",inventory["debug_warpable"],"debug-table rooms",inventory["entry_points"],"declared entry points",flush=True)
    if args.catalog:return 0
    if args.report:report(inventory);return 0
    if not 1<=args.limit<=RUN_MAX or args.offset<0:raise SystemExit("Bounded batch: 1..24 cases; offset >=0")
    build=stage_package()
    if COMMAND_COST:
        expected=os.environ.get("DVR_SWEEP_COMMAND_GUEST","")
        if not re.fullmatch(r"[0-9a-f]{64}",expected) or build["albw"]!=expected:
            raise SystemExit("Command cost requires the same exact sealed guest for off/on cells")
        if any(marker not in (STAGE/"albw").read_bytes() for marker in (b"ALBW_DVR_COMMAND_OBSERVE",b"DVR_COMMAND_PROFILE:")):
            raise SystemExit("Command cost requires the compiled observer and profiler")
        if COMMAND_INSPECT and b"DVR_LIVE_INSPECT:" not in (STAGE/"albw").read_bytes():
            raise SystemExit("Live diagnostic requires the compiled private-context inspector")
        if COMMAND_BOOTSTRAP and any(marker not in (STAGE/"albw").read_bytes() for marker in (b"ALBW_DVR_COMMAND_RESOURCE_BOOTSTRAP",b"DVR_COMMAND_BOOTSTRAP:",b"DVR_COMMAND_RESOURCE:")):
            raise SystemExit("Bootstrap cell requires the compiled resource-only startup observer")
        if COMMAND_CLOSURE and any(marker not in (STAGE/"albw").read_bytes() for marker in (b"ALBW_DVR_COMMAND_CLOSURE",b"DVR_COMMAND_ROOT:",b"strict native closure enabled")):
            raise SystemExit("Closure cell requires the compiled strict native producer")
    if ZELDA_FIXTURE and (build["albw"]!=os.environ.get("DVR_SWEEP_ZELDA_GUEST") or b"DVR_ZELDA_POSE:" not in (STAGE/"albw").read_bytes()):
        raise SystemExit("Zelda fixture requires the exact pose-enabled sealed guest")
    if CROSSING_CASE:
        expected_guest=os.environ.get("DVR_SWEEP_CROSSING_GUEST","")
        if not re.fullmatch(r"[0-9a-f]{64}",expected_guest) or build["albw"]!=expected_guest:
            raise SystemExit("Crossing diagnostic requires the exact approved sealed guest SHA256")
        if CROSSING_TIMING=="detail" and b"ALBW_DVR_PERIODIC_DETAIL" not in (STAGE/"albw").read_bytes():
            raise SystemExit("Periodic detail control requires the compiled diagnostic switch")
        if CROSSING_TIMING=="texture-off" and b"ALBW_NO_TEXUPLOAD_REUSE" not in (STAGE/"albw").read_bytes():
            raise SystemExit("Texture opt-out requires the compiled reuse switch")
        if CROSSING_TIMING=="frame-end" and b"ALBW_DVR_FRAME_END_TRACE" not in (STAGE/"albw").read_bytes():
            raise SystemExit("Frame-end diagnosis requires the compiled trace switch")
    if VISUAL_CASE:
        expected_guest=os.environ.get("DVR_SWEEP_VISUAL_GUEST","")
        if not re.fullmatch(r"[0-9a-f]{64}",expected_guest) or build["albw"]!=expected_guest:
            raise SystemExit("Visual diagnostic requires the exact approved sealed guest SHA256")
        if VISUAL_CASE=="flash-light" and b"DVR_VISUAL_PAIR:" not in (STAGE/"albw").read_bytes():
            raise SystemExit("Flash diagnostic requires compiled consecutive native-pair capture hook")
        if WALL_SOURCE_CASE:
            guest=(STAGE/"albw").read_bytes()
            if any(marker not in guest for marker in (b"DVR_WALL_SOURCE",b"DVR_WALL_ARCHIVE",b"DVR_WALL_MEMBER",b"DVR_SWEEP_DRAW:")):
                raise SystemExit("Wall diagnostic requires compiled source/archive/member and native draw hooks")
    # Capture the identity of the actual input save archive for reproducibility.
    save=args.fixture_source/"share/albw-port/save"
    fixture_id={str(p.relative_to(save)):digest(p) for p in sorted(save.rglob("*")) if p.is_file()}
    fixture_snapshot=WORK/"fixture-snapshot"
    fixture_snapshot.mkdir(exist_ok=True)
    # The run loop uses a private immutable snapshot, not repeated reads of
    # the owner's save as the batch executes.
    snapshot_owner=tempfile.TemporaryDirectory(prefix="batch-",dir=fixture_snapshot)
    snapshot=fixture(Path(snapshot_owner.name),args.fixture_source)
    copied={str(p.relative_to(snapshot/"share/albw-port/save")):digest(p)
            for p in sorted((snapshot/"share/albw-port/save").rglob("*")) if p.is_file()}
    if copied!=fixture_id:raise SystemExit("Fixture changed during snapshot; rerun with a stable copied profile.")
    chosen=[x for x in inventory["scenes"] if x["debug_warpable"] and (args.all or x["scene"] in args.scenes)]
    if not chosen:raise SystemExit("No debug-warpable scenes matched")
    if args.story and any(x["scene"]!="FieldLight26" for x in chosen):
        raise SystemExit("gulley-lead is a FieldLight26 event case, not a generic scene test.")
    chosen.sort(key=lambda s:(s["course_id"],s["room"]))
    cases=[]
    for scene in chosen:
        points=list(dict.fromkeys(x["point"] for x in scene["entries"])) or [0]
        if not args.all_entries:points=points[:1]
        if VISUAL_CASE:points=[0 if WALL_SOURCE_CASE else 1]
        if ZELDA_FIXTURE:
            if not any(e["point"]==8 for e in scene["entries"]):raise SystemExit("Authored Zelda entry8 missing")
            points=[8]
        for point,mode,view in itertools.product(points,args.modes,args.views):cases.append((scene,point,mode,view))
    print("Selected",len(cases),"cases, batch",args.offset,"to",min(len(cases),args.offset+args.limit),flush=True)
    results=[]
    run_cases=[(scene,point,mode,view,r) for scene,point,mode,view in cases[args.offset:args.offset+args.limit] for r in ((1,) if BENCHMARK_PROFILE or COMMAND_VISUAL else (1,2) if BENCHMARK else (0,))]
    for scene,point,mode,view,repeat in run_cases:
        if sum(p.stat().st_size for p in (WORK/"evidence").rglob("*") if p.is_file())>EVIDENCE_CAP:
            raise SystemExit("Evidence budget reached; archive selected results before continuing.")
        camera=inspection_camera(view,(-11.,.4,55.),1.5) if repeat and view=="side" else None
        if VISUAL_CASE.startswith("shadow-"):camera=inspection_camera(view,(-9.8,1.,-56.5),1.5)
        if VISUAL_CASE:
            projected=(VISUAL_WINDOW[1]-VISUAL_WINDOW[0]+1)*2*104000*4+16*1024*1024
            if projected+sum(p.stat().st_size for p in (WORK/"evidence").rglob("*") if p.is_file())>EVIDENCE_CAP:
                raise SystemExit("Visual evidence budget: archive prior results explicitly")
        results.append(run_case(scene,point,mode,view,args.rom,build,fixture_id,snapshot,args.story,camera,repeat))
        atomic_json(WORK/("latest-camera-batch.json" if PLAYER_CAMERA else "latest-profile-batch.json" if BENCHMARK_PROFILE else "latest-batch.json"),{"total_cases":len(run_cases) if BENCHMARK else len(cases),"offset":args.offset,"completed":len(results),"results":results})
    snapshot_owner.cleanup()
    print("Batch",len(results),"cases",sum(x["status"]=="smoke_pass" for x in results),"smoke passes; visual review not certified",flush=True)

    if not BENCHMARK_PROFILE and not PLAYER_CAMERA and not VISUAL_CASE:report(inventory)
    return 0 if all(r["status"]=="smoke_pass" for r in results) else 1

def main():
    global STAGE
    if os.environ.get("DVR_SWEEP_DESKTOP_COMPAT"):
        from dvr_desktop_compat import run
        return run(sys.modules[__name__])
    if not ACCEPTED_BASELINE:
        return run_main()
    source=ROOT/"native-vr-active"
    identity=accepted_package(source)
    scratch=WORK/"scratch";scratch.mkdir(parents=True,exist_ok=True)
    original_stage=STAGE
    with tempfile.TemporaryDirectory(prefix="accepted-baseline-",dir=scratch) as name:
        copy=Path(name)
        for n,h in ACCEPTED_GAME.items():
            shutil.copy2(source/n,copy/n)
            if digest(copy/n)!=h:raise RuntimeError("Accepted baseline copy differs: "+n)
        (copy/"SHA256SUMS").write_text("".join(f"{h}  {n}\n" for n,h in ACCEPTED_GAME.items()),encoding="ascii")
        if accepted_package(source)!=identity:raise RuntimeError("Accepted baseline source changed during copy")
        STAGE=copy
        try:
            rc=run_main()
            if stage_package()!=ACCEPTED_GAME:raise RuntimeError("Accepted baseline copy changed during fixture")
            return rc
        finally:
            STAGE=original_stage
            if accepted_package(source)!=identity:raise RuntimeError("Accepted baseline source changed during fixture")


if __name__=="__main__":sys.exit(main())
