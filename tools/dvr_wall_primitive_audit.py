#!/usr/bin/env python3
"""Map original wall plane triangles to exact native source index ranges.

The source range audit is independent of live visibility. The verifier takes
an actual submitted byte span plus its independently verified resource-relative
offset; it does not infer offset or resource identity from a model name/hash.
No renderer changes, GPU work, or gameplay mutations.
"""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import struct

import dvr_tree_authored_audit as geo
from dvr_interior_wall_audit import CASES, vertical_planes
from dvr_tree_resource_audit import sarc


SHELL={'m_wall','m_wallUra','m_wall0','m_wall0_out'}


def source_lists(b,model,mesh):
    """Return original culling table and raw submesh draw list independently."""
    cu=geo.u32(b,model+0x68);cn=geo.u32(b,model+0x6c)
    i=(mesh-geo.u32(b,model+0x40))//0x38
    if i>=cn:raise ValueError('No original cull entry')
    q=cu+i*0x1c;arr,num=struct.unpack_from('<2I',b,q+0x10)
    if not 0<num<=255:raise ValueError('Unsupported native list count')
    geo.span(b,arr,num*8)
    cull=[struct.unpack_from('<2I',b,arr+8*j) for j in range(num)]
    sub,nsub=struct.unpack_from('<2I',b,mesh+0x10);raw=[]
    for j in range(nsub):
        s=sub+j*0x34;regs={};primitive=0
        if b[s]!=0:raise ValueError('Not a static unskinned source mesh')
        for reg,val,mask in geo.commands(b,*struct.unpack_from('<2I',b,s+0x2c)):
            regs[reg]=val
            if reg==0x25e and mask&2:primitive=(val>>8)&3
        if primitive!=0 or 0x227 not in regs or 0x228 not in regs:
            raise ValueError('Unsupported raw submesh draw')
        raw.append((regs[0x227],regs[0x228]))
    return cull,raw


def rows_for(b,entries):
    rows=[];ordinal=0
    for word,count in entries:
        width=2 if word>>31 else 1;start=word&0x0fffffff
        if count<=0 or count%3:raise ValueError('Non-triangle source list')
        geo.span(b,start,count*width);data=bytes(b[start:start+count*width])
        rows.append(dict(offset=start,index_width=width,count=count,triangle_start=ordinal,
                         triangle_count=count//3,sha256=hashlib.sha256(data).hexdigest()))
        ordinal+=count//3
    return rows


def match_span(b,rows,offset,width,count,data):
    """Exact contiguous, triangle-aligned source range, including merged lists.

    `offset` must come from a proven original resource allocation mapping,
    not the PICA word alone. Reject copies with unknown mapping, reorderings,
    ambiguous/overlapping source intervals, partial triangles and changed bytes.
    """
    if width not in (1,2) or count<=0 or count%3 or len(data)!=width*count:
        raise ValueError('Invalid submitted triangle span')
    geo.span(b,offset,len(data))
    if bytes(b[offset:offset+len(data)])!=data:raise ValueError('Submitted bytes differ from source')
    cursor=offset;end=offset+len(data);out=[]
    while cursor<end:
        candidates=[r for r in rows if r['index_width']==width and r['offset']<=cursor<r['offset']+r['count']*width]
        if len(candidates)!=1:raise ValueError('Unowned or ambiguous primitive span')
        r=candidates[0];n=min(end,r['offset']+r['count']*width)-cursor
        delta=cursor-r['offset'];stride=3*width
        if delta%stride or n%stride:raise ValueError('Partial source triangle')
        first=r['triangle_start']+delta//stride
        out.extend(range(first,first+n//stride));cursor+=n
    return out


def analyze(raw,model,mesh_no,material):
    b,c,ver=geo.relocated(raw);tab,n=struct.unpack_from('<2I',b,c)
    if ver!=0x21:raise ValueError('Unexpected original BCH version')
    m,=[v for i in range(n) for v in [geo.u32(b,tab+i*4)] if geo.cstr(b,geo.u32(b,v+0x84))==model]
    if geo.u32(b,m+0x74):raise ValueError('Skinned model excluded')
    mesh=geo.u32(b,m+0x40)+mesh_no*0x38
    cull,sub=source_lists(b,m,mesh);source=sub or cull
    sr,cr=rows_for(b,source),rows_for(b,cull)
    # The geometry decoder uses the submesh commands when present, else
    # the cull entries. Independently prove that every cull triangle maps
    # to exactly that same ordered source stream; no ordinal guessing.
    mapped=[]
    for r in cr:
        a=r['offset'];z=a+r['count']*r['index_width']
        mapped.extend(match_span(b,sr,a,r['index_width'],r['count'],bytes(b[a:z])))
    ts,_=geo.decode(raw,model,mesh_no,material)
    if mapped!=list(range(len(ts))):raise ValueError('Raw/list triangle provenance mismatch')
    planes=vertical_planes(ts);labels={i:f"{p['axis']}={p['coordinate']}/{p['facing']}" for p in planes for i in p['source_triangle_ordinals']}
    for r in cr:
        i=r['triangle_start'];n=r['triangle_count'];hist=Counter(labels.get(j,'nonplanar_or_unclassified') for j in range(i,i+n))
        r.update(planes=dict(hist),mixed_plane=len(hist)>1)
    return b,sr,dict(model=model,mesh=mesh_no,material=material,triangles=len(ts),source_ranges=sr,
                     original_cull_ranges=cr,raw_submesh_draws=len(sub),
                     source_ordinal_provenance='verified',actual_submitted_ranges='unresolved',
                     primitive_planes=planes)


def selftest(b,rows):
    # Exact complete list and triangle-aligned subrange must map, while
    # wrong bytes, width, partial triangles and overlap must fail closed.
    r=rows[0];a=r['offset'];w=r['index_width'];n=r['count'];data=bytes(b[a:a+n*w]);checks=0
    assert match_span(b,rows,a,w,n,data)==list(range(r['triangle_start'],r['triangle_start']+n//3));checks+=1
    assert match_span(b,rows,a,w,3,data[:3*w])==[r['triangle_start']];checks+=1
    for args in ((rows,a,w,n,bytes([data[0]^1])+data[1:]),
                 (rows,a+w,w,3,bytes(b[a+w:a+4*w])),
                 (rows,a,w,1,data[:w]),(rows+[r],a,w,3,data[:3*w]),
                 (rows,a,3,3,bytes(b[a:a+9]))):
        try:match_span(b,*args)
        except ValueError:checks+=1
        else:raise AssertionError('Invalid submitted primitive span accepted')
    if len(rows)>1:
        s=rows[1]
        if s['offset']==a+n*w and s['index_width']==w:
            count=n+s['count'];expected=list(range(r['triangle_start'],s['triangle_start']+s['triangle_count']))
            assert match_span(b,rows,a,w,count,bytes(b[a:a+count*w]))==expected;checks+=1
    return checks


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--rom',type=Path,default=geo.ROM)
    p.add_argument('--interior',type=Path,default=geo.ROOT/'native-scene-sweep/interior-wall-audit.json')
    p.add_argument('--output',type=Path,default=geo.ROOT/'native-scene-sweep/wall-primitive-audit.json')
    a=p.parse_args();source=json.loads(a.interior.read_text(encoding='utf-8'));files=dict(geo.romfs_files(str(a.rom)))
    archives={};results=[];checks=0
    for r in source:
        archive=r['archive']
        if archive not in archives:archives[archive]=sarc(files[archive]())[1]
        raw,=[v for h,n,v in archives[archive] if h==int(r['member_hash'],16)]
        if hashlib.sha256(raw).hexdigest()!=r['sha256']:raise ValueError('Source asset changed')
        for m in r['meshes']:
            if m['name'] not in SHELL:continue
            b,rows,e=analyze(raw,r['model'],m['mesh'],m['name']);checks+=selftest(b,rows)
            e.update(archive=archive,member_hash=r['member_hash'],sha256=r['sha256'],
                     authored_unq=r['authored_actor']['UNQ'],material_index=m['material'],node=m['node'],
                     mechanism_excluded=r['model'].endswith('FallWall'))
            results.append(e)
            print(r['model'],m['mesh'],m['name'],len(e['original_cull_ranges']),'ranges',e['triangles'],'triangles',
                  sum(x['mixed_plane'] for x in e['original_cull_ranges']),'mixed ranges')
    if len(results)!=6:raise ValueError('Unexpected selected shell mesh inventory')
    a.output.write_text(json.dumps(dict(results=results,host_checks=checks,actual_runtime_receipts=0),indent=2),encoding='utf-8')
    print('PASS:',len(results),'source meshes;',checks,'exact span and rejection checks; no runtime producer receipt')
    return 0


if __name__=='__main__':raise SystemExit(main())
