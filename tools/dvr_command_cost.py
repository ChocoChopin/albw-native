"""Strict paired native desktop source-observer cost comparison.

Uses actual frame and sanitized pad/swap lineage, never inferred input-to-photon.
No thresholds are silently chosen as a performance acceptance decision.
"""
import argparse
import json
import math
from pathlib import Path
import statistics

FIELDS=("frame","busy","wait","render","blocked","exec","scanout","composite","frame_end",
        "shader","tex_decode","tex_upload","texpack_sync","texpack_drain","game","gfx_wait",
        "wait_sync","sleep","sched","swap0","romfs_main","swap","pace","core_wait","wait_other")

def require(ok,reason):
    if not ok:raise ValueError(reason)

def read_cell(path):
    result=json.loads((path/"result.json").read_text(encoding="utf-8"))
    b=result["benchmark"]
    require(result["status"]=="smoke_pass" and not result["failures"],"failed cell")
    require(b["configuration"]=="desktop-native","not a paced native desktop cell")
    lo,hi=b["frames"]
    require((lo,hi)==(3720,4440),"unexpected measurement interval")
    require(result["frame_trace"]["bad_rows"]==0,"bad frame rows")
    require(result["pad_timing"]["lineage_errors"]==0,"bad pad lineage")
    frames={};pads={};presents={}
    for src in (path/"dvr-guest-frames.tsv.1",path/"dvr-guest-frames.tsv"):
        if not src.exists():continue
        for line in src.read_text(encoding="ascii").splitlines():
            p=line.split("\t")
            if p[0]=="I":
                seq,prior,t,held,x,y=map(int,p[1:])
                require(seq not in pads,"duplicate pad sequence")
                pads[seq]=(prior,t,held,x,y)
            elif p[0]=="V":
                f,seq,prior,t,submit,ret=map(int,p[1:])
                if lo<=f<hi:
                    require(f not in presents,"duplicate presentation")
                    presents[f]=(seq,prior,t,submit,ret)
            elif p[0]=="F":
                f,t,area,prev,flags,period=map(int,p[1:7])
                if lo<=f<hi:
                    require(f not in frames and not flags&1,"invalid or duplicate frame")
                    values=list(map(float,p[7:7+len(FIELDS)]))
                    require(len(values)==len(FIELDS) and all(math.isfinite(x) and x>=0 for x in values),"invalid timing values")
                    frames[f]=(t,area,prev,period,dict(zip(FIELDS,values)))
    require(set(frames)==set(presents)==set(range(lo,hi)),"incomplete measured interval")
    rows={};last=0
    for f in range(lo,hi):
        seq,prior,t,submit,ret=presents[f]
        sample=pads.get(seq)
        stamp,area,prev,period,values=frames[f]
        require(sample and sample[:2]==(prior,t) and seq>last and 0<t<=submit<=ret and stamp==submit,"unmatched or repeated pad sample")
        last=seq
        rows[f]={"identity":(area,prev,period,sample[2:]),"values":{**values,
                 "pad_to_submit_ms":(submit-t)/1e6,"pad_to_swap_return_ms":(ret-t)/1e6}}
    return result,rows

def stats(values):
    v=sorted(values)
    return {"n":len(v),"mean":statistics.mean(v),"p50":statistics.median(v),
            "p95":v[math.ceil(.95*len(v))-1],"p99":v[math.ceil(.99*len(v))-1],"max":v[-1]}

def compare(off,on,bootstrap=False):
    a,x=read_cell(Path(off));b,y=read_cell(Path(on))
    require(a.get("command_cost",{}).get("mode")=="off" and b.get("command_cost",{}).get("mode")=="on","not explicit off/on cells")
    for key in ("build","save_fixture","actual","expected","scene","point","mode","view","render_options"):
        require(a[key]==b[key],"unmatched "+key)
    for key in ("layout_sha256","frames","repeat","configuration_env"):
        require(a["benchmark"][key]==b["benchmark"][key],"unmatched benchmark "+key)
    require(a["command_cost"]["input_env"]==b["command_cost"]["input_env"],"unmatched scripted input")
    require(all(x[f]["identity"]==y[f]["identity"] for f in x),"actual native area/input/period mismatch")
    off_cost,on_cost=a["command_cost"],b["command_cost"]
    require(not off_cost.get("live_inspect") and not on_cost.get("live_inspect"),"private inspection is not a matched cost control")
    require(not off_cost.get("bootstrap") and not off_cost.get("bootstrap_env"),"bootstrap leaked into off cell")
    require(bool(on_cost.get("bootstrap"))==bool(bootstrap),"explicit bootstrap mode mismatch")
    require(on_cost.get("bootstrap_env")==("1" if bootstrap else None),"bootstrap environment mismatch")
    if bootstrap:
        require(on_cost.get("bootstrap_start") and (on_cost.get("resource_end") or {}).get("bootstrap")==1,"startup resource receipt missing")
    require(not off_cost["failures"] and not on_cost["failures"],"invalid observer receipt")
    require(not off_cost["observer_receipts"] and on_cost["profiles"] and on_cost["end"],"observer receipt mismatch")
    require(all(v is None for v in off_cost["observer_env"].values()),"observer controls leaked into off cell")
    require(on_cost["observer_env"]=={"ALBW_DVR_COMMAND_OBSERVE":"1","ALBW_DVR_COMMAND_OBSERVE_RANGE":"3719-4440","ALBW_DVR_COMMAND_OBSERVE_PROFILE":"120"},"unexpected observer controls")
    out={"build":a["build"],"repeat":a["benchmark"]["repeat"],"matched_frames":len(x),
         "off":str(off),"on":str(on),"scope":"native CPU and pad-read to swap lineage; not physical scanout or causal pixel response",
         "image_hashes_equal":{k:a["images"][k]["sha256"]==b["images"][k]["sha256"] for k in a["images"].keys()&b["images"].keys()},
         "fps":{"off":a["benchmark"]["fps"],"on":b["benchmark"]["fps"]},"bootstrap":bool(bootstrap),
         "observer":{"profiled_ms":stats([p["observer_ns"]/1e6 for p in on_cost["profiles"]]),
                     "end_counters":on_cost["end"],"profiles":on_cost["profiles"],
                     "bootstrap_start":on_cost.get("bootstrap_start"),"resource_end":on_cost.get("resource_end")},
         "metrics":{}}
    for name in ("frame","busy","exec","render","game","swap","pad_to_submit_ms","pad_to_swap_return_ms"):
        p=[r["values"][name] for r in x.values()];q=[y[f]["values"][name] for f in x]
        out["metrics"][name]={"off":stats(p),"on":stats(q),"paired_delta_ms":stats([j-i for i,j in zip(p,q)])}
    return out

def compare_bootstrap(off,plain,boot):
    """All three cells must independently match the same native control.

    Report the direct per-frame bootstrap-minus-plain difference as well as
    each enabled mode's cost relative to native. A zero miss count is not a
    proof of full interpreter or surface closure.
    """
    ordinary=compare(off,plain)
    bootstrap=compare(off,boot,True)
    a,x=read_cell(Path(plain));b,y=read_cell(Path(boot))
    require(set(x)==set(y) and all(x[f]["identity"]==y[f]["identity"] for f in x),"unmatched enabled controls")
    ar=a["command_cost"].get("resource_end");br=b["command_cost"].get("resource_end")
    require(ar and br and ar.get("bootstrap")==0 and br.get("bootstrap")==1,"three-cell typed resource receipts required")
    kinds={"missing_"+k for k in ("other","layout","vertex","index","stream","instance","texture","program","fog","light")}
    require(kinds<=ar.keys() and kinds<=br.keys(),"incomplete resource classification")
    require(sum(ar[k] for k in kinds)==ordinary["observer"]["end_counters"]["selected_missing"] and
            sum(br[k] for k in kinds)==bootstrap["observer"]["end_counters"]["selected_missing"],"typed miss totals disagree")
    return {"scope":ordinary["scope"],"matched_frames":len(x),"ordinary":ordinary,"bootstrap":bootstrap,
            "bootstrap_minus_plain_ms":{name:stats([y[f]["values"][name]-x[f]["values"][name] for f in x]) for name in ordinary["metrics"]},
            "selected_misses":{kind:{"plain":ar[kind],"bootstrap":br[kind],"delta":br[kind]-ar[kind]} for kind in sorted(kinds)}}

if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__);p.add_argument("off",type=Path);p.add_argument("on",type=Path)
    p.add_argument("--bootstrap",action="store_true",help="explicitly compare an observer-on startup-resource cell with the off control")
    p.add_argument("--plain",type=Path,help="include the matched ordinary observer-on cell when --bootstrap is set")
    a=p.parse_args()
    if a.plain and not a.bootstrap:p.error("--plain requires --bootstrap")
    result=compare_bootstrap(a.off,a.plain,a.on) if a.plain else compare(a.off,a.on,a.bootstrap)
    print(json.dumps(result,indent=2))
