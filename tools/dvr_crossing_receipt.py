"""Fixed walking regressions for the two owner-reported native area routes.

The only debug warp is the initial fixture placement. Subsequent transitions
are real circle-pad steering through authored exit volumes. Stage file numbers
are one-based; receipts use the native zero-based scene index.
"""
import re

CASES = {
    "crash-north": dict(scene="FieldLight27", view="authored", initial_room=33, initial_point=5,
        areas=(32,26,32,26),
        route="at 3300;scene 0 33 5 0;at 3540;log;at 3560;goto 14.5 60.5 0.5;wait 90;log;goto 14.5 68 0.5;wait 90;log;goto 14.5 60.5 0.5;wait 90;log;at 4196;log;actors;at 4260;quit"),
    "sanctuary-return": dict(scene="FieldLight11", view="authored", initial_room=10, initial_point=3,
        areas=(9,16,9,10), capture=4800, visual_window=(3570,3625),
        # Exact first two edges confirmed on a76fff3b. On return, turn
        # before the blocked (-52,-38) target and the sign at (-49,-36.75);
        # approach the authored east-exit road from the south. The accepted
        # 1083e264 run reached (-35.801,-45.395) and (-29.792,-43.754)
        # but blocked on the previous two targets beyond those positions.
        # Aim at the measured reachable points; retain the strict no-block
        # and all-native-edges gate. This revised path is still a candidate.
        route="at 3300;scene 0 10 3 0;at 3540;log;at 3560;goto -52 -27 0.5;wait 90;log;goto -52 -34.5 0.8;wait 90;log;goto -43 -34.5 0.8;goto -39 -41 0.8;goto -35.8 -45.4 0.8;goto -29.8 -43.7 0.8;wait 90;log;at 4796;log;actors;at 4860;quit"),
    "sanctuary-stall": dict(scene="FieldLight17", view="authored", initial_room=10, initial_point=3,
        areas=(9,16), capture=5700, profile=True,
        route="at 3300;scene 0 10 3 0;at 3540;log;at 3560;goto -52 -27 0.5;wait 90;log;at 5696;log;actors;at 5760;quit"),
    # Authored FieldLight26 UNQ5 -> FieldLight18 point2, FieldLight18
    # UNQ7 -> FieldLight26 point1, then UNQ227 -> FieldLight21 point5.
    # Coordinates are world x/z, not the stage-local translations.
    "castle-transition": dict(scene="FieldLight21", view="authored", initial_room=26, initial_point=1,
        areas=(25,17,25,17,20), capture=4800, profile=True, profile_edges=True,
        route="at 3300;scene 0 26 1 0;at 3540;log;at 3560;goto -22 29.5 0.5;wait 90;log;goto -23.5 34.5 0.5;wait 90;log;goto -22 29.5 0.5;wait 90;log;goto -29.5 26 0.5;goto -34.5 25.5 0.5;wait 90;log;at 4796;log;actors;at 4860;quit"),
}


def capacity_receipt(log, required=512):
    """Require real paired initialization, not merely absence of rejects."""
    rows=re.findall(r"(?m)^DVR_ROOMVIS_CAPACITY:.*$",log)
    matches=[re.fullmatch(r"DVR_ROOMVIS_CAPACITY: manager=([0-9a-fA-F]{8}) paired=(\d+) bytes=(\d+)",l) for l in rows]
    valid=bool(rows) and all(m and int(m[1],16)!=0 and int(m[2])==required and int(m[3])==16+2*required*0x70 for m in matches)
    return {"required":required,"lines":rows,"failures":[] if valid else ["roomvis_paired_capacity_unconfirmed"]}


def recognize(log, name, stereo, exit_code):
    case=CASES[name]
    errors=[]
    requested=re.findall(r"(?m)^route: scene: course (\d+) \([^)]*\) scene (\d+) point (\d+) transition (\d+): (\w+)$",log)
    if requested!=[("0",str(case["initial_room"]),str(case["initial_point"]),"0","requested")]:
        errors.append("crossing_initial_warp_mismatch")
    rows=[(int(f),int(c),int(s),int(r)) for f,c,s,r in re.findall(
        r"(?m)^route: f=(\d+) course (-?\d+) scene (-?\d+) \(file (\d+)\)$",log)]
    actual=[]
    for f,c,s,r in rows:
        if c!=0 or r!=s+1:errors.append("crossing_wrong_course_or_scene")
        if not actual or actual[-1]!=s:actual.append(s)
    if tuple(actual)!=case["areas"]:errors.append("crossing_route_not_confirmed")
    if any(a[0]>=b[0] for a,b in zip(rows,rows[1:])):errors.append("crossing_nonmonotonic_receipts")
    # Route checkpoints alone could miss a brief unintended area change.
    # The existing perf hook records every actual native area transition.
    edges=[(int(f),int(c),int(s),int(nc),int(ns)) for c,s,nc,ns,f in re.findall(
        r"(?m)^perf: area (-?\d+):(-?\d+)->(-?\d+):(-?\d+) f=(\d+)$",log)
        if rows and rows[0][0]<=int(f)<=rows[-1][0]]
    expected_edges=[(0,a,0,b) for a,b in zip(case["areas"],case["areas"][1:])]
    if [e[1:] for e in edges]!=expected_edges:errors.append("crossing_native_edges_not_confirmed")
    if re.search(r"(?m)^route: (?:blocked|FAILED|warp to)",log):errors.append("crossing_steering_failed")
    if exit_code!=0 or not re.search(r"(?m)^route: quit at f=\d+$",log):errors.append("crossing_clean_exit_missing")
    if not stereo or stereo[0]!=stereo[1] or stereo[2]!=0 or stereo[0]<case.get("capture",4200):errors.append("crossing_stereo_incomplete")
    admission=re.findall(r"(?m)^DVR_ROOMVIS_ADMISSION:.*$",log)
    sphere=re.findall(r"(?m)^DVR_ROOMVIS_SPHERE_ADMISSION:.*$",log)
    rejects=re.findall(r"(?m)^DVR_ROOMVIS_READ_REJECT:.*$",log)
    if admission:errors.append("roomvis_admission_rejected")
    if sphere:errors.append("roomvis_sphere_admission_rejected")
    if rejects:errors.append("roomvis_read_rejected")
    return {"expected_areas":case["areas"],"observed_areas":actual,"route_receipts":rows,
            "native_edges":edges,"initial_warp":requested,"roomvis_admission":admission,
            "roomvis_sphere_admission":sphere,"roomvis_read_reject":rejects,"failures":sorted(set(errors))}
