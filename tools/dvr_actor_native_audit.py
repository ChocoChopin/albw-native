#!/usr/bin/env python3
"""Targeted original actor/light-lifetime audit, using existing ROM and receipts.

Read-only. No actor is admitted to the runtime scenery registry by this audit.
"""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import re
import struct

from extract_code import EU_SHA1
from event_catalog import byaml
import dvr_tree_authored_audit as geo
import dvr_tree_resource_audit as assets
from dvr_tree_boundary_audit import load_tiles, REPO


def original_code(path):
    b=path.read_bytes()
    if hashlib.sha1(b).hexdigest()!=EU_SHA1:
        raise ValueError('Unexpected original EU executable')
    def word(a):
        return struct.unpack_from('<I',b,a-0x100000)[0]
    def target(a):
        w=word(a)
        if w&0x0e000000!=0x0a000000:
            raise ValueError(f'Not ARM branch at {a:x}')
        return a+8+((w&0xffffff)-((w&0x800000)<<1))*4
    # Exact original direct calls, not just generated symbol names.
    expected={0x0016b644:0x00130134,0x0016b848:0x00130134,
              0x0013014c:0x004cf4f4,0x004cf554:0x004ce7dc,
              0x004cf578:0x004ce7dc,0x004cf560:0x00522dd8}
    for addr,want in expected.items():
        if target(addr)!=want:
            raise ValueError(f'Native lighting branch mismatch at {addr:x}: {target(addr):x}')
    globals_={0x0016b654:0x0070b960,0x0016b87c:0x0070b960,
              0x004cf580:0x00706e20,0x004cf584:0x0070bb18,
              0x0014f7f8:0,0x0014f7fc:0x00708998,0x0014f800:0x0070c8e0}
    for addr,want in globals_.items():
        if word(addr)!=want:raise ValueError(f'Native literal mismatch at {addr:x}')
    # 004CF51C begins with ldr r1,[r0,#0x54], cmp r1,0, bxeq lr.
    if [word(a) for a in range(0x004cf4f4,0x004cf500,4)]!=[0xe5901054,0xe3510000,0x012fff1e]:
        raise ValueError('Owner-pair gate changed')
    # Transition mode 3 retires the opposite actor generation before
    # the next active tick releases its resource group. Do not conflate
    # this selective callback (mode 1) with the full reset (mode 0).
    retire_branches={0x002fdbbc:0x004eefdc,0x004eeff4:0x004c4fd0,
                     0x004c4fe8:0x0052fd54,0x004efb7c:0x001e0af4,
                     0x004efbf4:0x004c50d8}
    for addr,want in retire_branches.items():
        if target(addr)!=want:
            raise ValueError(f'Native retirement branch mismatch at {addr:x}: {target(addr):x}')
    retire_words={0x002fdba8:0xe5d0007c,0x002fdbac:0xe3500003,
                  0x004eefe4:0xe1d006ba,0x004eefe8:0xe2601001,
                  0x004eeffc:0xe5c40067,0x004ef03c:0x00706e20,
                  0x004c5004:0x004c5034,0x004c5034:0xe5903000,
                  0x004c5038:0xe1a02001,0x004c503c:0xe3a01001,
                  0x004c5040:0xe5933024,0x004c5044:0xe12fff13,
                  0x004ecdc4:0xe3510001,0x004ecdd0:0xe5d402d4,
                  0x004ecdd4:0xe1500002,0x004ecddc:0xe59402c4,
                  0x004ecde0:0xe3100001,0x004ece54:0xe3a00001,
                  0x004ece58:0xe5c402d7,0x004ed05c:0xe1d116ba,
                  0x004ed060:0xe5c412d4,0x004ed0e8:0x00709df8,
                  0x004efb68:0xe5d40067,0x004efb80:0xe5c46067,
                  0x004c4850:0xe3a01000}
    for addr,want in retire_words.items():
        if word(addr)!=want:
            raise ValueError(f'Native retirement instruction mismatch at {addr:x}')
    # The small chest profile is not just a static model. Registration
    # supplies the exact factory and its vtable uses selective retirement.
    chest_words={0x005c5078:0x00693420,0x00693420:240,
                 0x005c507c:0x00606c98,0x00606d24:0x006dc4d4,
                 0x006dc4f8:0x004ecdc0}
    for addr,want in chest_words.items():
        if word(addr)!=want:
            raise ValueError(f'Native small chest registration mismatch at {addr:x}')
    keys=struct.unpack_from('<569H',b,0x69e248-0x100000)
    source=(REPO/'decomp/src/ghidra_fallback/ghidra_analyzed5_v4/003/func_003C5604.c').read_text()
    literals={int(i,0):int(p,16) for i,p in re.findall(r'puVar1\[(0x[0-9a-f]+|\d+)\] = \*DAT_([0-9a-f]+);',source)}
    source=(REPO/'native/game/func_005D0FF8.c').read_text()
    names=re.findall(r'"([^"\n]*)"',re.search(r'names_00729028\[\d+\] = \{(.*?)\};',source,re.S)[1])
    profiles={}
    for stage_id,profile,name in ((35,240,'MojTreasureBoxS'),(375,184,'MojDoorChurch'),
                                  (165,280,'MojTelephone'),(464,281,'MojTelephoneDark')):
        if keys.count(stage_id)!=1:raise ValueError('Nonunique original object key')
        actual=word(word(literals[keys.index(stage_id)]))
        if actual!=profile or names[actual]!=name:raise ValueError('Original object resolver changed')
        profiles[stage_id]=(profile,name)
    return profiles,dict(sha1=EU_SHA1,branches={hex(k):hex(v) for k,v in expected.items()},
                         literals={hex(k):hex(v) for k,v in globals_.items()},
                         retirement_branches={hex(k):hex(v) for k,v in retire_branches.items()},
                         retirement_words={hex(k):hex(v) for k,v in retire_words.items()},
                         chest_factory_words={hex(k):hex(v) for k,v in chest_words.items()})


# Original resource fingerprints verified before proposing any model copy.
CASES=(('FieldLight11',89,35,'TreasureBoxS',0,45608,'5b2019e173c44b298d779ba284b0adee1038aaf9ed675394941f25bc4ef55c21'),
       ('FieldLight11',133,375,'DoorChurch',5,28892,'6a380a101517c7b0bf9b9ef8ddcb6b69cafcec428469f171ceb3da5debb3ca89'),
       ('FieldLight11',129,165,'Telephone',6,47200,'2e9e59fa5bcea604eb7f46a1a4722b280a09533356e70a78cc30a66e04c04fd5'),
       ('FieldDark18',124,464,'TelephoneDark',6,49676,'e4603cf79aefbb72de1e9858351f41c46180128dfadd0f20abe2631d3c35cc0b'),
       ('FieldDark21',33,464,'TelephoneDark',6,49676,'e4603cf79aefbb72de1e9858351f41c46180128dfadd0f20abe2631d3c35cc0b'))


def model_detail(raw,name):
    b,c,v=geo.relocated(raw)
    if v!=0x21:raise ValueError('Unexpected BCH version')
    table,count=struct.unpack_from('<2I',b,c)
    models=[geo.u32(b,table+i*4) for i in range(count)]
    model,=[m for m in models if geo.cstr(b,geo.u32(b,m+0x84))==name]
    mesh,nmesh=struct.unpack_from('<2I',b,model+0x40)
    _,nb=struct.unpack_from('<2I',b,model+0x70)
    palettes=[]
    for i in range(nmesh):
        m=mesh+i*0x38
        sub,nsub=struct.unpack_from('<2I',b,m+0x10)
        for j in range(nsub):
            s=sub+j*0x34;kind=b[s];n=geo.u16(b,s+2)
            if n>20:raise ValueError('Unexpected native palette size')
            p=[geo.u16(b,s+4+2*k) for k in range(n)]
            if nb and any(k>=nb for k in p):raise ValueError('Bone outside original skeleton')
            palettes.append(dict(mesh=i,submesh=j,kind=kind,bones=p))
    # Only a bind pose, not the observed animation. This calculation cannot
    # establish a live snapshot or safely seed an unknown conditional actor.
    pose=geo.bones(b,model)
    if len(pose)!=nb:raise ValueError('Incomplete original skeleton')
    return dict(meshes=nmesh,bones=nb,bind_pose_bytes=nb*48,palettes=palettes,
                external_textures=assets.external_textures(raw,name))


def original_props(rom,profiles):
    files=dict(geo.romfs_files(str(rom)))
    tiles=load_tiles(REPO/'native/runtime/field_areas.h')
    _,pr=assets.sarc(files['Archive/ActorProfile.szs']())
    general={n.removesuffix('.byaml'):byaml(raw)['General'] for _,n,raw in pr
             if n and n.removesuffix('.byaml') in {x[1] for x in profiles.values()}}
    archive_cache={};stage_cache={};result=[]
    for area,unq,stage_id,name,nb,size,digest in CASES:
        if area not in stage_cache:
            stage_cache[area]=byaml(files[f'World/Byaml/{area}_stage.byaml']())
            mul,entries=assets.sarc(files[f'Archive/{area}.szs']())
            archive_cache[area]=(mul,[(h,n,raw,assets.models(raw)) for h,n,raw in entries if raw[:4]==b'BCH\0'])
        obj,=[x for x in stage_cache[area]['Objs'] if x['UNQ']==unq and x['ID']==stage_id]
        profile,pname=profiles[stage_id]
        raw=assets.select(*archive_cache[area],name)
        if raw is None or len(raw)!=size or hashlib.sha256(raw).hexdigest()!=digest:
            raise ValueError(f'Unexpected {area}/{name} asset')
        detail=model_detail(raw,name)
        if detail['bones']!=nb or detail['external_textures']:
            raise ValueError(f'Unexpected {area}/{name} resource closure')
        if name=='TreasureBoxS':
            b,c,_=geo.relocated(raw)
            mt=geo.u32(b,c)
            m=geo.u32(b,mt)
            mesh=geo.u32(b,m+0x40)
            nodes=[(geo.u16(b,mesh+i*0x38+4),geo.u16(b,mesh+i*0x38))
                   for i in range(detail['meshes'])]
            tables=[geo.u32(b,c+i*12+4) for i in range(15)]
            mat=geo.u32(b,m+0x34)
            textures=[geo.cstr(b,geo.u32(b,mat+i*0x2c+0x1c)) for i in range(tables[1])]
            if nodes!=[(0,0),(1,1),(2,0),(3,1)] or tables!=[1,2,0,2]+[0]*11 or textures!=['TreasureBoxS_Frame','TreasureBoxS_Wood']:
                raise ValueError('Unexpected small chest model/material/node layout')
            detail.update(mesh_node_material=nodes,texture_names=textures,
                          resource_content_counts=tables,
                          state_dependent_mesh_selection=True,
                          native_retirement_mode1_base=True)
        # All candidates have gameplay-relevant flags or state. Even an
        # unskinned, texture-contained chest may change its visible mesh.
        pos=list(obj['SRT'][6:]);pos[0]+=tiles[area]['x'];pos[2]+=tiles[area]['z']
        result.append(dict(area=area,unq=unq,stage_id=stage_id,profile=profile,name=pname,
                           model=name,world=pos,flags=obj['FLG'],args=obj['ARG'],
                           profile_executable_distance_raw=general[pname]['ExecutableDistance'],
                           asset_sha256=digest,bytes=size,**detail,retention_admitted=False,
                           reason='Need actual visible state/pose and flag lifetime; do not instantiate native actor'))
    return result


def crossing(path,frame,old,new,course):
    tiles=load_tiles(REPO/'native/runtime/field_areas.h')
    expected={n for n,t in tiles.items() if t['course']==course}
    text=path.read_text(encoding='utf-8',errors='replace')
    rows=re.findall(rf'^DVR_WORLD_LIGHT_BIND: f={frame} area=(\S+) old=(-?\d+) new=(-?\d+)$',text,re.M)
    if Counter(x[0] for x in rows)!=Counter(expected) or any((int(a),int(b))!=(old,new) for _,a,b in rows):
        raise ValueError(f'Unexpected crossing receipt at frame {frame}')
    if not re.search(rf'^perf: area \d+:\d+->\d+:\d+ f={frame}$',text,re.M):
        raise ValueError('No exact area-change receipt')
    return dict(frame=frame,count=len(rows),old=old,new=new,course=course,rendered_pixels_verified=False)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--code',type=Path,required=True)
    p.add_argument('--rom',type=Path,default=geo.ROM)
    p.add_argument('--receipts',type=Path,help='Existing DioramaVR root, optional retained log checks')
    a=p.parse_args()
    profiles,code=original_code(a.code)
    out=dict(original_code=code,props=original_props(a.rom,profiles),game_launched=False)
    if a.receipts:
        out['crossings']=[crossing(a.receipts/'native-vr-active/albw.log',102325,12,15,0),
            crossing(a.receipts/'native-tree-sweep/evidence/FieldLight10-p1-neighbours-authored/trace.txt',3661,12,15,0),
            crossing(a.receipts/'native-tree-sweep/evidence/FieldDark21-p4-neighbours-authored/trace.txt',3656,0,3,1)]
    print(json.dumps(out,indent=2))


if __name__=='__main__':main()
