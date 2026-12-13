#!/usr/bin/env python3
"""Check world-space ownership of audited tree-component bounds.

Reads existing topology TSV and generated field areas. No ROM mutation or
compilation. Matching bounds are candidates, not proof of identical geometry.
The old "mixed" rows cover only previously split components; newer
"component" rows cover all welded components in the selected materials.
"""
import argparse
import collections
import hashlib
import itertools
import json
import math
from pathlib import Path
import re

REPO = Path(__file__).resolve().parents[1]
ROOT = REPO.parent
FLOAT = r"([-+0-9.eE]+)f?"
TILE = re.compile(r"\{\s*(\d+)\s*,\s*(\d+)\s*,\s*" +
                  r"\s*,\s*".join([FLOAT] * 4) +
                  r'\s*,\s*"([^"]+)"\s*,\s*"([^"]+)"\s*\}')
EPS = 0.0002  # printed positions rounded to 0.0001 native units
NEAR = 0.25  # diagnostic tolerance, not a runtime ownership threshold

def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def load_tiles(path):
    tiles = {}
    for m in TILE.finditer(path.read_text()):
        c,scene,x,z,hx,hz,model,name = m.groups()
        assert name not in tiles
        tiles[name] = dict(course=int(c), scene=int(scene),
                           x=float(x), z=float(z), hx=float(hx), hz=float(hz),
                           model=model, name=name)
    assert len(tiles)==73, f"Unexpected tile table: {len(tiles)}"
    return tiles

def load_components(path, tiles):
    # Prefer full component rows when available; do not count mixed rows twice.
    rows = [line.split("\t") for line in path.read_text().splitlines()
            if line.startswith(("mixed\t","component\t"))]
    full = any(row[0]=="component" for row in rows)
    records = []
    for row in rows:
        if (row[0]=="component") != full:
            continue
        kind,archive,asset,model,mesh,material,group,*tail=row
        name=Path(archive).stem
        tile=tiles.get(name)
        if not tile or tile["model"]!=model:
            continue
        vals=list(map(float,tail[:6]))
        assert len(vals)==6 and all(math.isfinite(v) for v in vals)
        lo,hi=vals[:3],vals[3:]
        assert all(a<=b for a,b in zip(lo,hi))
        local=[(a+b)*.5 for a,b in zip(lo,hi)]
        # Registered terrain is translated only, no rotation.
        shift=(tile["x"],0,tile["z"])
        world_lo=[v+s for v,s in zip(lo,shift)]
        world_hi=[v+s for v,s in zip(hi,shift)]
        center=[(a+b)*.5 for a,b in zip(world_lo,world_hi)]
        boundary_distance=min(abs(abs(local[0])-tile["hx"]),
                              abs(abs(local[2])-tile["hz"]))
        own=abs(local[0])<=tile["hx"] and abs(local[2])<=tile["hz"]
        owners=[a["name"] for a in tiles.values() if a["course"]==tile["course"]
                and abs(center[0]-a["x"])<=a["hx"]+EPS
                and abs(center[2]-a["z"])<=a["hz"]+EPS]
        triangles=None
        fingerprints=None
        if full:
            assert len(tail)==10, f"Malformed full component row: {row}"
            triangles=int(tail[6])
            assert triangles>0 and tail[7] in ("0","1")
            # The source audit computes ownership before rounding coordinates
            # for printing. In particular, do not reclassify edge ties.
            own=tail[7]=="1"
            fingerprints={"fine":tail[8],"coarse":tail[9]}
            assert all(re.fullmatch(r"(?:[0-9a-fA-F]{16}|[0-9a-fA-F]{64})",v) for v in fingerprints.values())
        records.append(dict(area=name,course=tile["course"],asset=asset,model=model,
                            mesh=int(mesh),material=material,group=int(group),
                            lo=world_lo,hi=world_hi,center=center,
                            own=own,possible_owners=owners,
                            boundary_distance=boundary_distance,
                            triangles=triangles,fingerprints=fingerprints))
    assert records, "No matching canonical tree component records"
    return full, records

def bounds_delta(a,b):
    return max(abs(x-y) for key in ("lo","hi") for x,y in zip(a[key],b[key]))

def overlap(a,b):
    # Axis-aligned bounding-box intersection only. Flat planes and
    # disjoint triangle sets may share these bounds.
    return all(max(a["lo"][i],b["lo"][i])<=min(a["hi"][i],b["hi"][i])+EPS for i in range(3))

def identity(a):
    return {k:a[k] for k in ("area","model","mesh","material","group","center","lo","hi","own","possible_owners","triangles","fingerprints")}

def analyze(records):
    # Spatial buckets keep full-corpus work bounded. Compare only the same
    # world; never merge Light/Dark geometry. A 0.25-unit bucket plus its
    # neighbors contains every candidate with center distance <= NEAR.
    buckets=collections.defaultdict(list)
    for i,r in enumerate(records):
        q=tuple(math.floor(v/NEAR) for v in r["center"])
        buckets[(r["course"],*q)].append(i)
    matches=[]
    for i,a in enumerate(records):
        q=tuple(math.floor(v/NEAR) for v in a["center"])
        for delta in itertools.product((-1,0,1),repeat=3):
            key=(a["course"],*(x+y for x,y in zip(q,delta)))
            for j in buckets.get(key,()):
                if j<=i:continue
                b=records[j]
                if a["area"]==b["area"] and a["mesh"]==b["mesh"]:
                    continue
                if math.dist(a["center"],b["center"])>NEAR or not overlap(a,b):
                    continue
                d=bounds_delta(a,b)
                if d>NEAR:continue
                geometry="not_available"
                if a["fingerprints"] and b["fingerprints"]:
                    geometry="different"
                    if a["triangles"]==b["triangles"]:
                        if a["fingerprints"]["fine"]==b["fingerprints"]["fine"]:
                            geometry="oriented_position_match_1e4"
                        elif a["fingerprints"]["coarse"]==b["fingerprints"]["coarse"]:
                            geometry="oriented_position_match_1e3"
                matches.append(dict(kind="near_equal_bounds" if d>EPS else "equal_bounds_within_rounding",
                    relation="cross_area" if a["area"]!=b["area"] else "cross_mesh",
                    geometry=geometry,same_material=a["material"]==b["material"],
                    bounds_max_delta=d,retained_count=int(a["own"])+int(b["own"]),
                    a=identity(a),b=identity(b)))
    matches.sort(key=lambda m:(m["relation"],m["kind"],m["retained_count"],m["bounds_max_delta"]))
    ambiguous=[identity(a) for a in records if len(a["possible_owners"])>1]
    outside=[identity(a) for a in records if not a["possible_owners"]]
    return dict(total_components=len(records),
                by_course=dict(collections.Counter(a["course"] for a in records)),
                retained_by_center=sum(a["own"] for a in records),
                near_tile_edge=sum(a["boundary_distance"]<=EPS for a in records),
                ambiguous_centers=ambiguous,uncovered_centers=outside,
                match_counts=dict(collections.Counter(
                    f'{m["relation"]}:{m["kind"]}:retained={m["retained_count"]}' for m in matches)),
                geometry_match_counts=dict(collections.Counter(
                    f'{m["relation"]}:{m["geometry"]}:retained={m["retained_count"]}' for m in matches)),
                candidates=matches)

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--input",type=Path,default=ROOT/"native-scene-sweep/tree-topology-candidate.tsv")
    ap.add_argument("--tiles",type=Path,default=REPO/"native/runtime/field_areas.h")
    ap.add_argument("--output",type=Path,default=ROOT/"native-tree-sweep/boundary-audit.json")
    args=ap.parse_args()
    tiles=load_tiles(args.tiles)
    full,records=load_components(args.input,tiles)
    report=analyze(records)
    report.update(source_sha256=sha(args.input),tiles_sha256=sha(args.tiles),
                  scope="all exported welded components" if full else "previously split welded components only",
                  exact_bounds_tolerance=EPS,near_bounds_tolerance=NEAR,
                  limitations="Bounds overlap alone is not geometry identity. Matching fingerprints describe quantized oriented position multisets only, not exact float equality, UVs, normals or material state. Mixed-only ownership is estimated from printed bounds; low-detail archives and other materials may be missing.")
    args.output.parent.mkdir(parents=True,exist_ok=True)
    tmp=args.output.with_suffix(".tmp")
    tmp.write_text(json.dumps(report,indent=2),encoding="utf-8")
    tmp.replace(args.output)
    print(json.dumps({k:v for k,v in report.items()
                       if k not in ("candidates","ambiguous_centers","uncovered_centers")},indent=2))
    print("ambiguous",len(report["ambiguous_centers"]),"uncovered",len(report["uncovered_centers"]))
    return 0

if __name__=="__main__":
    raise SystemExit(main())
