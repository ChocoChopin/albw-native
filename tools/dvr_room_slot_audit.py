#!/usr/bin/env python3
"""Verify original MapDungeon slot names/collision and house flag routing.

No runtime admission is inferred. Only read original code, original archive
indices, and the existing derived ledger. No save/profile mutations.
"""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import struct

from extract_code import EU_SHA1
from event_catalog import romfs_files
from dvr_tree_authored_audit import ROM, ROOT
from dvr_map_actor_audit import sarc_index
from gen_field_areas import sarc_hash


def original_route(code):
    if hashlib.sha1(code).hexdigest()!=EU_SHA1:
        raise ValueError('Unexpected EU code')
    def word(a):return struct.unpack_from('<I',code,a-0x100000)[0]
    def string(a):return code[a-0x100000:].split(b'\0',1)[0].decode('ascii')
    # ARG0 signed halfword at spawn +0x28, and ARG4/category, ARG6/id
    # copied along with the complete spawn structure to actor +4.
    words={0x279e24:0xeb0003a8,0x27ad10:0xeb0b9898,0x27ad24:0xe354000d,
           0x27ad48:0xe59d1018,0x27ad50:0xe1c512b8,
           0x27ad6c:0xe59d3028,0x27ad70:0xe5c53030,
           0x27ad74:0xe59d3030,0x27ad78:0xe1c533b2,
           0x150e48:0xeb0e7065,0x4ecff8:0xe1a05001,
           0x4ed014:0xe2840004,0x4ed018:0xe3a02fb1,0x4ed020:0xebf084e7,
           0x6029bc:0xeaecc804,0x134ab0:0xe59652bc,
           0x134ad0:0xeb155325,0x134ad8:0xe1d682f8,
           0x134afc:0xeb15531a,0x134b04:0xe1d682f8,
           0x134b28:0xeb15530f,0x134b3c:0xeb0f4055,
           0x134b70:0xeb0ffa18,0x134b74:0xe58d0030,
           0x134c04:0xeb063834,0x134c08:0xe5840530,
           0x27e140:0xeb0c2aa0,0x27e148:0x159a4004,
           0x588bc8:0xe2802034,0x588bcc:0xe2800036,
           0x588bd0:0xe0800081,0x588bd4:0xe7d22001,
           0x588bd8:0xe1d010b0,0x588be4:0xeaffe5a3,
           0x582280:0xe3520005,0x58229c:0x5822dc,
           0x5822dc:0xe59f0018,0x5822f0:0xea000a1d,
           0x5822fc:0x70b728,0x584b78:0xebee6ff1,
           0x584b7c:0xe2841048,0x584b80:0xe1a022a0,
           0x584b84:0xe200001f,0x584b88:0xe7911102,
           0x584b90:0xe0110012,0x120b44:0xe59f1008,
           0x120b48:0xe0810080,0x120b4c:0xe1d000b0,
           0x120b54:0x69bc52}
    strings={0x27ae3c:'ARG',0x134e64:'MapActor/%s.bch',
             0x134e74:'MapActor/%s%02d.kcl',0x134e88:'%s%02d'}
    for a,v in words.items():
        if word(a)!=v:raise ValueError(f'Original instruction mismatch {a:x}')
    for a,v in strings.items():
        if string(a)!=v:raise ValueError(f'Original string mismatch {a:x}')
    bit=struct.unpack_from('<H',code,0x69bc52-0x100000+233*2)[0]
    if bit!=221:raise ValueError('Unexpected flag233 translation')
    return dict(code_sha1=EU_SHA1,words={hex(a):hex(v) for a,v in words.items()},
                strings={hex(a):v for a,v in strings.items()},
                room=dict(factory='0x60299c',constructor='0x1349d4',arg0='spawn+0x28 signed s16',
                          model_lookup='0x5333d8',model_instance_ctor='0x2c2cdc',actor_model='actor+0x530'),
                house=dict(arg4_category=4,arg6_flag_id=233,actor_category_offset='0x34',actor_id_offset='0x36',
                           category4_global='0x70b728',bit_index=bit,bit_word_offset=0x48+(bit//32)*4,
                           bit_mask=1<<(bit%32),predicate_false='idr_Link',predicate_true='idr_Rental',
                           actual_live_state='unresolved'))


def find_member(index,request):
    mult,entries=index;matches=[]
    for path in ('World/'+request,request):
        h=sarc_hash(path,mult)
        matches.extend(dict(path=path,hash=f'{h:08x}',bytes=z,named=n is not None)
                       for x,n,z in entries if x==h and (n is None or n==path))
    return matches


def annotate(files,code,stages):
    evidence=original_route(code);counts=Counter();exceptions=[]
    for scene,stage in stages.items():
        rows=[r for r in stage['records']['Objs'] if r.get('factory_candidate',{}).get('name')=='MapDungeon']
        if not rows:continue
        archive=f'Archive/{scene}.szs';idx=sarc_index(files[archive]())
        bounds=defaultdict(list)
        for r in stage['records']['System']:
            if r['original']['ID']==27:bounds[r['original']['UNQ']].append(r)
        counts['stages']+=1
        for row in rows:
            o=row['original'];slot=o['ARG'][0];name=o['NME']
            if o['TYP']!=7 or not -32768<=slot<=32767:raise ValueError('Unexpected room slot input')
            model=f'{name}{slot:02d}'
            bch=row['map_actor_resource']['candidates'];kcl=find_member(idx,f'MapActor/{model}.kcl')
            selected=[m for m in bch if model in m['model_names']]
            refs=[dict(key=b['key'],unq=b['original']['UNQ'],arg0=b['original']['ARG'][0],
                       srt=b['original']['SRT']) for link in o['LNK'] for b in bounds[link[0]]]
            ok=len(selected)==1 and len(kcl)==1
            counts['records']+=1;counts['exact_source_slot_and_kcl' if ok else 'source_slot_unresolved']+=1
            counts[f'linked_bounds_{len(refs)}']+=1
            if not ok:exceptions.append(dict(scene=scene,unq=o['UNQ'],model=model,kcl=kcl,bch=bch))
            row['map_dungeon_slot']=dict(archive=archive,slot=slot,expected_model=model,
                resource=selected,collision=kcl,room_bound_links=refs,
                source_status='unique_slot_and_collision' if ok else 'unresolved',
                actual_instance='unresolved',visible_index_ranges='unresolved')
    house,=[r for r in stages['IndoorLight1']['records']['Objs'] if r['original']['UNQ']==1]
    o=house['original'];a=o['ARG']
    if house['factory_candidate']['name']!='MojRentalHouse' or (a[4],a[6])!=(4,233):
        raise ValueError('Unexpected alternate house predicate source')
    idx=sarc_index(files['Archive/IndoorLight1.szs']())
    variants={name:{ext:find_member(idx,f'MapActor/{name}.{ext}') for ext in ('bch','kcl')}
              for name in ('idr_Link','idr_Rental')}
    if any(len(v)!=1 for m in variants.values() for v in m.values()):raise ValueError('House variant resource ambiguity')
    house['house_resource_state']=dict(**evidence['house'],variants=variants)
    evidence['house']['variants']=variants
    evidence['counts']=dict(counts);evidence['exceptions']=exceptions
    if counts['records']!=307 or counts['stages']!=108:raise ValueError('Unexpected MapDungeon inventory')
    return evidence


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--rom',type=Path,default=ROM)
    p.add_argument('--code',type=Path,default=ROOT/'albw-native/build/rom/eu_code.bin')
    p.add_argument('--ledger',type=Path,default=ROOT/'native-scene-sweep/coverage-ledger.json')
    a=p.parse_args();j=json.loads(a.ledger.read_text(encoding='utf-8'))
    e=annotate(dict(romfs_files(str(a.rom))),a.code.read_bytes(),j['stages'])
    print(json.dumps(e,indent=2));return int(bool(e['exceptions']))


if __name__=='__main__':raise SystemExit(main())
