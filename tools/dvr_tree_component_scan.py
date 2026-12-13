#!/usr/bin/env python3
"""Independently verify canonical tree components and world-position matches.

Uses the narrow, checked BCH geometry decoder from the authored-tree audit.
No build, game launch, ROM changes or owner profile access.
"""
import argparse
from collections import defaultdict, Counter
import hashlib
import json
import math
from pathlib import Path
import struct

import dvr_tree_authored_audit as geo
import dvr_tree_boundary_audit as boundary

def qround(v,scale):
    v*=scale
    return math.floor(v+.5) if v>=0 else math.ceil(v-.5)

def qpoint(p,scale):
    return tuple(qround(x,scale) for x in p)

def oriented_key(p,shift,scale):
    a,b,c=[qpoint(geo.add(v,shift),scale) for v in p]
    return min(a+b+c,b+c+a,c+a+b)

def fingerprint(keys):
    h=hashlib.sha256()
    for k in sorted(keys):h.update(struct.pack("<9q",*k))
    h.update(struct.pack("<Q",len(keys)))
    return h.hexdigest()

def groups(tri):
    parent=[];ids={};faces=[]
    def vertex(p):
        k=qpoint(p,10000.)
        if k not in ids:
            ids[k]=len(parent);parent.append(len(parent))
        return ids[k]
    def root(i):
        while parent[i]!=i:
            parent[i]=parent[parent[i]];i=parent[i]
        return i
    for t in tri:
        a,b,c=map(vertex,t)
        parent[root(b)]=root(a);parent[root(c)]=root(a)
        faces.append(a)
    out=defaultdict(list)
    for i,t in zip(faces,tri):out[root(i)].append(t)
    return out

def describe(component,tile):
    lo=tuple(min(p[j] for t in component for p in t) for j in range(3))
    hi=tuple(max(p[j] for t in component for p in t) for j in range(3))
    center=tuple(geo.f32(geo.f32(a+b)*.5) for a,b in zip(lo,hi))
    own=abs(center[0])<=tile["hx"] and abs(center[2])<=tile["hz"]
    solid=[]
    for t in component:
        n=geo.cross(geo.sub(t[1],t[0]),geo.sub(t[2],t[0]))
        if math.sqrt(geo.dot(n,n))>=1e-7:solid.append(t)
    if not solid:return None
    shift=(tile["x"],0,tile["z"])
    return dict(lo=lo,hi=hi,count=len(solid),own=own,
                hashes=[fingerprint([oriented_key(t,shift,s) for t in solid]) for s in (10000.,1000.)])

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--rom",type=Path,default=geo.ROM)
    ap.add_argument("--output",type=Path,default=geo.ROOT/"native-tree-sweep/component-scan")
    args=ap.parse_args()
    tiles=boundary.load_tiles(boundary.REPO/"native/runtime/field_areas.h")
    rows=[l.split("\t") for l in geo.TABLE.read_text().splitlines()]
    canonical=[r for r in rows if r[0]=="mesh" and r[6]=="1"]
    assert len(canonical)==41
    # The original candidate rows use model rather than SARC hash.
    refs={(r[1],r[2],r[3],r[4]):r for r in rows if r[0]=="candidate"}
    files=dict(geo.romfs_files(str(args.rom)))
    args.output.mkdir(parents=True,exist_ok=True)
    path=args.output/"components.tsv"
    tmp=path.with_suffix(".tmp");audits=[];all_ok=True
    with tmp.open("w",encoding="utf-8") as out:
        out.write("# component: archive hash model mesh material group local_min_xyz local_max_xyz nondegenerate_triangles center_owned sha256_oriented_world_position_1e4 sha256_oriented_world_position_1e3\n")
        for r in canonical:
            _,archive,asset,model,mesh,material,*_=r
            tile=tiles[Path(archive).stem]
            assert tile["model"]==model
            data=geo.sarc_asset(files[archive](),int(asset,16))
            tri,nv=geo.decode(data,model,int(mesh),material)
            stats,_=geo.normal_stats(tri)
            g=groups(tri)
            count=0;kept=0;dropped=0
            for key,t in g.items():
                d=describe(t,tile)
                if d is None:continue
                count+=1
                if d["own"]:kept+=d["count"]
                else:dropped+=d["count"]
                out.write("\t".join(map(str,("component",archive,asset,model,mesh,material,key)))+"\t"+
                          "\t".join(f"{x:.4f}" for x in (*d["lo"],*d["hi"]))+"\t"+
                          "\t".join(map(str,(d["count"],int(d["own"]),*d["hashes"])))+"\n")
            ref=refs[(archive,model,mesh,material)]
            checks=dict(vertices=nv==int(r[7]),triangles=len(tri)==int(r[9]),
                        degenerate=stats["degenerate"]==int(r[10]),
                        open_edges=stats["open_edges"]==int(r[17]),
                        area_fractions=max(abs(a-float(b)) for a,b in zip(stats["area_fractions"],r[21:24]))<.0001,
                        welded_components=len(g)==int(r[12]),
                        retained_triangles=kept==int(ref[7]),discarded_triangles=dropped==int(ref[8]))
            all_ok &= all(checks.values())
            audits.append(dict(archive=archive,model=model,mesh=int(mesh),material=material,
                asset_sha256=hashlib.sha256(data).hexdigest(),checks=checks,
                components=len(g),nondegenerate_components=count,kept=kept,dropped=dropped,
                expected_kept=int(ref[7]),expected_dropped=int(ref[8]),
                open_edges=stats["open_edges"],expected_open_edges=int(r[17])))
            print(archive,model,len(g),"components",kept,dropped,"PASS" if all(checks.values()) else checks,flush=True)
    tmp.replace(path)
    report=dict(scope="41 canonical selected tree-material meshes",verified_meshes=sum(all(a["checks"].values()) for a in audits),total_meshes=len(audits),all_checks=all_ok,
                source_sha256=hashlib.sha256(geo.TABLE.read_bytes()).hexdigest(),
                component_table_sha256=hashlib.sha256(path.read_bytes()).hexdigest(),meshes=audits)
    (args.output/"verification.json").write_text(json.dumps(report,indent=2),encoding="utf-8")
    print("Verified",report["verified_meshes"],"/",report["total_meshes"],"canonical meshes",flush=True)
    if not all_ok:
        raise SystemExit("Independent decoder diverged from native reference; do not use as deduplication proof")
if __name__=="__main__":main()
