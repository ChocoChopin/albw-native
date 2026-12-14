#!/usr/bin/env python3
"""Prove the sign constructor gate, exact stage placements and BCH identities.

The generated C inventory carries original placement and flag data only; it
does not assert that an unvisited sign is intact or authorize actor spawning.
"""
import argparse
import hashlib
import struct
from collections import Counter

from dvr_tree_authored_audit import ROM, ROOT, romfs_files, relocated, u32, cstr
from dvr_tree_boundary_audit import load_tiles, REPO
from dvr_tree_resource_audit import sarc, models, external_textures
from dvr_stage_factory_audit import factory_map
from dvr_room_slot_audit import original_route
from event_catalog import byaml
from gen_field_areas import sarc_hash


ASSETS = {
    277: ('Signboard', 22564, 'fbbafc630a3e9646a00ddca79d0dc53f444f53e055042cc50a06b2f0611d51d7', 0x35d1c23e9ce85eee),
    278: ('SignboardRental', 24960, 'e6fef1238d509a0aea370b23d36b25078ebf19dd302ae78daf8912836b917fcf', 0xbf762af4275541c6),
}
BITS = {232: 129, 233: 221, 235: 229, 242: 149, 250: 173, 375: 297, 902: 902}
HEADER = REPO/'native/runtime/dvr_sign_placements.inc'


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def native_proof(code):
    original_route(code)  # exact event-flag translation and lookup instructions
    mapping, _ = factory_map(code)
    require([mapping[i]['profile'] for i in (120, 542)] == [277, 278], 'sign factory changed')
    w = lambda a: struct.unpack_from('<I', code, a-0x100000)[0]
    words = {
        0x1e6af8: 0xe92d4070, 0x1e6afc: 0xe1a04000, 0x1e6b00: 0xe2800004,
        0x1e6b04: 0xeb0d8281, 0x1e6b08: 0xe3500000, 0x1e6b10: 0x1a000004,
        0x1e6b14: 0xe2840004, 0x1e6b18: 0xeb0d83f6, 0x1e6b1c: 0xe3500000,
        0x1e6b20: 0x13a00000, 0x1e6b28: 0xe3a00001, 0x1e6b2c: 0xe5c452d7,
        0x547510: 0xe5d02037, 0x547514: 0xe1d013ba, 0x547518: 0xe59f0004,
        0x54751c: 0xe5900000, 0x547520: 0xea00eb54, 0x547524: 0x70c8e0,
        0x547af8: 0xe1d013b8, 0x547afc: 0xe3510000, 0x547b00: 0x03a00001,
        0x547b04: 0x0a000003, 0x547b08: 0xe5d02036, 0x547b0c: 0xe59f0008,
        0x547b10: 0xe5900000, 0x547b14: 0xea00e9d7, 0x547b1c: 0x70c8e0,
        0x582278: 0xe3510000, 0x58227c: 0x0a00001c,
        # Category3 selects the current inline course owner and its 32-byte
        # flag bank. This is the same original route used by breakable walls.
        0x582298: 0x5822d4, 0x5822d4: 0xe5900040,
        0x52a034: 0xe2800f47, 0x52a038: 0xe1a022a1, 0x52a03c: 0xe7902102,
        0x52a040: 0xe201001f, 0x52a044: 0xe3a01001, 0x52a048: 0xe0120011,
        0x4ac000: 0xe2860044, 0x4ac004: 0xe2829018, 0x4ac008: 0xe1d211d8,
        0x4ac00c: 0xe1610381, 0x4ac010: 0xe0800101, 0x4ac014: 0xe5860040,
        0x1bbf78: 0xe2860f47, 0x1bbf80: 0xe3a02020,
    }
    require(all(w(a) == v for a, v in words.items()), 'original sign constructor flag gate changed')
    require(all(struct.unpack_from('<H', code, 0x69bc52-0x100000+2*i)[0] == bit for i, bit in BITS.items()), 'sign flag mapping changed')
    # Prove the common sign factory calls its constructor and the constructor
    # calls this precise gate. The Ghidra listing is not the proof of the call.
    def target(a):
        i = w(a)
        if i & 0x0e000000 != 0x0a000000:
            return None
        return a+8+((i & 0xffffff)-((i & 0x800000)<<1))*4
    require(any(target(a) == 0x1c3d30 for a in range(0x603de8, 0x603e10, 4)), 'common sign factory route changed')
    require(sum(target(a) == 0x1e6af8 for a in range(0x1c3d30, 0x1c4190, 4)) == 1, 'sign constructor gate route changed')
    require(target(0x547520)==0x582278 and target(0x5822d8)==0x52a034,
            'sign negative course flag dispatch changed')


def fingerprint(raw):
    h = 14695981039346656037
    for x in raw:
        h = ((h ^ x)*1099511628211) & 0xffffffffffffffff
    return h


def asset(entries, mult, profile):
    name, size, sha, fnv = ASSETS[profile]
    path = 'World/Actor/'+name+'.bch'
    found = [raw for h, n, raw in entries if h == sarc_hash(path, mult) and n in (None, path)]
    require(len(found) == 1, 'missing or ambiguous exact '+path)
    raw = found[0]
    require((len(raw), hashlib.sha256(raw).hexdigest(), fingerprint(raw)) == (size, sha, fnv), 'sign asset differs: '+path)
    require(set(models(raw)) == {'Signboard_Upper', 'Signboard_Lower'}, 'sign model identities differ')
    b,c,_ = relocated(raw)
    for i in range(u32(b,c+4)):
        m = u32(b,u32(b,c)+4*i)
        name2 = cstr(b,u32(b,m+0x84))
        mt,nmat = struct.unpack_from('<2I',b,m+0x34)
        require(nmat == 1 and u32(b,m+0x44) == 1 and u32(b,m+0x74) == 0, 'unexpected sign mesh/material/skeleton layout')
        require(cstr(b,u32(b,mt+0x1c)) == name and not cstr(b,u32(b,mt+0x20)) and not cstr(b,u32(b,mt+0x24)), 'unexpected sign texture reference')
        require(not external_textures(raw,name2), 'sign texture is not embedded')
    return raw


def bit(category, ident):
    if ident == 0:
        return -1  # no predicate
    if category == 4 and ident in BITS:
        return BITS[ident]
    return -2  # other native domains are not independently proven


def course_sign_bit(stage, o, xyz):
    require(o['ID']==120 and o['TYP']==3 and o['UNQ']==235 and
            o['FLG']==[0,3,0,171] and xyz==[58.,0.,70.], 'course-local sign differs')
    # Same original bit selects the nearby breakable rubble and its
    # explicitly linked camera-focus actor. This admits only the sign.
    wall,=[r for r in stage['Objs'] if r['UNQ']==233]
    focus,=[r for r in stage['Objs'] if r['UNQ']==234]
    require(wall['ID']==239 and wall['ARG'][4:7]==[3,0,171] and
            wall['SRT'][6:]==[-6.,0.,-27.] and wall['FLG']==[0]*4 and
            focus['ID']==41 and focus['FLG']==[0,3,0,171] and
            focus['ARG'][4:7]==[3,0,171] and focus['LNK']==[[233,0,0]],
            'original linked course-local flag users differ')
    return 128*8+171


def generate():
    native_proof((ROOT/'albw-native/build/rom/eu_code.bin').read_bytes())
    files = dict(romfs_files(str(ROM)))
    tiles = load_tiles(REPO/'native/runtime/field_areas.h')
    rows = []
    source_assets = {}
    for course, prefix in ((0,'FieldLight'),(1,'FieldDark')):
        origins = {r['NME']:r['POS'] for r in byaml(files['World/Byaml/'+prefix+'_course.byaml']())['SET']}
        for name in sorted(tiles):
            t = tiles[name]
            if t['course'] != course:
                continue
            stage = byaml(files['World/Byaml/'+name+'_stage.byaml']())
            candidates = [o for o in stage['Objs'] if o.get('ID') in (120,542) and o.get('TYP') == 3]
            if not candidates:
                continue
            mult, entries = sarc(files['Archive/'+name+'.szs']())
            for profile in {277 if o['ID']==120 else 278 for o in candidates}:
                raw=asset(entries,mult,profile)
                if profile in source_assets:
                    require(source_assets[profile]==raw,'sign resources not byte-identical')
                else:
                    source_assets[profile]=raw
            for o in candidates:
                profile = 277 if o['ID']==120 else 278
                pc,nc,p,n = o['FLG']
                xyz = [struct.unpack('<f',struct.pack('<f',a+b))[0] for a,b in zip(o['SRT'][6:],origins[name])]
                neg=bit(nc,n)
                if (course,t['scene'],o['UNQ'],profile)==(0,34,235,277):
                    neg=course_sign_bit(stage,o,xyz)
                rows.append((course,t['scene'],o['UNQ'],profile,bit(pc,p),neg,xyz,name,o['FLG']))
    counts = Counter(r[3] for r in rows)
    require(counts == {277:30,278:7}, f'original sign count differs: {counts}')
    require(len({r[:3] for r in rows}) == len(rows), 'duplicate stage sign identity')
    house, = [r for r in rows if r[7]=='FieldLight27']
    require(house[:6] == (0,26,54,277,-1,-1) and house[6] == [10.5,3.,52.], 'Link house sign differs')
    course_sign, = [r for r in rows if r[5]>=128*8]
    require(course_sign[:6]==(0,34,235,277,-1,1195), 'unexpected course-local sign')
    # A 0.12-unit position match must be unique within each profile/course.
    for i,r in enumerate(rows):
        for s in rows[i+1:]:
            require(r[0]!=s[0] or r[3]!=s[3] or any(abs(a-b)>=limit for a,b,limit in zip(r[6],s[6],(.24,.4,.24))), 'ambiguous sign placement')
    def f32(x):
        t = format(x,'.9g')
        return t+('.0' if '.' not in t and 'e' not in t else '')+'f'
    out = ['/* Generated by tools/dvr_sign_source_audit.py from original registered stages. */']
    for c,s,u,p,a,b,xyz,name,flg in sorted(rows,key=lambda r:r[:3]):
        out.append('    {%d,%d,%d,%d,%d,%d,{%s}}, /* %s FLG %s */' % (c,s,u,p,a,b,','.join(map(f32,xyz)),name,flg))
    return '\n'.join(out)+'\n', rows, source_assets


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--generate',action='store_true')
    ap.add_argument('--fixture',action='store_true',help='write exact original source asset bytes for the private host test')
    a = ap.parse_args()
    header, rows, assets = generate()
    if a.generate:
        require(not HEADER.exists(), 'refuse to overwrite existing generated inventory')
        HEADER.write_bytes(header.encode('ascii'))
    else:
        require(HEADER.read_bytes()==header.encode('ascii'), 'checked-in sign inventory differs from original')
    if a.fixture:
        p=ROOT/'native-scene-sweep/scratch/dvr-sign-source-fixture.bin'
        payload=assets[277]+assets[278]
        if p.exists():
            require(p.read_bytes()==payload,'existing sign fixture differs')
        else:
            p.write_bytes(payload)
        print('private source fixture SHA256',hashlib.sha256(payload).hexdigest(),len(payload))
    print('PASS: original sign factory/constructor/flag gate, exact BCH texture variants, %d original registered sign placements' % len(rows))
    print('inventory SHA256',hashlib.sha256(header.encode('ascii')).hexdigest())


if __name__ == '__main__':
    main()
