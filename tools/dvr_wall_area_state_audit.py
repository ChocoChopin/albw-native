#!/usr/bin/env python3
"""Source proof of native wall gameplay controls, not a fade policy."""
import argparse
from collections import Counter
import json
import math
import struct

from dvr_actor_condition_audit import original_gate, sha
from dvr_tree_authored_audit import ROOT, ROM
from event_catalog import romfs_files, byaml


def native_proof(code):
    original_gate(code)
    words={
        0x6930d8:30,0x5e4f74:0x6930d8,0x5e4f78:0x608024,
        0x608030:0xebec0e9f,0x608040:0xebed237e,0x608054:0xe5830000,
        0x608060:0xe5831320,0x608064:0xed800a00,0x608068:0xed800a01,
        0x60806c:0xed800a02,0x608074:0xed800a03,0x608078:0xed800a04,
        0x60807c:0xed800a05,0x608084:0xebf47e32,0x608090:0x424,
        0x608094:0x6e0d98,0x608098:0x7f7fffff,0x60809c:0xff7fffff,
        0x6e0db4:0x327a54,0x6e0de4:0x327a28,
        0x327954:0xedd01a05,0x327958:0xed9f2a30,0x32795c:0xedd02a07,
        0x327960:0xed900a06,0x327978:0xe2801b01,0x32797c:0xe281100c,
        0x32798c:0x3dc10a00,0x327990:0x3dc11a03,0x327994:0x2dc11a00,
        0x327998:0x2dc10a03,0x3279a4:0x3d810a01,0x3279a8:0x3dc12a04,
        0x3279ac:0x2dc12a01,0x3279b0:0x2d810a04,0x3279b8:0x3d811a02,
        0x3279bc:0x3d812a05,0x3279c0:0x2d812a02,0x3279c4:0x2d811a05,
        0x3279cc:0xed900af4,0x3279d0:0xed901af5,0x3279d4:0xedd00af6,
        0x3279dc:0xedc11a00,0x3279e8:0xedc11a01,0x3279f4:0xedc11a02,
        0x327a00:0xed810a03,0x327a0c:0xed810a04,0x327a18:0xed810a05,
        0x327a20:0x3f000000,0x327a24:0,
        0x327a60:0xeb098458,0x327a64:0xe3500000,0x327a68:0x1a000022,
        0x327a6c:0xe59f0088,0x327a74:0xe5900000,0x327a78:0xe590001c,
        0x327a8c:0xee311a21,0x327a94:0xeef41ae0,0x327aa0:0x9ef40ae1,
        0x327aa8:0x8a000012,0x327ab0:0xeef40ac1,0x327abc:0x9eb41ae0,
        0x327ac4:0x8a00000b,0x327acc:0xeef40ac0,0x327ad8:0x9eb40ae0,
        0x327ae0:0x8a000004,0x327ae4:0xe5940000,0x327ae8:0xe590104c,
        0x327af4:0xe12fff11,0x327afc:0x70fb60,0x327b00:0x3dcccccd,
        0x588bc8:0xe2802034,0x588bcc:0xe2800036,0x588bd0:0xe0800081,
        0x588bd4:0xe7d22001,0x588bd8:0xe1d010b0,0x588be0:0xe5900000,
        0x588be4:0xeaffe5a3,0x588be8:0x70c8e0,
        0x327a34:0xeb08bd00,0x327a38:0xe3500000,0x327a3c:0x1a000002,
        0x327a48:0xea00e740,0x327a50:0x70fb60,
        0x556e3c:0xe5900028,0x556e40:0xe5900004,0x556e44:0xe35005fe,
        0x556e48:0x13a00001,0x556e4c:0x03a00000,
        0x361750:0xe5900010,0x361754:0xe3a01001,0x361758:0xe5c016c7,
        0x36175c:0xe12fff1e,
        0x53f5e8:0xe5900010,0x53f5ec:0xe2801c06,0x53f5f0:0xe5d026c5,
        0x53f5f4:0xe3520000,0x53f5f8:0x05d110c7,0x53f5fc:0x03510000,
        0x53f600:0x1a000026,0x52e600:0xe2800c06,0x52e60c:0xe5d010c5,
        0x52e614:0xe3510000,0x52e618:0x05d000c7,0x52e61c:0x03500000,
        0x52e620:0x1a000056,
        0x1dbbe4:0xe5c4a6c7,0x1de884:0xe5c496c7,0x1dec78:0xe5c076c7,
    }
    for a,v in words.items():
        if struct.unpack_from('<I',code,a-0x100000)[0]!=v:
            raise ValueError(f'Original wall area instruction differs at {a:x}')
    name=b'AreaDisableWallIn\0'
    if code[0x5e4f60-0x100000:0x5e4f60-0x100000+len(name)]!=name:
        raise ValueError('Original wall area name differs')
    return dict(words={hex(k):hex(v) for k,v in words.items()},
                constructor='00608024 allocates 0x424 and initializes gameplay AABB at actor+40c/+418',
                callback='00327a54: return if 00588bc8(actor,0) true; otherwise test actual player xyz with y+0.1 inclusive; call virtual +4c inside',
                secondary_predicate='00588bc8(actor,0) uses actor+34 category and actor+36 id (ARG4/ARG6)',
                effect='00327a28: if 00556e3c(*0070fb60) returns zero (state +28->+4 is float 1.0), tail-call 00361750 to write 1 at player subobject+6c7',
                readers=['0053f5e0','0052e5f8'],
                other_stores=['001dbbe4','001de884','001dec78'],
                scope='Game state control, not render wall mesh selection; no live callback or store timing certified')


def source_box(srt):
    if len(srt)!=9 or not all(math.isfinite(v) for v in srt) or any(srt[3:6]):
        raise ValueError('Unsupported source transform')
    sx,sy,sz,_,_,_,x,y,z=srt
    halfx=abs(sx)/2;halfz=abs(sz)/2
    return [[x-halfx,y+min(0,sy),z-halfz],[x+halfx,y+max(0,sy),z+halfz]]


def related_proof(code):
    words={
        0x693304:169,0x5e36a8:0x693304,0x5e36ac:0x607fac,
        0x607fb4:0xe3a00e32,0x607fc8:0xebfb9405,0x607fd4:0xe3a01001,
        0x607fd8:0xe5840000,0x607fdc:0xe59f0010,0x607fe0:0xe5900000,
        0x607fe4:0xebf56589,0x607ff0:0x6e09ac,0x607ff4:0x70fb60,
        0x6e09b8:0x323320,0x6e09c8:0x3232e8,
        0x3232f0:0xe3a01000,0x3232f4:0xeb099633,0x3232f8:0xe3500000,
        0x3232fc:0x0a000005,0x323304:0xe3a01000,0x32330c:0xeb00f8bf,
        0x323310:0xe3a00001,0x323314:0xe5c402d7,0x32331c:0x70fb60,
        0x323330:0xe5841000,0x323338:0xe3500000,0x32333c:0x13a01000,
        0x323340:0x1b00f8b2,0x32334c:0xea07276a,0x323350:0x6e09ac,
        0x361610:0xe5900010,0x361614:0xe5c016c5,0x361618:0xe12fff1e,
        0x6930dc:31,0x5e4fc0:0x6930dc,0x5e4fc4:0x608154,
        0x60815c:0xe59f0074,0x608170:0xebed2332,0x608184:0xe5830320,
        0x608190:0xe5831000,0x608194:0xed800a00,0x608198:0xed800a01,
        0x60819c:0xed800a02,0x6081a8:0xed800a03,0x6081ac:0xed800a04,
        0x6081b0:0xed800a05,0x6081b8:0xebf47de5,0x6081c4:0xe4832320,
        0x6081cc:0xe4831104,0x6081d0:0xe5834000,0x6081d8:0x438,
        0x6081dc:0x6e0d98,0x6081e8:0x6e1088,
        0x6e109c:0x327b9c,0x6e10a4:0x327a54,0x6e10d4:0x327c18,
        0x327ba8:0xe1d502bc,0x327bac:0xe3500001,0x327bb0:0x1a000017,
        0x327bb4:0xe3a0000c,0x327bb8:0xebf78fbd,0x327bc8:0xe5807000,
        0x327bcc:0xe5807004,0x327bd0:0xe5807008,0x327bd8:0xe5850424,
        0x327c10:0xea000005,0x327c18:0xe5901424,0x327c20:0xe5900000,
        0x327c24:0xea00e673,0x327c28:0x70fb60,
        0x327c30:0xe5901424,0x327c40:0xe5813000,0x327c90:0xed810a00,
        0x3615f8:0xe5900010,0x3615fc:0xe3a02001,0x361600:0xe5900604,
        0x361604:0xe5c0252e,0x361608:0xe5801030,0x36160c:0xe12fff1e,
    }
    for a,v in words.items():
        if struct.unpack_from('<I',code,a-0x100000)[0]!=v:raise ValueError(f'Related control instruction differs at {a:x}')
    for a,name in ((0x5e3694,b'TagDisableWallIn\0'),(0x5e4fac,b'AreaNoCalcWallNrm\0')):
        if code[a-0x100000:a-0x100000+len(name)]!=name:raise ValueError('Related control name differs')
    return dict(words={hex(k):hex(v) for k,v in words.items()},
                tag=dict(constructor='00607fac calls 00361610(player,1)',setter='00361610 writes player subobject+6c5',
                         lifecycle='003232e8: true secondary predicate calls setter with 0 and sets actor+2d7=1; 00323320 teardown clears 6c5 when player exists',
                         distinction='Constructor and lifecycle, not player membership in a volume; do not treat source translation as bounds'),
                normal=dict(constructor='00608154 initializes inherited AABB, derives vtable 6e1088 and clears actor+424',
                            initialization='00327b9c branches on actor+2bc==1, allocates 12-byte storage, stores actor+424, calls 00327c2c; actual allocation/lifetime unresolved',
                            callback='Inherited 00327a54 checks player position and secondary gate, virtual +4c resolves 00327c18',
                            effect='00327c18 calls 003615f8(player, actor+424); player subobject+604 target gets byte+52e=1 and pointer+30=actor+424'))


def related_rows(code,files,ledger,flagged):
    proof=related_proof(code);rows=[]
    for scene,stage in ledger['stages'].items():
        targets=[r for r in stage['records']['Objs'] if r.get('factory_candidate',{}).get('profile') in (31,169)]
        if not targets:continue
        raw=files[stage['stage']]()
        if sha(raw)!=stage['stage_sha256']:raise ValueError('Related control source bytes differ')
        original=byaml(raw)['Objs']
        for r in targets:
            o=r['original'];p=r['factory_candidate']['profile'];a=o['ARG'];f=o['FLG']
            if original[int(r['key'].rsplit('/',1)[1])]!=o or (o['ID'],o['TYP'])!={31:(569,6),169:(556,5)}[p]:raise ValueError('Related control identity differs')
            if any(f) and flagged[r['key']]['flags']!=f:raise ValueError('Related control flags differ')
            if p==31:
                if a[0]!=1 or any(a[1:]) or any(f) or o['NME']!='Invalid':raise ValueError('AreaNoCalcWallNrm source inputs differ')
                box=source_box(o['SRT'])
            else:
                if o['SRT'][:6]!=[1,1,1,0,0,0] or 'NME' in o:raise ValueError('Tag source fields differ')
                box=None
            rows.append(dict(key=r['key'],profile=p,unq=o['UNQ'],clp=o['CLP'],srt=o['SRT'],args=a,flags=f,
                             local_box=box,secondary=dict(category=a[4],id=a[6]),
                             stage_gate_projection=flagged[r['key']]['persisted_only'] if any(f) else 'unconditional_generic_gate',
                             live_bounds='unresolved',live_callback='unresolved',live_store='unresolved'))
    if Counter(r['profile'] for r in rows)!=Counter({31:6,169:18}):raise ValueError('Related control count differs')
    special=[r for r in rows if any(r['flags']) or r['secondary']['id']]
    if len(special)!=1 or special[0]['key']!='FieldLight18/Objs/125' or special[0]['unq']!=501 or special[0]['flags']!=[4,4,251,410] or special[0]['secondary']!=dict(category=4,id=410):
        raise ValueError('Conditional tag identity differs')
    return dict(proof=proof,rows=rows,conditional_tag=special[0],scope='Separate native gameplay effects; no runtime or resource binding admission')


def inside(box,position):
    p=[position[0],position[1]+.1,position[2]]
    return all(lo<=v<=hi for lo,v,hi in zip(box[0],p,box[1]))


def self_test():
    b=source_box([3.5,2,8,0,0,0,21,0,-38.5])
    if b!=[[19.25,0,-42.5],[22.75,2,-34.5]]:raise ValueError('Incorrect source bounds')
    cases=[([21,0,-38],True),([16,0,-49.5],False),([19.25,0,-42.5],True),
           ([22.75,1,-34.5],True),([19.24,0,-38],False),([21,2,-38],False),
           ([21,-.11,-38],False),([21,-.09,-38],True)]
    for p,expected in cases:
        if inside(b,p)!=expected:raise ValueError('Incorrect membership')
    if source_box([4,-2,6,0,0,0,1,3,4])!=[[-1,1,1],[3,3,7]]:raise ValueError('Negative vertical extent')
    try:source_box([1,1,1,0,90,0,0,0,0])
    except ValueError:pass
    else:raise ValueError('Unexpected source rotation admitted')
    return len(cases)+3


def audit(code,files,ledger_raw,condition_raw):
    proof=native_proof(code);ledger=json.loads(ledger_raw);condition=json.loads(condition_raw)
    if condition['ledger_sha256']!=sha(ledger_raw):raise ValueError('Stale condition source')
    flagged={r['key']:r for r in condition['flagged_rows']};rows=[];scenes={}
    for scene,stage in ledger['stages'].items():
        targets=[r for r in stage['records']['Objs'] if r.get('factory_candidate',{}).get('profile')==30]
        if not targets:continue
        raw=files[stage['stage']]()
        if sha(raw)!=stage['stage_sha256']:raise ValueError('Stage bytes differ')
        original=byaml(raw);scenes[scene]=original
        for r in targets:
            o=r['original'];i=int(r['key'].rsplit('/',1)[1]);a=o['ARG'];f=o['FLG']
            if original['Objs'][i]!=o or o['ID']!=568 or o['TYP']!=6 or o['NME']!='Invalid':
                raise ValueError('Source wall volume identity differs')
            if min(o['SRT'][:3])<1 or any(f) and flagged[r['key']]['flags']!=f:
                raise ValueError('Source wall volume condition differs')
            if a[4] not in (0,3,4) or (a[4]==0)!=(a[6]==0):raise ValueError('Secondary predicate differs')
            rows.append(dict(key=r['key'],profile=30,unq=o['UNQ'],clp=o['CLP'],srt=o['SRT'],args=a,flags=f,
                             local_box=source_box(o['SRT']),secondary=dict(category=a[4],id=a[6]),
                             stage_gate_projection=flagged[r['key']]['persisted_only'] if any(f) else 'unconditional_generic_gate',
                             live_bounds='unresolved',live_callback='unresolved',live_store='unresolved'))
    secondary=Counter(r['secondary']['category'] for r in rows if r['secondary']['id'])
    if (len(rows),len(scenes),sum(any(r['flags']) for r in rows),secondary)!=(51,21,5,Counter({3:3,4:4})):
        raise ValueError('Source volume coverage changed')
    scene='DungeonEast1';stage=ledger['stages'][scene];slot=stage['native_mapdata']['slot']
    if slot!={'scene':scene,'course':9,'scene0':0,'tag':0}:raise ValueError('Native slot differs')
    volumes=[r for r in rows if r['key'].startswith(scene+'/')]
    if {r['unq'] for r in volumes}!={297,300}:raise ValueError('East source controls differ')
    entries=[]
    for point,expected,unq in ((23,[297],124),(18,[],68)):
        key=stage['native_sample_table']['slots'][str(point)]
        r=next(r for r in stage['records']['System'] if r['key']==key);o=r['original']
        if scenes[scene]['System'][int(key.rsplit('/',1)[1])]!=o or o['ID']!=7 or o['ARG'][0]!=point or o['CLP']!=5 or any(o['FLG']) or o['UNQ']!=unq:
            raise ValueError('Source entry identity differs')
        membership=[v['unq'] for v in volumes if inside(v['local_box'],o['SRT'][6:])]
        if membership!=expected:raise ValueError('Source route membership differs')
        entries.append(dict(key=key,point=point,unq=unq,clp=5,position=o['SRT'][6:],source_membership=membership))
    related=related_rows(code,files,ledger,flagged)
    return dict(scope='Native gameplay volume source proof and candidate entry geometry only; no runtime or visual certification',
                ledger_sha256=sha(ledger_raw),condition_sha256=sha(condition_raw),proof=proof,rows=rows,
                related=related,
                candidate=dict(scene=scene,slot=slot,entries=entries,volumes=volumes,
                               required_live=['actual scene and CLP','actor UNQ and allocation lifetime','actual actor AABB','actual Link xyz','secondary predicate result and +28->+4 state','callback and 6c7 store before/after; independent of any wall fade'],
                               runtime='unresolved'))


def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('--self-test',action='store_true');a=ap.parse_args()
    checks=self_test()
    if a.self_test:print(json.dumps(dict(checks=checks)));return 0
    root=ROOT/'native-scene-sweep';code=(ROOT/'albw-native/build/rom/eu_code.bin').read_bytes()
    r=audit(code,dict(romfs_files(str(ROM))),(root/'coverage-ledger.json').read_bytes(),(root/'nonmap-condition-audit.json').read_bytes())
    path=root/'wall-area-state-audit.json';tmp=path.with_suffix('.json.tmp');tmp.write_text(json.dumps(r,indent=2),encoding='utf-8');tmp.replace(path)
    print(json.dumps(dict(checks=checks,records=len(r['rows']),related_counts=dict(Counter(v['profile'] for v in r['related']['rows'])),scenes=len({v['key'].split('/')[0] for v in r['rows']}),candidate=r['candidate'],sha256=sha(path.read_bytes())),indent=2));return 0


if __name__=='__main__':raise SystemExit(main())
