#!/usr/bin/env python3
"""Read-only original geometry proof for the second Kakariko gateway's LOD pair.

The shared local pivot is a candidate, not a runtime transform. In particular
the low-detail archive's live placement and both raster routes need proof.
"""
import argparse
import hashlib
import math
import re
import struct

import dvr_tree_authored_audit as geo
import dvr_tree_component_scan as scan
import dvr_tree_payload_audit as payload
import dvr_map_texture_dependency_audit as textures
import dvr_course_texture_audit as course
from dvr_gateway_audit import ground_height, points
from event_catalog import byaml


ASSETS = (
    ('FieldLight9', 0xf036ddd9, 'fld_o_11', 12, 15, 15, 212, 316, 7,
     'ccefe9615902062cbf28e8c178ae1bd8328972a92a0b9e75dbefeb1d0fb1c573'),
    ('FieldLight16', 0x947fdb3a, 'fld_o_11_low', 10, 11, 11, 38, 80, 4,
     '15f0675037d165cae60318aa862ec1326ecc25200a626f613dd9528d9d1f29c8'),
)
LEAN = math.atan2(1.64765, 4.59021)
PIVOT = 11.84
ARCH_TEXTURES = {
    'sp_arch': (13, 64, 128, 4, 10880, '4ae20a8b9b27641e2b11f6041190dd9c83447391cfe2db132fa9eae6dee70b86'),
    'sp_arch_nrm': (12, 64, 128, 3, 5376, 'fc798b088bebdfdcadcccb667ffee183303c0d66b590cd2cd38ead2058a8f033'),
}


def material_proof(files, code, assets):
    """Require exact local material and texture payload parity, not live binding."""
    course.original_proof(code)
    states = []
    for spec, raw in zip(ASSETS, assets):
        area, _, name, mat_id = spec[:4]
        state = payload.material_state(raw, name, 1, 'm_sp_arch')
        states.append(state)
        src = textures.inspect(raw)
        mat = next(m for m in src['models'] if m['name'] == name)['materials'][mat_id]
        assert mat['name'] == 'm_sp_arch'
        assert mat['refs'] == [dict(unit=i, name=n, source_unit_enabled=True)
                               for i, n in enumerate(ARCH_TEXTURES)]
        for n, expected in ARCH_TEXTURES.items():
            row, = [t for t in src['textures'] if t['name'] == n]
            assert tuple(row[k] for k in ('format', 'width', 'height', 'levels', 'bytes', 'identity')) == expected
            print(area, n, 'embedded', row['identity'], 'bytes', row['bytes'])
        selected = course.select(code, 0, int(area.removeprefix('FieldLight'))-1)
        assert selected['path'] == 'World/Course/fld_o_Common.bch'
        common = textures.inspect(files[selected['path']]())
        assert not set(ARCH_TEXTURES) & {t['name'] for t in common['textures']}
    assert states[0] == states[1], 'High/low arch material payload differs'
    print('PASS: identical original arch material state and both embedded texture payloads; live binding remains unobserved.')


def measure(raw, spec):
    area, key, name, mat_id, nmesh, nmat, nt, nv, ground_mesh, digest = spec
    assert hashlib.sha256(raw).hexdigest() == digest
    b, c, v = geo.relocated(raw)
    assert v == 0x21 and geo.u32(b, c + 4) == 1
    m = geo.u32(b, geo.u32(b, c))
    assert geo.cstr(b, geo.u32(b, m + 0x84)) == name
    assert geo.fp(b, m + 4, 12) == (1., 0., 0., 0., 0., 1., 0., 0., 0., 0., 1., 0.)
    assert geo.u32(b, m + 0x44) == nmesh and geo.u32(b, m + 0x38) == nmat
    mesh = geo.u32(b, m + 0x40) + 0x38
    assert not geo.u32(b, m + 0x74) and not geo.u32(b, mesh + 0x14)
    assert geo.u16(b, mesh) == mat_id
    assert geo.u32(b,m)==4 and geo.u32(b,mesh+0x2c)==m
    # Exact metadata consumed by production dvr_gateway_shape.
    header=(geo.Path(__file__).resolve().parents[1]/'native/render/dvr_architecture.h').read_text()
    row=re.search(r'\{"'+name+r'",1,'+str(mat_id)+','+str(nmesh)+','+str(nmat)+r',\{([^}]+)\},DVR_GATEWAY_PAIR_FOOT_Z,\{([^}]+)\},DVR_GATEWAY_LEAN_RAD\}',header)
    assert row, name
    centre=tuple(float(x.rstrip('f')) for x in row[1].split(','))
    world=tuple(float(x.rstrip('f')) for x in row[2].split(','))
    assert math.dist(centre,geo.fp(b,mesh+0x20,3))<1e-6
    assert world==(-80.,0.,-48.)
    assert float(re.search(r'#define DVR_GATEWAY_PAIR_FOOT_Z ([0-9.]+)f',header)[1])==PIVOT
    tri, vertices = geo.decode(raw, name, 1, 'm_sp_arch')
    assert len(tri) == nt and vertices == nv
    ground, _ = geo.decode(raw, name, ground_mesh, 'm_o_grassA')
    pillars = []
    for ts in scan.groups(tri).values():
        edges = {tuple(sorted((t[j], t[(j + 1) % 3]))) for t in ts for j in range(3)}
        axes = []
        for u, w in edges:
            x, y, z = geo.sub(w, u)
            if abs(x) < .01 and abs(abs(y) - 4.59021) < .001 and abs(abs(z) - 1.64765) < .001:
                if y < 0:
                    u, w = w, u
                    x, y, z = -x, -y, -z
                assert abs(math.atan2(-z, y) - LEAN) < 1e-5
                axes.append((u, w))
        if axes:
            assert len(axes) == 1
            embedded = [p for p in points(ts) if p[1] <= 0.]
            assert embedded
            x = sum(p[0] for p in embedded) / len(embedded)
            assert any(abs(h) < 1e-5 for h in ground_height(ground, x, PIVOT))
            pillars.append(axes[0])
    assert len(pillars) == 2
    ps = points(tri)
    feet = [p for p in ps if p[1] <= 0.]
    # cos(theta)>0 throughout [-LEAN,+LEAN]. Dividing y' by cos(theta)
    # gives y-tan(theta)*(z-pivot), affine in tan(theta). Its two endpoint
    # inequalities prove every embedded vertex remains embedded for ALL ratios.
    t = math.tan(LEAN)
    lo = max(p[2] + p[1] / t for p in feet)
    hi = min(p[2] - p[1] / t for p in feet)
    assert lo + .01 < PIVOT < hi - .01
    for ratio in (0., .25, .5, 1., 1.5, 2.):
        a = LEAN * (1. - ratio)
        co, si = math.cos(a), math.sin(a)

        def f(p):
            return p[0], co*p[1]-si*(p[2]-PIVOT), PIVOT+si*p[1]+co*(p[2]-PIVOT)

        assert math.dist(f((0., 0., PIVOT)), (0., 0., PIVOT)) < 1e-10
        assert all(abs(math.dist(u, w)-math.dist(f(u), f(w))) < 1e-8
                   for tri_ in tri for u, w in zip(tri_, tri_[1:] + tri_[:1]))
        assert max(f(p)[1] for p in feet) < 0.
        assert all(abs(math.atan2(-geo.sub(f(w), f(u))[2], geo.sub(f(w), f(u))[1]) - LEAN*ratio) < 1e-5
                   for u, w in pillars)
        print(name, 'ratio', ratio, 'highest embedded', max(f(p)[1] for p in feet),
              'max displacement', max(math.dist(p, f(p)) for p in ps))
    print(area, hex(key), name, 'sha256', digest, 'footing pivot interval', lo, hi)
    return sorted(pillars), lo, hi


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--rom', type=geo.Path, default=geo.ROM)
    ap.add_argument('--code', type=geo.Path, default=geo.ROOT/'albw-native/build/rom/eu_code.bin')
    args = ap.parse_args()
    files = dict(geo.romfs_files(str(args.rom)))
    # Verify both authored stage placements, including the low LOD's
    # nonzero local offset. Their effective world translations coincide.
    field=(geo.Path(__file__).resolve().parents[1]/'native/runtime/field_areas.h').read_text()
    for area,name,unq in (('FieldLight9','fld_o_11',12),('FieldLight16','fld_o_11_low',309)):
        stage=byaml(files['World/Byaml/'+area+'_stage.byaml']())
        rows=[x for x in stage['Objs'] if x.get('NME')==name]
        assert len(rows)==1
        x=rows[0];assert (x['ID'],x['TYP'],x['UNQ'])==(25,7,unq)
        assert tuple(x['SRT'][:6])==(1.,1.,1.,0.,0.,0.)
        origin=re.search(r'\{0,\s*\d+,\s*([-\d.]+)f,\s*([-\d.]+)f,\s*\d+,\s*\d+,\s*"[^"]+",\s*"'+area+r'"\}',field)
        assert origin
        s=x['SRT'];world=(float(origin[1])+s[6],s[7],float(origin[2])+s[8])
        assert math.dist(world,(-80.,0.,-48.))<1e-5
        print('placement',area,name,'UNQ',unq,'local',s[6:],'world',world)
    assets = [geo.sarc_asset(files['Archive/' + a[0] + '.szs'](), a[1]) for a in ASSETS]
    observed = [measure(raw, spec) for raw, spec in zip(assets, ASSETS)]
    material_proof(files, args.code.read_bytes(), assets)
    # The measured pillar edges must actually match in the original local
    # geometry, not just have a similar slope.
    assert all(math.dist(u, w) < 1e-4 for a, b in zip(observed[0][0], observed[1][0]) for u, w in zip(a, b))
    print('PASS: exact paired arch LOD geometry, shared ground pivot', PIVOT,
          'interval', max(a[1] for a in observed), min(a[2] for a in observed))
    print('Authored placement proven; no live placement, visibility, shadow, or raster acceptance established.')


if __name__ == '__main__':
    main()
