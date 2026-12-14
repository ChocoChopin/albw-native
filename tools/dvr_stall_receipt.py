"""Associate main-thread samples with slow guest present intervals.

The loader's platform counter advances at shot_maybe(), before present.
Samples at f-1 therefore cover the preceding present tail and pre-shot
work for F[f]; they are candidates, not exact attribution to a function.
Cycle deltas describe the interval since the previous sampled resume,
not the cost of the instruction at the sampled PC.
"""
import collections
import math
import re


def analyze(frame_lines, sample_lines, area=16, capture=5700, edges=None):
    errors=[]
    rows=list(sample_lines)
    meta=re.fullmatch(r"# qpc_hz=(\d+) samples=(\d+) dropped=(\d+) raced=(\d+)",rows[1]) if len(rows)>1 else None
    if not meta or int(meta[1])<=0 or int(meta[2])!=len(rows)-2 or int(meta[3]):
        return {"failures":["crossing_profile_incomplete"],"timing_equivalent":False}
    hz=int(meta[1]); by_frame=collections.defaultdict(list); previous=None
    for line in rows[2:]:
        fields=line.split("\t")
        try:
            f,qpc,pc,cycles,valid,module,offset=fields
            f,qpc,pc,cycles,valid,offset=int(f),int(qpc),int(pc,16),int(cycles),int(valid),int(offset,16)
            if f<0 or qpc<=0 or pc<=0 or cycles<0 or valid not in (0,1) or not module or offset<0:
                raise ValueError("invalid sample")
            if previous and (qpc<=previous[1] or f<previous[0]):raise ValueError("unordered sample")
            # Only adjacent samples with the same frame counter can provide
            # a within-counter cycle interval. Never infer a CPU duration.
            delta=cycles if valid and previous and f==previous[0] else None
            by_frame[f].append((qpc,pc,module,offset,delta))
            previous=(f,qpc)
        except (ValueError,TypeError):errors.append("crossing_profile_bad_sample")
    frames={}
    for line in frame_lines:
        if not line.startswith("F\t"):continue
        p=line.split("\t")
        try:
            if len(p)!=39:raise ValueError("bad frame row")
            f,sc,prev,flags=int(p[1]),int(p[3]),int(p[4]),int(p[5])
            ms,game=float(p[7]),float(p[21])
            if f in frames or not math.isfinite(ms) or not math.isfinite(game) or ms<0 or game<0:
                raise ValueError("bad frame duration")
            frames[f]=(sc,prev,flags,ms,game)
        except (ValueError,IndexError):errors.append("crossing_profile_bad_frame")
    if edges is None:
        eligible=[f for f,(sc,prev,flags,ms,game) in frames.items() if sc==prev==area and not flags&1 and f<capture]
    else:
        # Require the exact native edge receipt and matching F row. A slow
        # unchanged-area frame is not evidence about a requested crossing.
        eligible=[]
        for f,c,prev,nc,sc in edges:
            if c!=0 or nc!=0 or f>=capture or f in eligible or f not in frames or frames[f][:2]!=(sc,prev) or frames[f][2]&1:
                errors.append("crossing_profile_edge_mismatch")
            else:eligible.append(f)
    covered=[f for f in eligible if f-1 in by_frame]
    if not eligible or not covered or not by_frame or max(by_frame)<capture-60 or (edges is not None and (len(eligible)!=len(edges) or len(covered)!=len(eligible))):
        errors.append("crossing_profile_coverage_incomplete")
    stalls=[]; edge_samples=[]
    for f in sorted(eligible):
        sc,prev,flags,ms,game=frames[f]
        if edges is None and (ms<=33.333 or game<=25):continue
        samples=by_frame.get(f-1,[])
        pcs=collections.Counter((m,o,pc) for _,pc,m,o,_ in samples)
        cycles=[d for *_,d in samples if d is not None]
        result={"frame":f,"from_area":prev,"to_area":sc,"frame_ms":ms,"game_residual_ms":game,"prior_counter_samples":len(samples),
                       "sample_span_ms":round(1000*(samples[-1][0]-samples[0][0])/hz,3) if samples else None,
                       "same_counter_cycle_intervals":len(cycles),"cycle_delta_sum":sum(cycles),
                       "low_cycle_intervals_under_50000":sum(d<50000 for d in cycles),
                       "top_pcs":[{"module":m,"offset":f"{o:08x}","pc":f"{pc:08x}","samples":n} for (m,o,pc),n in pcs.most_common(12)]}
        if edges is not None:edge_samples.append(result)
        if ms>33.333 and game>25:stalls.append(result)
    return {"failures":sorted(set(errors)),"qpc_hz":hz,"samples":int(meta[2]),"dropped":int(meta[3]),"boundary_races":int(meta[4]),
            "area":area if edges is None else None,"scope":"steady_area" if edges is None else "native_edges","eligible_frames":len(eligible),"prior_counter_sampled_frames":len(covered),"observed_stalls":stalls,"edge_samples":edge_samples,
            "status":"incomplete" if errors else "observed" if stalls else "not_observed", "timing_equivalent":False}
