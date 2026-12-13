#!/usr/bin/env python3
"""Verify the two guarded runtime index-restoration rules against original ROM.

The geometry union is derived independently of the C ordinal ranges. No
replacement mesh, ROM bytes or index payload is written out.
"""
import argparse
from collections import Counter
import math
from pathlib import Path
import re
import struct

import dvr_tree_authored_audit as geo
import dvr_tree_component_scan as scan
import dvr_tree_boundary_audit as boundary

def fingerprint(raw):
    h=14695981039346656037
    for x in raw:
        h=((h^x)*1099511628211)&0xffffffffffffffff
    return h

def index_spans(raw,name,mesh):
    b,c,v=geo.relocated(raw)
    tab,count=struct.unpack_from("<2I",b,c)
    models=[geo.u32(b,tab+4*i) for i in range(count)]
    model,=[o for o in models if geo.cstr(b,geo.u32(b,o+0x84))==name]
    me=geo.u32(b,model+0x40)+mesh*0x38
    ss,ns=struct.unpack_from("<2I",b,me+0x10)
    lists=[]
    if ns:
        for i in range(ns):
            q=ss+i*0x34
            assert b[q]==0
            regs={}
            for reg,val,mask in geo.commands(b,*struct.unpack_from("<2I",b,q+0x2c)):
                regs[reg]=val
                if reg==0x25e and mask&2:assert (val>>8)&3==0
            lists.append((regs[0x227],regs[0x228]))
    else:
        co,cn=struct.unpack_from("<2I",b,model+0x68)
        assert mesh<cn
        arr,num,flag=struct.unpack_from("<3I",b,co+mesh*0x1c+16)
        assert flag>>16==65535
        lists=[struct.unpack_from("<2I",b,arr+8*j) for j in range(num)]
    out=[]
    for addr,num in lists:
        width=2 if addr>>31 else 1
        off=addr&0xfffffff
        assert num%3==0 and off+num*width<=len(raw)
        assert raw[off:off+num*width]==b[off:off+num*width]
        out.extend((off+i*width,width) for i in range(0,num,3))
    return out

def nondeg(t):
    n=geo.cross(geo.sub(t[1],t[0]),geo.sub(t[2],t[0]))
    return math.sqrt(geo.dot(n,n))>=1e-7

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--rom",type=Path,default=geo.ROM)
    args=ap.parse_args()
    source=(boundary.REPO/"native/runtime/neighbour_terrain.c").read_text()
    files=dict(geo.romfs_files(str(args.rom)))
    tiles=boundary.load_tiles(boundary.REPO/"native/runtime/field_areas.h")
    rows=[l.split("\t") for l in geo.TABLE.read_text().splitlines()
          if l.startswith("mesh\t") and l.split("\t")[6]=="1"]
    data={}
    for area,groups in (("FieldDark18",[3109,3142,3068]),("FieldDark27",[277,176,155])):
        ref,=[r for r in rows if Path(r[1]).stem==area]
        raw=geo.sarc_asset(files[ref[1]](),int(ref[2],16))
        tri,nv=geo.decode(raw,ref[3],int(ref[4]),ref[5])
        assert len(tri)==int(ref[9]) and nv==int(ref[7])
        allgroups=scan.groups(tri);ordinals={id(t):i for i,t in enumerate(tri)}
        tile=tiles[area];shift=(tile["x"],0,tile["z"])
        candidates={}
        dropped=set()
        for component in allgroups.values():
            d=scan.describe(component,tile)
            if d and not d["own"]:dropped.update(ordinals[id(t)] for t in component)
        for k in groups:
            assert not scan.describe(allgroups[k],tile)["own"]
            candidates.update((ordinals[id(t)],scan.oriented_key(t,shift,1000.))
                              for t in allgroups[k] if nondeg(t))
        m=re.search(r'\{"'+area+r'","([^"]+)",(\d+),UINT64_C\(0x([0-9a-f]+)\),(\d+),(\d+),',source)
        assert m
        model,size,hash_,mesh,count=m.groups()
        assert (model,int(size),int(hash_,16),int(mesh))==(ref[3],len(raw),fingerprint(raw),int(ref[4]))
        altered=bytes([raw[0]^1])+raw[1:]
        assert fingerprint(altered)!=int(hash_,16)
        name=area.replace("Field","").lower()
        body=re.search(r'nt_orphan_'+name+r'\[\]\s*=\s*\{(.*?)\};',source,re.S)[1]
        ranges=[(int(a),int(b)) for a,b in re.findall(r'\{(\d+),(\d+)\}',body)]
        selection=[i for a,b in ranges for i in range(a,b)]
        assert selection==sorted(set(selection)) and len(selection)==int(count)
        assert set(selection)<=dropped and set(selection)<=candidates.keys()
        spans=index_spans(raw,model,int(mesh))
        assert len(spans)==len(tri)
        # Simulate original clipping, then restoring only audited triplets.
        baseline=bytearray(raw)
        for i in dropped:
            off,w=spans[i];baseline[off+w:off+3*w]=raw[off:off+w]*2
        restored=bytearray(baseline);allowed=set()
        for i in selection:
            off,w=spans[i];original=raw[off:off+3*w]
            assert len({original[j*w:(j+1)*w] for j in range(3)})==3
            assert baseline[off:off+3*w]==original[:w]*3
            restored[off:off+3*w]=original;allowed.update(range(off,off+3*w))
        changes={i for i,(a,b) in enumerate(zip(baseline,restored)) if a!=b}
        assert changes and changes<=allowed
        assert all(restored[off:off+3*w]==raw[off:off+3*w] for off,w in (spans[i] for i in selection))
        data[area]=(Counter(candidates.values()),Counter(candidates[i] for i in selection))
        print(area,"guard matches; restored",len(selection),"original triangles; changed",len(changes),"index bytes")
    a,ka=data["FieldDark18"];b,kb=data["FieldDark27"]
    assert sum(a.values())==200 and sum(b.values())==360 and sum((a&b).values())==182
    assert ka==a-b and kb==b and ka+kb==a|b
    print("PASS: 378 oriented faces restored, all unique source coverage retained, 182 matched copies omitted.")
if __name__=="__main__":main()
