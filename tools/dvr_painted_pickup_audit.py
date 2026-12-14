#!/usr/bin/env python3
"""Original painted pickup ownership; no live admission or fixture mutation."""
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


SPECS={299:('HeartPaint',288,133,30),300:('RupeePaint',289,331,41)}
COLORS=('green','blue','red')


def constructor(code):
    original_gate(code)
    def w(a):return struct.unpack_from('<I',code,a-0x100000)[0]
    words={0x69350c:299,0x693510:300,0x5be998:0x69350c,0x5be99c:0x604e34,
           0x5beac4:0x693510,0x5beac8:0x604ed8,0x604e54:0xeaf0eb1e,
           0x604ef8:0xeaf0ed31,0x604e5c:0x44c,0x604f00:0x4b4,
           0x23fb58:0xebfc3a32,0x23fb5c:0xe5840430,0x23fb78:0xe1a01003,
           0x23fb7c:0xebfca9de,0x23fb80:0xe5840438,0x23fb84:0xe59432d0,
           0x23fb8c:0xe59f23e0,0x23fb94:0xe59331c8,0x23fb98:0xe3a01000,
           0x23fb9c:0xebfca699,0x23ff74:0x70c030,0x240018:0xeb0c3647,
           0x2400b4:0xeb07d576,0x2400d4:0xebfffdff,
           0x240468:0xebfc37ee,0x24046c:0xe5840430,0x240488:0xe3a01003,
           0x24048c:0xebfca79a,0x240490:0xe59f7408,0x240494:0xe3a05000,
           0x240498:0xe58404b0,0x24049c:0xe59402d0,0x2404a0:0xe0872185,
           0x2404a4:0xe1a01005,0x2404a8:0xe59031c8,0x2404ac:0xe59404b0,
           0x2404b0:0xebfca454,0x2404b4:0xe2855001,0x2404b8:0xe3550003,
           0x2404bc:0xbafffff6,0x2408a0:0x75cf8c,0x240934:0xeb0c3400,
           0x2409d4:0xeb07d32e,0x2409f4:0xe1d002f8,0x2409f8:0xe3500000,
           0x2409fc:0xa000002,0x240a00:0xe3500001,0x240a04:0xa00000f,
           0x240a08:0xaa00000c,0x240a1c:0xe5c4a4ac,0x240a20:0xeb0201e7,
           0x240a30:0xebfc9fd5,0x240a40:0xe3500002,0x240a44:0xaa00000d,
           0x240a48:0xe3a00001,0x240a54:0xe5c404ac,0x240a60:0xeb0201d7,
           0x240a70:0xebfc9fc5,0x240a80:0xe3a00002,0x240a88:0xe5c404ac,
           0x240a98:0xeb0201c9,0x240aa8:0xebfc9fb7,0x240ab0:0xebfffdbf,
           0x23f910:0xe5940438,0x23f918:0xebfca858,0x23f928:0xebfca55b,
           0x23f930:0xeb0a3c64,0x23f934:0xe5d40410,0x23f944:0xa000003,
           0x23f94c:0xe3a01000,0x23f954:0xea0a3ebd,0x23f958:0xe3a01001,
           0x23f95c:0xeb0a3ebb,0x23f960:0xe5940434,0x23f9cc:0xeb07d730,
           0x2401e8:0xe59404b0,0x2401f0:0xebfca622,0x240200:0xebfca325,
           0x240208:0xeb0a3a2e,0x24020c:0xe5d40410,0x24021c:0xa000003,
           0x240224:0xe3a01000,0x24022c:0xea0a3c87,0x240230:0xe3a01001,
           0x240234:0xeb0a3c85,0x240238:0xe5940434,0x2402a4:0xeb07d4fa}
    names={0x5be988:'MojHeartPaint',0x5be9b0:'HeartPaint',0x5beab4:'MojRupeePaint',
           0x5beadc:'RupeePaint_green',0x5beaf0:'RupeePaint_blue',0x5beb00:'RupeePaint_red',
           0x23ff8c:'cState_Appear',0x23ffa0:'cState_Disappear',
           0x2408b0:'cState_Appear',0x2408c4:'cState_Disappear'}
    for a,v in words.items():
        if w(a)!=v:raise ValueError(f'Original instruction differs at {a:x}')
    for a,s in names.items():
        if code[a-0x100000:a-0x100000+len(s)+1]!=s.encode()+b'\0':raise ValueError(f'Original name differs at {a:x}')
    return dict(words={hex(k):v for k,v in words.items()},names={hex(k):v for k,v in names.items()},
        heart=dict(factory='00604e34 -> 0023fad4',model='actor+430',animator='actor+438',slots=['HeartPaint']),
        rupee=dict(factory='00604ed8 -> 002403c4',model='actor+430',animator='actor+4b0',
                   slots=['RupeePaint_'+c for c in COLORS],selection='signed spawn ARG0 clamped 0..2, stored actor+4ac'),
        common=dict(collision='actor+434',visibility='actor+410 zero: native 004cf450(1) and collision update; else 004cf450(0)',
                    states=['Appear','Disappear'],resource='factory+1c8 ResFile'))


def payload(raw,profile):
    name=SPECS[profile][0];decl=declarations(raw);meta=inspect(raw);b,c,v=relocated(raw)
    if decl['models']!=[dict(name=name,material_count=1,bone_count=0)]:raise ValueError('Unexpected pickup model')
    expected=[name] if profile==299 else [name+'_'+c for c in reversed(COLORS)]
    if [a['name'] for a in decl['animations']]!=expected:raise ValueError('Unexpected pickup animations')
    textures={t['name']:t for t in meta['textures']};refs=meta['models'][0]['materials'][0]['refs']
    if [t['name'] for t in refs]!=[expected[-1]+'0','hera_wall00_nrm_link'] or len(textures)!=3*len(expected)+1:
        raise ValueError('Unexpected pickup static texture closure')
    s=u32(raw,12);sl=u32(raw,36 if v==0x21 else 32)
    def string(ptr):
        if not s<=ptr<s+sl:raise ValueError('String outside section')
        return bytes(b[ptr:b.index(0,ptr,s+sl)]).decode()
    table,count=struct.unpack_from('<2I',b,c+9*12);curves=[]
    if count!=len(expected):raise ValueError('Material animation count differs')
    for i,anim in enumerate(decl['animations']):
        if anim['frame_extent']!=12 or anim['header_flags']!='00010101' or len(anim['elements'])!=1:
            raise ValueError('Unexpected pickup loop animation')
        el=anim['elements'][0]
        if el['target']!=name or el['candidates']!=[dict(model=name,indices=[0])]:raise ValueError('Pickup target differs')
        a=u32(b,table+i*4);q=u32(b,u32(b,a+12));p=u32(b,q+12);span(b,p,36)
        if (struct.unpack_from('<HHI',b,q+4),struct.unpack_from('<2f',b,p),struct.unpack_from('<BBH',b,p+12))!=((13,6,0xe00),(0.,8.),(0,6,3)):
            raise ValueError('Unexpected pickup texture curve')
        if b[p+8:p+12]!=b'\0'*4 or struct.unpack_from('<4f',b,p+16)!=(1.,0.,1.,.125):raise ValueError('Curve scales differ')
        np,n=struct.unpack_from('<2I',b,a+24);span(b,np,n*4)
        names=[string(u32(b,np+4*j)) for j in range(n)]
        if names!=[anim['name']+str(j) for j in range(3)] or any(n not in textures for n in names):raise ValueError('Texture dictionary differs')
        k=u32(b,p+32);span(b,k,24);keys=list(struct.iter_unpack('<2f',b[k:k+24]))
        if keys!=[(0.,0.),(4.,1.),(8.,2.)]:raise ValueError('Texture keys differ')
        if len({textures[n]['identity'] for n in names})!=3:raise ValueError('Texture payload alias')
        curves.append(dict(name=anim['name'],keys=[dict(frame=f,index=int(i),texture=names[int(i)]) for f,i in keys],dictionary=[textures[n] for n in names]))
    if len({t['identity'] for t in textures.values()})!=len(textures):raise ValueError('Unexpected texture identity alias')
    return dict(declarations=decl,static_refs=refs,curves=curves)


def audit(code,files,ledger_raw,condition):
    proof=constructor(code);ledger=json.loads(ledger_raw)
    if condition['ledger_sha256']!=sha(ledger_raw):raise ValueError('Stale condition sidecar')
    flagged={r['key']:r for r in condition['flagged_rows']};rows=[];archives=[];payloads={};scenes=Counter()
    for scene,stage in ledger['stages'].items():
        targets=[r for r in stage['records']['Objs'] if r.get('factory_candidate',{}).get('profile') in SPECS]
        if not targets:continue
        stage_raw=files[f'World/Byaml/{scene}_stage.byaml']()
        if sha(stage_raw)!=stage['stage_sha256']:raise ValueError('Stage digest differs')
        original=byaml(stage_raw)['Objs'];path=f'Archive/{scene}.szs';mult,entries=sarc(files[path]());members={}
        for profile in sorted({r['factory_candidate']['profile'] for r in targets}):
            name=SPECS[profile][0];member=f'World/Actor/{name}.bch';h=sarc_hash(member,mult)
            matches=[raw for k,n,raw in entries if k==h and n in (None,member)]
            if len(matches)!=1:raise ValueError(f'Missing/ambiguous {scene} {member}')
            raw=matches[0];digest=sha(raw)
            if digest not in payloads:payloads[digest]=payload(raw,profile)
            binding=dict(scene=scene,profile=profile,member=member,hash=f'{h:08x}',bytes=len(raw),sha256=digest)
            archives.append(binding);members[profile]=binding;scenes[profile]+=1
        for r in targets:
            profile=r['factory_candidate']['profile'];o=r['original'];a=o['ARG'];i=int(r['key'].rsplit('/',1)[1])
            if o!=original[i] or o['ID']!=SPECS[profile][1] or o['TYP']!=1:raise ValueError('Original pickup record differs')
            if any(o['FLG']) and flagged[r['key']]['flags']!=o['FLG']:raise ValueError('Condition differs')
            selection='HeartPaint' if profile==299 else 'RupeePaint_'+COLORS[max(0,min(2,a[0]))]
            if selection not in [c['name'] for c in payloads[members[profile]['sha256']]['curves']]:raise ValueError('Native named animation absent')
            rows.append(dict(key=r['key'],profile=profile,unq=o['UNQ'],srt=o['SRT'],flags=o['FLG'],args=a,
                             source=members[profile],initial_animation_candidate=selection,
                             stage_gate_projection=flagged[r['key']]['persisted_only'] if any(o['FLG']) else 'unconditional_generic_gate',
                             active_state='unresolved',live_collision='unresolved',live_draw='unresolved'))
    if Counter(r['profile'] for r in rows)!=Counter({p:s[2] for p,s in SPECS.items()}) or scenes!=Counter({p:s[3] for p,s in SPECS.items()}):
        raise ValueError('Pickup coverage changed')
    house=[r for r in rows if r['key'].startswith('IndoorLight1/') and r['unq']==65]
    if len(house)!=1 or house[0]['profile']!=300:raise ValueError('House wall pickup absent')
    return dict(scope='Original source ownership and named animation candidates; preserve independent gameplay pickups; no live state or wall fade admission',
                ledger_sha256=sha(ledger_raw),proof=proof,rows=rows,archives=archives,payloads=payloads,house_pickup=house[0])


def main():
    root=ROOT/'native-scene-sweep';code=(ROOT/'albw-native/build/rom/eu_code.bin').read_bytes()
    ledger=(root/'coverage-ledger.json').read_bytes();condition=(root/'nonmap-condition-audit.json').read_bytes()
    r=audit(code,dict(romfs_files(str(ROM))),ledger,json.loads(condition));r['condition_sha256']=sha(condition)
    path=root/'painted-pickup-audit.json';tmp=path.with_suffix('.json.tmp');tmp.write_text(json.dumps(r,indent=2),encoding='utf-8');tmp.replace(path)
    print(json.dumps(dict(placements=dict(Counter(x['profile'] for x in r['rows'])),archive_bindings=len(r['archives']),
                          payloads=len(r['payloads']),animations=dict(Counter(x['initial_animation_candidate'] for x in r['rows'])),
                          house_pickup=r['house_pickup'],sha256=sha(path.read_bytes())),indent=2))
    return 0


if __name__=='__main__':raise SystemExit(main())
