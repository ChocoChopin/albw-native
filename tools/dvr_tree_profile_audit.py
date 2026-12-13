#!/usr/bin/env python3
"""Read-only original tree placement/profile and apple eligibility audit.

Use the already extracted verified EU .code file; no asset or code extraction
to disk, no build, no fixture modification. Native story state is not inferred
from BYAML FLG or from the presence of a model in its original archive.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct

import dvr_tree_authored_audit as geo
import dvr_tree_resource_audit as resources
from event_catalog import byaml
from extract_code import EU_SHA1

REPO = Path(__file__).resolve().parents[1]
EXPECTED = {110:(333,'MassTree'),111:(334,'MassTreeD'),
            122:(336,'MassTreeStump'),123:(337,'MassTreeStumpD'),
            251:(338,'MassTreeLightYellow'),256:(341,'MassTreeApple'),
            545:(339,'MassTreeDarkYellow'),546:(340,'MassTreeDarkRed')}


def original_profiles(code):
    # Exact EU original literal addresses (Ghidra DAT labels are already EU,
    # even when a generated function has a different USA symbol address).
    if hashlib.sha1(code).hexdigest()!=EU_SHA1:
        raise ValueError('Unexpected original executable revision')
    def u32(addr):
        off=addr-0x100000
        if not 0<=off<=len(code)-4:raise ValueError('Literal outside original .code')
        return struct.unpack_from('<I',code,off)[0]
    def indirect(addr):return u32(u32(addr))
    keys=struct.unpack_from('<569H',code,0x69e248-0x100000)
    # Reproduce native 003C79C0 -> 003C5604 -> 0019B04C for exactly the
    # audited keys, without guessing absent/generated switch entries.
    source=(REPO/'decomp/src/ghidra_fallback/ghidra_analyzed5_v4/003/func_003C5604.c').read_text()
    literals={int(i,0):int(p,16) for i,p in re.findall(r'puVar1\[(0x[0-9a-f]+|\d+)\] = \*DAT_([0-9a-f]+);',source)}
    names_source=(REPO/'native/game/func_005D0FF8.c').read_text()
    names=re.findall(r'"([^"\n]*)"',re.search(r'names_00729028\[\d+\] = \{(.*?)\};',names_source,re.S)[1])
    result={}
    for key,want in EXPECTED.items():
        if keys.count(key)!=1:raise ValueError(f'Nonunique original key {key}')
        idx=keys.index(key);literal=literals[idx];profile=indirect(literal)
        actual=(profile,names[profile])
        if actual!=want:raise ValueError(f'Original placement resolver differs for {key}: {actual}')
        result[key]=dict(native_index=idx,literal=hex(literal),profile=profile,name=actual[1])
    # 004D7BB8 treats this profile specially. 00584488 is the constructor
    # condition; 00584368 uses the same flag when deriving fruit count.
    if indirect(0x004d7d9c)!=341 or u32(0x00584494)!=902 or u32(0x005843bc)!=902:
        raise ValueError('Unexpected apple constructor/fruit condition')
    children=[indirect(p) for p in (0x004e0518,0x004e051c)]
    if children!=[36,37]:raise ValueError('Unexpected original fruit actor profiles')
    return result,dict(profile=341,story_flag=902,course_exceptions=[7,37],
                       child_profiles=[dict(profile=i,name=names[i]) for i in children])


def apple_asset(rom):
    files=dict(geo.romfs_files(str(rom)))
    stage=byaml(files['World/Byaml/FieldLight26_stage.byaml']())
    rows=[]
    for section in ('Objs','System'):
        matches=[x for x in stage[section] if x.get('TYP')==9 and x.get('ID')==256]
        if len(matches)!=1:raise ValueError(f'Expected one apple placement in {section}')
        p=matches[0]
        if (p['UNQ'],p['FLG'],p['LNK'],p['SRT'])!=(42,[0,0,0,0],[[42,-1,-1]],[1,1,1,0,0,0,7,3,-1.5]):
            raise ValueError(f'Unexpected apple placement in {section}')
        rows.append(dict(section=section,unique_id=p['UNQ'],local=p['SRT'][6:],stage_flags=p['FLG']))
    mult,entries=resources.sarc(files['Archive/FieldLight26.szs']())
    entries=[(h,n,raw,resources.models(raw)) for h,n,raw in entries if raw[:4]==b'BCH\0']
    raw=resources.select(mult,entries,'TreeApple')
    if raw is None:raise ValueError('Missing original apple model')
    digest=hashlib.sha256(raw).hexdigest()
    if len(raw)!=49824 or digest!='7604d02f32b3f3435a39a00ba465d7e658de5657525c70d8cf6da46a1e6f1eb3':
        raise ValueError('Unexpected apple model bytes')
    b,c,v=geo.relocated(raw);tab,count=struct.unpack_from('<2I',b,c)
    models=[geo.u32(b,tab+4*i) for i in range(count)]
    model,=[m for m in models if geo.cstr(b,geo.u32(b,m+0x84))=='TreeApple']
    mats,nmat=struct.unpack_from('<2I',b,model+0x34)
    mesh,nmesh=struct.unpack_from('<2I',b,model+0x40)
    _,nbone=struct.unpack_from('<2I',b,model+0x70)
    if (v,nmat,nmesh,nbone)!=(0x21,2,2,21):raise ValueError('Unexpected apple model layout')
    result=[]
    for i,expected in enumerate(((1,'mtTreeApple',['TreeLight','TreeLight_nrm','']),
                                 (0,'m_shadow',['shadow','','']))):
        m=mesh+i*0x38;mi=geo.u16(b,m);mat=mats+mi*0x2c
        name=geo.cstr(b,geo.u32(b,mat+0x28))
        slots=[geo.cstr(b,geo.u32(b,mat+k)) for k in (0x1c,0x20,0x24)]
        sm,n=struct.unpack_from('<2I',b,m+0x10)
        if (mi,name,slots)!=expected or n!=1 or b[sm]!=2 or geo.u16(b,sm+2)!=1 or geo.u16(b,sm+4)!=0:
            raise ValueError(f'Unexpected apple material/rigid palette for mesh {i}')
        result.append(dict(mesh=i,material=mi,name=name,slots=slots,skinning=2,palette=[0]))
    if geo.bones(b,model)[0]!=((1.,0.,0.,0.),(0.,1.,0.,0.),(0.,0.,1.,0.)):
        raise ValueError('Apple root bind pose not identity')
    _,profiles=resources.sarc(files['Archive/ActorProfile.szs']())
    profile,=[byaml(raw) for _,name,raw in profiles if name=='MassTreeApple.byaml']
    if profile['General']['MassByteSize']!=7:raise ValueError('Unexpected apple state size')
    return dict(placements=rows,world_position=[-9,3,46.5],bytes=len(raw),sha256=digest,
                bones=nbone,meshes=result,mass_bytes=7,authored_eligible=False,
                reason='Native story predicate must be observed; fruit actors have separate gameplay state')


def dark_assets(rom):
    """Verify only the exact six Dark owner archives and linked stage groups."""
    from dvr_tree_boundary_audit import load_tiles
    tiles=load_tiles(REPO/'native/runtime/field_areas.h')
    files=dict(geo.romfs_files(str(rom)))
    owners={'FieldDark2':2,'FieldDark17':2,'FieldDark18':4,
            'FieldDark19':1,'FieldDark28':2,'FieldDark29':5}
    origins={x['NME']:x['POS'] for x in byaml(files['World/Byaml/FieldDark_course.byaml']())['SET']
             if 'NME' in x and 'POS' in x}
    placements=[]
    for area,tile in tiles.items():
        if tile['course']!=1:continue
        stage=byaml(files['World/Byaml/'+area+'_stage.byaml']())
        rows=[o for o in stage.get('System',[]) if (o.get('TYP'),o.get('ID'))==(9,111)]
        controllers=[o for o in stage.get('Objs',[]) if (o.get('TYP'),o.get('ID'))==(9,111)]
        if len(rows)!=owners.get(area,0) or len(controllers)!=bool(rows):
            raise ValueError(f'Unexpected regular Dark group in {area}')
        if not rows:continue
        ctrl,=controllers
        if ctrl['FLG']!=[0,0,0,0] or any(ctrl['ARG']) or sorted(ctrl['LNK'])!=sorted([o['UNQ'],-1,-1] for o in rows):
            raise ValueError(f'Conditional/unmatched Dark group {area}')
        for o in rows:
            if o['FLG']!=[0,0,0,0] or len(o['SRT'])!=9 or o['SRT'][:6]!=[1,1,1,0,0,0]:
                raise ValueError(f'Conditional/unsupported Dark placement {area}/{o["UNQ"]}')
            placements.append(dict(area=area,model='TreeDark',unq=o['UNQ'],
                                   pos=[a+b for a,b in zip(origins[area],o['SRT'][6:])]))
        mult,entries=resources.sarc(files['Archive/'+area+'.szs']())
        entries=[(h,n,raw,resources.models(raw)) for h,n,raw in entries if raw[:4]==b'BCH\0']
        raw=resources.select(mult,entries,'TreeDark')
        matching=[r for _,_,r,ms in entries if 'TreeDark' in ms]
        if raw is None or any(r!=raw for r in matching) or len(raw)!=27248 or \
           hashlib.sha256(raw).hexdigest()!='ebcfc51344255aa6219481a933c3cefea5b0c7119bf8de25120c1488d8ebe217' or \
           resources.external_textures(raw,'TreeDark')!=['TreeDark','TreeDark_nrm','shadow']:
            raise ValueError(f'Unexpected original Dark resource {area}')
    if len(placements)!=16 or len({tuple(p['pos']) for p in placements})!=16:
        raise ValueError('Expected 16 distinct registered Dark placements')
    return placements,tiles


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--code',type=Path,required=True,help='Existing original EU eu_code.bin (read only)')
    ap.add_argument('--rom',type=Path,default=geo.ROM)
    args=ap.parse_args()
    mapping,condition=original_profiles(args.code.read_bytes())
    print(json.dumps(dict(stage_profile_mapping=mapping,apple_condition=condition,apple_asset=apple_asset(args.rom)),indent=2))
    return 0


if __name__=='__main__':raise SystemExit(main())
