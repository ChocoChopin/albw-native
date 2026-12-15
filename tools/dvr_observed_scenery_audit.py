#!/usr/bin/env python3
"""Verify the original conditional mass-scenery placements and native flag domains.

The generated inventory only identifies previously observed native scenery. It
cannot authorize construction, predict intact state, or certify live pixels.
"""
import argparse
from collections import Counter
import struct

from dvr_actor_condition_audit import original_gate
from dvr_sign_source_audit import native_proof as course_flag_proof, require
from dvr_stage_factory_audit import factory_map
from dvr_tree_authored_audit import ROOT, ROM, romfs_files
from dvr_tree_boundary_audit import REPO, load_tiles
from event_catalog import byaml


HEADER = REPO / 'native/runtime/dvr_observed_scenery_placements.inc'
FAMILIES = {51: (316, 'MassGrass', 'DVR_OBS_GRASS'),
            69: (323, 'MassRock', 'DVR_OBS_ROCK'),
            118: (319, 'MassLawnLight', 'DVR_OBS_LAWN')}
GROUPS = {(1, 69, 11): ([4, 3, 250, 138], 31),
          (5, 69, 83): ([0, 4, 0, 348], 4),
          (13, 51, 11): ([0, 4, 0, 730], 14),
          (13, 118, 83): ([0, 4, 0, 730], 18),
          (13, 69, 105): ([0, 4, 0, 730], 5)}


def generate(code, files, tiles):
    original_gate(code)  # Objs loader, Type9 generic positive/negative gate.
    course_flag_proof(code)  # Category3 current inline course bank and bit test.
    mapping, _ = factory_map(code)
    for ident, (profile, name, _) in FAMILIES.items():
        require((mapping[ident]['profile'], mapping[ident]['name']) == (profile, name), 'mass factory changed')
    for event, bit in ((250, 173), (348, 269), (730, 685)):
        require(struct.unpack_from('<H', code, 0x69bc52-0x100000+2*event)[0] == bit, 'original event translation changed')
    # Original MassRock constructor traverses its linked placement array,
    # passes position/rotation to the model transform and copies original scale.
    words = {0x60aa98: 0xebfb2a71, 0x4d5470: 0xe5901478,
             0x4d54a4: 0xe5946480, 0x4d54e0: 0xe59402d0,
             0x4d54ec: 0xebf1e289, 0x4d5500: 0xe5960000,
             0x4d5510: 0xe590101c, 0x4d5514: 0xe5902020,
             0x4d5518: 0xe2803004, 0x4d5520: 0xeb000a58,
             0x4d5538: 0xe5912010, 0x4d553c: 0xe5852074,
             0x4d5540: 0xe5912014, 0x4d5544: 0xe5852078,
             0x4d5548: 0xe5911018, 0x4d554c: 0xe585107c,
             0x4d5550: 0xebffe55c, 0x4d557c: 0xe2866004,
             0x4d45a4: 0xebf583a0, 0x4d45dc: 0xebf58375,
             # Shared mass constructor creates the model through virtual+54
             # then applies the same linked position/rotation/scale.
             0x1e5208: 0xe5951000, 0x1e5214: 0xe590c054,
             0x1e5220: 0xe12fff3c, 0x1e5230: 0xe5950000,
             0x1e5240: 0xe590101c, 0x1e5244: 0xe5902020,
             0x1e5248: 0xe2803004, 0x1e5250: 0xeb0bcb0c,
             0x1e5268: 0xe5912010, 0x1e526c: 0xe5862074,
             # Original profile-indexed resource array and full count.
             0x2e012c: 0xe3500d0a, 0x2e0130: 0x359f1008,
             0x2e0134: 0x37910100, 0x2e0140: 0x707c80,
             0x2e0188: 0xe3500d0a, 0x2e018c: 0x359f1008,
             0x2e0190: 0x37d10000, 0x2e019c: 0x693ce0,
             0x70818c: 0x72a6a8,
             # Exact initialization of both adjacent RockSLight SafeStrings.
             0x5d9768: 0xe59f0368, 0x5d976c: 0xe28f1fda,
             0x5d9774: 0xe5801004, 0x5d9778: 0xe5804000,
             0x5d977c: 0xe5a04008, 0x5d9780: 0xe28f1e36,
             0x5d9784: 0xe5801004, 0x5d9ad8: 0x72a6a8,
             # Constructor installs the vtable, calls slot0 creation then
             # slot1 creation on the same linked child array. Loader selects
             # resource at bundle+0x1c8 + 4*slot and model index zero.
             0x60aa3c: 0xe59f2084, 0x60aa50: 0xe5802000,
             0x60aa78: 0xe1a03001, 0x60aa7c: 0xe1a02001,
             0x60aa8c: 0xebef69be, 0x60aac8: 0x6ec3b4,
             0x6ec408: 0x1e5338, 0x1e5358: 0xe59002d0,
             0x1e535c: 0xe1a0200c, 0x1e5360: 0xebfda2ec,
             0x4d54e4: 0xe3a02001, 0x4d54d4: 0xe3a03000,
             0x14df20: 0xe2800f72, 0x14df28: 0xe7900102,
             0x14df38: 0xe59020c8, 0x14df48: 0x87902103}
    require(all(struct.unpack_from('<I', code, a-0x100000)[0] == w for a,w in words.items()), 'mass placement path changed')
    require(code[0x693ce0-0x100000+323]==2 and
            code[0x5d9adc-0x100000:0x5d9adc-0x100000+11]==b'RockSLight\0' and
            code[0x5d9ae8-0x100000:0x5d9ae8-0x100000+12]==b'RockSLightB\0',
            'MassRock model roles differ')
    origins = {x['NME']: x['POS'] for x in byaml(files['World/Byaml/FieldLight_course.byaml']())['SET']}
    rows = []
    counts = Counter()
    all_grouped = 0
    for area, tile in sorted(tiles.items(), key=lambda kv: (kv[1]['course'], kv[1]['scene'])):
        course, scene = tile['course'], tile['scene']
        if course != 0:
            continue
        stage = byaml(files['World/Byaml/'+area+'_stage.byaml']())
        system = [x for x in stage['System'] if x['TYP']==9 and x['ID'] in FAMILIES]
        parents = [x for x in stage['Objs'] if x['TYP']==9 and x['ID'] in FAMILIES]
        for x in system:
            linked = [p for p in parents if p['ID']==x['ID'] and [x['UNQ'],-1,-1] in p['LNK']]
            require(len(linked)==1, f'ambiguous original group {area}/{x["UNQ"]}')
            parent = linked[0]
            all_grouped += 1
            require(x['FLG']==parent['FLG'], 'child and controller predicate differ')
            if not any(x['FLG']):
                continue
            group=(scene,x['ID'],parent['UNQ'])
            require(group in GROUPS and x['FLG']==GROUPS[group][0], 'unknown conditional group')
            require(x['CLP']==parent['CLP']==0 and x['ARG']==parent['ARG']==[0]*14,
                    'conditional group has additional original state')
            require(x['SRT'][:6]==[1,1,1,0,0,0], 'conditional SRT differs')
            xyz=x['SRT'][6:]
            # No other same-family placement shares even the authored seeding
            # X/Z tolerance (which ignores height); no competing Objs origin.
            near=lambda p: abs(xyz[0]-p['SRT'][6])<.24 and abs(xyz[2]-p['SRT'][8])<.24
            require(not any(y is not x and y['ID']==x['ID'] and near(y) for y in system), 'overlapping original home')
            require(not any(y is not parent and near(y) and abs(xyz[1]-y['SRT'][7])<.4 for y in stage['Objs']), 'ambiguous original actor at home')
            world=tuple(a+b for a,b in zip(xyz,origins[area]))
            require(all(round(v,1)==v for v in world), 'world precision would be lost')
            require(abs(world[0]-tile['x'])<tile['hx']-.25 and abs(world[2]-tile['z'])<tile['hz']-.25, 'ambiguous spatial area')
            rows.append((scene,FAMILIES[x['ID']][2],x['UNQ'],parent['UNQ'],world))
            counts[group]+=1
    require(counts==Counter({k:v[1] for k,v in GROUPS.items()}) and len(rows)==72, 'conditional inventory differs')
    print('Original grouped MassGrass/MassRock/MassLawnLight placements:', all_grouped)
    print('Original conditional groups:', dict(counts))
    print('Original profile323 owns independent RockSLight and RockSLightB roles at 40 conditional homes')
    print('Original flag translations: 250->173, 348->269, 730->685; course bit138')
    def f(x):
        return f'{x:.1f}f'
    return ('/* Generated by tools/dvr_observed_scenery_audit.py from the original ROM.\n'
            ' * Scene (zero-based), source family, child UNQ, group UNQ, world home. */\n'+
            ''.join(f'    {{{scene},{family},{unq},{parent},{{{",".join(map(f,world))}}}}},\n'
                    for scene,family,unq,parent,world in rows))


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--write',action='store_true',help='regenerate exact source inventory')
    a=ap.parse_args()
    text=generate((ROOT/'albw-native/build/rom/eu_code.bin').read_bytes(),
                  dict(romfs_files(str(ROM))),load_tiles(REPO/'native/runtime/field_areas.h'))
    if a.write:
        HEADER.write_bytes(text.encode('ascii'))
    require(HEADER.read_text()==text, 'generated conditional inventory differs')
    print('PASS: 72 exact source placements; no runtime admission or raster assertion')


if __name__=='__main__':
    main()
