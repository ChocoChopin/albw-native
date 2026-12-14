#!/usr/bin/env python3
"""Audit original tree geometry/material correspondence on the west edge of FieldLight26.

Checks the original full-detail pair, before and after the production
centre-owned component decision. No ROM, build, save or raster is changed.
Quantized positions identify candidates; raw corner payload comparisons are
separate. Live selected texture and native/resident ownership need receipts.
"""
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path

import dvr_tree_authored_audit as geo
import dvr_tree_boundary_audit as boundary
import dvr_tree_component_scan as scan
import dvr_tree_payload_audit as payload


ASSETS = (
    ('FieldLight25', 0xc5e7a4fe, 'fld_o_2A', 2),
    ('FieldLight26', 0xcc1b7aef, 'fld_o_2B', 3),
)
MATERIAL = 'm_o_TreeLight'
SCALE = 10000.
EDGE_X = -32.


def in_strip(points):
    return (min(v[0] for v in points) <= EDGE_X+2 and
            max(v[0] for v in points) >= EDGE_X-2 and
            min(v[2] for v in points) <= 64 and max(v[2] for v in points) >= 32)


def corner(p):
    return tuple((k, tuple(p[k][0])) for k in sorted(p))


def collect(raw, name, mesh, tile):
    data = {}
    triangles, _ = geo.decode(raw, name, mesh, MATERIAL, payload=data)
    assert len(triangles) == len(data['faces'])
    groups = scan.groups(triangles)
    owner = {}
    for group, ts in groups.items():
        desc = scan.describe(ts, tile)
        if desc:
            for tri in ts:
                owner[id(tri)] = (group, desc['own'])
    shift = tile['x'], 0., tile['z']
    assert tile['course'] == 0
    result = []
    for retained_only in (False, True):
        faces, edges, vertices = Counter(), defaultdict(list), defaultdict(set)
        selected = Counter()
        for tri, attrs in zip(triangles, data['faces']):
            if id(tri) not in owner or (retained_only and not owner[id(tri)][1]):
                continue
            normal = geo.cross(geo.sub(tri[1], tri[0]), geo.sub(tri[2], tri[0]))
            if geo.dot(normal, normal) < 1e-14:
                continue
            world = tuple(geo.add(p, shift) for p in tri)
            if not in_strip(world):
                continue
            points = tuple(scan.qpoint(p, SCALE) for p in world)
            assert len(set(points)) == 3
            faces[scan.oriented_key(tri, shift, SCALE)] += 1
            selected[owner[id(tri)]] += 1
            for i in range(3):
                j = (i+1)%3
                u, v = points[i], points[j]
                a, b = corner(attrs[i]), corner(attrs[j])
                vertices[u].add(a)
                edges[min((u,v),(v,u))].append((u < v, a if u < v else b, b if u < v else a))
        result.append((faces, edges, vertices, selected))
    return result


def compare(a, b):
    af, ae, av, ag = a
    bf, be, bv, bg = b
    identical = sum((af & bf).values())
    # Shared open edges are the authored joins, unlike interior coincident
    # or duplicate edges. Compare opposite winding and all corner payloads.
    open_a = {k: v[0] for k,v in ae.items() if len(v)==1}
    open_b = {k: v[0] for k,v in be.items() if len(v)==1}
    common = open_a.keys() & open_b.keys()
    same_winding = sum(open_a[k][0] == open_b[k][0] for k in common)
    different = Counter()
    for k in common:
        for x,y in zip(open_a[k][1:], open_b[k][1:]):
            assert [p[0] for p in x]==[p[0] for p in y]
            different.update(sem for (sem,p),(_,q) in zip(x,y) if p!=q)
    shared_vertices = av.keys() & bv.keys()
    return dict(triangles=[sum(af.values()),sum(bf.values())],
                components=[len(ag),len(bg)],
                dropped_component_triangles=[sum(n for (_,own),n in x.items() if not own) for x in (ag,bg)],
                identical_oriented_faces=identical,
                shared_vertices=len(shared_vertices),
                shared_vertices_disjoint_payload=sum(not av[k]&bv[k] for k in shared_vertices),
                shared_open_edges=len(common),same_winding_edges=same_winding,
                different_raw_corner_semantics=dict(different),
                shared_edge_x=[min((v[0]/SCALE for k in common for v in k),default=None),
                               max((v[0]/SCALE for k in common for v in k),default=None)])


def main():
    tiles=boundary.load_tiles(boundary.REPO/'native/runtime/field_areas.h')
    files=dict(geo.romfs_files(geo.ROM))
    meshes,materials,digests=[],[],[]
    for area,key,name,mesh in ASSETS:
        raw=geo.sarc_asset(files[f'Archive/{area}.szs'](),key)
        digests.append(hashlib.sha256(raw).hexdigest())
        meshes.append(collect(raw,name,mesh,tiles[area]))
        materials.append(payload.material_state(raw,name,mesh,MATERIAL))
    native=compare(meshes[0][0],meshes[1][0])
    resident=compare(meshes[0][1],meshes[1][1])
    print(json.dumps(dict(assets=[dict(area=a[0],model=a[2],mesh=a[3],sha256=d) for a,d in zip(ASSETS,digests)],
                          material_field_equality={k:materials[0][k]==materials[1][k] for k in materials[0]},
                          original=native,retained=resident),indent=2))
    assert native==resident,'The resident component policy changes the original seam strip'
    assert materials[0]==materials[1],'The original material states differ'
    print('PASS: source seam strip and material state unchanged by resident tree component selection.')


if __name__=='__main__':
    main()
