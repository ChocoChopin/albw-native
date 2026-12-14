#!/usr/bin/env python3
"""Read-only source and archived-route evidence for the house and graveyard.

No live actor is retained by this audit. Source flags do not establish pose,
gameplay state or live draw submission. Never mutate a save or launch a game.
"""
import hashlib
import json
import re
import struct
import argparse

from extract_code import EU_SHA1
from event_catalog import byaml
from dvr_tree_authored_audit import ROOT, ROM, romfs_files, relocated, u32, u16, bones
from dvr_tree_resource_audit import sarc, models
from dvr_actor_native_audit import model_detail
from dvr_map_animation_audit import declarations
from dvr_entry_slot_audit import original_route
from dvr_tree_boundary_audit import REPO, load_tiles
from dvr_house_fixture_audit import SAVE, SLOTS, LAYOUT, proof as save_proof, inspect as inspect_save


TOMBS = {
    192: (245, 474, 0x3c7820, 0x693434, 0x604fdc, 0x6d4ddc,
          'TombNormal', 0xe859ebf9, 31440,
          'd97b3624ada102e3d65cef57d75880b74f4725909a2d65528eedec2a533f778a', (82, 85, 87)),
    193: (246, 311, 0x3c6a68, 0x693438, 0x603e6c, 0x6cfd24,
          'TombBoneA', 0x82b295bd, 33168,
          '05c1d765f28a7b5d904294f4fbdc8f210e065367f589ce89fbe9368c2b8c04e1', (78, 81, 83, 84, 129, 130)),
    194: (247, 234, 0x3c6934, 0x69343c, 0x605014, 0x6d4ed0,
          'TombStairs', 0x13f11c72, 32680,
          'e6d58ffece24bf2ba933c31a2e24d5806f1e724d66592e2eeee670bcc4316099', (72,)),
}
VT = {0x24:0x4ecdc0, 0x4c:0x524498, 0x54:0x524544, 0x58:0x176664,
      0x5c:0x1766b4, 0x60:0x54e1fc, 0x64:0x54e624, 0x6c:0x54e33c}


def require(ok, message):
    if not ok:
        raise ValueError(message)


def sha(b):
    return hashlib.sha256(b).hexdigest()


def native(code):
    require(hashlib.sha1(code).hexdigest() == EU_SHA1, 'Wrong original executable')
    w = lambda a: struct.unpack_from('<I', code, a-0x100000)[0]
    keys = struct.unpack_from('<569H', code, 0x69e248-0x100000)
    original_route(code)
    out = {}
    for key, (profile, index, literal, address, factory, vtable, name, *_rest) in TOMBS.items():
        require(keys.count(key)==1 and keys[index]==key and w(literal)==address and w(address)==profile,
                'Native placement resolver mismatch: '+name)
        # Literal at +0x34, with actual store of both primary and secondary vtable.
        require(w(factory+0x34)==vtable and w(factory+0x28)==0xe5801000 and
                w(factory+0x2c)==0xe5802320 and w(factory+0x30)==0xe8bd8010,
                'Native factory vtable mismatch: '+name)
        require(all(w(vtable+off)==target for off,target in VT.items()), 'Native pushable/retire vtable mismatch: '+name)
        out[name] = dict(profile=profile, stage_id=key, factory=hex(factory), vtable=hex(vtable),
                         callbacks={hex(k):hex(v) for k,v in VT.items()})
    return out


def state_proof(code):
    """Separate actual actor state writes from visual snapshots."""
    w=lambda a:struct.unpack_from('<I',code,a-0x100000)[0]
    words={
        # Moving state writes and actual predicate setter, not the stage FLG gate.
        0x176378:0xe5900530,0x176390:0xe3a02001,0x1763b8:0xe3a01000,
        0x1763c0:0xe1a00004,0x1763c4:0xeb104a08,0x1763ec:0xe5c454cc,
        0x1763f0:0xe5c40490,0x588bec:0xe1a03002,0x588bf0:0xe2802034,
        0x588bf4:0xe2800036,0x588bfc:0xe7d22001,0x588c00:0xe1d010b0,
        0x588c0c:0xeafc936b,0x588c10:0x70c8e0,
        # Base actor update always executes, followed by a cull-dependent
        # secondary attachment/state update; cannot just force this gate.
        0x4bc9c8:0xebf245da,0x4bc9cc:0xe5d41860,0x4bc9d8:0x05d0005e,
        0x4bc9e4:0xe5d40915,0x4bc9ec:0x1a00001a,0x4bca14:0xe59417a4,
        0x4bca20:0xe59428fc,0x4bca28:0xeb000f29,0x4bca30:0xe5c41912,
        0x4bca34:0xe5d40910,0x4bca40:0xe5d40913,0x4bca6c:0xeb000b76,
        0x4bca7c:0xea000440,
    }
    require(all(w(a)==v for a,v in words.items()), 'Native state/cull proof differs')
    def target(a):
        v=w(a);return a+8+((v&0xffffff)-((v&0x800000)<<1))*4
    require(target(0x1763c4)==0x588bec and target(0x4bc9c8)==0x14e138 and
            target(0x4bca28)==0x4c06d4,'Unexpected original call target')
    return dict(words={hex(a):hex(v) for a,v in words.items()},
                tomb_move='EU00176370 writes secondary native flag predicate 0 via 00588bec; moving +0x4cc=1 and state +0x490=2',
                common_update='EU004bc9c0 always calls base 0014e138, then gates secondary attachment/position update on +0x860/+0x85e/+0x915; animation-only isolation unresolved')


def identity_proof(code):
    w=lambda a:struct.unpack_from('<I',code,a-0x100000)[0]
    words={0x279f48:0x00514e55,0x279f4c:0x00524553,
           0x279d08:0xe59d00b4,0x279d10:0xe1c405b4,
           0x279ccc:0xe59d111c,0x279cd0:0xe1c415b6,
           0x4ed014:0xe2840004,0x4ed018:0xe3a02fb1,0x4ed020:0xebf084e7,
           0x4ed05c:0xe1d116ba,0x4ed060:0xe5c412d4}
    require(all(w(a)==v for a,v in words.items()),'Native authored identity offsets differ')
    return dict(words={hex(a):hex(v) for a,v in words.items()},
                authored_unq_actor_offset=0x58,authored_ser_actor_offset=0x5a,
                identity_type='signed 16-bit stage fields; SpawnParam copied to actor+4',
                native_generation_offset=0x2d4,
                lifetime_note='native generation is a double-buffer selector, not a monotonically unique lifetime')


def pose_source(raw,name):
    data=declarations(raw)
    a,=data['animations'];e,=a['elements']
    require(a['section']=='skeletal_animations' and a['name']=='TombOpen' and
            a['frame_extent']==90. and a['header_flags']=='00030000' and
            e['target']=='Tomb' and e['slot']==0 and e['kind']==4 and
            e['flags']=='003f0000' and e['candidates']==[dict(model=name,indices=[1])],
            'Unexpected TombOpen animation declaration')
    b,c,_=relocated(raw);table,n=struct.unpack_from('<2I',b,c)
    require(n==1,'Unexpected tomb model count');m=u32(b,table)
    mesh,nmesh=struct.unpack_from('<2I',b,m+0x40)
    indices=[(u16(b,mesh+i*0x38+4),u16(b,mesh+i*0x38)) for i in range(nmesh)]
    require(indices==[(0,0),(1,0)],'Unexpected tomb node/material indices')
    return dict(animation=a,mesh_node_material=indices,bind_world=bones(b,m),
                live_pose='unresolved',live_material='unresolved')


def private_fixture(code):
    root=ROOT/'native-resident-acceptance-data'
    p=save_proof(code)
    layout=(root/LAYOUT).read_bytes()
    require(re.search(rb'(?m)^volume\s+\d+',layout) is not None,'Missing fixture layout volume')
    slots={n:inspect_save((root/SAVE/'savedata'/n).read_bytes(),p) for n in SLOTS}
    return dict(root=root.name,layout_sha256=sha(layout),slots=slots,
                game_launched=False,fixture_modified=False)


def stage_rows(files, name):
    raw = files['World/Byaml/'+name+'_stage.byaml']()
    return byaml(raw), sha(raw)


def entry(stage, point):
    rows = [x for x in stage['System'] if x['ID']==7 and x['ARG'][0]==point]
    require(len(rows)==1 and rows[0]['FLG']==[0,0,0,0], 'Missing/unverified fixture entry')
    r=rows[0]
    return dict(unq=r['UNQ'], point=point, position=r['SRT'][6:], room=r['CLP'])


def route(stage, target, point):
    rows=[r for r in stage['Objs'] if r['ID']==56 and r['ARG'][11]==target and r['ARG'][0]==point]
    require(len(rows)==1, 'Missing/ambiguous authored boundary volume')
    r=rows[0]
    # AreaLoad is distinct from AreaChangeScene; do not interpret ARG0 as
    # a spawn sample without native proof. The debug start sample is separate.
    return dict(unq=r['UNQ'], authored_arg11=target, authored_arg0=point, srt=r['SRT'], flags=r['FLG'])


def audit(code, files, tiles):
    proof=native(code)
    grave,grave_hash=stage_rows(files,'FieldLight12')
    house,house_hash=stage_rows(files,'FieldLight27')
    south,south_hash=stage_rows(files,'FieldLight33')
    sign,=[r for r in house['Objs'] if r.get('NME')=='SignBoardLinkHouse']
    require(sign['UNQ']==54 and sign['ID']==120,'House sign identity changed')
    require(tiles['FieldLight27']['scene']==26 and tiles['FieldLight33']['scene']==32 and
            tiles['FieldLight12']['scene']==11,'Unexpected terrain slot')
    _,members=sarc(files['Archive/FieldLight12.szs']())
    _,profiles=sarc(files['Archive/ActorProfile.szs']())
    resources={};placements=[]
    for key, (profile, _, _, _, _, _, name, member_hash, size, digest, unqs) in TOMBS.items():
        selected=[raw for h,n,raw in members if h==member_hash and models(raw)==(name,)]
        require(len(selected)==1 and len(selected[0])==size and sha(selected[0])==digest,'Tomb resource changed: '+name)
        raw=selected[0]; detail=model_detail(raw,name)
        b,c,_=relocated(raw)
        counts=[u32(b,c+i*12+4) for i in range(15)]
        require(detail['meshes']==2 and detail['bones']==2 and not detail['external_textures'] and
                counts==[1,1,0,1,0,0,0,0,1,0,0,0,0,0,0], 'Unexpected skeletal resource layout')
        pr,=[byaml(raw) for _,n,raw in profiles if n=='Moj'+name+'.byaml']
        require(pr['General']['MassByteSize']==4 and pr['Collision'][0]['Type']==8,'Native actor profile changed')
        resources[name]=dict(**proof[name],member_hash=hex(member_hash),sha256=digest,bytes=size,
                             profile_general=pr['General'],collision=pr['Collision'],content_counts=counts,
                             pose_source=pose_source(raw,name),**detail)
        rows=[r for r in grave['Objs'] if r['ID']==key]
        require(tuple(sorted(r['UNQ'] for r in rows))==unqs,'Unexpected tomb instance inventory')
        for r in rows:
            require(r['FLG']==[0,0,0,0] and r['SRT'][:6]==[1,1,1,0,0,0], 'Unexpected tomb placement')
            t=tiles['FieldLight12']; x,y,z=r['SRT'][6:]
            placements.append(dict(unq=r['UNQ'],profile=profile,stage_id=key,model=name,world=[x+t['x'],y,z+t['z']],
                                   args=r['ARG'],flags=r['FLG'],retention_admitted=False))
    # Exact source crossings. The first is the reported downhill candidate;
    # a matching archive transition is not a synchronized symptom marker.
    routes=[dict(source='FieldLight27',adjacent='FieldLight33',**route(house,32,1),debug_start=entry(house,3)),
            dict(source='FieldLight33',adjacent='FieldLight27',**route(south,26,3),debug_start=entry(south,5))]
    # Derive route geometry directly from authored data, including neighboring
    # graveyard boundaries. This is planning evidence, not a runtime result.
    for scene,point,return_arg,grave_start,neighbor_start in ((10,2,1,1,2),(12,3,2,2,3)):
        name='FieldLight'+str(scene+1); neighbor,_=stage_rows(files,name)
        routes.append(dict(source='FieldLight12',adjacent=name,**route(grave,scene,point),debug_start=entry(grave,grave_start)))
        routes.append(dict(source=name,adjacent='FieldLight12',**route(neighbor,11,return_arg),debug_start=entry(neighbor,neighbor_start)))
    return dict(source_sha256={'FieldLight12':grave_hash,'FieldLight27':house_hash,'FieldLight33':south_hash},
                house_sign=sign,graveyard=placements,resources=resources,routes=routes,
                native_state_proof=state_proof(code),native_identity_proof=identity_proof(code),
                runtime_admitted=False,reason='Pushable model has mutable pose/collision/quest state; native lifetime must be observed')


def archive_routes():
    rows=[]
    for name in ('201620','203025'):
        p=ROOT/'local-development-notes'/('acceptance-76fd24c9-20261213-'+name+'-crash')/'albw.log'
        b=p.read_bytes(); s=b.decode('utf-8','replace')
        crossings=[dict(frame=int(f),old=int(a),new=int(z)) for a,z,f in re.findall(r'^perf: area 0:(\d+)->0:(\d+) f=(\d+)',s,re.M)]
        link=re.findall(r'^DVR_ACTOR_MODEL: Link_model model=(0x[0-9a-f]+)',s,re.M)
        require(any(x['old']==26 and x['new']==32 for x in crossings) and len(link)==1,'Missing expected archive evidence')
        if name=='203025':
            require(any(x['old']==10 and x['new']==11 for x in crossings) and
                    any(x['old']==11 and x['new']==10 for x in crossings), 'Missing actual graveyard traversal')
        rows.append(dict(archive=name,log_sha256=sha(b),link_model_at_logged_observation=link[0],
                         crossings=crossings,individual_per_frame_submission=False,pixel_proof=False))
    return rows


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--write-report',action='store_true')
    args=parser.parse_args()
    code=(ROOT/'albw-native/build/rom/eu_code.bin').read_bytes()
    result=audit(code,dict(romfs_files(str(ROM))),load_tiles(REPO/'native/runtime/field_areas.h'))
    result['archived_routes']=archive_routes()
    result['private_fixture']=private_fixture(code)
    if args.write_report:
        path=ROOT/'native-scene-sweep/tomb-continuity-audit.json'
        data=(json.dumps(result,indent=2)+'\n').encode('utf-8')
        tmp=path.with_suffix('.tmp');tmp.write_bytes(data);tmp.replace(path)
        print(f'{path.name}: {sha(data)}; 10 exact placements, 3 original assets, 6 reciprocal routes, 3 verified private save CRCs; runtime unresolved')
    else:
        print(json.dumps(result,indent=2))
