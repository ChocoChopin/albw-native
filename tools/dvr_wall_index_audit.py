#!/usr/bin/env python3
"""Verify source triangle ordinals against actual native BCH draw indices.

Runs the pure C plan with original source bytes. No asset data is written to
Git. Tests direct, unskinned, single-submesh shell draws only; a runtime
visible-list path must first prove the exact same submitted index stream.
"""
import argparse
import json
from pathlib import Path
import struct
import subprocess

from dvr_wall_policy_probe import CASES, checked_planes, geo


def native_index_stream(raw, case, evidence):
    checked_planes(raw, case, evidence)
    _,name,_,_,mesh,node,material,matname,_,admitted=case
    if not admitted:
        raise ValueError('unadmitted source shell')
    b,cont,ver=geo.relocated(raw)
    table,n=struct.unpack_from('<2I',b,cont)
    model,=[p for i in range(n) for p in [geo.u32(b,table+4*i)]
            if geo.cstr(b,geo.u32(b,p+0x84))==name]
    off=geo.u32(b,model+0x40)+mesh*0x38
    ss,ns=struct.unpack_from('<2I',b,off+0x10)
    if ver!=0x21 or ns!=1 or b[ss]!=0 or geo.u32(b,model+0x74):
        raise ValueError(f'{name}: unsupported direct/submesh skin route')
    regs={};prim=0;kicks=[]
    for reg,val,mask in geo.commands(b,*struct.unpack_from('<2I',b,ss+0x2c)):
        regs[reg]=val
        if reg==0x25e and mask&2:prim=(val>>8)&3
        if reg==0x22f and val&1:kicks.append((regs[0x227],regs[0x228],prim))
    if len(kicks)!=1:
        raise ValueError(f'{name}: expected one native indexed draw, got {kicks}')
    addr,count,prim=kicks[0];width=2 if addr>>31 else 1
    if prim!=0 or count%3 or count>1536:
        raise ValueError(f'{name}: unsupported primitive/count')
    data=geo.span(b,addr&0xfffffff,count*width)
    row,=[m for m in evidence['meshes'] if (m['mesh'],m['node'],m['material'],m['name'])==
          (mesh,node,material,matname)]
    planes=row['vertical_planes'];mapping=[-1]*(count//3)
    for p,plane in enumerate(planes):
        for i in plane['source_triangle_ordinals']:
            if mapping[i]!=-1:raise ValueError('duplicate triangle')
            mapping[i]=p
    if -1 in mapping or len(mapping)!=row['triangles']:
        raise ValueError('incomplete native index partition')
    fingerprint=14695981039346656037
    for v in data:fingerprint=((fingerprint^v)*1099511628211)&0xffffffffffffffff
    return data,count,width,planes,mapping,fingerprint


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--rom',type=Path,default=geo.ROM)
    ap.add_argument('--audit',type=Path,default=geo.ROOT/'native-scene-sweep/interior-wall-audit.json')
    ap.add_argument('--probe',required=True,type=Path)
    args=ap.parse_args()
    audit=json.loads(args.audit.read_text(encoding='utf-8'));files=dict(geo.romfs_files(str(args.rom)))
    lines=[];tests=[]
    for case in CASES:
        if not case[-1]:continue
        scene,name,member,*_=case
        evidence,=[r for r in audit if r['scene']==scene and r['model']==name]
        raw=geo.sarc_asset(files[evidence['archive']](),member)
        data,count,width,planes,mapping,fingerprint=native_index_stream(raw,case,evidence)
        print(f'{name}: {count} original indices ({width*8}-bit), {len(planes)} planes, fingerprint {fingerprint:016x}')
        # Every single obstructing plane and all planes together. The exact
        # original bytes are supplied to C, and changed-byte fallback is
        # tested for every case in the C probe.
        for selected in range(len(planes)+1):
            alpha=[.28 if selected==p or selected==len(planes) else 1. for p in range(len(planes))]
            depths=list(range(len(planes)))
            tests.append((name,selected,mapping,alpha,depths))
            lines.extend((f'{count} {width} {len(planes)}', ' '.join(map(str,data)),
                          ' '.join(map(str,mapping)), ' '.join(f'{a} {d}' for a,d in zip(alpha,depths)),
                          f'{fingerprint:016x}'))
    result=subprocess.run([str(args.probe.resolve())],text=True,check=True,capture_output=True,
                          input=str(len(tests))+'\n'+'\n'.join(lines)+'\n')
    output=result.stdout.splitlines()
    if len(output)!=len(tests):raise ValueError('missing C result')
    for line,(name,selected,mapping,alpha,depths) in zip(output,tests):
        n,opaque,*items=line.split();n,opaque=int(n),int(opaque)
        seen=[];opaque_order=[];transparent_order=[]
        if len(items)!=n or not 0<=opaque<=n:raise ValueError('span count')
        for i,item in enumerate(items):
            first,count,plane,opacity=item.split(':');first,count,plane=int(first),int(count),int(plane)
            assert first%3==count%3==0 and count>0 and first+count<=3*len(mapping)
            span=list(range(first//3,(first+count)//3))
            assert all(mapping[j]==plane for j in span) and float(opacity)==alpha[plane]
            assert (i<opaque)==(alpha[plane]==1.)
            seen.extend(span)
            if i<opaque:opaque_order.extend(span)
            else:transparent_order.append(depths[plane])
        assert sorted(seen)==list(range(len(mapping)))
        assert opaque_order==[i for i,p in enumerate(mapping) if alpha[p]==1.]
        assert transparent_order==sorted(transparent_order,reverse=True)
        print(f'{name} fade={selected}: {n} original index spans ({opaque} opaque), every triangle exactly once')
    print(f'{len(tests)}/{len(tests)} exact native index plans and fallback controls passed; GPU integration untested')


if __name__=='__main__':main()
