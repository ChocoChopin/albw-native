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
        areas=(9,16,9,10),
        route="at 3300;scene 0 10 3 0;at 3540;log;at 3560;goto -52 -27 0.5;wait 90;log;goto -52 -38 0.5;wait 90;log;goto -36 -39 0.5;goto -28 -47 0.5;wait 90;log;at 4196;log;actors;at 4260;quit"),
    "sanctuary-stall": dict(scene="FieldLight17", view="authored", initial_room=10, initial_point=3,
        areas=(9,16), capture=5700, profile=True,
        route="at 3300;scene 0 10 3 0;at 3540;log;at 3560;goto -52 -27 0.5;wait 90;log;at 5696;log;actors;at 5760;quit"),
}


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
    return {"expected_areas":case["areas"],"observed_areas":actual,"route_receipts":rows,
            "native_edges":edges,"initial_warp":requested,"failures":sorted(set(errors))}
