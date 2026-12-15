"""Fixed authored-mono visual fixtures; never a cadence/latency benchmark.

One explicitly selected cell, one sealed package, one private profile.
The screen-target captures and producer receipts require manual visual review.
"""
import argparse
import json
import math
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from dvr_crossing_receipt import CASES as CROSSINGS

BOOT, END = 3300, 4260
RAW_LOG_CAP = 12 * 1024 * 1024
CASE_ARCHIVE_RESERVE = 36 * 1024 * 1024
HOUSE = (10.5, 3., 52.)
HALVES = ("Signboard_Upper", "Signboard_Lower")
CASES = {}


def static_case(scene, course, room, point, **kw):
    return dict(scene=scene, course=course, room=room, point=point,
                areas=(room-1,), probes=(4199,), phases=(room-1,),
                route=f"at {BOOT};scene {course} {room} {point} 0;at 3540;log;at 4196;log;actors;at {END};quit",
                resident=False, **kw)


# Same historically exercised natural route in both cells. Only the initial
# warp is a debug placement. 3800/3880 were settled off-area on the old seal;
# require the actual new edge progression rather than assuming old timings.
for resident in (False, True):
    CASES["house-"+("resident" if resident else "local")] = dict(
        kind="sign", scene="FieldLight33", course=0, room=33, point=5,
        areas=(32,26,32,26), probes=(3600,3800,3880,4199),
        phases=(26,32,32,26), route=CROSSINGS["crash-north"]["route"],
        resident=resident)

# The north crossing reaches the cliff corridor, not the house facade.
# These stationary entries are independently verified in the original stage.
# Keep the old crossing unchanged as a lifetime control.
for resident in (False, True):
    suffix="resident" if resident else "local"
    c=static_case("FieldLight27",0,27,5,kind="sign",entry_position=(12.,3.,50.5))
    c["resident"]=resident
    CASES["house-p5-"+suffix]=c
    for point,pos in ((9,(15.,0.,99.)),(8,(23.25,-3.,110.))):
        c=static_case("FieldLight33",0,33,point,kind="player",entry_position=pos)
        c["resident"]=resident
        CASES[f"downhill-p{point}-"+suffix]=c

# The authored camera follows the real player at the specified source entry.
# Native high and retained high are separate positive controls. The two
# retained cells have identical camera/entry/route; only one restore flag varies.
for name, target, model, mesh, material, count, local, adjacent, rule in (
    ("seam16", "FieldLight16", "fld_o_18", 13, 1, 541, (16,18), (23,10), "SOURCE_ONLY"),
    ("seam23", "FieldLight23", "fld_o_28", 0, 0, 216, (23,10), (16,18), "SOURCE_ONLY"),
    ("roots9", "FieldLight9", "fld_o_11", 0, 0, 48, (9,2), (10,4), "SOURCE_ONLY"),
    ("crown9", "FieldLight9", "fld_o_11", 0, 0, 224, (9,2), (10,4), "CROWN"),
):
    for mode in ("local","resident","legacy"):
        room,point=local if mode=="local" else adjacent
        c=static_case("FieldLight"+str(room),0,room,point,kind="foliage",
                      target=target, model=model, mesh=mesh, material=material,
                      count=count, rule=rule, legacy=mode=="legacy")
        c["resident"]=mode!="local"
        CASES[name+"-"+mode]=c

# Close, stationary diagnostics for the original source components. Keep the
# original unconditional entry, then one explicit debug placement within that
# same scene. These are not natural crossings or replacement-camera tests.
# Source-ground and nearby authored-object audits: 49626/48287/24951/86814.
# Bounds are world-space geometry, never guessed screen-space rectangles.
for name, base, local, adjacent, origin, cluster in (
    ("seam16-close", "seam16", (16,18,(-99.5,0,26.5),(-117,0,29)),
     (23,10,(-105,0,58),(-117,0,38)), (-96,0,0),
     ((-120.0192,0,32.1818),(-114.9314,3.8164,36.4487))),
    ("seam23-close", "seam23", (23,10,(-105,0,58),(-100,0,45)),
     (24,0,(-86.8828,0,48.3672),(-91,0,45)), (-112,0,48),
     ((-96.5349,0,34.1408),(-93.9907,.7277,54.3718))),
    ("roots9-close", "roots9", (9,2,(-66.5,0,-40),(-67,0,-43)),
     (10,4,(-61.5,3,-56),(-62,0,-40)), (-80,0,-48),
     ((-64.5349,0,-42.1610),(-63.4509,.5983,-40.9642))),
    ("crown9-south", "crown9", (9,2,(-66.5,0,-40),(-67,0,-43)),
     (10,4,(-61.5,3,-56),(-62,0,-40)), (-80,0,-48),
     ((-65.5136,2.4811,-45.0785),(-62.4130,3.8164,-42.0307))),
    ("crown9-north", "crown9", (9,2,(-66.5,0,-40),(-67,0,-50)),
     (10,4,(-61.5,3,-56),(-58,0,-48)), (-80,0,-48),
     ((-65.5136,2.4811,-51.0785),(-62.4130,3.8164,-48.0307))),
):
    for mode in ("local","resident","legacy"):
        room,point,entry,placed=local if mode=="local" else adjacent
        prior=CASES[base+"-"+mode]
        c=static_case("FieldLight"+str(room),0,room,point,
                      **{k:prior[k] for k in ("kind","target","model","mesh","material","count","rule","legacy")},
                      entry_position=entry, position_warp=placed,
                      target_position=origin, cluster_bounds=cluster,
                      target_mesh_count={"FieldLight16":34,"FieldLight23":12,"FieldLight9":15}[prior["target"]])
        c["resident"]=mode!="local"
        xyz=" ".join(map(str,placed))
        c["route"]=f"at {BOOT};scene 0 {room} {point} 0;at 3540;log;at 3600;warp {xyz};at 3710;log;at 4196;log;actors;at {END};quit"
        CASES[name+"-"+mode]=c

# Keep historical cases immutable. New cells require positive native follow
# camera evidence at the settled pose and at the exact draw probe. FL23 p10
# entered the Rupee Rush conversation; p1 is the verified alternate entry.
# The south local pose settled at -43.4 in the old run, so request that pose
# explicitly rather than weakening the settled-position tolerance.
for base in ("seam16-close","crown9-south","crown9-north"):
    for mode in ("local","resident","legacy"):
        c=dict(CASES[base+"-"+mode],camera_proof=True)
        if base=="seam16-close" and mode!="local":
            c.update(point=1,entry_position=(-98,0,61.5))
        if base=="crown9-south" and mode=="local":
            c["position_warp"]=(-67,0,-43.4)
        xyz=" ".join(map(str,c["position_warp"]))
        c["route"]=(f"at {BOOT};scene 0 {c['room']} {c['point']} 0;at 3540;log;"
                    f"at 3600;warp {xyz};at 3710;log;at 4196;log;at 4198;log;actors;at {END};quit")
        CASES[base+"-clear-"+mode]=c

# Native mono has no optical packet: these are authored column controls,
# not tests of the optical recovery policy. Do not substitute synthetic eyes.
for name,scene,course,room,point,model,mesh,material in (
    ("indoor12-p0","IndoorLight12",2,12,0,"dgn_CastleIndoor00",7,3),
    ("indoor12-p1","IndoorLight12",2,12,1,"dgn_CastleIndoor00",7,3),
    ("indoor12-p2","IndoorLight12",2,12,2,"dgn_CastleIndoor00",7,3),
    ("dungeoncastle1-p0","DungeonCastle1",12,1,0,"dgn_Castle1F00",5,2),
):
    CASES[name]=static_case(scene,course,room,point,kind="indoor",
                            model=model,mesh=mesh,material=material)

BLOCKED = ("indoor-optical", "indoor-actor-optical", "targeted-camera")
SELECTOR = "DVR_SWEEP_DESKTOP_COMPAT"
ALLOWED = {SELECTOR, SELECTOR+"_GUEST", SELECTOR+"_RECEIPT",
           "DVR_SWEEP_ACCEPTANCE", "DVR_SWEEP_ISOLATED_DRIVER"}


def selection(env):
    name=env.get(SELECTOR,"")
    if name in BLOCKED:
        raise ValueError("Native authored mono lacks the required desktop visibility/target-camera packet")
    if name not in CASES or env.get("DVR_SWEEP_ACCEPTANCE")!="1":
        raise ValueError("Desktop compatibility requires one named isolated acceptance cell")
    if any(k.startswith("DVR_SWEEP_") and k not in ALLOWED and v
           for k,v in env.items()):
        raise ValueError("Desktop visual fixture cannot mix with timing, camera, crossing or other sweep overrides")
    guest,receipt=env.get(SELECTOR+"_GUEST",""),env.get(SELECTOR+"_RECEIPT","")
    if not re.fullmatch(r"[0-9a-f]{64}",guest) or not re.fullmatch(r"[0-9]{1,24}",receipt):
        raise ValueError("Desktop compatibility requires exact approved sealed guest SHA256 and receipt")
    return name,CASES[name],guest,receipt


def render_environment(case, inherited, profile, scratch):
    env={k:v for k,v in inherited.items() if not k.startswith(("ALBW_","DVR_"))}
    full=str(int(case["resident"]))
    env.update(ALBW_DATA_DIR=str(profile), ALBW_NO_UPDATE_CHECK="1", ALBW_AUDIO="0",
               ALBW_INTERP="0", ALBW_SPEED="0:3300", ALBW_RENDER_SCALE="1",
               ALBW_PRESS="1800:A,2200:A,2700:A", ALBW_ROUTE=case["route"],
               ALBW_DVR_NEIGHBOUR=full, ALBW_NEIGHBOURS=full, ALBW_DVR_FULL_COURSE=full,
               ALBW_DVR_PERIODIC_DETAIL="1", ALBW_PERF="2", ALBW_PERF_INTERVAL="2",
               ALBW_DVR_TREE_SOURCE_ONLY_LEGACY=str(int(case.get("rule")=="SOURCE_ONLY" and case.get("legacy",False))),
               ALBW_DVR_TREE_CROWN_LEGACY=str(int(case.get("rule")=="CROWN" and case.get("legacy",False))),
               ALBW_DVR_INDOOR_WORLD_VIEW="0", ALBW_DVR_ACTOR_VIEW="0" if case["kind"]=="indoor" else "1",
               ALBW_DVR_SWEEP_DRAW_AT=",".join(map(str,case["probes"])),
               ALBW_SHOT=",".join(str(f+1) for f in case["probes"]), ALBW_SHOT_DIR=str(scratch))
    if case["kind"]=="sign":env["ALBW_DVR_SIGN_BIND_TRACE"]="1"
    # These existing frame-entry / post-submit receipts are emitted only
    # by full-course mode. No stereo capture or replacement camera is used.
    if case["kind"]=="player" and case["resident"]:
        env["ALBW_DVR_VISUAL_FRAMES"]="4199:4199"
    if case.get("camera_proof"):
        env["ALBW_DVR_COMPAT_CAMERA_TRACE"]="1"
        if case["resident"]:env["ALBW_DVR_VISUAL_FRAMES"]="4199:4199"
    for hint in ("SDL_JOYSTICK_HIDAPI","SDL_JOYSTICK_RAWINPUT","SDL_JOYSTICK_DIRECTINPUT",
                 "SDL_JOYSTICK_GAMEINPUT","SDL_JOYSTICK_WGI","SDL_XINPUT_ENABLED",
                 "SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS"):
        env[hint]="0"
    if inherited.get("DVR_SWEEP_ISOLATED_DRIVER"):
        env["SDL_VIDEO_DRIVER"]=inherited["DVR_SWEEP_ISOLATED_DRIVER"]
    return env


def rows(log, tag):
    return [dict(re.findall(r"(\w+)=([^\s]+)",line)) for line in log.splitlines()
            if line.startswith(tag+": ")]


def number(row,key,base=10):
    try:return int(row.get(key,""),base)
    except (ValueError,TypeError):return -1


def address(row,key):
    return number(row,key,16)


def at(row,frame):
    return number(row,"f")==frame


def position_close(actual, expected, tolerance=.12):
    return (actual is not None and len(actual)==len(expected)==3 and
            all(math.isfinite(x) and abs(x-y)<=tolerance for x,y in zip(actual,expected)))


def draw_position(row):
    try:
        return tuple(map(float,row["pos"].split(",")))
    except (KeyError,ValueError):return None


def house_pos(row):
    return position_close(draw_position(row),HOUSE)


def texture_payload(t):
    prefix="unit_" if number(t,"unit_ops")>0 else ""
    if (number(t,"unit_ops")<0 or number(t,prefix+"ops")<=0 or
            number(t,prefix+"payload") not in (1,2) or address(t,prefix+"blob")<=0):
        return None
    return tuple(address(t,prefix+k) for k in ("addr","size","fmt"))


def texture_ok(t):
    # The producer reports the executed cache/marker payload, not a fresh
    # decode of arbitrary guest words. Later per-unit CALLs take precedence.
    if (t.get("wanted")!="Signboard" or number(t,"unit")!=0 or
            number(t,"mesh")!=0 or number(t,"material")!=0 or
            min(address(t,k) for k in ("res","tex","canonical"))<=0):
        return False
    payload=texture_payload(t)
    # Verified original BCH unit0: 64x128, format13, 3 mip levels.
    # Rental uses the same dimensions/format but four levels. The native
    # binder supplies max level from the texture's mip count minus one.
    # This checks the effective command, not the texel bytes or raster.
    return bool(payload and payload[0]>0 and payload[1]==0x00800040 and
                payload[2]>=0 and (payload[2]&0xF0F)==0x20D and ((payload[2]>>12)&0xF)<=2)


def recognize(case, log, exit_code):
    errors=[]
    def require(ok,tag):
        if not ok:errors.append(tag)
    requested=re.findall(r"(?m)^route: scene: course (\d+) \([^)]*\) scene (\d+) point (\d+) transition (\d+): (\w+)$",log)
    require(requested==[(str(case["course"]),str(case["room"]),str(case["point"]),"0","requested")],"initial_warp")
    route=[tuple(map(int,m)) for m in re.findall(r"(?m)^route: f=(\d+) course (-?\d+) scene (-?\d+) \(file (\d+)\)$",log)]
    pos_rows=re.findall(r"(?m)^route: f=(\d+) pos (-?[\d.]+) (-?[\d.]+) (-?[\d.]+)$",log)
    positions={}
    for f,x,y,z in pos_rows:
        try:p=tuple(map(float,(x,y,z)))
        except ValueError:continue
        require(int(f) not in positions,"duplicate_position_receipt")
        positions[int(f)]=p
    observed=[]
    for f,c,s,r in route:
        require(c==case["course"] and r==s+1 and f in positions and
                all(math.isfinite(x) for x in positions.get(f,())),"route_scene_position")
        if not observed or observed[-1]!=s:observed.append(s)
    # The route executes before the next presentation; 'at N' logs N+1.
    final_log=4199 if case.get("camera_proof") else 4197
    require(tuple(observed)==case["areas"] and bool(route) and route[0][0]==3541 and route[-1][0]==final_log,"route_progression")
    if "position_warp" in case:
        # Exact original entry first, then settled position at both later
        # checkpoints. An unsuccessful/debug-no-player warp cannot pass.
        settled=(3711,4197,4199) if case.get("camera_proof") else (3711,4197)
        require(tuple(f for f,_,_,_ in route)==(3541,*settled),"localized_checkpoints")
        require(position_close(positions.get(3541),case["entry_position"],.75),"authored_entry_position")
        require(all(position_close(positions.get(f),case["position_warp"],.25)
                    for f in settled),"localized_settled_position")
    elif "entry_position" in case:
        # Settled, stationary entries: permit a small ground/contact
        # adjustment, not a different corridor or another gameplay route.
        require(all(position_close(positions.get(f),case["entry_position"],.75)
                    for f in (3541,4197)), "authored_entry_position")
    require(all(a[0]<b[0] for a,b in zip(route,route[1:])),"route_order")
    edges=[(int(f),int(c),int(s),int(nc),int(ns)) for c,s,nc,ns,f in re.findall(
        r"(?m)^perf: area (-?\d+):(-?\d+)->(-?\d+):(-?\d+) f=(\d+)$",log)
        if route and route[0][0]<=int(f)<END]
    expect=[(case["course"],a,case["course"],b) for a,b in zip(case["areas"],case["areas"][1:])]
    require([e[1:] for e in edges]==expect and all(a[0]<b[0] for a,b in zip(edges,edges[1:])),"native_edges")
    def area_at(frame):
        area=route[0][2] if route else -1
        for edge in edges:
            if edge[0]<=frame:area=edge[4]
        return area
    require(all(area_at(f)==s for f,c,s,r in route),"edge_checkpoint_mismatch")
    require(exit_code==0 and re.findall(r"(?m)^route: quit at f=(\d+)$",log)==[str(END+1)],"clean_exit")
    require(not re.search(r"(?im)^.*(?:SIGSEGV|access violation|fatal error|route: (?:FAILED|blocked))",log),"runtime_or_steering_error")
    warps=re.findall(r"(?m)^route: warp to.*$",log)
    expected_warps=["route: warp to "+" ".join(f"{x:.2f}" for x in case["position_warp"])] if "position_warp" in case else []
    require(warps==expected_warps,"position_warp_control")
    require(not re.search(r"(?m)^(?:DVR_NATIVE_STEREO:|DVR_SWEEP_CAMERA:|DVR_TIMING:|DVR_SWEEP_TARGET:)",log),"unexpected_stereo_or_vr_camera")
    require(not any(tag in log for tag in ("DVR_ROOMVIS_ADMISSION:","DVR_ROOMVIS_SPHERE_ADMISSION:","DVR_ROOMVIS_READ_REJECT:")),"roomvis_reject")
    cameras=rows(log,"DVR_COMPAT_CAMERA") if case.get("camera_proof") else []
    pair_checks=rows(log,"DVR_WORLD_PAIR_CHECK") if case.get("camera_proof") and case["resident"] else []
    if case.get("camera_proof"):
        require(tuple(number(r,"f") for r in cameras)==(3541,3711,4197,4199),"camera_checkpoints")
        for f in (3711,4197,4199):
            samples=[r for r in cameras if at(r,f)]
            require(len(samples)==1 and all(number(r,"valid")==1 and address(r,"controller")>0 and
                    number(r,"follow")>=0 and number(r,"follow")==number(r,"active") and
                    0<=number(r,"action")<178 and number(r,"action")!=0x91 and
                    number(r,"on_follow")==1 and number(r,"blending")==0 and number(r,"text_recent")==0
                    for r in samples),f"clear_follow_camera_{f}")
    residency=rows(log,"DVR_WORLD_RESIDENCY")
    require(any(number(r,"resident")>0 and number(r,"wanted")>0 and number(r,"course")==case["course"] and
                BOOT<=number(r,"f")<=case["probes"][-1] and number(r,"scene") in case["areas"] for r in residency)
            if case["resident"] else not residency,"residency_control")
    draws=rows(log,"DVR_SWEEP_DRAW")
    textures=rows(log,"DVR_SIGN_TEX_DRAW")
    signs=rows(log,"DVR_SIGN_SCENERY")
    coverage=rows(log,"DVR_WORLD_COVERAGE")
    restores=rows(log,"DVR_TREE_"+case.get("rule","SOURCE_ONLY")+"_RESTORE")
    player_frames=rows(log,"DVR_WORLD_VISUAL_PLAYER_FRAME") if case["kind"]=="player" else []
    player_slots=rows(log,"DVR_WORLD_VISUAL_PLAYER_SLOT") if case["kind"]=="player" else []
    player_submits=rows(log,"DVR_WORLD_VISUAL_PLAYER") if case["kind"]=="player" else []
    player_queues=rows(log,"DVR_WORLD_VISUAL_QUEUE") if case["kind"]=="player" else []
    selected=[]
    for frame,phase in zip(case["probes"],case["phases"]):
        require(area_at(frame)==phase,f"phase_{frame}")
        ds=[d for d in draws if at(d,frame)]
        require(bool(ds),f"draw_probe_{frame}")
        if case["kind"]=="sign":
            for half in HALVES:
                hits=[d for d in ds if d.get("model")==half and house_pos(d)]
                ids={address(d,"instance") for d in hits}
                required=phase==26 or case["resident"]
                require((len(ids)==1 if required else len(ids)<=1) and
                        all(i>0 for i in ids) and
                        all(number(d,"mesh")==0 and number(d,"material")==0 for d in hits),f"sign_draw_{half}_{frame}")
                for ident in ids:
                    ts=[t for t in textures if at(t,frame) and t.get("model")==half and address(t,"instance")==ident]
                    require(bool(ts) and all(texture_ok(t) for t in ts) and
                            len({texture_payload(t) for t in ts})==1,f"sign_texture_{half}_{frame}")
                    if case["resident"]:
                        valid=[s for s in signs if at(s,frame) and house_pos(s) and
                               s.get("model")==half and number(s,"course")==0 and number(s,"scene")==26 and
                               number(s,"unq")==54 and number(s,"profile")==277 and number(s,"enabled")==1 and
                               number(s,"allowed")==1 and number(s,"current_scene")==phase and number(s,"added")>0]
                        event,key,native=("observe","source",1) if phase==26 else ("resident","copy",0)
                        require(any(s.get("event")==event and address(s,key)==ident and number(s,"native_submitted")==native
                                    for s in valid),f"sign_owner_{half}_{frame}")
                        require(not any(s.get("event")!=event for s in valid),f"sign_dual_owner_{half}_{frame}")
                    selected.extend(ts)
            require(not any(at(s,frame) and house_pos(s) and number(s,"profile")!=277 and number(s,"added")>0
                            for s in signs),f"wrong_sign_profile_{frame}")
        elif case["kind"]=="player":
            # Original ActorCommon c2692a4c Link_model mesh0/material4 is
            # 'main', not the separate flattened/sl wall representation.
            body=[d for d in ds if d.get("model")=="Link_model" and
                  number(d,"mesh")==0 and number(d,"material")==4]
            ids={address(d,"instance") for d in body}
            require(len(ids)==1 and min(ids,default=0)>0,f"player_body_{frame}")
            terminal=positions.get(4197)
            require(bool(body) and terminal is not None and
                    all(position_close(draw_position(d),terminal,.25) for d in body),
                    f"player_body_position_{frame}")
            if case["resident"]:
                # A native render registration, owner/handle and actual
                # queued primitives at the selected frame, not merely the
                # existence of a named actor in an actor-list dump.
                for ident in ids:
                    owners=[r for r in player_frames if at(r,frame) and
                            number(r,"data_valid")==number(r,"actor_valid")==number(r,"controller_valid")==1 and
                            min(address(r,k) for k in ("data","actor","handle","controller"))>0 and
                            ident in (address(r,"primary"),address(r,"secondary"))]
                    def owned_slot(r,o):
                        slot=number(r,"slot")
                        return (slot in (0,1) and
                            address(o,("primary","secondary")[slot])==ident and
                            address(r,"model")==address(r,"node_model")==ident and
                            address(r,"pair1")==address(o,"handle") and
                            min(address(r,k) for k in ("owner","pair0","node"))>0 and
                            all(number(r,k)==1 for k in ("model_valid","owner_valid","handle_match","node_valid","registered","enabled")) and
                            number(r,"dead")==0)
                    def submitted(r,o,slot):
                        return (at(r,frame) and address(r,"model")==ident and
                            r.get("name")=="Link_model" and
                            all(address(r,k)==address(o,k) for k in ("actor","handle","data")) and
                            all(address(r,k)==address(slot,k) for k in ("owner","pair0","pair1")) and
                            number(r,"native_ok")==1 and number(r,"optical_rejected")==0 and
                            address(r,"optical_passes")>0 and number(r,"added")>0 and
                            number(r,"resident")==-1 and number(r,"pass")==0)
                    valid=[r for o in owners for slot in player_slots if at(slot,frame) and owned_slot(slot,o)
                           for r in player_submits if submitted(r,o,slot)]
                    require(bool(valid),f"player_live_owner_{frame}")
                    require(any(at(q,frame) and address(q,"model")==ident and number(q,"pass")==0 and
                                q.get("name")=="Link_model" and number(q,"unknown")==0 and
                                number(q,"duplicate")==0 and number(q,"saturated")==0 and
                                number(q,"after")-number(q,"before") in {number(r,"added") for r in valid}
                                for q in player_queues),f"player_queued_body_{frame}")
            selected.extend(body)
        else:
            hits=[d for d in ds if d.get("model")==case["model"] and
                  number(d,"mesh")==case["mesh"] and number(d,"material")==case["material"]]
            ids={address(d,"instance") for d in hits}
            require(len(ids)==1 and all(i>0 for i in ids),f"target_mesh_{frame}")
            if "target_position" in case:
                require(bool(hits) and all(position_close(draw_position(d),case["target_position"],.05) for d in hits),
                        f"target_authored_position_{frame}")
            if case["resident"]:
                owners=[r for r in coverage if at(r,frame) and r.get("area")==case["target"] and
                        number(r,"complete")==1 and number(r,"added")>0 and number(r,"added")==number(r,"expected")]
                require(len(ids)==1 and {address(r,"owner") for r in owners}==ids,f"resident_owner_{frame}")
                if "position_warp" in case:
                    require(bool(owners) and all(number(r,"pair_proof")==1 and number(r,"expected")==case["target_mesh_count"] and
                            number(r,"slots")==2*case["target_mesh_count"] for r in owners),
                            f"paired_coverage_{frame}")
                if case.get("camera_proof"):
                    checks=[r for r in pair_checks if at(r,frame) and r.get("name")==case["model"] and
                            address(r,"model") in ids and number(r,"pass")==1]
                    require(len(checks)==1 and all(r.get("reason")=="complete" and number(r,"descriptor")==-1 and
                            number(r,"added")==number(r,"primary")==number(r,"secondary")==case["target_mesh_count"]
                            for r in checks),f"pair_check_{frame}")
                require(not any(d.get("model")==case["model"]+"_low" for d in ds),f"duplicate_low_{frame}")
            selected.extend(hits)
    if case["kind"]=="sign" and case["resident"]:
        admitted=[r for r in rows(log,"DVR_SIGN_RESOURCE") if number(r,"profile")==277]
        require(bool(admitted) and all(number(r,"bound")==1 and number(r,"bytes")==22564 and
                    address(r,"owned")>0 and address(r,"holder")>0 for r in admitted),"sign_owned_dictionary")
    if case["kind"]=="foliage" and case["resident"]:
        matched=[r for r in restores if r.get("area")==case["target"]]
        require(not matched if case["legacy"] else bool(matched) and
                all(r.get("model")==case["model"] and number(r,"mesh")==case["mesh"] and
                    number(r,"restored")==number(r,"expected")==case["count"] for r in matched),"restore_control")
        if "position_warp" in case:
            assets=[r for r in rows(log,"DVR_WORLD_ASSET") if r.get("area")==case["target"]]
            policy=1025+(16 if case["rule"]=="SOURCE_ONLY" else 32)*int(case["legacy"])
            require(bool(assets) and assets[0].get("source")=="rom" and
                    all(r.get("source") in ("rom","resident") and number(r,"policy")==policy for r in assets),"target_asset_policy")
            if case["target"]=="FieldLight9":
                other,expected=("CROWN",224) if case["rule"]=="SOURCE_ONLY" else ("SOURCE_ONLY",48)
                other_rows=[r for r in rows(log,"DVR_TREE_"+other+"_RESTORE") if r.get("area")==case["target"]]
                require(bool(other_rows) and all(r.get("model")==case["model"] and number(r,"mesh")==case["mesh"] and
                        number(r,"restored")==number(r,"expected")==expected for r in other_rows),"other_restore_unchanged")
    # Full raw receipts are separately archived. The structured result only
    # duplicates the rows relevant to this selected cell and frame set.
    result=dict(failures=sorted(set(errors)), route=route, positions=positions,
                native_edges=edges, selected_draw_or_texture=selected, residency=residency,
                sign_receipts=[s for s in signs if case["kind"]=="sign" and house_pos(s) and number(s,"f") in case["probes"]],
                coverage=[r for r in coverage if r.get("area")==case.get("target") and number(r,"f") in case["probes"]],
                restore_receipts=[r for r in restores if r.get("area")==case.get("target")],
                player_receipts=dict(frames=player_frames,slots=player_slots,submits=player_submits,
                                     queues=[r for r in player_queues if r.get("name")=="Link_model"]),
                scope="authored mono producer evidence; optical recovery and actual sign/seam/player pixels not certified")
    if case.get("camera_proof"):
        result["camera_receipts"]=cameras
        result["pair_check_receipts"]=[r for r in pair_checks if r.get("name")==case.get("model") and number(r,"f") in case["probes"]]
    return result


def capture_archive(case, scratch, evidence, log, sweep):
    failures=[]; images={}
    for frame in case["probes"]:
        for screen in ("top","bottom"):
            name=f"shot_{frame+1}_{screen}.ppm"
            src=scratch/name
            if not src.is_file():
                failures.append("missing_"+name);continue
            if src.stat().st_size>512*1024:
                failures.append("oversize_"+name);continue
            # Keep original bytes as well as the human-readable PNG.
            shutil.copy2(src,evidence/name)
            try:
                w,h,d,raw=sweep.read_image(src)
                # The pinned desktop fixture uses 427x240 top (actual
                # d765e325 desktop-native capture), not the 3DS 400x240.
                if d!=3 or (w,h)!=(427 if screen=="top" else 320,240):
                    failures.append("unexpected_dimensions_"+name)
                im=sweep.image_metrics(raw,d,w,h)
                if im["unique_rgb"]<8 and screen=="top":failures.append("blank_"+name)
                if not any(line.startswith("plat: wrote ") and line.replace("\\","/").endswith("/"+name)
                           for line in log.splitlines()):
                    failures.append("unreceipted_"+name)
                dst=evidence/(src.stem+".png");sweep.png(dst,w,h,d,raw)
                im["raw_file_sha256"]=sweep.digest(evidence/name)
                im["png_sha256"]=sweep.digest(dst);images[name]=im
            except (OSError,ValueError,AssertionError,KeyError):
                failures.append("invalid_"+name)
    return images,failures


def archive_logs(scratch, profile, private, evidence):
    # All paths are unique to this run. Account for rotation and keep exact
    # source bytes; never join different log streams into invented lineage.
    streams=[];total=0
    for label,path in (("scratch",scratch/"albw.log"),("profile",profile/"albw.log"),
                       ("package",private/"albw.log"),("launch",scratch/"launch.log")):
        paths=[p for p in (path.with_name(path.name+".1"),path) if p.is_file()]
        total+=sum(p.stat().st_size for p in paths)
        if paths:streams.append((label,paths))
    if total>RAW_LOG_CAP:return "oversize","",["raw_log_budget_exceeded"]
    candidates=[]
    for label,paths in streams:
        parts=[]
        for p in paths:
            shutil.copy2(p,evidence/(label+"-"+p.name))
            parts.append(p.read_text(errors="replace"))
        candidates.append((label,"\n".join(parts)))
    candidates.sort(key=lambda pair:("route: quit at f=" in pair[1],pair[1].count("route: f="),len(pair[1])),reverse=True)
    label,log=candidates[0] if candidates else ("missing","")
    # A second complete but contradictory route must not be ignored.
    def lineage(text):
        return [l for l in text.splitlines() if l.startswith(("route: scene:","route: warp to","route: f=","route: quit at f=","perf: area "))]
    errors=["conflicting_complete_logs"] if any("route: quit at f=" in s and lineage(s)!=lineage(log)
                   for _,s in candidates[1:]) else []
    (evidence/"trace.txt").write_text(log,encoding="utf-8")
    return label,log,errors


def run(sweep, argv=None):
    """Only called by the explicit selector, before the old runner dispatch."""
    try:name,case,guest,receipt=selection(os.environ)
    except ValueError as e:raise SystemExit(str(e))
    # The existing isolated worker supplies these exact historical defaults.
    # They are not alternate selectors for this case.
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scenes",nargs="+",default=["FieldLight26"])
    parser.add_argument("--modes",nargs="+",default=["neighbours"])
    parser.add_argument("--limit",type=int,default=1)
    source=sweep.ROOT/"native-resident-acceptance-data"
    parser.add_argument("--fixture-source",type=Path,default=source)
    args=parser.parse_args(argv)
    if (args.scenes,args.modes,args.limit)!=(["FieldLight26"],["neighbours"],1) or args.fixture_source.resolve()!=source.resolve():
        raise SystemExit("Desktop compatibility pins its named cell and disposable fixture source")
    stage=sweep.STAGE
    provenance=stage/"build-provenance.json"
    seal=json.loads(provenance.read_text(encoding="utf-8"))
    package=sweep.stage_package()
    seal_hash=sweep.digest(provenance)
    sealed_package=seal.get("package")
    # The existing game-only manifest contains four files; canonical provenance
    # also seals the three XR host companions. Verify all seven without launching
    # or copying the XR host into this mono fixture.
    companions={"diorama_native_game.exe","dvr_gl_ring.dll","openxr_loader.dll"}
    def verify_sealed_package():
        return (isinstance(sealed_package,dict) and set(sealed_package)==set(package)|companions
                and all(sealed_package.get(n)==h for n,h in package.items())
                and all(sweep.digest(stage/n)==h for n,h in sealed_package.items()))
    if seal.get("receipt")!=receipt or seal.get("state")!="compiled" or not verify_sealed_package() or package["albw"]!=guest:
        raise SystemExit("Desktop compatibility sealed identity differs")
    markers=[b"DVR_SWEEP_DRAW:"]
    if case["kind"]=="sign":markers.extend((b"DVR_SIGN_TEX_DRAW",b"DVR_SIGN_RESOURCE:"))
    if case["kind"]=="foliage":markers.append(("DVR_TREE_"+case["rule"]+"_RESTORE:").encode())
    if case["kind"]=="player" and case["resident"]:
        markers.extend((b"DVR_WORLD_VISUAL_PLAYER_FRAME:",b"DVR_WORLD_VISUAL_PLAYER_SLOT:",
                        b"DVR_WORLD_VISUAL_PLAYER:",b"DVR_WORLD_VISUAL_QUEUE:"))
    if case["resident"]:markers.append(b"DVR_WORLD_COVERAGE:")
    if case["resident"] and "position_warp" in case:markers.append(b"pair_proof=")
    if case.get("camera_proof"):
        markers.append(b"DVR_COMPAT_CAMERA:")
        if case["resident"]:markers.append(b"DVR_WORLD_PAIR_CHECK:")
    binary=(stage/"albw").read_bytes()
    if not all(m in binary for m in markers):raise SystemExit("Required compiled desktop fixture probes are absent")
    del binary
    inventory=sweep.catalog(sweep.ROM)
    matches=[s for s in inventory["scenes"] if s["scene"]==case["scene"] and s["debug_warpable"] and
             s["course_id"]==case["course"] and s["room"]==case["room"]]
    if len(matches)!=1 or not any(e["point"]==case["point"] and not any(e["flags"]) for e in matches[0]["entries"]):
        raise SystemExit("Original unconditional entry not verified")
    work=sweep.ROOT/"native-dev-builds/desktop-compat-evidence"
    work.mkdir(parents=True,exist_ok=True)
    if CASE_ARCHIVE_RESERVE+sum(p.stat().st_size for p in work.rglob("*") if p.is_file())>sweep.EVIDENCE_CAP:
        raise SystemExit("Desktop compatibility evidence budget reached; archive explicitly")
    evidence=work/(name+"-"+receipt+"-"+guest[:12])
    evidence.mkdir() # Never overwrite existing cell evidence.
    shutil.copy2(provenance,evidence/"build-provenance.json")
    if sweep.digest(evidence/"build-provenance.json")!=seal_hash:
        raise RuntimeError("Sealed provenance changed during archive copy")
    def fixture_hash(root):
        save=root/"share/albw-port/save"
        return dict(layout=sweep.digest(root/"config/albw-port/layout.cfg"),
                    saves={p.relative_to(save).as_posix():sweep.digest(p) for p in sorted(save.rglob("*")) if p.is_file()})
    before=fixture_hash(source)
    with tempfile.TemporaryDirectory(prefix="desktop-compat-",dir=work) as tmp:
        scratch=Path(tmp); private=scratch/"package";private.mkdir()
        for n,h in package.items():
            shutil.copy2(stage/n,private/n)
            if sweep.digest(private/n)!=h:raise RuntimeError("Private package copy differs")
        profile=sweep.fixture(scratch,source)
        if fixture_hash(profile)!=before or fixture_hash(source)!=before:
            raise RuntimeError("Disposable fixture changed during snapshot")
        env=render_environment(case,os.environ,profile,scratch)
        with (scratch/"launch.log").open("wb") as out:
            proc=subprocess.Popen([str(private/"ALBW.exe"),"--system-gl","--rom",str(sweep.ROM)],
                cwd=scratch,env=env,stdout=out,stderr=subprocess.STDOUT,
                creationflags=getattr(subprocess,"BELOW_NORMAL_PRIORITY_CLASS",0))
            try:rc=proc.wait(timeout=140)
            except subprocess.TimeoutExpired:
                subprocess.run(["taskkill","/PID",str(proc.pid),"/T","/F"],stdout=out,stderr=subprocess.STDOUT,check=False)
                rc=124;proc.wait(timeout=10)
        label,log,log_errors=archive_logs(scratch,profile,private,evidence)
        result=recognize(case,log,rc)
        images,errors=capture_archive(case,scratch,evidence,log,sweep)
        result["failures"].extend(log_errors+errors)
        try:unchanged=sweep.stage_package()==package and sweep.digest(provenance)==seal_hash and verify_sealed_package() and all(sweep.digest(private/n)==h for n,h in package.items())
        except (OSError,ValueError,AssertionError):unchanged=False
        if not unchanged:
            result["failures"].append("sealed_package_changed")
        if fixture_hash(source)!=before:result["failures"].append("fixture_source_changed")
    result.update(cell=name,case=case,receipt=receipt,build=package,provenance_sha256=seal_hash,
                  git=seal.get("git"),fixture=before,entry=matches[0]["entries"],selected_log=label,
                  presentation="authored native mono screen targets",timing_equivalent=False,
                  options={k:v for k,v in env.items() if k.startswith("ALBW_") and k not in ("ALBW_DATA_DIR","ALBW_SHOT_DIR")},
                  images=images,visual_review="pending manual review",status="fail" if result["failures"] else "producer_pass_visual_pending")
    result["archive_sha256"]={p.name:sweep.digest(p) for p in evidence.iterdir() if p.is_file()}
    sweep.atomic_json(evidence/"result.json",result)
    print(name,result["status"],evidence,result["failures"],flush=True)
    return int(bool(result["failures"]))
