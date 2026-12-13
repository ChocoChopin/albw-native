#!/usr/bin/env python3
"""Identify plane-local decoration components in two exact room fixtures.

This is an offline candidate manifest, not runtime admission. Only selected
original mesh identities are inspected; floor furniture, separate actors,
mechanisms, ambiguous attachments and unsupported geometry stay native.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct

from dvr_wall_policy_probe import CASES,checked_planes,geo
from dvr_tree_component_scan import groups


DETAILS={
    'idr_MilkUra':((3,6,12,'m_obj_paper'),(12,84,10,'m_obj_candle_lamp'),
                   (16,114,13,'m_obj_photoUra')),
    'idr_Link':((1,1,11,'m_obj_candle_lamp'),(2,3,15,'m_obj_photo'),
                (10,41,14,'m_obj_paper'),(16,67,19,'m_window')),
}


def projected_inside(v,normal,offset,tri):
    p=geo.sub(v,tuple(x*(geo.dot(v,normal)-offset) for x in normal))
    a,b,c=tri;u=geo.sub(b,a);w=geo.sub(c,a);q=geo.sub(p,a)
    uu=geo.dot(u,u);uw=geo.dot(u,w);ww=geo.dot(w,w)
    den=uu*ww-uw*uw
    if den<=1e-12:return False
    s=(ww*geo.dot(q,u)-uw*geo.dot(q,w))/den
    t=(uu*geo.dot(q,w)-uw*geo.dot(q,u))/den
    return s>=-1e-6 and t>=-1e-6 and s+t<=1+1e-6


def attachment(vertices,planes):
    # Source-only conservative evidence: near a real wall face, above the
    # floor, compact in depth, and supported by actual triangles (not a box).
    # These tolerances are fixture candidate limits in original world units.
    if min(v[1] for v in vertices)<=.15:return None,[]
    candidates=[]
    for name,n,d,tris in planes:
        delta=[abs(geo.dot(v,n)-d) for v in vertices]
        if min(delta)>.25 or max(delta)>.65:continue
        supported=sum(any(projected_inside(v,n,d,t) for t in tris) for v in vertices)
        if supported*4<3*len(vertices):continue
        candidates.append(dict(plane=name,near=round(min(delta),5),far=round(max(delta),5),
                               support=[supported,len(vertices)]))
    return (candidates[0]['plane'] if len(candidates)==1 else None),candidates


def inspect(raw,case,evidence):
    shell,_,_=checked_planes(raw,case,evidence)
    model=case[1];b,cont,ver=geo.relocated(raw)
    table,n=struct.unpack_from('<2I',b,cont)
    m,=[p for i in range(n) for p in [geo.u32(b,table+4*i)] if geo.cstr(b,geo.u32(b,p+0x84))==model]
    mesh,nmesh=struct.unpack_from('<2I',b,m+0x40);out=[]
    for index,node,material,name in DETAILS[model]:
        row,=[x for x in evidence['meshes'] if (x['mesh'],x['node'],x['material'],x['name'])==
              (index,node,material,name)]
        if index>=nmesh or (geo.u16(b,mesh+index*0x38),geo.u16(b,mesh+index*0x38+4))!=(material,node):
            raise ValueError('Original detail identity mismatch')
        tris,_=geo.decode(raw,model,index,name);ordinal={id(t):i for i,t in enumerate(tris)}
        components=groups(tris)
        if len(tris)!=row['triangles'] or len(components)!=row['component_count']:
            raise ValueError('Detail topology diverged from compatibility audit')
        seen=[];counts={};records=[]
        for component,tt in sorted(components.items()):
            ids=sorted(ordinal[id(t)] for t in tt);seen.extend(ids)
            vertices=sorted(set(v for t in tt for v in t))
            plane,support=attachment(vertices,shell)
            counts[plane or 'native']=counts.get(plane or 'native',0)+len(ids)
            records.append(dict(component=component,source_triangle_ordinals=ids,
                                candidate_plane=plane,support=support))
        if sorted(seen)!=list(range(len(tris))):raise ValueError('Incomplete detail partition')
        out.append(dict(mesh=index,node=node,material=material,name=name,triangles=len(tris),
                        components=records,triangle_counts=counts,
                        runtime_admitted=False,requires_live_index_span=True))
    return dict(scene=case[0],model=model,member_hash=f'{case[2]:08x}',authored_unq=case[3],
                sha256=case[8],details=out)


def controls():
    wall=[('front',(0,0,-1),0,[((-2,0,0),(2,0,0),(2,4,0)),((-2,0,0),(2,4,0),(-2,4,0))])]
    v=[(-1,1,-.1),(1,1,-.1),(1,2,-.1),(-1,2,-.1)]
    assert attachment(v,wall)[0]=='front'
    assert attachment([(x,y-1,z) for x,y,z in v],wall)[0] is None
    assert attachment([(x,y,z-1) for x,y,z in v],wall)[0] is None
    assert attachment([(x+5,y,z) for x,y,z in v],wall)[0] is None
    assert attachment(v,wall+[("ambiguous",*wall[0][1:])])[0] is None
    # Bounding box overlaps but real face contains an opening.
    opening=[('front',(0,0,-1),0,[((-2,0,0),(-1.5,0,0),(-1.5,4,0)),
                                 ((1.5,0,0),(2,0,0),(1.5,4,0))])]
    assert attachment(v,opening)[0] is None


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--rom',type=Path,default=geo.ROM)
    p.add_argument('--audit',type=Path,default=geo.ROOT/'native-scene-sweep/interior-wall-audit.json')
    p.add_argument('--output',type=Path)
    args=p.parse_args();controls()
    audit=json.loads(args.audit.read_text(encoding='utf-8'));files=dict(geo.romfs_files(str(args.rom)))
    result=[]
    for case in CASES:
        if not case[-1]:continue
        evidence,=[r for r in audit if r['scene']==case[0] and r['model']==case[1]]
        raw=geo.sarc_asset(files[evidence['archive']](),case[2])
        if hashlib.sha256(raw).hexdigest()!=case[8]:raise ValueError('Detail resource identity mismatch')
        r=inspect(raw,case,evidence);result.append(r)
        for detail in r['details']:
            print(r['model'],detail['mesh'],detail['name'],len(detail['components']),detail['triangle_counts'])
    if args.output:args.output.write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')
    print('Six attachment controls passed; source components only, no runtime admission')


if __name__=='__main__':main()
