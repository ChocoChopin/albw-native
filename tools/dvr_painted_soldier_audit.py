#!/usr/bin/env python3
"""Original MojSoliderPaint constructor, mode-6 texture pattern and stage inputs.

Read-only audit; does not launch, change fixtures, or admit a retained actor.
The similarly named MojHyruleSoliderPaint is a distinct native profile.
"""
from collections import Counter
import hashlib
import json
import struct

from dvr_actor_condition_audit import original_gate
from dvr_map_animation_audit import declarations
from dvr_map_texture_dependency_audit import inspect
from dvr_tree_authored_audit import ROOT, ROM, relocated, span, u32
from dvr_tree_resource_audit import sarc
from event_catalog import romfs_files, byaml
from gen_field_areas import sarc_hash


def sha(b):return hashlib.sha256(b).hexdigest()


def constructor(code):
    original_gate(code)
    def w(a):return struct.unpack_from('<I',code,a-0x100000)[0]
    words={0x27ad8c:0xe59d1034,0x27ad90:0xe1c513b4,
           0x693508:298,0x5ce604:0x693508,0x5ce608:0x606b9c,
           0x5ce60c:0x75dcec,0x5ce618:0x70c238,0x5ce5a0:0xebef33dd,
           0x5ce5b0:0xe59f0060,0x5ce5b4:0xe28f1060,0x5ce5bc:0xe5801004,
           0x606ba4:0xe3a00e49,0x606bbc:0xeaf3066c,
           0x2c85ec:0xe3a03000,0x2c85f0:0xe1a02003,0x2c85f4:0xe1a01009,
           0x2c8608:0xebfa1786,0x2c860c:0xe5840430,0x2c8630:0xebfa8731,
           0x2c8638:0xe584c480,0x2c863c:0xe59402d0,0x2c8640:0xe59f2330,
           0x2c8644:0xe3a01000,0x2c8648:0xe59031c8,0x2c8650:0xebfa83ec,
           0x2c8978:0x70c238,0x2c8b14:0xe1d802f8,0x2c8b18:0xe5941484,
           0x2c8b20:0xe3500000,0x2c8b24:0xb1a00002,0x2c8b2c:0xe1510000,
           0x2c8b30:0xb1a00001,0x2c8b38:0xe5941480,0x2c8b3c:0xe5910014,
           0x2c8b50:0x1d800a02,0x2c8b54:0x15c09026,
           0x2c8b68:0xe1d403b8,0x2c8b6c:0xe3500000,0x2c8b7c:0xeb0e6a22,
           0x2c8b8c:0xebfffde4,0x2c8b90:0xe1d803b2,0x2c8b94:0xe3500000,
           0x2c8ba4:0xeb0b0007,0x2c8bac:0x15c492d7,
           0x2c8330:0xe5900480,0x2c8334:0xebfa85d1,0x2c833c:0xe5941430,
           0x2c8348:0xebfa82d3,0x2c839c:0xe19200d4,0x2c83a4:0xe3500000,
           0x2c83a8:0x13500002,0x2c83ac:0x13500003,0x2c83b0:0xe5940430,
           0x2c83bc:0xe3a01000,0x2c83c0:0xea081c22,0x2c83c4:0xe3a01001,
           0x2c83c8:0xeb081c20}
    strings={0x5ce5f4:'MojSoliderPaint',0x5ce61c:'SoliderPaint',0x2c8990:'cState_Appear',
             0x2c89a4:'cState_Disappear',0x2c89b8:'cState_ChangeAppear',
             0x2c89cc:'cState_ChangeAppearWait',0x2c89e4:'cState_Erase'}
    for a,v in words.items():
        if w(a)!=v:raise ValueError(f'Original soldier constructor differs at {a:x}')
    for a,s in strings.items():
        if code[a-0x100000:a-0x100000+len(s)+1]!=s.encode()+b'\0':
            raise ValueError(f'Original soldier name differs at {a:x}')
    return dict(words={hex(k):hex(v) for k,v in words.items()},strings={hex(k):v for k,v in strings.items()},
                factory='00606b9c -> EU002c8574',profile=298,model_slot=0,
                model_instance='actor+0x430',material_animator='actor+0x480',
                animation_request='SoliderPaint, animator index0, factory+0x1c8 ResFile',
                initial_frame='signed spawn ARG0 clamped to animator length',
                initial_state='actor+0x38 (copied spawn+0x34 ARG7) nonzero selects state1 instead of0',
                secondary='nonzero spawn ARG6 and actor category/id predicate true sets actor+0x2d7',
                visibility='state byte actor+0x410 equal0/2/3 calls 004cf450 with1; others0')


def curve(raw):
    b,c,v=relocated(raw);meta=inspect(raw);decl=declarations(raw)
    models=decl['models'];anims=decl['animations']
    if models!=[dict(name='SoliderPaint',material_count=1,bone_count=0)] or len(anims)!=1:
        raise ValueError('Unexpected painted model/animation count')
    a=u32(b,u32(b,c+9*12));q=u32(b,u32(b,a+12));p=u32(b,q+12)
    span(b,a,32);span(b,q,16);span(b,p,36)
    if (struct.unpack_from('<HHI',b,q+4),struct.unpack_from('<2f',b,p),struct.unpack_from('<BBH',b,p+12))!=((13,6,0xe00),(0.,5.),(0,6,6)):
        raise ValueError('Unexpected mode6 step curve layout')
    if b[p+8:p+12]!=b'\0'*4 or struct.unpack_from('<3f',b,p+16)!=(1.,0.,1.):
        raise ValueError('Unexpected mode6 scales')
    s=u32(raw,12);sl=u32(raw,36 if v==0x21 else 32)
    def name(ptr):
        if not s<=ptr<s+sl:raise ValueError('String outside section')
        return bytes(b[ptr:b.index(0,ptr,s+sl)]).decode('utf-8')
    np,n=struct.unpack_from('<2I',b,a+24)
    if n!=5:raise ValueError('Unexpected painted texture dictionary')
    span(b,np,n*4);names=[name(u32(b,np+i*4)) for i in range(n)]
    k=u32(b,p+32);span(b,k,48);keys=list(struct.iter_unpack('<2f',b[k:k+48]))
    if keys!=[(0.,0.),(1.,1.),(2.,2.),(3.,3.),(4.,4.),(5.,4.)]:raise ValueError('Unexpected mode6 keys')
    if names!=['SoliderPaint_'+s for s in ('greensword','greenspear','bluesword','bluearrow','redspear')]:
        raise ValueError('Unexpected painted dictionary sequence')
    tex={t['name']:t for t in meta['textures']}
    if len(tex)!=6 or len({tex[n]['identity'] for n in names})!=5:raise ValueError('Painted textures not distinct and complete')
    if anims[0]['elements'][0]['candidates']!=[dict(model='SoliderPaint',indices=[0])]:
        raise ValueError('Source pattern target missing or ambiguous')
    refs=meta['models'][0]['materials'][0]['refs']
    if [t['name'] for t in refs]!=[names[0],'hera_wall00_nrm_link'] or any(t['name'] not in tex for t in refs):
        raise ValueError('Unexpected source texture references')
    return dict(declaration=decl,encoding=6,keys=[dict(frame=f,index=int(i),texture=names[int(i)]) for f,i in keys],
                dictionary=[tex[n] for n in names],static_refs=refs,live_binding='unresolved')


def audit(code,files,ledger_raw,condition):
    proof=constructor(code);ledger=json.loads(ledger_raw)
    if condition['ledger_sha256']!=sha(ledger_raw):raise ValueError('Stale condition sidecar')
    flagged={r['key']:r for r in condition['flagged_rows']};rows=[];payloads={};archives={}
    for scene in ('FieldLight18','DungeonCastle7'):
        stage=ledger['stages'][scene]
        stage_raw=files[f'World/Byaml/{scene}_stage.byaml']()
        if sha(stage_raw)!=stage['stage_sha256']:raise ValueError('Stage digest differs')
        original=byaml(stage_raw)['Objs']
        path=f'Archive/{scene}.szs';mult,entries=sarc(files[path]());member='World/Actor/SoliderPaint.bch'
        h=sarc_hash(member,mult);matches=[raw for k,n,raw in entries if k==h and n in (None,member)]
        if len(matches)!=1:raise ValueError('Painted resource missing or ambiguous')
        raw=matches[0];digest=sha(raw)
        if digest!='e4fac00d544ad8110ce7dd16aa572fd289d5b39b0a868ebe48efe7483c786379':
            raise ValueError('Unexpected painted resource digest')
        if digest not in payloads:payloads[digest]=curve(raw)
        archives[scene]=dict(path=path,member=member,hash=f'{h:08x}',bytes=len(raw),sha256=digest)
        for r in stage['records']['Objs']:
            if r.get('factory_candidate',{}).get('profile')!=298:continue
            o=r['original'];i=int(r['key'].rsplit('/',1)[1]);source=original[i]
            if o!=source or o['ID']!=257 or o['TYP']!=1 or flagged[r['key']]['flags']!=o['FLG']:
                raise ValueError('Original placement/condition identity mismatch')
            a=o['ARG'];frame=max(0,min(5,a[0]));texture=payloads[digest]['keys'][frame]['texture']
            rows.append(dict(key=r['key'],unq=o['UNQ'],srt=o['SRT'],flags=o['FLG'],args=a,
                             source_resource=archives[scene],initial_frame_candidate=frame,
                             initial_texture_candidate=texture,initial_state_candidate=int(a[7]!=0),
                             secondary_predicate=dict(category=a[4],id=a[6],live='unresolved') if a[6] else None,
                             persisted_projection=flagged[r['key']]['persisted_only'],runtime='unresolved'))
    if Counter(r['key'].split('/')[0] for r in rows)!=Counter(FieldLight18=16,DungeonCastle7=4):
        raise ValueError('Unexpected painted placement scope')
    pair=[r for r in rows if r['key'] in ('FieldLight18/Objs/64','FieldLight18/Objs/116')]
    if [r['unq'] for r in pair]!=[309,491] or pair[0]['srt']!=pair[1]['srt'] or [r['flags'] for r in pair]!=[[0,4,0,251],[4,0,251,0]]:
        raise ValueError('Complementary pair identity differs')
    stage=ledger['stages']['FieldLight18'];entry=[e for e in stage['entries'] if e['point']==16]
    if len(entry)!=1 or entry[0]['flags']!=[0]*4:raise ValueError('Target entry no longer unconditional')
    return dict(scope='Source identity and initial candidates only; no live constructor state, texture bind, collision or draw certification',
                ledger_sha256=sha(ledger_raw),proof=proof,archives=archives,payloads=payloads,rows=rows,
                candidate_case=dict(scene='FieldLight18',entry=entry[0],pair=pair,
                    required_live_receipt=['actual stage UNQ and flag251 evaluation','secondary room flag42','native state byte and visibility/collision','animation frame and material texture payload','actual primitive and draw'],
                    existing_roster_limit='name/position does not disambiguate complementary co-located actors'))


def main():
    root=ROOT/'native-scene-sweep';code=(ROOT/'albw-native/build/rom/eu_code.bin').read_bytes()
    ledger=(root/'coverage-ledger.json').read_bytes();condition=(root/'nonmap-condition-audit.json').read_bytes()
    r=audit(code,dict(romfs_files(str(ROM))),ledger,json.loads(condition));r['condition_sha256']=sha(condition)
    path=root/'painted-soldier-audit.json';tmp=path.with_suffix('.json.tmp')
    tmp.write_text(json.dumps(r,indent=2),encoding='utf-8');tmp.replace(path)
    print(json.dumps(dict(placements=len(r['rows']),archives=len(r['archives']),payloads=len(r['payloads']),
                    frames=dict(Counter(x['initial_frame_candidate'] for x in r['rows'])),
                    secondary=sum(x['secondary_predicate'] is not None for x in r['rows']),
                    candidate=r['candidate_case'],sha256=sha(path.read_bytes())),indent=2))
    return 0


if __name__=='__main__':raise SystemExit(main())
