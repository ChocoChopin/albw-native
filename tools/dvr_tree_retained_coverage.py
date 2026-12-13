#!/usr/bin/env python3
"""Find dropped tree components without surviving oriented-face coverage.

A component-level match misses partial source copies. This independent scan
checks the original nondegenerate triangle multisets against retained terrain
of the same course, then separates isolated gaps from nearby but different
geometry. Quantized position matches are not proof of material equivalence.
"""
import argparse
from collections import Counter, defaultdict
import json
import math
from pathlib import Path
import struct

import dvr_tree_authored_audit as geo
import dvr_tree_boundary_audit as boundary
import dvr_tree_component_scan as scan

GRID=1000.
CELL=4.
MARGIN=.25

def cells(lo,hi,pad=0):
    for x in range(math.floor((lo[0]-pad)/CELL),math.floor((hi[0]+pad)/CELL)+1):
        for z in range(math.floor((lo[2]-pad)/CELL),math.floor((hi[2]+pad)/CELL)+1):
            yield x,z

def overlaps(a,b,pad):
    return all(a["lo"][j]<=b["hi"][j]+pad and b["lo"][j]<=a["hi"][j]+pad
               for j in range(3))

def solid(t):
    n=geo.cross(geo.sub(t[1],t[0]),geo.sub(t[2],t[0]))
    return geo.dot(n,n)>=1e-14

def key(t,shift):
    return struct.pack("<9i",*scan.oriented_key(t,shift,GRID))

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--rom",type=Path,default=geo.ROM)
    ap.add_argument("--output",type=Path,default=geo.ROOT/"native-tree-sweep/component-scan/retained-coverage.json")
    args=ap.parse_args()
    rows=[l.split("\t") for l in geo.TABLE.read_text().splitlines()]
    refs={(r[1],r[2],r[3],r[4]):r for r in rows if r[0]=="candidate"}
    canonical=[r for r in rows if r[0]=="mesh" and r[6]=="1"]
    assert len(canonical)==41
    tiles=boundary.load_tiles(boundary.REPO/"native/runtime/field_areas.h")
    files=dict(geo.romfs_files(str(args.rom)))
    all_reports=[]
    totals=Counter()
    for course in (0,1):
        kept=Counter()
        retained=[]
        dropped=[]
        spatial=defaultdict(list)
        for r in canonical:
            _,archive,asset,model,mesh,material,*_=r
            area=Path(archive).stem
            tile=tiles[area]
            if tile["course"]!=course:
                continue
            shift=(tile["x"],0.,tile["z"])
            data=geo.sarc_asset(files[archive](),int(asset,16))
            tri,nv=geo.decode(data,model,int(mesh),material)
            assert len(tri)==int(r[9]) and nv==int(r[7])
            groups=scan.groups(tri)
            assert len(groups)==int(r[12])
            counts=Counter()
            for group,ts in groups.items():
                lo=tuple(min(p[j] for t in ts for p in t) for j in range(3))
                hi=tuple(max(p[j] for t in ts for p in t) for j in range(3))
                center=tuple(geo.f32(geo.f32(a+b)*.5) for a,b in zip(lo,hi))
                own=abs(center[0])<=tile["hx"] and abs(center[2])<=tile["hz"]
                keys=Counter(key(t,shift) for t in ts if solid(t))
                n=sum(keys.values())
                if not n:continue
                item=dict(area=area,model=model,mesh=int(mesh),material=material,group=group,
                          lo=geo.add(lo,shift),hi=geo.add(hi,shift),center=geo.add(center,shift),triangles=n)
                counts["kept" if own else "dropped"]+=n
                if own:
                    # Multiplicity is per component; across source copies
                    # the maximum is enough for coverage, not their sum.
                    for k,v in keys.items():
                        if kept[k]<v:kept[k]=v
                    i=len(retained)
                    retained.append(item)
                    for cell in cells(item["lo"],item["hi"]):spatial[cell].append(i)
                else:dropped.append((item,keys))
            ref=refs[(archive,model,mesh,material)]
            assert (counts["kept"],counts["dropped"])==(int(ref[7]),int(ref[8]))
            assert counts["kept"]+counts["dropped"]==int(r[9])-int(r[10])
            print(area,"coverage indexed",counts["kept"],counts["dropped"],flush=True)
        for item,keys in dropped:
            matched=sum(min(v,kept.get(k,0)) for k,v in keys.items())
            nearby={i for cell in cells(item["lo"],item["hi"],MARGIN) for i in spatial.get(cell,())}
            near=[retained[i] for i in nearby if overlaps(item,retained[i],MARGIN)]
            x,_,z=item["center"]
            owners=[name for name,t in tiles.items() if t["course"]==course and
                    abs(x-t["x"])<=t["hx"] and abs(z-t["z"])<=t["hz"]]
            n=item["triangles"]
            kind=("fully_position_covered" if matched==n else
                  "partial_position_coverage" if matched else
                  "near_different_geometry" if near else
                  "isolated_inside_registered_world" if owners else "isolated_outside_registered_world")
            totals[kind+"_components"]+=1
            totals[kind+"_source_faces"]+=n
            totals[kind+"_unmatched_faces"]+=n-matched
            all_reports.append(dict(course=course,**item,matched_faces=matched,
                unmatched_faces=n-matched,classification=kind,nominal_owners=owners,
                nearby_retained_count=len(near),
                nearby_retained=[dict(area=t["area"],group=t["group"],triangles=t["triangles"])
                                 for t in sorted(near,key=lambda t:(t["area"],t["group"]))[:8]]))
        print("Course",course,"retained",len(retained),"dropped",len(dropped),flush=True)
    assert len(all_reports)==1060
    assert sum(r["triangles"] for r in all_reports)==41806
    report=dict(scope="original canonical whole-component clipping; prior orphan restoration not applied",
                position_grid=1/GRID,nearby_bbox_margin=MARGIN,totals=dict(totals),components=all_reports)
    args.output.parent.mkdir(parents=True,exist_ok=True)
    tmp=args.output.with_suffix(".tmp")
    tmp.write_text(json.dumps(report,indent=2),encoding="utf-8")
    tmp.replace(args.output)
    print(json.dumps(totals,indent=2))
    print("Largest isolated components inside registered world:")
    for r in sorted((r for r in all_reports if r["classification"]=="isolated_inside_registered_world"),
                    key=lambda r:-r["triangles"])[:30]:
        print(r["area"],r["group"],r["triangles"],r["center"],r["nominal_owners"])
if __name__=="__main__":
    main()
