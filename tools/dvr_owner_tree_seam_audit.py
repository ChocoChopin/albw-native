#!/usr/bin/env python3
"""Find lost authored joins at the owner-reported Hyrule landmark sites.

Original ROM only. A shared boundary position is not a restoration proof:
require an open edge from each original mesh, opposite winding, matching
corner payload and a missing component after centre ownership. Report the
opposite-winding joins separately from coincident same-winding edges.
"""
from collections import Counter, defaultdict
from pathlib import Path
import argparse
import json

import dvr_tree_authored_audit as geo
import dvr_tree_boundary_audit as boundary
import dvr_tree_component_scan as scan
import dvr_tree_payload_audit as payload
import dvr_tree_orphan_audit as orphan

SITES = (
    ('fortune-pool', 'FieldLight9', 'FieldLight10', 0, -64., -64., -32.),
    ('kakariko-southwest', 'FieldLight16', 'FieldLight23', 2, 32., -128., -96.),
    ('kakariko-southeast', 'FieldLight16', 'FieldLight24', 2, 32., -96., -64.),
    ('kakariko-south-grove', 'FieldLight23', 'FieldLight24', 0, -96., 32., 64.),
    ('fortune-south', 'FieldLight9', 'FieldLight16', 2, -32., -96., -64.),
    ('pool-south', 'FieldLight10', 'FieldLight17', 2, -32., -64., -32.),
)


def load(files, ref, tile):
    raw=geo.sarc_asset(files[ref[1]](),int(ref[2],16))
    data={}
    tri,nv=geo.decode(raw,ref[3],int(ref[4]),ref[5],payload=data)
    groups=scan.groups(tri)
    assert nv==int(ref[7]) and len(tri)==int(ref[9]) and len(groups)==int(ref[12])
    ordinals={id(t):i for i,t in enumerate(tri)}
    shift=(tile['x'],0.,tile['z'])
    faces={}; parts={}
    for group,ts in groups.items():
        d=scan.describe(ts,tile)
        if d is None:continue
        idx=[]
        for t in ts:
            if not orphan.nondeg(t):continue
            i=ordinals[id(t)];idx.append(i)
            q=tuple(scan.qpoint(geo.add(p,shift),10000.) for p in t)
            if len(set(q))!=3:continue
            corners=tuple(tuple((k,tuple(p[k][0])) for k in sorted(p)) for p in data['faces'][i])
            faces[i]=(group,q,corners)
        parts[group]=(d,idx)
    return (faces,parts,payload.material_state(raw,ref[3],int(ref[4]),ref[5]))


def edges(mesh,axis,coord,lo,hi):
    out=defaultdict(list)
    for i,(group,points,attrs) in mesh[0].items():
        for j in range(3):
            k=(j+1)%3;u,v=points[j],points[k]
            if u==v:continue
            other=2-axis
            if min(u[axis],v[axis])>coord+20000 or max(u[axis],v[axis])<coord-20000:continue
            if min(u[other],v[other])>hi or max(u[other],v[other])<lo:continue
            out[min((u,v),(v,u))].append((group,i,u<v,attrs[j] if u<v else attrs[k],attrs[k] if u<v else attrs[j]))
    return {k:es[0] for k,es in out.items() if len(es)==1}


def compare(a,b,axis,coord,lo,hi):
    coord,lo,hi=(round(x*10000) for x in (coord,lo,hi))
    ae,be=edges(a,axis,coord,lo,hi),edges(b,axis,coord,lo,hi)
    lost=Counter();compatible=Counter();stats=Counter()
    for edge in ae.keys()&be.keys():
        x,y=ae[edge],be[edge]
        stats['common_open_edges']+=1
        if x[2]==y[2]:
            stats['same_winding_open_edges']+=1
            continue
        stats['original_opposite_open_joins']+=1
        own=(a[1][x[0]][0]['own'],b[1][y[0]][0]['own'])
        if all(own):continue
        stats['lost_joins']+=1
        lost[(x[0],y[0],*own)]+=1
        if x[3:]==y[3:]:
            compatible[(x[0],y[0],*own)]+=1
            stats['lost_identical_payload_joins']+=1
    groups=[]
    for k,n in lost.most_common():
        g,h,own_a,own_b=k
        groups.append(dict(groups=[g,h],owned=[own_a,own_b],joins=n,identical_payload=compatible[k],
                           faces=[len(a[1][g][1]),len(b[1][h][1])]))
    return dict(stats=dict(stats),same_material=a[2]==b[2],groups=groups)


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--rom',type=Path,default=geo.ROM)
    args=ap.parse_args()
    tiles=boundary.load_tiles(boundary.REPO/'native/runtime/field_areas.h')
    refs={Path(r[1]).stem:r for r in (line.split('\t') for line in geo.TABLE.read_text().splitlines() if line.startswith('mesh\t')) if r[6]=='1'}
    files=dict(geo.romfs_files(str(args.rom)))
    meshes={}
    for name in sorted({a for _,a,b,*_ in SITES}|{b for _,a,b,*_ in SITES}):
        meshes[name]=load(files,refs[name],tiles[name])
    for label,a,b,axis,coord,lo,hi in SITES:
        print(json.dumps(dict(site=label,tiles=[a,b],**compare(meshes[a],meshes[b],axis,coord,lo,hi))),flush=True)


if __name__=='__main__':main()
