"""Strict paired native desktop source-observer cost comparison.

Uses actual frame and sanitized pad/swap lineage, never inferred input-to-photon.
No thresholds are silently chosen as a performance acceptance decision.
"""
import argparse
import hashlib
import json
import math
from pathlib import Path
import statistics
import struct
import zlib

FIELDS=("frame","busy","wait","render","blocked","exec","scanout","composite","frame_end",
        "shader","tex_decode","tex_upload","texpack_sync","texpack_drain","game","gfx_wait",
        "wait_sync","sleep","sched","swap0","romfs_main","swap","pace","core_wait","wait_other")

def require(ok,reason):
    if not ok:raise ValueError(reason)

def archived_lcd_digest(path,meta):
    """Decode the sweep's own lossless RGB PNG format. The recorded digest
    covers raw RGB bytes, not PNG or PPM container bytes. No image library or
    trust in receipt-only equality. Reject malformed or changed archives."""
    data=path.read_bytes()
    require(data[:8]==b"\x89PNG\r\n\x1a\n","invalid LCD PNG signature")
    chunks=[];offset=8
    while offset<len(data):
        require(offset+12<=len(data),"truncated LCD PNG")
        size,tag=struct.unpack_from(">I4s",data,offset)
        require(size<=len(data)-offset-12,"truncated LCD chunk")
        payload=data[offset+8:offset+8+size]
        crc=struct.unpack_from(">I",data,offset+8+size)[0]
        require(zlib.crc32(tag+payload)&0xffffffff==crc,"LCD PNG CRC mismatch")
        chunks.append((tag,payload));offset+=12+size
    require([k for k,v in chunks]==[b"IHDR",b"IDAT",b"IEND"] and len(chunks[0][1])==13 and not chunks[2][1],"unexpected sweep PNG format")
    w,h,depth,color,compression,filtering,interlace=struct.unpack(">2I5B",chunks[0][1])
    require((w,h)==(meta["width"],meta["height"]) and 1<=w<=8192 and 1<=h<=8192 and
            (depth,color,compression,filtering,interlace)==(8,2,0,0,0),"LCD PNG shape mismatch")
    stride=w*3+1;size=stride*h
    dec=zlib.decompressobj();raw=dec.decompress(chunks[1][1],size+1)
    require(len(raw)==size and dec.eof and not dec.unused_data and not dec.unconsumed_tail and
            all(raw[y*stride]==0 for y in range(h)),"LCD PNG scanline mismatch")
    return hashlib.sha256(b"".join(raw[y*stride+1:(y+1)*stride] for y in range(h))).hexdigest()

def read_cell(path):
    result=json.loads((path/"result.json").read_text(encoding="utf-8"))
    b=result["benchmark"]
    require(result["status"]=="smoke_pass" and not result["failures"],"failed cell")
    require(b["configuration"]=="desktop-native","not a paced native desktop cell")
    lo,hi=b["frames"]
    require((lo,hi)==(3720,4440),"unexpected measurement interval")
    require(result["frame_trace"]["bad_rows"]==0,"bad frame rows")
    require(result["pad_timing"]["lineage_errors"]==0,"bad pad lineage")
    expected_images={"shot_4560_top.ppm","shot_4560_bottom.ppm"}
    require(set(result["images"])==expected_images,"missing or unexpected LCD capture")
    for name,meta in result["images"].items():
        require(archived_lcd_digest(path/Path(name).with_suffix(".png"),meta)==meta["sha256"],"archived LCD hash mismatch: "+name)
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
                 "pad_to_submit_ms":(submit-t)/1e6,"pad_to_swap_return_ms":(ret-t)/1e6},
                 "lineage":{"pad_seq":seq,"pad_ns":t,"submit_ns":submit,"return_ns":ret}}
    return result,rows

def stats(values):
    v=sorted(values)
    return {"n":len(v),"mean":statistics.mean(v),"p50":statistics.median(v),
            "p95":v[math.ceil(.95*len(v))-1],"p99":v[math.ceil(.99*len(v))-1],"max":v[-1]}

def tail_evidence(rows):
    order=sorted(rows)
    worst=sorted(order,key=lambda f:(-rows[f]["values"]["frame"],f))[:5]
    return {"first_frame":{"frame_id":order[0],**rows[order[0]]["values"]},
            "worst_frames":[{"frame_id":f,**rows[f]["values"]} for f in worst],
            "whole_window_ms":stats([rows[f]["values"]["frame"] for f in order]),
            "after_first_frame_ms":stats([rows[f]["values"]["frame"] for f in order[1:]]) if len(order)>1 else None}

def midpoint_causality(rows):
    """Necessary timing evidence, not an estimate of physical scanout.

    An exact input-dependent intermediate pose cannot use a later endpoint
    before that endpoint's actual observed input sample. Native submission
    midpoints are a reference grid, not a proposed delayed output policy.
    """
    order=sorted(rows)
    if len(order)<2 or any("lineage" not in rows[f] for f in order):return None
    samples=[]
    subdivisions={m:[] for m in (2,3,4)}
    for a,b in zip(order,order[1:]):
        x,y=rows[a]["lineage"],rows[b]["lineage"]
        require(b==a+1 and y["submit_ns"]>x["submit_ns"] and y["pad_seq"]>x["pad_seq"],"invalid adjacent native lineage")
        samples.append((2*y["pad_ns"]-x["submit_ns"]-y["submit_ns"])/2e6)
        for m,deltas in subdivisions.items():
            # Compare at full integer timestamp precision. These are
            # reference slots between measured native submissions, not a
            # prediction of the display's actual scanout phase.
            for k in range(1,m):
                deltas.append(m*y["pad_ns"]-(m-k)*x["submit_ns"]-k*y["submit_ns"])
    return {"scope":"next actual pad-read minus midpoint of adjacent native swap submissions; not seal, render-ready or physical scanout",
            "pairs":len(samples),"next_input_after_midpoint":sum(x>0 for x in samples),"next_input_minus_midpoint_ms":stats(samples),
            "subdivision_bounds":{"scope":"necessary input-availability bound only; no proof of render-ready endpoints or display slots",
                "controls":{str(m):{"interior_slots":len(deltas),"next_input_after_slot":sum(d>0 for d in deltas),
                    "next_input_at_slot":sum(d==0 for d in deltas),"next_input_before_slot":sum(d<0 for d in deltas),
                    "next_input_minus_slot_ms":stats([d/(m*1e6) for d in deltas])} for m,deltas in subdivisions.items()}}}

def matched_native_identity(a,b,x,y):
    for key in ("save_fixture","actual","expected","scene","point","mode","view","render_options"):
        require(a[key]==b[key],"unmatched "+key)
    for key in ("layout_sha256","frames","repeat","configuration_env"):
        require(a["benchmark"][key]==b["benchmark"][key],"unmatched benchmark "+key)
    require(a["command_cost"]["input_env"]==b["command_cost"]["input_env"],"unmatched scripted input")
    require(set(x)==set(y) and all(x[f]["identity"]==y[f]["identity"] for f in x),"actual native area/input/period mismatch")
    require(set(a["images"])==set(b["images"]),"unmatched LCD capture inventory")

def native_off(result):
    c=result["command_cost"]
    require(c.get("mode")=="off" and not c.get("failures") and not c.get("observer_receipts") and
            not c.get("live_inspect") and not c.get("bootstrap") and not c.get("bootstrap_env") and
            not c.get("closure") and not c.get("closure_env") and
            all(v is None for v in c["observer_env"].values()),"not an isolated observer-disabled native control")

def compare_native_revision(previous,current):
    """Separate cross-binary native regression; never label it a matched
    observer overhead experiment. Exact fixture, input and LCD identity."""
    a,x=read_cell(Path(previous));b,y=read_cell(Path(current))
    native_off(a);native_off(b);matched_native_identity(a,b,x,y)
    images={k:a["images"][k]["sha256"]==b["images"][k]["sha256"] for k in a["images"]}
    require(all(images.values()),"native cross-revision LCD mismatch")
    return {"scope":"cross-binary native-only regression; software pad-read to swap, not physical input-to-photon",
            "previous_build":a["build"],"current_build":b["build"],"repeat":a["benchmark"]["repeat"],
            "matched_frames":len(x),"image_hashes_equal":images,"fps":{"previous":a["benchmark"]["fps"],"current":b["benchmark"]["fps"]},
            "tails":{"previous":tail_evidence(x),"current":tail_evidence(y)},
            "midpoint_causality":{"previous":midpoint_causality(x),"current":midpoint_causality(y)},
            "metrics":{k:{"previous":stats([x[f]["values"][k] for f in x]),"current":stats([y[f]["values"][k] for f in x]),
                          "paired_delta_ms":stats([y[f]["values"][k]-x[f]["values"][k] for f in x])}
                       for k in ("frame","busy","exec","render","game","swap","pad_to_submit_ms","pad_to_swap_return_ms")}}

def compare(off,on,bootstrap=False,closure=False,unprofiled=False):
    a,x=read_cell(Path(off));b,y=read_cell(Path(on))
    require(a.get("command_cost",{}).get("mode")=="off" and b.get("command_cost",{}).get("mode")=="on","not explicit off/on cells")
    require(a["build"]==b["build"],"unmatched build")
    matched_native_identity(a,b,x,y)
    off_cost,on_cost=a["command_cost"],b["command_cost"]
    native_off(a)
    require(not off_cost.get("live_inspect") and not on_cost.get("live_inspect"),"private inspection is not a matched cost control")
    require(not off_cost.get("bootstrap") and not off_cost.get("bootstrap_env"),"bootstrap leaked into off cell")
    require(bool(on_cost.get("bootstrap"))==bool(bootstrap),"explicit bootstrap mode mismatch")
    require(on_cost.get("bootstrap_env")==("1" if bootstrap else None),"bootstrap environment mismatch")
    require(bool(on_cost.get("closure"))==bool(closure) and on_cost.get("closure_env")==("1" if closure else None),"explicit native closure mode mismatch")
    if closure:
        require(bootstrap and on_cost.get("root_end") and "published" in on_cost["end"],"native closure receipt missing")
    if bootstrap:
        require(on_cost.get("bootstrap_start") and (on_cost.get("resource_end") or {}).get("bootstrap")==1,"startup resource receipt missing")
    require(not off_cost["failures"] and not on_cost["failures"],"invalid observer receipt")
    profile_every=0 if unprofiled else 120
    require(off_cost.get("profile_every",120)==on_cost.get("profile_every",120)==profile_every,"unmatched profiler control")
    require(not off_cost["observer_receipts"] and bool(on_cost["profiles"])==bool(profile_every) and on_cost["end"],"observer receipt mismatch")
    if unprofiled:require(not on_cost.get("phases") and not on_cost.get("phase_end"),"unexpected sampled timing")
    require(all(v is None for v in off_cost["observer_env"].values()),"observer controls leaked into off cell")
    require(on_cost["observer_env"]=={"ALBW_DVR_COMMAND_OBSERVE":"1","ALBW_DVR_COMMAND_OBSERVE_RANGE":"3719-4440","ALBW_DVR_COMMAND_OBSERVE_PROFILE":str(profile_every)},"unexpected observer controls")
    out={"build":a["build"],"repeat":a["benchmark"]["repeat"],"matched_frames":len(x),
         "off":str(off),"on":str(on),"scope":"native CPU and pad-read to swap lineage; not physical scanout or causal pixel response",
         "image_hashes_equal":{k:a["images"][k]["sha256"]==b["images"][k]["sha256"] for k in a["images"].keys()&b["images"].keys()},
         "fps":{"off":a["benchmark"]["fps"],"on":b["benchmark"]["fps"]},"bootstrap":bool(bootstrap),"closure":bool(closure),"profile_every":profile_every,
         "observer":{"profiled_ms":stats([p["observer_ns"]/1e6 for p in on_cost["profiles"]]) if profile_every else None,
                     "end_counters":on_cost["end"],"profiles":on_cost["profiles"],
                     "bootstrap_start":on_cost.get("bootstrap_start"),"resource_end":on_cost.get("resource_end"),
                     "gap_end":on_cost.get("gap_end"),"root_end":on_cost.get("root_end"),
                     "closure_end":on_cost.get("closure_end"),"phases":on_cost.get("phases",[]),
                     "phase_end":on_cost.get("phase_end")},
         "tails":{"off":tail_evidence(x),"on":tail_evidence(y)},
         "midpoint_causality":{"off":midpoint_causality(x),"on":midpoint_causality(y)},"metrics":{}}
    require(all(out["image_hashes_equal"].values()),"matched native LCD mismatch")
    for name in ("frame","busy","exec","render","game","swap","pad_to_submit_ms","pad_to_swap_return_ms"):
        p=[r["values"][name] for r in x.values()];q=[y[f]["values"][name] for f in x]
        out["metrics"][name]={"off":stats(p),"on":stats(q),"paired_delta_ms":stats([j-i for i,j in zip(p,q)])}
    return out

def compare_bootstrap(off,plain,boot,unprofiled=False):
    """All three cells must independently match the same native control.

    Report the direct per-frame bootstrap-minus-plain difference as well as
    each enabled mode's cost relative to native. A zero miss count is not a
    proof of full interpreter or surface closure.
    """
    ordinary=compare(off,plain,unprofiled=unprofiled)
    bootstrap=compare(off,boot,True,unprofiled=unprofiled)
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
    p.add_argument("--closure",action="store_true",help="compare a strict native closure producer cell; not desktop acceptance")
    p.add_argument("--unprofiled",action="store_true",help="require explicitly matched timer-profiling-disabled controls; diagnostic summaries may still cost time")
    p.add_argument("--native-revision",action="store_true",help="compare two observer-disabled native revisions, not observer overhead")
    a=p.parse_args()
    if a.plain and not a.bootstrap:p.error("--plain requires --bootstrap")
    if a.closure and (not a.bootstrap or a.plain):p.error("--closure requires --bootstrap without --plain")
    if a.native_revision and (a.bootstrap or a.plain or a.closure or a.unprofiled):p.error("native revision comparison is separate from observer controls")
    result=compare_native_revision(a.off,a.on) if a.native_revision else compare_bootstrap(a.off,a.plain,a.on,a.unprofiled) if a.plain else compare(a.off,a.on,a.bootstrap,a.closure,a.unprofiled)
    print(json.dumps(result,indent=2))
