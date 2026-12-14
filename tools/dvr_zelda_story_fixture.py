#!/usr/bin/env python3
"""Prove the authored first Zelda encounter; prepare only a private branch fixture.

Follows the fixed-source, new-destination derivation in dvr_house_fixture_audit.
The derived save is synthetic, not authentic story progression. No runtime
launch, owner profile, or modification of an existing fixture is permitted.
"""
import argparse
import json
import shutil
import struct
import zlib

import dvr_house_fixture_audit as save
import dvr_tree_authored_audit as geo
from dvr_event_resource_audit import flow, native_route
from dvr_stage_factory_audit import factory_map
from dvr_tree_resource_audit import sarc
from event_catalog import byaml
from gen_field_areas import sarc_hash


SOURCE = geo.ROOT/'native-viewport-test-data'
DEST = geo.ROOT/'native-scene-sweep/zelda-flag224-private-fixture'
BITS = {222:93, 223:97, 224:101, 251:177, 730:685}
SLOT = save.SAVE/'savedata/Save_0.bin'
CRC = 0xdfc
BYTE, MASK = 0x4c, 0x20


def proof(code, files):
    save_proof = save.proof(code)
    native_route(code)
    mapping, _ = factory_map(code)
    def word(a):return struct.unpack_from('<I',code,a-0x100000)[0]
    def target(a):
        w=word(a)
        assert w&0x0e000000==0x0a000000
        return a+8+((w&0xffffff)-((w&0x800000)<<1))*4
    # Original AreaEventTalk factory and constructor chain; the Wait
    # handler queries positive ARG flag 0, then enters state 1 on true.
    assert target(0x604708)==0x1e70ec
    assert target(0x1e6cf4)==0x324a0c
    assert target(0x1e7b2c)==0x588bc8
    assert [word(a) for a in (0x1e7b28,0x1e7b30,0x1e7b34,0x1e7b3c)]==[
        0xe3a01000,0xe3500000,0x0a000003,0xe3a01001]
    assert [word(a) for a in (0x588bc8,0x588bcc,0x588bd0,0x588bd4,0x588bd8)]==[
        0xe2802034,0xe2800036,0xe0800081,0xe7d22001,0xe1d010b0]
    assert all(struct.unpack_from('<H',code,0x69bc52-0x100000+2*f)[0]==b for f,b in BITS.items())
    assert (0x40+BITS[224]//8,1<<(BITS[224]%8))==(BYTE,MASK)
    stage=byaml(files['World/Byaml/IndoorLight12_stage.byaml']())
    objs={o['UNQ']:o for o in stage['Objs']}
    z,t,d=objs[23],objs[45],objs[100]
    assert (z['ID'],mapping[z['ID']]['name'],z['NME'],z['FLG'])==(139,'NpcZelda','ZeldaFirstTimeEvent_00',[0,4,0,251])
    assert (d['ID'],mapping[d['ID']]['name'],d['FLG'])==(548,'NpcZeldaDemo',[0,4,0,224])
    assert (t['ID'],mapping[t['ID']]['name'],t['NME'],t['FLG'],t['ARG'][4:8])==(
        83,'AreaEventTalk','ZeldaFirstTimeEvent_01',[0,4,0,224],[4,4,223,224])
    entry,=[o for o in stage['System'] if o['ID']==7 and o['ARG'][0]==8]
    assert entry['UNQ']==21 and entry['SRT'][6:]==[0.,5.,-35.5]
    assert all(abs(a-b)<s/2 for a,b,s in zip(entry['SRT'][6:],t['SRT'][6:],t['SRT'][:3]))
    table=byaml(files['World/Byaml/FlowChart.byaml']())
    name='FieldLight_1B_Zelda'
    assert name in table['Load']['IndoorLight']
    assert all(table['Table']['File'][dict(table['Table']['Entry'])[e]]==name for e in (z['NME'],t['NME']))
    request='World/Flow/'+name+'.msbf'
    multiplier, members=sarc(files['EU_English/IndoorLight.szs']())
    key=sarc_hash(request,multiplier)
    payload,=[b for h,n,b in members if h==key and n in (None,request)]
    detail=flow(payload)
    assert key==0xeadabb51 and detail['sha256']=='edc10487bf70694bcf60cc3f653d3208e433b547b58a8741efb58b6b6a9cf661'
    assert detail['labels'][z['NME']]==0 and detail['labels'][t['NME']]==3
    return dict(save_proof=save_proof,flag_bits=BITS,changed_byte=BYTE,changed_mask=MASK,
                stage='IndoorLight12',course_id=2,room=12,entry_point=8,
                actors=[z,t,d],entry=entry,flow=dict(archive='EU_English/IndoorLight.szs',
                request=request,sha256=detail['sha256'],entry_nodes={z['NME']:0,t['NME']:3}),
                authored_eligibility='223 true, 224 false; Zelda placement negative 251; live state unresolved')


def inspect(b):
    if len(b)!=0x1604 or struct.unpack_from('<I',b,CRC)[0]!=zlib.crc32(b[:CRC]):
        raise ValueError('Unexpected private save size or main CRC')
    return dict(sha256=save.sha(b),flags={f:bool(b[0x40+bit//8]&(1<<(bit%8))) for f,bit in BITS.items()})


def derive(b):
    before=inspect(b)
    if before['flags']!={222:True,223:True,224:True,251:False,730:False}:
        raise ValueError('Not the expected viewport disposable story state')
    d=bytearray(b);d[BYTE]&=~MASK
    struct.pack_into('<I',d,CRC,zlib.crc32(d[:CRC]))
    after=inspect(d)
    flags=dict(before['flags']);flags[224]=False
    diff=[i for i,(x,y) in enumerate(zip(b,d)) if x!=y]
    if after['flags']!=flags or d[BYTE]^b[BYTE]!=MASK or not set(diff)<={BYTE,*range(CRC,CRC+4)}:
        raise ValueError('Unexpected change outside exact flag and main CRC')
    # Byte-exact reverse is the immutable original, not an assumed reset.
    r=bytearray(d);r[BYTE]|=MASK;struct.pack_into('<I',r,CRC,zlib.crc32(r[:CRC]))
    if bytes(r)!=b:raise ValueError('Reverse delta does not restore original')
    return bytes(d),dict(before=before,after=after,changed_offsets=diff,reverse_exact=True)


def prepare(d,receipt):
    if DEST.exists() or DEST.is_symlink() or DEST.parent.resolve()!=(geo.ROOT/'native-scene-sweep').resolve():
        raise ValueError('Fresh fixed private destination required')
    original=save.inventory(SOURCE/save.SAVE)
    layout=(SOURCE/save.LAYOUT).read_bytes()
    if original[str(SLOT.relative_to(save.SAVE))]!=receipt['before']['sha256']:
        raise ValueError('Disposable source changed since proof')
    DEST.mkdir()
    (DEST/save.LAYOUT).parent.mkdir(parents=True)
    (DEST/save.LAYOUT).write_bytes(layout)
    shutil.copytree(SOURCE/save.SAVE,DEST/save.SAVE)
    if save.inventory(DEST/save.SAVE)!=original:raise ValueError('Copy diverged from frozen source')
    (DEST/SLOT).write_bytes(d)
    expected=dict(original);expected[str(SLOT.relative_to(save.SAVE))]=save.sha(d)
    if save.inventory(DEST/save.SAVE)!=expected or save.inventory(SOURCE/save.SAVE)!=original or (SOURCE/save.LAYOUT).read_bytes()!=layout:
        raise ValueError('Source or unrelated private archive bytes changed')
    receipt.update(source=str(SOURCE),private_fixture=str(DEST),source_unchanged=True,
                   original_archive_hashes=original,private_archive_hashes=expected,
                   layout_sha256=save.sha(layout),synthetic_branch_only=True,actual_reentry='unresolved')
    (DEST/'zelda-flag-receipt.json').write_text(json.dumps(receipt,indent=2),encoding='utf-8')


def verify(d,receipt):
    """Check both frozen inputs before or after a scratch runtime run."""
    stored=json.loads((DEST/'zelda-flag-receipt.json').read_text(encoding='utf-8'))
    original=save.inventory(SOURCE/save.SAVE)
    derived=save.inventory(DEST/save.SAVE)
    if original!=stored['original_archive_hashes'] or derived!=stored['private_archive_hashes']:
        raise ValueError('Frozen source or derived archive changed')
    if (SOURCE/save.LAYOUT).read_bytes()!=(DEST/save.LAYOUT).read_bytes() or save.sha((DEST/save.LAYOUT).read_bytes())!=stored['layout_sha256']:
        raise ValueError('Frozen layout changed')
    if (DEST/SLOT).read_bytes()!=d or stored['changed_offsets']!=receipt['changed_offsets']:
        raise ValueError('Frozen slot differs from exact reversible derivation')
    return dict(source_unchanged=True,private_fixture_unchanged=True,reverse_exact=True,
                actual_reentry='unresolved')


def main():
    p=argparse.ArgumentParser();mode=p.add_mutually_exclusive_group()
    mode.add_argument('--prepare',action='store_true');mode.add_argument('--verify',action='store_true');a=p.parse_args()
    code=(geo.ROOT/'albw-native/build/rom/eu_code.bin').read_bytes()
    original_proof=proof(code,dict(geo.romfs_files(geo.ROM)))
    b=(SOURCE/SLOT).read_bytes();d,receipt=derive(b)
    # Refuse corrupted CRC, already-cleared flag, wrong source story state.
    invalid=bytearray(b);invalid[0]^=1
    for bad in (bytes(invalid),d,bytes(b[:-1])):
        try:derive(bad)
        except ValueError:pass
        else:raise AssertionError('invalid branch fixture accepted')
    if a.prepare:prepare(d,receipt)
    if a.verify:receipt['verification']=verify(d,receipt)
    print(json.dumps(dict(proof=original_proof,receipt=receipt),indent=2))
    return 0


if __name__=='__main__':raise SystemExit(main())
