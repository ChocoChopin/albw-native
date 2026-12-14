#!/usr/bin/env python3
"""Audit original constructor model ownership for animated multi-model map actors.

Source constructor path only. A constructor-owned component is not proof of
an active draw or animation. Later changes to the actor remain unresolved.
"""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import struct

from dvr_tree_authored_audit import ROOT
from extract_code import EU_SHA1


def proof(code):
    if hashlib.sha1(code).hexdigest()!=EU_SHA1:
        raise ValueError('Unexpected EU executable')
    branches={0x60599c:0x279868,0x606ad0:0x279868,0x60b17c:0x505b44,
              0x60a8a0:0x505724,0x279a50:0x277d10,0x279a64:0x278c08,
              0x279a78:0x278158,0x279a8c:0x279018,0x1ba354:0x5333d8,
              0x1ba428:0x2c2cdc,0x505bb4:0x5055dc,0x505bdc:0x5055dc,
              0x505c00:0x5055dc,0x505ce8:0x169608,0x505cfc:0x16a02c}
    for a in (0x2798f8,0x279918,0x279938,0x279958,0x279978,0x2799a8):branches[a]=0x69185c
    for a in (0x2799cc,0x2799f4):branches[a]=0x6916c8
    for base,lookup,model,loads,binds in (
        (0x278164,0x27823c,0x278294,(0x278338,0x2783e8,0x278490),(0x278354,0x2783fc,0x2784a4)),
        (0x278c14,0x278cc8,0x278d2c,(0x278dd0,0x278e78,0x278f1c),(0x278de4,0x278e8c,0x278f30)),
        (0x279024,0x2790fc,0x27915c,(0x279200,0x2792ac,0x279350,0x279594),(0x27921c,0x2792c0,0x279364,0x2795a8))):
        branches.update({base:0x1ba1ec,lookup:0x5333d8,model:0x2c2cdc})
        branches.update({a:0x169608 for a in loads})
        branches.update({a:0x16a02c for a in binds})
    words={0x1ba340:0xe59010c8,0x1ba344:0xe3510001,0x1ba34c:0x159512bc,
           0x1ba42c:0xe584040c,0x27998c:0x13a07003,0x2799b0:0x13a07004,
           0x2799d8:0x13a07002,0x2799fc:0x13a07001,0x279a00:0xe5c574ab,
           0x278298:0xe5840494,0x278328:0xe5840498,0x2783d8:0xe584049c,0x278480:0xe58404a0,
           0x278d30:0xe5840494,0x278dc0:0xe5840498,0x278e74:0xe584049c,0x278f18:0xe58404a0,
           0x279160:0xe5840494,0x2791f0:0xe5840498,0x27929c:0xe584049c,0x279340:0xe58404a0,
           0x279584:0xe58404a4,0x27959c:0xe5943494,
           0x60a884:0xe3a03000,0x60a888:0xe1a02003,0x60a8a8:0xe5840410,0x60a8ac:0xe5841414,
           0x505858:0xe59010c8,0x505860:0xe1510008,0x505864:0x859000d0,0x50586c:0x87900108,
           0x505bb8:0xe5840410,0x505be0:0xe5840414,0x505c10:0xe8820401,
           0x505c90:0xe584041c,0x505cf4:0xe5943410}
    strings={0x279b0c:'dgn_WaterSurfaceEnt',0x279b20:'dgn_WaterSurfaceB1Na',
             0x279b38:'dgn_WaterSurfaceB1Nb',0x279b50:'dgn_WaterSurfaceB1Nc',
             0x279b68:'dgn_HagureSurfaceB3',0x279b7c:'WaterSurface_33',
             0x279b8c:'dgn_WaterSurfaceMain',0x279ba4:'dgn_',0x278530:'%sWave',
             0x278538:'%s_switch',0x278fe0:'%sWave',0x278fe8:'%s_switch',
             0x2793ec:'%sWave',0x2793f4:'%s_switch',0x279400:'%s_StampSwitch',
             0x505d74:'vr_Hera_Cloud',0x505d88:'vr_Hera',0x505d90:'vr_Hera_mountain'}
    def word(a):return struct.unpack_from('<I',code,a-0x100000)[0]
    for a,b in branches.items():
        w=word(a)
        if w&0xe000000!=0xa000000 or a+8+4*((w&0xffffff)-((w&0x800000)<<1))!=b:
            raise ValueError(f'Unexpected original branch at {a:x}')
    for a,w in words.items():
        if word(a)!=w:raise ValueError(f'Unexpected original instruction at {a:x}')
    for a,s in strings.items():
        if code[a-0x100000:a-0x100000+len(s)+1]!=s.encode()+b'\0':
            raise ValueError(f'Unexpected original string at {a:x}')
    return dict(sha1=EU_SHA1,checked_branches=len(branches),checked_words=len(words),checked_strings=len(strings))


def constructor(nme,profile,names):
    if profile in ('MapSurfaceFloor','MapSurfaceRoom'):
        exact={'dgn_WaterSurfaceEnt','dgn_WaterSurfaceB1Na','dgn_WaterSurfaceB1Nb',
               'dgn_WaterSurfaceB1Nc','dgn_HagureSurfaceB3'}
        kind=3 if nme in exact else 4 if nme=='WaterSurface_33' else 2 if 'dgn_WaterSurfaceMain' in nme else 1 if 'dgn_' in nme else 0
        if kind not in (1,2,3):raise ValueError(f'Unsupported water variant {nme}')
        components={0x40c:nme,0x494:nme+'Wave'}
        binds=[(0x498,nme,0x40c),(0x49c,nme+'_switch',0x40c),(0x4a0,nme+'Wave_switch',0x494)]
        if kind==2:binds.append((0x4a4,nme+'_StampSwitch',0x494))
        return kind,components,binds
    if profile=='MapVRSky' and nme=='vr_Sky':
        return None,{0x410:names[0]},[]
    if profile=='MapVRHera' and nme=='vr_Hera':
        return None,{0x410:'vr_Hera_Cloud',0x414:'vr_Hera',0x418:'vr_Hera_mountain'},[(0x41c,'vr_Hera_Cloud',0x410)]
    raise ValueError(f'Unsupported profile {profile}/{nme}')


def audit(ledger,animation):
    records={r['key']:r for s in ledger['stages'].values() for r in s['records']['Objs']}
    counts=Counter();rows=[]
    for row in animation['rows']:
        names=[m['name'] for m in row['models']]
        for p in row['placements']:
            if p['source_model'] is not None:continue
            r=records[p['key']];nme=r['original']['NME'];profile=r['factory_candidate']['name']
            c,=r['map_actor_resource']['candidates']
            if (c['archive'],c['member_hash'])!=(row['archive'],row['member_hash']):raise ValueError('Member identity mismatch')
            kind,components,binds=constructor(nme,profile,names)
            selected=[];bindings=[];seen=set()
            for offset,name in components.items():
                if names.count(name)!=1:raise ValueError(f'Nonunique component {name}')
                selected.append(dict(actor_offset=hex(offset),model=name,source_index=names.index(name)))
            for offset,anim,modeloffset in binds:
                matching=[a for a in row['animations'] if a['name']==anim and a['section']=='material_animations']
                if len(matching)!=1:raise ValueError(f'Nonunique animation {anim}')
                a,=matching;model=components[modeloffset];seen.add(anim);channels=[]
                for e in a['elements']:
                    opt=[x for x in e['candidates'] if x['model']==model]
                    status='unique_source_target' if len(opt)==1 and len(opt[0]['indices'])==1 else 'absent_source_target' if not opt else 'ambiguous_source_target'
                    channels.append(dict(index=e['index'],target=e['target'],status=status,indices=opt[0]['indices'] if len(opt)==1 else []))
                    counts[status]+=1
                bindings.append(dict(actor_offset=hex(offset),animation=anim,source_animation_index=a['index'],model=model,model_offset=hex(modeloffset),channels=channels,conditional=(offset==0x4a4)))
            unmatched=[a['name'] for a in row['animations'] if a['name'] not in seen]
            counts['placements']+=1;counts['components']+=len(selected);counts['constructor_animation_requests']+=len(bindings)
            counts['animations_without_initial_request']+=len(unmatched);counts['channels_without_initial_request']+=sum(len(a['elements']) for a in row['animations'] if a['name'] not in seen)
            counts['declared_models_without_initial_component']+=len(set(names)-set(components.values()))
            counts[f'profile_{profile}']+=1
            if kind is not None:counts[f'water_subtype_{kind}']+=1
            rows.append(dict(key=p['key'],archive=row['archive'],member_hash=row['member_hash'],member_sha256=row['member_sha256'],profile=profile,nme=nme,water_subtype=kind,components=selected,animation_requests=bindings,other_declared_models=sorted(set(names)-set(components.values())),other_declared_animations=unmatched,actual_active_state='unresolved'))
    if counts['placements']!=13:raise ValueError(f'Expected 13 unresolved multi-model placements, got {counts}')
    return dict(counts=dict(counts),rows=rows,scope='Original constructor source selection and animation requests only; later model creation, visibility, active binding, time and runtime draws unresolved')


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--code',type=Path,default=ROOT/'albw-native/build/rom/eu_code.bin')
    ap.add_argument('--ledger',type=Path,default=ROOT/'native-scene-sweep/coverage-ledger.json')
    ap.add_argument('--animation',type=Path,default=ROOT/'native-scene-sweep/map-animation-audit.json')
    ap.add_argument('--output',type=Path,default=ROOT/'native-scene-sweep/map-multimodel-audit.json');a=ap.parse_args()
    lb=a.ledger.read_bytes();ab=a.animation.read_bytes();j=audit(json.loads(lb),json.loads(ab))
    j.update(original_proof=proof(a.code.read_bytes()),ledger_sha256=hashlib.sha256(lb).hexdigest(),animation_sha256=hashlib.sha256(ab).hexdigest())
    a.output.write_text(json.dumps(j,indent=2),encoding='utf-8');print(json.dumps({k:v for k,v in j.items() if k!='rows'},indent=2))
    return 0


if __name__=='__main__':raise SystemExit(main())
