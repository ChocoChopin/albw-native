#!/usr/bin/env python3
"""Bounded, same-build tree ownership A/B tests. No compilation/deployment."""
import argparse
import collections
import ctypes
import hashlib
import importlib.util
import json
import msvcrt
import os
import re
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

import dvr_scene_sweep as sweep

ROOT = sweep.ROOT
WORK = ROOT / "native-tree-sweep"
SOURCE = ROOT / "native-dev-builds/staged"
PACKAGE = WORK / "package"
CAP = 48 * 1024 * 1024
NAMES = ("ALBW.exe", "albw", "albw.ssmap", "SDL3.dll")

def require_private_isolation():
    # Preserve the established noninteractive route. Other sessions must
    # prove actual desktop isolation, never just a launch/environment flag.
    session=ctypes.c_ulong()
    if not ctypes.windll.kernel32.ProcessIdToSessionId(os.getpid(),ctypes.byref(session)):
        raise ctypes.WinError()
    if session.value==0:
        return dict(pid=os.getpid(),session=0,isolation="session-0")
    spec=importlib.util.spec_from_file_location("dvr_private_desktop",ROOT/"dvr_private_desktop.py")
    if spec is None or spec.loader is None:
        raise RuntimeError("Private desktop verification helper unavailable")
    helper=importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    return helper.require_isolated_desktop()

def check_private_isolation():
    # No game, lock, package snapshot or evidence mutation. Exercise the
    # actual preflight and the ordinary subprocess desktop inheritance.
    parent=require_private_isolation()
    print("Tree guard:",json.dumps(parent),flush=True)
    raw=subprocess.check_output([sys.executable,"-B","-c",
        "import json; from dvr_tree_sweep import require_private_isolation; print(json.dumps(require_private_isolation()))"],
        cwd=Path(__file__).resolve().parent,timeout=15,text=True)
    child=json.loads(raw)
    for key in ("session","station","desktop","receiving_input","isolation"):
        if parent.get(key)!=child.get(key):
            raise RuntimeError(f"Tree guard descendant desktop differs: {child}")
    print("Tree guard descendant:",json.dumps(child),flush=True)
    return 0

def verify_package(source, experiment="ownership", targeted=False, expected_guest=None, binding_trace=False):
    # Prefer the installed, manifest-verified build; shared staging may be
    # rewritten by the compilation thread during a compatibility run.
    src_dir = ROOT / "native-vr-active" if source=="active" else SOURCE
    if source=="active":
        manifest=json.loads((src_dir/"installed-sha256.json").read_text())
        build={name:manifest[name] for name in NAMES}
        for name,h in build.items():
            if sweep.digest(src_dir/name)!=h:
                raise RuntimeError("Installed package changed during read: "+name)
    else:
        sweep.STAGE=src_dir
        build=sweep.stage_package()
    if expected_guest is not None and build["albw"]!=expected_guest:
        raise RuntimeError("Sealed guest does not match the authorized acceptance hash")
    # Validate source identity and diagnostic support BEFORE replacing our
    # single test snapshot. Both visibility trace generations are supported.
    guest=(src_dir/"albw").read_bytes()
    if hashlib.sha256(guest).hexdigest()!=build["albw"]:
        raise RuntimeError("Source changed during marker check")
    if any(marker not in guest for marker in
           (b"DVR_TREE_OWNERSHIP:", b"ALBW_DVR_TREE_LEGACY",
            b"DVR_SWEEP_CAMERA:", b"DVR_SWEEP_DRAW:")) or not any(
           marker in guest for marker in
           (b"DVR_SWEEP_VISIBILITY:",b"DVR_VIEW_VISIBILITY:")):
        raise RuntimeError("Compiled tree/camera hooks not present")
    if experiment=="orphan" and any(marker not in guest for marker in
            (b"DVR_TREE_ORPHAN_RESTORE:",b"ALBW_DVR_TREE_ORPHAN_LEGACY")):
        raise RuntimeError("Package lacks the Dark26 restoration and its A/B control")
    if experiment=="foliage" and any(marker not in guest for marker in
            (b"DVR_TREE_TWOSIDED:",b"ALBW_DVR_TREE_TWOSIDED",b"ALBW_DVR_TREE_TWOSIDED_AT")):
        raise RuntimeError("Package lacks the scoped two-sided foliage experiment")
    if experiment=="gap" and any(marker not in guest for marker in
            (b"DVR_TREE_GAP_RESTORE:",b"ALBW_DVR_TREE_GAP_LEGACY")):
        raise RuntimeError("Package lacks isolated tree gap recovery")
    if experiment=="scenery" and any(marker not in guest for marker in
            (b"ALBW_DVR_TREE_SCENERY_LEGACY",b"DVR_SCENERY_TREE:",b"area_offscreen_records=")):
        raise RuntimeError("Package lacks the tree snapshot compatibility policy")
    if experiment=="gateway" and any(marker not in guest for marker in
            (b"DVR_GATEWAY_INCLINE:",b"ALBW_DVR_GATEWAY_MODE",b"ALBW_DVR_GATEWAY_PROBE_AT")):
        raise RuntimeError("Package lacks the Kakariko gateway experiment")
    if targeted and any(marker not in guest for marker in
            (b"ALBW_DVR_SWEEP_TARGET",b"DVR_SWEEP_TARGET:")):
        raise RuntimeError("Package lacks the explicit inspection camera")
    if binding_trace and any(marker not in guest for marker in
            (b"DVR_TREE_COMMON:",b"DVR_TREE_TEX_BIND:",b"DVR_TREE_TEX_DRAW:")):
        raise RuntimeError("Package lacks the complete regular-tree binding probe")
    PACKAGE.mkdir(exist_ok=True)
    for name in NAMES:
        src,dst=src_dir/name,PACKAGE/name
        if not dst.exists() or sweep.digest(dst)!=build[name]:
            tmp=dst.with_suffix(dst.suffix+".new")
            shutil.copy2(src,tmp)
            if sweep.digest(tmp)!=build[name]:
                tmp.unlink()
                raise RuntimeError("Source changed during package snapshot")
            os.replace(tmp,dst)
    sweep.STAGE=PACKAGE
    for name,expected in build.items():
        if sweep.digest(PACKAGE/name)!=expected:
            raise RuntimeError("Package verification failed: "+name)
    (PACKAGE/"SHA256SUMS").write_text("".join(
        f"{build[name]}  {name}\n" for name in NAMES))
    return build

def decode_png(path):
    # Runner writes only 8-bit RGB/RGBA, filter zero, non-interlaced PNG.
    b = path.read_bytes()
    assert b[:8] == b"\x89PNG\r\n\x1a\n"
    chunks, i = [], 8
    while i < len(b):
        n, tag = struct.unpack_from(">I4s", b, i)
        data = b[i+8:i+8+n]
        if tag == b"IHDR":
            w,h,depth,kind,comp,filt,inter = struct.unpack(">2I5B",data)
            assert depth == 8 and kind in (2,6) and comp == filt == inter == 0
        elif tag == b"IDAT":
            chunks.append(data)
        i += 12+n
    d = 3 if kind == 2 else 4
    rows = zlib.decompress(b"".join(chunks))
    stride = w*d+1
    assert len(rows) == stride*h
    assert all(rows[y*stride] == 0 for y in range(h))
    return w,h,d,b"".join(rows[y*stride+1:(y+1)*stride] for y in range(h))

def compare_image(a,b):
    w,h,d,p = decode_png(a)
    w2,h2,d2,q = decode_png(b)
    assert (w,h,d)==(w2,h2,d2)
    n=0; delta=0; x0=w; y0=h; x1=y1=-1
    for i in range(0,len(p),d):
        if p[i:i+3]==q[i:i+3]:
            continue
        n+=1
        delta+=sum(abs(p[i+j]-q[i+j]) for j in range(3))
        x,y=(i//d)%w,(i//d)//w
        x0=min(x,x0);y0=min(y,y0);x1=max(x,x1);y1=max(y,y1)
    return dict(width=w,height=h,changed_pixels=n,fraction=n/(w*h),
                mean_rgb_abs_delta=delta/(3*w*h),
                changed_bbox=[x0,y0,x1,y1] if n else None)

def actor_inventory(r):
    return collections.Counter((a["name"],tuple(a["position"])) for a in r["actors"])

def fixture_hashes(profile):
    save = profile / "share/albw-port/save"
    hashes = {str(p.relative_to(save)):sweep.digest(p)
              for p in sorted(save.rglob("*")) if p.is_file()}
    hashes["layout.cfg"] = sweep.digest(profile/"config/albw-port/layout.cfg")
    return hashes

def ownership_audit(lines):
    path = ROOT/"native-scene-sweep/tree-topology-candidate.tsv"
    if not path.is_file():
        return dict(available=False, matched=0, mismatches=["candidate table unavailable"])
    expected, degenerate = {}, {}
    for line in path.read_text().splitlines():
        t=line.split("\t")
        if t[0]=="candidate":
            k=(Path(t[1]).stem,t[2],t[3],t[4])
            expected[k]=(int(t[7]),int(t[8]))
        elif t[0]=="mesh" and t[6]=="1":
            k=(Path(t[1]).stem,t[3],t[4],t[5])
            degenerate[k]=int(t[10])
    seen=set();bad=[];ignored=0
    for line in lines:
        m=re.search(r"area=(\S+) model=(\S+) mesh=(\d+) material=(\S+) kept=(\d+) dropped=(\d+)",line)
        if not m:
            bad.append(line);continue
        k=tuple(m.groups()[:4]);a,b=map(int,m.groups()[4:])
        repeated=k in seen
        seen.add(k)
        if k not in expected or k not in degenerate:
            bad.append(dict(key=k,observed=[a,b],reason="missing candidate row"))
            continue
        c,d=expected[k];g=degenerate[k]
        # The candidate edge audit excludes preexisting degenerate source
        # triangles; the runtime counts all triangles, even zero-area ones.
        if a<c or b<d or a+b!=c+d+g:
            bad.append(dict(key=k,observed=[a,b],expected=[c,d],degenerate=g))
        elif not repeated:
            ignored+=g
    # Count unique valid meshes; a bad repeated receipt invalidates its
    # mesh too. A malformed receipt still fails the whole audit.
    invalid_keys={tuple(row["key"]) for row in bad if isinstance(row,dict)}
    return dict(available=True,matched=len(seen-invalid_keys),unique=len(seen),
                source_degenerate_triangles=ignored,mismatches=bad,
                candidate_sha256=sweep.digest(path))

ORPHAN_EXPECTED = {
    ("FieldDark18","fld_u_1B",16):18,
    ("FieldDark27","fld_u_2C",3):360,
}

GAP_EXPECTED = {
    ("FieldDark12","fld_u_14",12):336,
    ("FieldDark24","fld_u_29",0):1248,
    ("FieldDark32","fld_u_32",5):192,
    ("FieldLight11","fld_o_13",8):36,
    ("FieldLight24","fld_o_29",6):326,
    ("FieldLight32","fld_o_32",6):63,
}
GAP_SCENES = {
    "FieldDark3":{"FieldDark12"},
    "FieldDark31":{"FieldDark24","FieldDark32"},
    "FieldLight3":{"FieldLight11"},
    "FieldLight31":{"FieldLight24","FieldLight32"},
}

def orphan_audit(lines, enabled, table=ORPHAN_EXPECTED, required=None, kind="ORPHAN"):
    """Validate each restoration receipt, including repeated resource loads."""
    pattern = re.compile(
        r"DVR_TREE_"+kind+r"_RESTORE: area=(\S+) model=(\S+) "
        r"mesh=(\d+) restored=(\d+) expected=(\d+)")
    observed = collections.defaultdict(list)
    bad = []
    for line in lines:
        m = pattern.fullmatch(line.strip())
        if not m:
            bad.append(line)
            continue
        area,model,mesh,restored,expected=m.groups()
        key=(area,model,int(mesh))
        observed[key].append((int(restored),int(expected)))
        n=table.get(key)
        if not enabled or n is None or (int(restored),int(expected))!=(n,n):
            bad.append(line)
    missing = sorted((set(table) if required is None else set(required))-set(observed)) if enabled else []
    return dict(enabled=enabled,passed=not bad and not missing,
                receipts=[dict(area=k[0],model=k[1],mesh=k[2],
                               counts=v) for k,v in sorted(observed.items())],
                missing=missing,invalid=bad,
                restored_unique_faces=sum(table[k] for k,v in observed.items()
                    if enabled and k in table
                    and all(x==(table[k],)*2 for x in v)))

def test_orphan_receipts():
    def receipt(key, restored, expected):
        a,m,i=key
        return f"DVR_TREE_ORPHAN_RESTORE: area={a} model={m} mesh={i} restored={restored} expected={expected}"
    keys=list(ORPHAN_EXPECTED)
    good=[receipt(k,ORPHAN_EXPECTED[k],ORPHAN_EXPECTED[k]) for k in keys]
    assert orphan_audit([],False)["passed"]
    assert not orphan_audit(good,False)["passed"]
    assert not orphan_audit([],True)["passed"]
    assert not orphan_audit(good[:1],True)["passed"]
    assert not orphan_audit(good+["bad receipt"],True)["passed"]
    assert not orphan_audit(good+[receipt(keys[0],0,18)],True)["passed"]
    assert not orphan_audit(good+[receipt(keys[1],360,359)],True)["passed"]
    assert not orphan_audit(good+[receipt(("other","model",1),1,1)],True)["passed"]
    result=orphan_audit(good+good,True)
    assert result["passed"] and result["restored_unique_faces"]==378
    # Site-specific visibility: allow other known source receipts in the
    # same course but never use them as a substitute for the target site.
    dark={k:v for k,v in GAP_EXPECTED.items() if k[0].startswith("FieldDark")}
    required={k for k in dark if k[0] in GAP_SCENES["FieldDark31"]}
    gap=[receipt(k,n,n).replace("ORPHAN","GAP") for k,n in dark.items()]
    def check(lines,enabled=True):
        return orphan_audit(lines,enabled,dark,required,"GAP")
    assert check(gap)["passed"] and check(gap)["restored_unique_faces"]==1776
    assert check(gap[1:])["passed"] and check(gap[1:])["restored_unique_faces"]==1440
    assert not check(gap[:1])["passed"]
    assert not check(gap,False)["passed"] and check([],False)["passed"]
    assert not check(gap+[gap[-1].replace("restored=192","restored=0")])["passed"]
    assert check(gap+gap)["restored_unique_faces"]==1776
    boot=[receipt(k,n,n).replace("ORPHAN","GAP") for k,n in GAP_EXPECTED.items()
          if k[0].startswith("FieldLight")]
    mixed=orphan_audit(boot+gap,True,GAP_EXPECTED,required,"GAP")
    assert mixed["passed"] and mixed["restored_unique_faces"]==2201
    assert not orphan_audit(boot,True,GAP_EXPECTED,required,"GAP")["passed"]
    assert not orphan_audit(boot+gap+[boot[0].replace("restored=36","restored=0")],
                            True,GAP_EXPECTED,required,"GAP")["passed"]
    # Camera provenance: test that a target cannot silently fall back to
    # the ordinary camera and that different poses cannot share evidence.
    c=sweep.inspection_camera("side",[-1,2.5,32.5],.5)
    f=sweep.CAMERA_START
    log=(f"DVR_SWEEP_CAMERA: f={f} pitch=-20.000 yaw=60.000 distance=0.500 convergence=15.5 ratio=1.0\n"
         f"DVR_SWEEP_TARGET: f={f} xyz=-1.000000,2.500000,32.500000 distance=0.500000")
    assert sweep.inspection_receipt(log,c)
    assert not sweep.inspection_receipt(log.splitlines()[0],c)
    assert not sweep.inspection_receipt(log.replace("32.500000","33.500000"),c)
    assert not sweep.inspection_receipt(log.replace("distance=0.500 ","distance=1.500 "),c)
    assert not sweep.inspection_receipt(log.replace(f"f={f}",f"f={f-1}"),c)
    assert not sweep.inspection_receipt(log,sweep.inspection_camera("side",None,.5))
    early=dict(c,snapshot_isolation=True,from_frame=sweep.BOOT-120)
    before=log.replace(f"f={f}",f"f={sweep.BOOT-120}")
    assert not sweep.inspection_receipt(log,early)
    assert sweep.inspection_receipt(before+"\n"+log,early)
    assert not sweep.inspection_receipt(before.splitlines()[0]+"\n"+log,early)
    assert not sweep.inspection_receipt(before.replace("32.500000","33.500000")+"\n"+log,early)
    assert sweep.inspection_camera("side") is None
    for view,target,distance in (("authored",[-1,2.5,32.5],.5),
                                 ("side",[1,2],.5),("side",[1,2,float("nan")],.5),
                                 ("side",[1,2,513],.5),("side",None,.34),("side",None,4.0)):
        try:sweep.inspection_camera(view,target,distance)
        except ValueError:pass
        else:raise AssertionError("Invalid inspection camera accepted")
    print("PASS: nine orphan and nine gap receipt cases, including cross-course boot; explicit inspection camera validation and receipt checks.")
    return 0

def capture_quality(r):
    eyes=[r["images"].get("dvr-native-"+eye+".pam") for eye in ("left","right")]
    fractions=[(im["alpha_occupied"]/(im["width"]*im["height"])
                 if im and im["alpha_occupied"] is not None else 0) for im in eyes]
    # This is a tree visual-review eligibility gate, not a universal
    # rendering requirement. A legitimate sky view may have little coverage.
    # It cannot be used to certify tree geometry.
    return dict(eye_alpha_fractions=fractions,
                adequate_tree_review=all(f>=.5 for f in fractions)
                    and all(im and not (im["dominant_rgb"]==[0,0,0] and im["dominant_fraction"]>.5)
                            for im in eyes))

def placement_acceptance(by_scene,build,hashes,fixture,binding_trace):
    from dvr_tree_acceptance import exact_positions, placement_audit, texture_audit
    expected,registered=exact_positions(sweep.ROM)
    targets=[by_scene[n] for n in ("FieldLight11","FieldDark18")]
    for scene in targets:
        if not any(e["point"]==0 and e["flags"]==[0,0,0,0] for e in scene["entries"]):
            raise RuntimeError("Acceptance entry point is not the original unconditional point0")
        if (WORK/"evidence"/(scene["scene"]+"-p0-neighbours-authored")).exists():
            raise RuntimeError("Placement evidence key already exists; preserve the prior result")
    sweep.BOOT,sweep.CAMERA_START,sweep.CAPTURE,sweep.END=3300,3450,3650,3710
    if binding_trace:
        os.environ["DVR_SWEEP_ALBW_DVR_TREE_BIND_TRACE"]="1"
    receipts=[]
    for scene in targets:
        if sum(p.stat().st_size for p in (WORK/"evidence").rglob("*") if p.is_file())>CAP:
            raise RuntimeError("Tree evidence budget reached")
        r=sweep.run_case(scene,0,"neighbours","authored",sweep.ROM,build,hashes,fixture,None)
        if fixture_hashes(fixture)!=hashes:
            raise RuntimeError("Frozen fixture changed during placement acceptance")
        audit=placement_audit(r,expected,registered,build["albw"])
        report=dict(case_key=r["key"],build=build,save_fixture=hashes,
                    placement_audit=audit,capture_quality=capture_quality(r),visual_review="pending")
        if binding_trace:
            report["texture_audit"]=texture_audit(r,build["albw"])
        sweep.atomic_json(WORK/"evidence"/r["key"]/"acceptance.json",report)
        receipts.append(report)
        sweep.atomic_json(WORK/"latest-placement-acceptance.json",receipts)
        print(json.dumps(report,sort_keys=True),flush=True)
    return 0 if all(r["placement_audit"]["passed"] and
                    (not binding_trace or r["texture_audit"]["passed"]) for r in receipts) else 1


def run():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--self-test", action="store_true", help="Check receipt validation without launching the game")
    ap.add_argument("--check-isolation", action="store_true", help="Verify actual desktop isolation and ordinary child inheritance without running a test")
    ap.add_argument("--placement-acceptance",action="store_true",help="Exactly two original point0 authored cases, no A/B duplication")
    ap.add_argument("--guest-sha256",help="Exact authorized sealed guest hash for placement acceptance")
    ap.add_argument("--binding-trace",action="store_true",help="Opt-in regular-tree provenance for placement acceptance; requires compiled markers")
    ap.add_argument("--experiment", choices=("ownership","orphan","foliage","gap","scenery","gateway"), default="ownership")
    ap.add_argument("--scenes", nargs="+")
    ap.add_argument("--views", nargs="+", choices=sweep.VIEWS, default=["side"])
    ap.add_argument("--target", type=float, nargs=3, metavar=("X","Y","Z"), help="Native world coordinates to inspect (one scene)")
    ap.add_argument("--distance", type=float, help="Offline inspection distance in metres")
    ap.add_argument("--snapshot-isolation",action="store_true",
                    help="Scenery only: start the targeted camera before scene entry and disable authored pre-seeding in both private cases")
    ap.add_argument("--limit", type=int, default=3, help="Maximum A/B pairs, 1..6")
    ap.add_argument("--offset", type=int, default=0)
    ap.add_argument("--fixture-source", type=Path, default=sweep.PROFILE)
    ap.add_argument("--source", choices=("active","staged"), default="active")
    args=ap.parse_args()
    if args.self_test:return test_orphan_receipts()
    if args.check_isolation:return check_private_isolation()
    if args.placement_acceptance:
        if args.source!="staged" or not re.fullmatch(r"[0-9a-f]{64}",args.guest_sha256 or ""):
            ap.error("placement acceptance requires --source staged and the authorized --guest-sha256")
        if args.scenes or args.target is not None or args.distance is not None or args.snapshot_isolation or args.offset or args.views!=["side"] or args.experiment!="ownership" or args.limit!=3:
            ap.error("placement acceptance uses its fixed two-scene authored fixture")
    elif args.binding_trace or args.guest_sha256:
        ap.error("--binding-trace and --guest-sha256 require --placement-acceptance")
    if args.scenes is None:
        args.scenes=(["FieldLight16"] if args.experiment=="gateway" else
                     list(GAP_SCENES) if args.experiment=="gap" else
                     ["FieldDark26","FieldDark18","FieldDark27"] if args.experiment=="orphan" else
                     ["FieldLight25","FieldLight26","FieldLight27"])
    if args.experiment=="gap" and not set(args.scenes)<=GAP_SCENES.keys():
        ap.error("gap experiment requires one of the four verified owner scenes")
    if args.experiment=="gateway":
        if args.scenes!=["FieldLight16"]:
            ap.error("gateway experiment is restricted to FieldLight16")
        if args.target is None and "authored" not in args.views:
            args.target=[-72.52,2.2,28.1]
            if args.distance is None:args.distance=.6
    if args.target is not None and len(args.scenes)!=1:
        ap.error("An explicit world-space target requires one scene")
    try:cameras={v:sweep.inspection_camera(v,args.target,args.distance) for v in args.views}
    except ValueError as e:ap.error(str(e))
    if args.snapshot_isolation:
        if args.experiment!="scenery" or args.target is None or any(c is None for c in cameras.values()):
            ap.error("--snapshot-isolation requires scenery and an explicit target/non-authored view")
        for c in cameras.values():
            c.update(snapshot_isolation=True,from_frame=sweep.BOOT-120)
    assert 1<=args.limit<=6 and args.offset>=0
    print("Tree guard:",json.dumps(require_private_isolation()),flush=True)
    WORK.mkdir(exist_ok=True)
    with (WORK/"tree-sweep.lock").open("a+b") as lock:
        lock.seek(0)
        try: msvcrt.locking(lock.fileno(),msvcrt.LK_NBLCK,1)
        except OSError: raise RuntimeError("Another tree sweep is active")
        sweep.WORK=WORK
        # Do not inherit experimental overrides from another thread.
        for k in list(os.environ):
            if k.startswith(("ALBW_","DVR_SWEEP_")): os.environ.pop(k)
        build=verify_package(args.source,"scenery" if args.placement_acceptance else args.experiment,
                             args.target is not None,args.guest_sha256,args.binding_trace)
        inventory=sweep.catalog(sweep.ROM)
        by_scene={s["scene"]:s for s in inventory["scenes"] if s["debug_warpable"]}
        pairs=[]
        jobs=[(by_scene[n],v) for n in args.scenes for v in args.views]
        with tempfile.TemporaryDirectory(prefix="fixture-",dir=WORK) as tmp:
            before=fixture_hashes(args.fixture_source)
            fixture=sweep.fixture(Path(tmp),args.fixture_source)
            hashes=fixture_hashes(fixture)
            if before!=hashes or fixture_hashes(args.fixture_source)!=hashes:
                raise RuntimeError("Save or layout changed during fixture snapshot")
            if args.placement_acceptance:
                return placement_acceptance(by_scene,build,hashes,fixture,args.binding_trace)
            for scene,view in jobs[args.offset:args.offset+args.limit]:
                if sum(p.stat().st_size for p in (WORK/"evidence").rglob("*") if p.is_file())>CAP:
                    raise RuntimeError("Tree evidence budget reached")
                point=scene["entries"][0]["point"] if scene["entries"] else 0
                modes={"ownership":("tree-legacy","neighbours"),
                       "orphan":("orphan-legacy","orphan-restored"),
                       "foliage":("foliage-authored","foliage-twosided"),
                       "gap":("gap-legacy","gap-restored"),
                       "scenery":("tree-scenery-legacy","tree-scenery-complete"),
                       "gateway":("gateway-authored","gateway-upright")}[args.experiment]
                a,b=(sweep.run_case(scene,point,mode,view,sweep.ROM,build,hashes,fixture,None,cameras[view])
                     for mode in modes)
                # An A/B test must actually reach the corrected loader, not
                # merely report a camera trace or load the title screen.
                checks={"both_smoke_pass":a["status"]==b["status"]=="smoke_pass",
                        "same_actors":actor_inventory(a)==actor_inventory(b),
                        "new_rule_executed":bool(b["tree_ownership"]),
                        "no_unsupported_tree":not any("unsupported" in x for x in b["tree_ownership"]),
                        "same_pose":a["camera_trace"]==b["camera_trace"],
                        "inspection_camera_verified":all(r["inspection_camera_verified"] for r in (a,b)),
                        "same_visibility":a["visibility_trace"]==b["visibility_trace"]}
                control={"ownership":"ALBW_DVR_TREE_LEGACY",
                         "orphan":"ALBW_DVR_TREE_ORPHAN_LEGACY",
                         "foliage":"ALBW_DVR_TREE_TWOSIDED",
                         "gap":"ALBW_DVR_TREE_GAP_LEGACY",
                         "scenery":"ALBW_DVR_TREE_SCENERY_LEGACY",
                         "gateway":"ALBW_DVR_GATEWAY_MODE"}[args.experiment]
                before_value,after_value=(("authored","upright") if args.experiment=="gateway" else
                    ("0","1") if args.experiment=="foliage" else ("1","0"))
                checks["correct_control_values"]=(a["render_options"].get(control)==before_value and b["render_options"].get(control)==after_value)
                options=lambda r:{k:v for k,v in r["render_options"].items() if k!=control}
                checks["same_other_options"]=options(a)==options(b)
                audit=ownership_audit(b["tree_ownership"])
                checks["runtime_counts_match_candidate"]=audit["available"] and audit["matched"]>0 and not audit["mismatches"]
                orphan = None
                if args.experiment=="orphan":
                    before=orphan_audit(a["tree_orphan_restore"],False)
                    after=orphan_audit(b["tree_orphan_restore"],True)
                    base_audit=ownership_audit(a["tree_ownership"])
                    checks["same_base_tree_ownership"]=(
                        base_audit["available"] and base_audit["matched"]>0
                        and not base_audit["mismatches"]
                        and collections.Counter(a["tree_ownership"])==collections.Counter(b["tree_ownership"]))
                    checks["orphan_disabled_control"]=before["passed"]
                    checks["orphan_restoration_verified"]=after["passed"] and after["restored_unique_faces"]==378
                    # Load-time receipts alone are not evidence of submission.
                    required={key[1] for key in ORPHAN_EXPECTED}
                    checks["both_sources_submitted"]=all(required<=set(r["terrain_draw_models"]) for r in (a,b))
                    orphan=dict(control=before,restored=after,base_ownership=base_audit)
                elif args.experiment=="gap":
                    target=scene["scene"]
                    # Boot may load the other overworld before the debug
                    # route enters this scene. Validate all known receipts;
                    # only the target site's sources satisfy its coverage gate.
                    table=GAP_EXPECTED
                    required={k for k in table if k[0] in GAP_SCENES[target]}
                    before=orphan_audit(a["tree_gap_restore"],False,table,required,"GAP")
                    after=orphan_audit(b["tree_gap_restore"],True,table,required,"GAP")
                    checks["gap_disabled_control"]=before["passed"]
                    checks["gap_restoration_verified"]=after["passed"]
                    checks["same_base_tree_ownership"]=(
                        collections.Counter(a["tree_ownership"])==collections.Counter(b["tree_ownership"]))
                    checks["same_orphan_restoration"]=(
                        collections.Counter(a["tree_orphan_restore"])==collections.Counter(b["tree_orphan_restore"]))
                    checks["target_sources_submitted"]=all(
                        {k[1] for k in required}<=set(r["terrain_draw_models"]) for r in (a,b))
                    orphan=dict(control=before,restored=after,required=sorted(required))
                elif args.experiment=="scenery":
                    # Only receipts from the requested native scene count.
                    # This establishes offscreen snapshot creation, not
                    # the eventual proxy draw on a later transition.
                    records=[r for r in b["tree_scenery"]
                             if r["course"]==scene["course_id"] and r["scene"]==scene["room"]-1
                             and sweep.BOOT<=r["frame"]<=sweep.CAPTURE]
                    checks["legacy_no_tree_snapshot_receipts"]=not a["tree_scenery"]
                    checks["offscreen_tree_snapshot_observed"]=any(r["offscreen_records"]>0 for r in records)
                    if args.snapshot_isolation:
                        checks["isolated_authored_seeding_disabled"]=all(
                            r["render_options"].get("ALBW_DVR_AUTHORED_SCENERY")=="0" and
                            r["render_options"].get("ALBW_DVR_SWEEP_FROM")==str(sweep.BOOT-120)
                            for r in (a,b))
                    checks["same_base_tree_ownership"]=(
                        collections.Counter(a["tree_ownership"])==collections.Counter(b["tree_ownership"]))
                    checks["same_orphan_restoration"]=(
                        collections.Counter(a["tree_orphan_restore"])==collections.Counter(b["tree_orphan_restore"]))
                    checks["same_gap_restoration"]=(
                        collections.Counter(a["tree_gap_restore"])==collections.Counter(b["tree_gap_restore"]))
                elif args.experiment=="gateway":
                    pattern=(r"DVR_GATEWAY_INCLINE: f="+str(sweep.CAPTURE-1)+
                             r" capture_probe=1 model=fld_o_18 mesh=0 authored=([0-9.]+) target=0\.00000 ratio=0\.00000")
                    checks["gateway_authored_control"]=not a["gateway_incline"]
                    checks["gateway_corrected_receipt"]=any(
                        m and abs(float(m[1])-19.74558)<.002
                        for m in (re.fullmatch(pattern,l) for l in b["gateway_incline"]))
                    checks["gateway_mesh_in_both_captures"]=all(r["gateway_mesh_submitted"] for r in (a,b))
                    checks["same_base_tree_ownership"]=(
                        collections.Counter(a["tree_ownership"])==collections.Counter(b["tree_ownership"]))
                    checks["same_orphan_restoration"]=(
                        collections.Counter(a["tree_orphan_restore"])==collections.Counter(b["tree_orphan_restore"]))
                    checks["same_gap_restoration"]=(
                        collections.Counter(a["tree_gap_restore"])==collections.Counter(b["tree_gap_restore"]))
                elif args.experiment=="foliage":
                    checks["authored_culling_control"]=not a["tree_twosided"]
                    checks["tagged_foliage_draw_observed"]=any(
                        re.fullmatch(r"DVR_TREE_TWOSIDED: f="+str(sweep.CAPTURE-1)+
                                     r" capture_probe=1 indices=[1-9][0-9]*",line.strip())
                        for line in b["tree_twosided"])
                    checks["same_base_tree_ownership"]=(
                        collections.Counter(a["tree_ownership"])==collections.Counter(b["tree_ownership"]))
                    checks["same_orphan_restoration"]=(
                        collections.Counter(a["tree_orphan_restore"])==collections.Counter(b["tree_orphan_restore"]))
                    checks["same_gap_restoration"]=(
                        collections.Counter(a["tree_gap_restore"])==collections.Counter(b["tree_gap_restore"]))
                    checks["same_model_inventory"]=(
                        a["terrain_draw_models"]==b["terrain_draw_models"])
                else:
                    checks["legacy_no_new_rule"]=not a["tree_ownership"]
                quality=[capture_quality(r) for r in (a,b)]
                checks["capture_eligible_for_tree_review"]=all(q["adequate_tree_review"] for q in quality)
                images={}
                for key in set(a["images"])&set(b["images"]):
                    name=Path(key).stem+".png"
                    images[key]=compare_image(WORK/"evidence"/a["key"]/name,
                                              WORK/"evidence"/b["key"]/name)
                pair=dict(experiment=args.experiment,scene=scene["scene"],point=point,view=view,build=build,
                          inspection_camera=cameras[view],
                          save_fixture=hashes,case_keys=[a["key"],b["key"]],checks=checks,
                          images=images,visual_review="pending",
                          legacy_failures=a["failures"],corrected_failures=b["failures"],
                          corrected_ownership=b["tree_ownership"],
                          ownership_audit=audit,capture_quality=quality,
                          orphan_audit=orphan if args.experiment=="orphan" else None,
                          gap_audit=orphan if args.experiment=="gap" else None,
                          foliage_receipts=[a.get("tree_twosided",[]),b.get("tree_twosided",[])],
                          tree_scenery_receipts=[a.get("tree_scenery",[]),b.get("tree_scenery",[])],
                          gateway_receipts=[a.get("gateway_incline",[]),b.get("gateway_incline",[])])
                sweep.atomic_json(WORK/"evidence"/b["key"]/"pair.json",pair)
                pairs.append(pair)
                sweep.atomic_json(WORK/"latest-pairs.json",pairs)
                print(scene["scene"],view,json.dumps(checks),
                      "changed_pixels",{n:v["changed_pixels"] for n,v in images.items()},flush=True)
        return 0 if pairs and all(all(p["checks"].values()) for p in pairs) else 1

if __name__=="__main__":
    sys.exit(run())
