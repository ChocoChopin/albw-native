#!/usr/bin/env python3
"""Original interior wall/embedded-cue geometry inventory for selected fixtures.

Source-space evidence only. Never select a live mesh for fade, spawn a game,
modify saves, or infer the actual camera/room from a source bounding box.
"""
import argparse
from collections import defaultdict
import hashlib
import json
import math
from pathlib import Path
import struct

import dvr_tree_authored_audit as geo
from extract_code import EU_SHA1
from dvr_tree_component_scan import groups
from dvr_tree_resource_audit import sarc


# Historical p0 model inventories include MilkUra, Link, East1F00 and
# FallWall. Rental is the alternate authored asset, not an observed variant.
# Name inventories alone do not prove exact captured draw/mesh identity.
CASES=(('IndoorDark1',0xfd1a6347,'idr_MilkUra',3),
       ('IndoorLight1',0x3026b53c,'idr_Link',1),
       ('IndoorLight1',0x25437700,'idr_Rental',1),
       ('DungeonEast1',0xcdce25fc,'dgn_East1F00',2),
       ('DungeonEast1',0xf942426a,'dgn_East1F_FallWall',208))


def native_interior_state(code):
    if hashlib.sha1(code).hexdigest()!=EU_SHA1:
        raise ValueError('Unexpected original EU executable')
    def word(a):return struct.unpack_from('<I',code,a-0x100000)[0]
    def string(a):return code[a-0x100000:].split(b'\0',1)[0].decode('ascii')
    words={0x605c38:0xeaf1e12c,0x604ef8:0xeaf0ed31,
           0x27e12c:0xe59a4000,0x27e138:0xe1a01009,0x27e13c:0xe1a00006,
           0x27e140:0xeb0c2aa0,0x27e144:0xe3500000,0x27e148:0x159a4004,
           0x27e158:0xeb102d83,0x27e168:0xeb102d7f,0x27e514:0x70c180,
           0x70c180:0x6f874e,0x70c184:0x6f8757,
           0x240468:0xebfc37ee,0x24048c:0xebfca79a,0x2404b0:0xebfca454,
           0x240934:0xeb0c3400,0x2409d4:0xeb07d32e,0x240ab0:0xebfffdbf}
    strings={0x6f874e:'idr_Link',0x6f8757:'idr_Rental',
             0x27e518:'MapActor/%s.bch',0x27e528:'MapActor/%s.kcl',
             0x5beab4:'MojRupeePaint',0x5beadc:'RupeePaint_green',
             0x5beaf0:'RupeePaint_blue',0x5beb00:'RupeePaint_red',
             0x2408b0:'cState_Appear',0x2408c4:'cState_Disappear'}
    if any(word(a)!=v for a,v in words.items()) or any(string(a)!=v for a,v in strings.items()):
        raise ValueError('Original house/paint constructor identity mismatch')
    return dict(executable_sha1=EU_SHA1,words={hex(a):hex(v) for a,v in words.items()},
                strings={hex(a):v for a,v in strings.items()},
                house=dict(factory='0x605c18',constructor='0x27e0f0',
                           predicate='0x588bc8',false_model='idr_Link',true_model='idr_Rental',
                           requests=['MapActor/%s.bch','MapActor/%s.kcl'],
                           live_flag_value='unresolved'),
                wall_paint=dict(factory='0x604ed8',constructor='0x2403c4',
                                model_constructor='0x14e428',animation_constructor='0x16a2fc',
                                collision_constructor='0x54d93c',
                                native_states=['cState_Appear','cState_Disappear'],
                                live_state='unresolved'))


def bounds(ts):
    return [[round(fn(v[j] for t in ts for v in t),5) for j in range(3)] for fn in (min,max)]


def orientations(ts):
    a=[0.,0.,0.]
    for t in ts:
        n=geo.cross(geo.sub(t[1],t[0]),geo.sub(t[2],t[0]));area=math.sqrt(geo.dot(n,n))*.5
        if area<1e-8:continue
        f=abs(n[1])/(area*2)
        a[0 if f<.2 else 1 if f>.8 else 2]+=area
    total=sum(a)
    return dict(area=round(total,5),vertical_fraction=round(a[0]/total,5) if total else 0,
                horizontal_fraction=round(a[1]/total,5) if total else 0)


def vertical_planes(ts):
    """Source triangle ordinals on axis-aligned vertical planes.

    Ordinals refer to the checked decoder's source index-list order. They
    cannot be applied to native filtered draw ranges without a mapping.
    """
    planes=defaultdict(list)
    for i,t in enumerate(ts):
        n=geo.cross(geo.sub(t[1],t[0]),geo.sub(t[2],t[0]));length=math.sqrt(geo.dot(n,n))
        if length<1e-8:continue
        for axis in (0,2):
            values=[v[axis] for v in t]
            if abs(n[axis])/length>.999 and max(values)-min(values)<.01:
                planes[axis,round(sum(values)/3,3),1 if n[axis]>0 else -1].append((i,t))
                break
    return [dict(axis='x' if axis==0 else 'z',coordinate=coordinate,facing=sign,
                 source_triangle_ordinals=[i for i,t in members],bounds=bounds([t for i,t in members]),
                 **orientations([t for i,t in members]))
            for (axis,coordinate,sign),members in sorted(planes.items())]


def plane_near_bounds(plane,box,band):
    axis=0 if plane['axis']=='x' else 2
    a,b=box;lo,hi=plane['bounds'];c=plane['coordinate']
    return (a[axis]<=c+band and b[axis]>=c-band and
            all(a[j]<=hi[j]+band and b[j]>=lo[j]-band for j in range(3) if j!=axis))


def inspect(raw,model,materials):
    b,c,ver=geo.relocated(raw);tab,count=struct.unpack_from('<2I',b,c)
    m,=[p for i in range(count) for p in [geo.u32(b,tab+i*4)] if geo.cstr(b,geo.u32(b,p+0x84))==model]
    mat,nmat=struct.unpack_from('<2I',b,m+0x34);mesh,nmesh=struct.unpack_from('<2I',b,m+0x40)
    stride=0x2c if ver==0x21 else 0x58;rows=[]
    for i in range(nmesh):
        p=mesh+i*0x38;mi=geo.u16(b,p);node=geo.u16(b,p+4)
        if mi>=nmat:raise ValueError('Mesh material outside original table')
        name=geo.cstr(b,geo.u32(b,mat+mi*stride+stride-4));state=materials.get(mi)
        if state is None or state['name']!=name:raise ValueError(f'Material identity mismatch {model}/{i}/{mi}/{name}')
        r=dict(mesh=i,node=node,material=mi,name=name,material_state=state,
               render_layers=[layer for layer in range(4) if geo.u32(b,m+0x48+8*layer)<=p<geo.u32(b,m+0x4c+8*layer)])
        try:
            ts,nv=geo.decode(raw,model,i,name)
            if not ts:raise ValueError('Empty mesh geometry')
            r.update(triangles=len(ts),vertices_upper_bound=nv,bounds=bounds(ts),**orientations(ts))
            # Same original mesh/material can include disconnected wall,
            # furniture or detail islands. Preserve the original ranges.
            components=[]
            for k,tri in groups(ts).items():
                stats=orientations(tri)
                if stats['area']>0:components.append(dict(id=k,triangles=len(tri),bounds=bounds(tri),**stats))
            r['component_count']=len(components)
            r['components']=sorted(components,key=lambda a:(-a['area'],a['id']))
            r['mixed_orientation']=r['vertical_fraction']>.2 and r['horizontal_fraction']>.2
            r['vertical_planes']=vertical_planes(ts)
        except (AssertionError,ValueError,IndexError,KeyError,struct.error) as exc:
            r['geometry_unresolved']=f'{type(exc).__name__}: {exc}'
        rows.append(r)
    # Only report illustrative proximity for explicitly inspected shell
    # material identities. Names are not a general wall admission policy.
    for r in rows:
        if r['name'] not in ('m_wall','m_wallUra','m_wall0','m_wall0_out'):continue
        for p in r.get('vertical_planes',[]):
            p['nearby_component_candidates']=[dict(mesh=other['mesh'],material=other['material'],name=other['name'],component=c['id'])
                for other in rows if other is not r for c in other.get('components',[])
                if plane_near_bounds(p,c['bounds'],.35)]
    return dict(sha256=hashlib.sha256(raw).hexdigest(),bytes=len(raw),version=ver,model=model,
                model_world=geo.fp(b,m+4,12),bones=geo.u32(b,m+0x74),
                resource_content_counts=[geo.u32(b,c+12*i+4) for i in range(15)],meshes=rows)


def audit(rom,ledger,code):
    native=native_interior_state(code)
    files=dict(geo.romfs_files(str(rom)));archives={};results=[]
    materials=ledger['resources']['material_rows']
    for scene,member,model,unq in CASES:
        archive=f'Archive/{scene}.szs'
        if archive not in archives:archives[archive]=sarc(files[archive]())[1]
        raw,=[raw for h,n,raw in archives[archive] if h==member]
        stage=ledger['stages'][scene];actor,=[r for r in stage['records']['Objs'] if r['original']['UNQ']==unq]
        table={int(r['material_index']):r['fields'] for r in materials if (r['archive'],r['member_hash'],r['model'])==(archive,f'{member:08x}',model)}
        detail=inspect(raw,model,table)
        detail.update(scene=scene,archive=archive,member_hash=f'{member:08x}',authored_actor=actor['original'],
                      profile=actor.get('factory_candidate'),
                      room_bounds=[r['original'] for r in stage['records']['System'] if r['original']['ID']==27],
                      separate_objects=[dict(original=r['original'],profile=r.get('factory_candidate',{}).get('name')) for r in stage['records']['Objs'] if r is not actor],
                      visual='unresolved',actual_instance_mesh_state='unresolved')
        if scene=='IndoorLight1':detail['native_state_evidence']=native
        # These three fixed room-shell placements are authored identity;
        # the moving FallWall is deliberately excluded from this comparison.
        identity=(1.,0.,0.,0.,0.,1.,0.,0.,0.,0.,1.,0.)
        if actor['original']['SRT']==[1.,1.,1.,0.,0.,0.,0.,0.,0.] and detail['model_world']==identity:
            for mesh in detail['meshes']:
                if mesh['name'] not in ('m_wall','m_wallUra','m_wall0','m_wall0_out'):continue
                for plane in mesh.get('vertical_planes',[]):
                    plane['nearby_separate_actor_candidates']=[dict(unq=r['original']['UNQ'],profile=r['profile'],position=r['original']['SRT'][6:])
                        for r in detail['separate_objects'] if plane_near_bounds(plane,[r['original']['SRT'][6:]]*2,.5)]
        results.append(detail)
    return results


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--rom',type=Path,default=geo.ROM)
    p.add_argument('--code',type=Path,default=geo.ROOT/'albw-native/build/rom/eu_code.bin')
    p.add_argument('--ledger',type=Path,default=geo.ROOT/'native-scene-sweep/coverage-ledger.json')
    p.add_argument('--output',type=Path,help='Optional derived local JSON; not a runtime receipt')
    a=p.parse_args();j=json.loads(a.ledger.read_text(encoding='utf-8'));results=audit(a.rom,j,a.code.read_bytes())
    if a.output:
        a.output.write_text(json.dumps(results,indent=2),encoding='utf-8')
    for r in results:
        print(r['scene'],r['model'],r['member_hash'],r['sha256'],'bones',r['bones'],
              'world',r['model_world'],'meshes',len(r['meshes']))
        for m in r['meshes']:
            print(' ',m['mesh'],m['node'],m['material'],m['name'],m.get('bounds'),
                  m.get('vertical_fraction'),m.get('horizontal_fraction'),m.get('component_count'),
                  m.get('triangles'),m.get('geometry_unresolved',''))
            if m['name'] in ('m_wall','m_wallUra','m_wall0','m_wall0_out'):
                for p in m.get('vertical_planes',[]):
                    print('   plane',p['axis'],p['coordinate'],p['facing'],len(p['source_triangle_ordinals']),
                          p['bounds'],sorted({x['name'] for x in p['nearby_component_candidates']}),
                          p.get('nearby_separate_actor_candidates',[]))
    return 0


if __name__=='__main__':raise SystemExit(main())
