#!/usr/bin/env python3
"""Bounded source proof for the named MapActor kind-6 texture pattern.

Checks declared dictionary and packed step keys against original bytes. The
source target name being absent is not proof of a native unbound sentinel,
and no live evaluator result, active binding, or draw is claimed.
"""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import struct

from dvr_tree_authored_audit import ROM, ROOT, relocated, span, u32
from dvr_tree_resource_audit import sarc
from dvr_map_texture_dependency_audit import inspect
from event_catalog import romfs_files


def sha(b):return hashlib.sha256(b).hexdigest()


def pattern(raw,animation_index,element_index):
    b,c,v=relocated(raw);s=u32(raw,12);sl=u32(raw,36 if v==0x21 else 32)
    def name(ptr):
        if not s<=ptr<s+sl:raise ValueError('Pattern string outside strings')
        return bytes(b[ptr:b.index(0,ptr,s+sl)]).decode('utf-8')
    def item(p,n,i):
        if not 0<=i<n<=65536:raise ValueError('Invalid table index')
        span(b,p,4*n);return u32(b,p+4*i)
    a=item(*struct.unpack_from('<2I',b,c+9*12),animation_index)
    q=item(*struct.unpack_from('<2I',b,a+0xc),element_index)
    span(b,a,0x20);span(b,q,0x10)
    target=name(u32(b,q));slot,kind,flags=struct.unpack_from('<HHI',b,q+4)
    if (kind,slot,flags)!=(6,13,0xe00):raise ValueError('Unexpected pattern layout')
    p=u32(b,q+0xc);span(b,p,0x24)
    start,end=struct.unpack_from('<2f',b,p)
    interpolation,encoding,count=struct.unpack_from('<BBH',b,p+0xc)
    scale,bias,frame_scale,inv_extent=struct.unpack_from('<4f',b,p+0x10)
    if (interpolation,encoding,count)!=(0,7,2) or b[p+8:p+0xc]!=b'\0'*4:
        raise ValueError('Unexpected packed step curve')
    names_ptr,n=struct.unpack_from('<2I',b,a+0x18)
    if n!=2:raise ValueError('Unexpected pattern dictionary size')
    names=[name(item(names_ptr,n,j)) for j in range(n)]
    key_ptr=u32(b,p+0x20);span(b,key_ptr,count*4)
    keys=[]
    f32=lambda x:struct.unpack('<f',struct.pack('<f',x))[0]
    for j in range(count):
        word=u32(b,key_ptr+4*j)
        frame=f32(start+f32((word&0xfff)*frame_scale))
        value=f32(bias+f32((word>>12)*scale))
        index=int(value)
        if not 0<=index<n:raise ValueError('Invalid packed pattern key')
        keys.append(dict(word=f'{word:08x}',frame=frame,value=value,index=index,texture=names[index]))
    if [x['frame'] for x in keys]!=[0.0,10.0] or [x['index'] for x in keys]!=[0,1] or (start,end)!=(0.0,10.0):
        raise ValueError('Unexpected pattern key sequence')
    textures=inspect(raw)['textures'];suppliers=[]
    for n in names:
        candidates=[t for t in textures if t['name']==n]
        if len(candidates)!=1:raise ValueError('Nonunique local pattern texture')
        suppliers.append(candidates[0])
    if len({t['identity'] for t in suppliers})!=2:raise ValueError('Identical pattern payloads')
    return dict(animation=name(u32(b,a)),target=target,slot=slot,kind=kind,flags=f'{flags:08x}',
                dictionary=names,interpolation=interpolation,encoding=encoding,extent=[start,end],
                value_scale=scale,value_bias=bias,frame_scale=frame_scale,inverse_extent=inv_extent,
                keys=keys,local_texture_candidates=suppliers)


def audit(files,animation):
    channels=[(r,a,e) for r in animation['rows'] for a in r['animations'] for e in a['elements'] if e['kind']==6]
    if len(channels)!=70 or len({r['archive'] for r,a,e in channels})!=70:
        raise ValueError('Unexpected kind-6 coverage')
    cache={};patterns={};rows=[];counts=Counter()
    for r,a,e in channels:
        path=r['archive'];_,entries=sarc(files[path]());matches=[b for k,n,b in entries if f'{k:08x}'==r['member_hash']]
        if len(matches)!=1:raise ValueError('Missing or ambiguous pattern member')
        raw=matches[0];digest=sha(raw)
        if digest!=r['member_sha256']:raise ValueError('Pattern member digest changed')
        if digest not in patterns:patterns[digest]=pattern(raw,a['index'],e['index'])
        p=patterns[digest]
        if p['target']!=e['target'] or p['animation']!=a['name']:raise ValueError('Pattern identity mismatch')
        targets=[];texture_users=[]
        for k,n,b in entries:
            if b[:4]!=b'BCH\0':continue
            h=sha(b)
            if h not in cache:cache[h]=inspect(b)
            for m in cache[h]['models']:
                for mat in m['materials']:
                    ref=dict(member_hash=f'{k:08x}',model=m['name'],material=mat['name'],material_index=mat['index'])
                    if mat['name']==p['target']:targets.append(ref)
                    names=[t['name'] for t in mat['refs'] if t['name'] in p['dictionary']]
                    if names:texture_users.append(dict(**ref,textures=names))
        counts['archives']+=1;counts['target_matches']+=len(targets);counts['static_texture_users']+=len(texture_users)
        if not targets:counts['archives_without_exact_target']+=1
        rows.append(dict(archive=path,member_hash=r['member_hash'],member_sha256=digest,
                         exact_same_archive_target_candidates=targets,static_same_archive_texture_users=texture_users,
                         runtime_bind_index='unresolved',runtime_pattern_state='unresolved'))
    counts['unique_pattern_payloads']=len(patterns);counts['inspected_unique_bch_payloads']=len(cache)
    return dict(counts=dict(counts),patterns=patterns,rows=rows,
                scope='Original source declarations, packed mode-7 step keys and exact same-stage model/material names. No live evaluator or binding proof.')


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--rom',type=Path,default=ROM)
    ap.add_argument('--animation',type=Path,default=ROOT/'native-scene-sweep/map-animation-audit.json')
    ap.add_argument('--output',type=Path,default=ROOT/'native-scene-sweep/map-texture-pattern-audit.json');a=ap.parse_args()
    data=a.animation.read_bytes();j=audit(dict(romfs_files(str(a.rom))),json.loads(data));j['animation_sha256']=sha(data)
    a.output.write_text(json.dumps(j,indent=2),encoding='utf-8');print(json.dumps({k:v for k,v in j.items() if k!='rows'},indent=2));return 0


if __name__=='__main__':raise SystemExit(main())
