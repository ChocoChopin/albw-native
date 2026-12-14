#!/usr/bin/env python3
"""Bounded original named MapActor animation declaration and target audit.

The resource declaration is not an active animation binding. Per-model
name matches are source candidates only; no native bind index, time,
curve evaluation, texture substitution, or visible state is inferred.
"""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
import math
from pathlib import Path
import struct
import sys

from dvr_tree_authored_audit import ROM, ROOT, relocated, span, u32
from dvr_tree_resource_audit import sarc
from dvr_map_texture_dependency_audit import inspect
from event_catalog import romfs_files

KINDS={8:'skeletal_animations',9:'material_animations',10:'visibility_animations'}


def digest(b):return hashlib.sha256(b).hexdigest()


def declarations(raw):
    b,c,v=relocated(raw);s=u32(raw,12);sl=u32(raw,36 if v==0x21 else 32)
    def name(p):
        if not s<=p<s+sl:raise ValueError('Animation name outside string section')
        return bytes(b[p:b.index(0,p,s+sl)]).decode('utf-8')
    def table(p,n):
        if n>65536:raise ValueError('Oversized source table')
        span(b,p,4*n)
        return [u32(b,p+4*i) for i in range(n)]
    info=inspect(raw);models=[]
    for m,p in zip(info['models'],table(*struct.unpack_from('<2I',b,c))):
        sk,n=struct.unpack_from('<2I',b,p+0x70)
        if n>4096:raise ValueError('Oversized skeleton')
        span(b,sk,0x64*n)
        bones=[dict(index=i,name=name(u32(b,sk+i*0x64+0x5c))) for i in range(n)]
        models.append(dict(index=m['index'],name=m['name'],materials=m['materials'],bones=bones))
    animations=[]
    for section,kind in KINDS.items():
        a,n=struct.unpack_from('<2I',b,c+12*section)
        for i,p in enumerate(table(a,n)):
            span(b,p,0x14)
            an=name(u32(b,p));frame=struct.unpack_from('<f',b,p+8)[0]
            if not math.isfinite(frame) or frame<0:raise ValueError('Invalid source animation length')
            elements=[]
            for j,q in enumerate(table(*struct.unpack_from('<2I',b,p+0xc))):
                span(b,q,0xc);target=name(u32(b,q));slot,typ,flags=struct.unpack_from('<HHI',b,q+4)
                candidates=[]
                if section!=10:
                    for m in models:
                        matches=[r['index'] for r in m['materials' if section==9 else 'bones'] if r['name']==target]
                        if matches:candidates.append(dict(model=m['name'],indices=matches))
                elements.append(dict(index=j,target=target,slot=slot,kind=typ,flags=f'{flags:08x}',
                                     candidates=candidates,actual_bind_index='unresolved'))
            animations.append(dict(section=kind,index=i,name=an,frame_extent=frame,header_flags=f'{u32(b,p+4):08x}',elements=elements))
    return dict(models=[dict(name=m['name'],material_count=len(m['materials']),bone_count=len(m['bones'])) for m in models],animations=animations)


def audit(files,ledger,base):
    records={r['key']:r for stage in ledger['stages'].values() for r in stage['records']['Objs'] if 'map_actor_resource' in r}
    grouped=defaultdict(list);counts=Counter();kinds=Counter();slots=Counter();rows=[];parsed={}
    for row in base['rows']:
        if row['status']!='source_metadata_verified':raise ValueError('Incomplete base resource audit')
        if any(x in row['sections'] for x in KINDS.values()):grouped[row['archive']].append(row)
    for i,(path,members) in enumerate(sorted(grouped.items())):
        _,entries=sarc(files[path]())
        for member in members:
            h=member['member_hash'];raw,=[b for k,n,b in entries if f'{k:08x}'==h]
            sha=digest(raw)
            if sha!=member['member_sha256']:raise ValueError('Source member digest changed')
            if sha not in parsed:parsed[sha]=declarations(raw)
            data=parsed[sha]
            if Counter(a['section'] for a in data['animations'])!=Counter({k:v for k,v in member['sections'].items() if k in KINDS.values()}):raise ValueError('Animation count disagrees with prior source audit')
            placements=[]
            for key in member['records']:
                r=records[key];c,=r['map_actor_resource']['candidates']
                if (c['archive'],c['member_hash'])!=(path,h):raise ValueError('Placement source identity mismatch')
                expected=r.get('map_dungeon_slot',{}).get('expected_model')
                names=[m['name'] for m in data['models']]
                if expected and expected not in names:raise ValueError('Original dungeon slot model missing')
                selected=expected or (names[0] if len(names)==1 else None)
                result=Counter()
                for a in data['animations']:
                    for e in a['elements']:
                        options=[x for x in e['candidates'] if x['model']==selected] if selected else []
                        if not selected:status='model_selection_unresolved'
                        elif not options:status='no_target_in_selected_source_model'
                        elif len(options)==1 and len(options[0]['indices'])==1:status='unique_target_in_selected_source_model'
                        else:status='ambiguous_target_in_selected_source_model'
                        result[status]+=1;counts['placement_channel_'+status]+=1
                placements.append(dict(key=key,source_model=selected,selection='verified_dungeon_suffix' if expected else 'single_declared_model' if selected else 'unresolved',channel_candidates=dict(result),active_animation='unresolved'))
            for a in data['animations']:
                counts[a['section']]+=1
                for e in a['elements']:
                    counts['source_channels']+=1;kinds[f"{a['section']}:{e['kind']}"]+=1
                    slots[f"{a['section']}:{e['kind']}:{e['slot']}"]+=1
                    if not e['candidates']:counts['source_channels_without_member_target']+=1
                    if len(e['candidates'])>1:counts['source_channels_matching_multiple_models']+=1
            counts['members']+=1;counts['placements']+=len(placements)
            rows.append(dict(archive=path,member_hash=h,member_sha256=sha,**data,placements=placements))
        if (i+1)%20==0:print(f'Animated source archives {i+1}/{len(grouped)}',file=sys.stderr,flush=True)
    counts['archives']=len(grouped);counts['distinct_payloads']=len(parsed)
    return dict(counts=dict(counts),channel_kinds=dict(kinds),channel_slots=dict(slots),rows=rows,
                scope='Exact source animation declarations and target names, conditional selected-model matches; runtime slots, bind indices, curves, texture patterns and visibility remain unresolved')


def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('--rom',type=Path,default=ROM)
    ap.add_argument('--ledger',type=Path,default=ROOT/'native-scene-sweep/coverage-ledger.json')
    ap.add_argument('--base',type=Path,default=ROOT/'native-scene-sweep/map-texture-dependency-audit.json')
    ap.add_argument('--output',type=Path,default=ROOT/'native-scene-sweep/map-animation-audit.json');a=ap.parse_args()
    base=a.base.read_bytes();ledger=a.ledger.read_bytes()
    j=audit(dict(romfs_files(str(a.rom))),json.loads(ledger),json.loads(base))
    j.update(base_sha256=digest(base),ledger_sha256=digest(ledger))
    a.output.write_text(json.dumps(j,indent=2),encoding='utf-8');print(json.dumps({k:v for k,v in j.items() if k!='rows'},indent=2));return 0


if __name__=='__main__':raise SystemExit(main())
