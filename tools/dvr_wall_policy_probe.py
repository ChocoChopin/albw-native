#!/usr/bin/env python3
"""Run the C fourth-wall policy against original, locally decoded room geometry.

This is an offline geometry/identity test; its poses are controlled geometric
probes, not captures from a running game. No ROM assets are written to Git.
"""
import argparse
import hashlib
import json
import math
from pathlib import Path
import struct
import subprocess

import dvr_tree_authored_audit as geo


# Exact source identity audited by Compatibility. A name or material alone
# cannot admit a room, and the two alternative house assets are distinct.
CASES = (
    ('IndoorDark1', 'idr_MilkUra', 0xfd1a6347, 3, 6, 22, 18, 'm_wallUra',
     'c71fb914427486f4aa29907be56310be4625d28de8e3ef2063c165fea82acd48', True),
    ('IndoorLight1', 'idr_Link', 0x3026b53c, 1, 5, 18, 18, 'm_wall',
     'a13cde4fd38637de25b27c6725619aa4dc39fa973c7b27132da18ac49ecc2f66', True),
    ('IndoorLight1', 'idr_Rental', 0x25437700, 1, 2, 11, 16, 'm_wall',
     '6cc381b95ff0fd9d14d744692deabd62e249791bd61c3a72352e8ce75e960ca4', False),
    ('DungeonEast1', 'dgn_East1F00', 0xcdce25fc, 2, 1, 4, 8, 'm_wall0',
     '65af5f479d3296971748cd59ae2f32e852dbfa5ef8a2ddcf74f4b7e510962751', False),
    ('DungeonEast1', 'dgn_East1F_FallWall', 0xf942426a, 208, 2, 2, 2, 'm_wall0',
     '1d8cb2803eaac1419d2f1a17113cbb100118711c24cea73d04d1efd631ff6210', False),
)


def checked_planes(raw, case, evidence):
    scene, model, member, unq, mesh, node, material, name, sha, admitted = case
    if hashlib.sha256(raw).hexdigest() != sha or evidence['sha256'] != sha:
        raise ValueError(f'{model}: source resource changed')
    if (evidence['scene'], evidence['member_hash'], evidence['authored_actor']['UNQ']) != (
            scene, f'{member:08x}', unq):
        raise ValueError(f'{model}: authored identity mismatch')
    b, cont, ver = geo.relocated(raw)
    table, count = struct.unpack_from('<2I', b, cont)
    m, = [p for i in range(count) for p in [geo.u32(b, table + 4*i)]
          if geo.cstr(b, geo.u32(b, p+0x84)) == model]
    meshes, n = struct.unpack_from('<2I', b, m+0x40)
    if mesh >= n or (geo.u16(b, meshes+mesh*0x38), geo.u16(b, meshes+mesh*0x38+4)) != (material, node):
        raise ValueError(f'{model}: native mesh identity changed')
    # The two admitted fixture shells have identity placement/model
    # transforms. Dynamic or room-complex assets are exclusion controls.
    if admitted and (tuple(geo.fp(b, m+4, 12)) != (1,0,0,0,0,1,0,0,0,0,1,0) or
                     evidence['authored_actor']['SRT'] != [1,1,1,0,0,0,0,0,0]):
        raise ValueError(f'{model}: fixture is no longer an identity placement')
    row, = [r for r in evidence['meshes'] if (r['mesh'],r['node'],r['material'],r['name']) ==
            (mesh,node,material,name)]
    triangles, _ = geo.decode(raw, model, mesh, name)
    if len(triangles) != row['triangles']:
        raise ValueError(f'{model}: source index-list topology mismatch')
    planes = []
    used = set()
    for p in row['vertical_planes']:
        axis = {'x':0,'z':2}[p['axis']]
        normal = tuple(p['facing'] if k==axis else 0 for k in range(3))
        coordinate = p['coordinate']
        indices = p['source_triangle_ordinals']
        if not indices or used.intersection(indices):
            raise ValueError(f'{model}: overlapping or empty source plane')
        used.update(indices)
        ts = [triangles[i] for i in indices]
        for t in ts:
            n = geo.cross(geo.sub(t[1],t[0]),geo.sub(t[2],t[0]))
            if not (geo.dot(n,normal)>0 and all(abs(v[axis]-coordinate)<.015 for v in t)):
                raise ValueError(f'{model}: actual source triangle not on nominated plane')
        planes.append((f"{p['axis']}={coordinate:g}/{p['facing']:+d}",
                       normal,coordinate*p['facing'],ts))
    if admitted and len(used)!=len(triangles):
        raise ValueError(f'{model}: incomplete shell partition')
    return planes, len(triangles), len(used)


def rotate(v, angle, translate):
    c,s=math.cos(angle),math.sin(angle)
    return (c*v[0]+s*v[2]+translate[0],v[1]+translate[1],-s*v[0]+c*v[2]+translate[2])


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--rom', type=Path, default=geo.ROM)
    p.add_argument('--audit', type=Path, default=geo.ROOT/'native-scene-sweep/interior-wall-audit.json')
    p.add_argument('--probe', required=True, type=Path, help='Compiled dvr_wall_policy_test executable')
    args=p.parse_args()
    audit=json.loads(args.audit.read_text(encoding='utf-8'))
    files=dict(geo.romfs_files(str(args.rom)))
    lines=[]; probes=[]; models=[]

    def queue(model, label, plane, eyes, samples, valid, expected, turn=0):
        name,normal,offset,tri=plane
        if turn:
            delta=(14,2,-19)
            normal=rotate(normal,turn,(0,0,0))
            offset+=geo.dot(normal,delta)
            tri=[tuple(rotate(v,turn,delta) for v in t) for t in tri]
            eyes=[rotate(e,turn,delta) for e in eyes]
            samples=[(rotate(v,turn,delta),w) for v,w in samples]
        ident=len(probes)
        probes.append((model,label,name,valid,expected))
        lines.append(f'{ident} {int(valid)} {len(tri)} {len(samples)}')
        lines.append(' '.join(map(str,(*normal,offset))))
        lines.extend(' '.join(map(str,v)) for t in tri for v in t)
        lines.extend(' '.join(map(str,v)) for v in eyes)
        lines.extend(' '.join(map(str,(*v,w))) for v,w in samples)

    for case in CASES:
        scene,model,member,*_=case
        evidence,=[r for r in audit if r['scene']==scene and r['model']==model]
        raw=geo.sarc_asset(files[evidence['archive']](),member)
        planes,tri_count,partitioned=checked_planes(raw,case,evidence)
        models.append((model,tri_count,partitioned,len(planes),case[-1]))
        if not case[-1]:
            # Same-looking Rental stateful wall, complex East dungeon and
            # rail-driven mechanism deliberately remain ineligible.
            for plane in planes:
                queue(model,'unadmitted authored identity',plane,[(5,1,4),(5.1,1,4)],
                      [((5,1,-6),1)],False,(0,0,0,0))
            continue
        front='z=-2/-1'
        back=next(name for name,*_ in planes if name.startswith('z=') and name.endswith('/+1'))
        right='x=6/-1'
        # Two houses share a real open doorway, but Link's front wall also
        # has window holes. Select the exact geometry, not its bounding box.
        for plane in planes:
            name=plane[0]
            expected=(1,1,1,1) if name==front else (0,0,0,0)
            queue(model,'front low solid',plane,[(5.4,1,4),(5.5,1,4)],[((5.5,1,-6),1)],True,expected)
            queue(model,'front low solid rotated',plane,[(5.4,1,4),(5.5,1,4)],[((5.5,1,-6),1)],True,expected,math.radians(37))
            queue(model,'front high clear',plane,[(5.4,20,4),(5.5,20,4)],[((5.5,1,-6),1)],True,(0,0,0,0))
            queue(model,'through doorway',plane,[(-.1,1,4),(.1,1,4)],[((0,1,-6),1)],True,(0,0,0,0))
            queue(model,'right-side orbit',plane,[(14,1,-7),(14,1,-7.1)],[((0,1,-7),1)],True,
                  (1,1,1,1) if name==right else (0,0,0,0))
            # The rear view selects a different plane of exactly the same mesh.
            queue(model,'rear orbit',plane,[(5.4,2,-24),(5.5,2,-24)],[((5.5,2,-6),1)],True,
                  (1,1,1,1) if name==back else (0,0,0,0))
            # Ray enters an actual Link window at x=2.8,y=3. A solid
            # Milk wall at the same coordinates provides the control.
            window_hit=model=='idr_MilkUra' and name==front
            queue(model,'through window or solid control',plane,[(2.75,3,4),(2.85,3,4)],
                  [((2.8,3,-6),1)],True,(1,1,1,1) if window_hit else (0,0,0,0))
        # Ensure that a real narrow doorway edge can occlude just one eye.
        plane,=[p for p in planes if p[0]==front]
        queue(model,'asymmetric doorway edge',plane,[(1.1,1,0),(2.0,1,0)],
              [((1.1,1,-6),1)],True,(0,1,1,1))

    result=subprocess.run([str(args.probe.resolve()),'--probe'],
                          input=str(len(probes))+'\n'+'\n'.join(lines)+'\n',
                          text=True,check=True,capture_output=True)
    output=result.stdout.splitlines()
    if len(output)!=len(probes):
        raise ValueError('missing C policy results')
    failures=[]
    for i,(line,probe) in enumerate(zip(output,probes)):
        idx,valid,l,r,union,score=line.split()
        observed=(int(l,16),int(r,16),int(union,16),float(score))
        model,label,plane,expected_valid,expected=probe
        if int(idx)!=i or bool(int(valid))!=expected_valid or observed!=expected:
            failures.append((model,label,plane,observed,expected))
    for model,total,mapped,planes,admitted in models:
        print(f'{model}: {mapped}/{total} source triangles partitioned, {planes} planes, '
              f'geometry fixture eligible={admitted}')
    for failure in failures:
        print('FAIL',failure)
    print(f'{len(probes)-len(failures)}/{len(probes)} C geometry decisions verified; actual game rendering untested')
    return bool(failures)


if __name__=='__main__':
    raise SystemExit(main())
