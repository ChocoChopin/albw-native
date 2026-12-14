#!/usr/bin/env python3
"""Read-only proof of alternate-house persisted flag; optional fresh private fixture.

The altered fixture is a synthetic branch test, not authentic story progression.
No process launch, owner data access, or existing fixture replacement.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import zlib

from dvr_room_slot_audit import original_route
from dvr_tree_authored_audit import ROOT


SLOTS=tuple(f'Save_{i}.bin' for i in range(3))
FIXED_ROOTS=('native-stock-data','native-resident-acceptance-data')
SAVE=Path('share/albw-port/save')
LAYOUT=Path('config/albw-port/layout.cfg')


def proof(code):
    route=original_route(code)['house']
    def w(a):return struct.unpack_from('<I',code,a-0x100000)[0]
    words={0x4c3a48:0xe92d4010,0x4c3a8c:0xe59f00e0,0x4c3a90:0xe5941014,
           0x4c3a94:0xe3a02080,0x4c3a98:0xe5900000,0x4c3a9c:0xe2811040,
           0x4c3aa0:0xe2800048,0x4c3aa4:0xebf12a46,0x4c3b74:0x70b728,
           0x4c3bcc:0xe59f11a8,0x4c3bd0:0xe5940014,0x4c3bd4:0xe3a02080,
           0x4c3bd8:0xe5911000,0x4c3bdc:0xe2800040,0x4c3be0:0xe2811048,
           0x4c3be4:0xebf129f6,0x4c3d7c:0x70b728,0x4c3d4c:0xe59f1040,
           0x4c3d54:0xe5945dfc,0x4c3d58:0xebff75ad,0x4c3d60:0xe5840dfc,
           0x4c3d94:0xdfc,0x4a14ec:0xedb88320}
    for a,v in words.items():
        if w(a)!=v:raise ValueError(f'Original save/load instruction mismatch at {a:x}')
    bit=route['bit_index'];offset=0x40+bit//8;mask=1<<(bit%8)
    if (offset,mask)!=(0x5b,0x20):raise ValueError('Unexpected alternate-house bit mapping')
    return dict(original=route,words={hex(a):hex(v) for a,v in words.items()},
                load='0x4c3a8c..0x4c3aa4: save+0x40 -> EventFlags+0x48, 0x80 bytes',
                store='0x4c3bcc..0x4c3be4: EventFlags+0x48 -> save+0x40, 0x80 bytes',
                copy_target='0x10e3c4',save_byte=offset,save_mask=mask,
                checksum_offset=0xdfc,checksum_polynomial='0xedb88320',
                scope='persisted bit only; later live flag and actual resource instance unresolved')


def sha(b):return hashlib.sha256(b).hexdigest()


def inspect(b,p):
    if len(b)!=0x1604:raise ValueError('Unexpected save size')
    c=struct.unpack_from('<I',b,p['checksum_offset'])[0]
    if c!=zlib.crc32(b[:p['checksum_offset']]):raise ValueError('Invalid main save CRC')
    return dict(bytes=len(b),sha256=sha(b),main_crc32=f'{c:08x}',
                persisted_flag233=bool(b[p['save_byte']]&p['save_mask']))


def change(b,p):
    before=inspect(b,p)
    if before['persisted_flag233']:raise ValueError('Expected false baseline flag')
    d=bytearray(b);d[p['save_byte']]|=p['save_mask']
    struct.pack_into('<I',d,p['checksum_offset'],zlib.crc32(d[:p['checksum_offset']]))
    diff=[i for i,(x,y) in enumerate(zip(b,d)) if x!=y]
    if not inspect(d,p)['persisted_flag233'] or not set(diff)<={p['save_byte'],*range(p['checksum_offset'],p['checksum_offset']+4)} or p['save_byte'] not in diff:
        raise ValueError('Mutation exceeded exact flag/checksum boundary')
    return bytes(d),diff


def inventory(root):
    return {str(f.relative_to(root)):sha(f.read_bytes()) for f in sorted(root.rglob('*')) if f.is_file()}


def prepare(source,destination,p):
    # Fixed source and fresh sibling under the harness tree; never accept an
    # arbitrary output path or replace a previous experiment.
    dest_root=ROOT/'native-scene-sweep'
    if source.resolve()!=(ROOT/'native-resident-acceptance-data').resolve():raise ValueError('Private fixture source required')
    if destination.parent.resolve()!=dest_root.resolve() or destination.exists() or destination.is_symlink():raise ValueError('Fresh private fixture destination required')
    save=source/SAVE;before=inventory(save)
    layout=(source/LAYOUT).read_bytes()
    changes={}
    for n in SLOTS:
        b=(save/'savedata'/n).read_bytes();d,diff=change(b,p)
        changes[n]=(d,dict(before=inspect(b,p),after=inspect(d,p),changed_offsets=diff))
    destination.mkdir()
    (destination/LAYOUT).parent.mkdir(parents=True)
    (destination/LAYOUT).write_bytes(layout)
    shutil.copytree(save,destination/SAVE)
    if inventory(destination/SAVE)!=before:raise ValueError('Copy diverged from frozen source')
    for n,(d,_) in changes.items():(destination/SAVE/'savedata'/n).write_bytes(d)
    after=inventory(destination/SAVE)
    expected=dict(before)
    for n,(d,_) in changes.items():expected[str(Path('savedata')/n)]=sha(d)
    if after!=expected or inventory(save)!=before or (source/LAYOUT).read_bytes()!=layout:
        raise ValueError('Source changed or unexpected output differences')
    result=dict(source=str(source),private_fixture=str(destination),source_unchanged=True,
                original_archive_hashes=before,private_archive_hashes=after,
                layout_sha256=sha(layout),slots={n:r for n,(_,r) in changes.items()},
                synthetic_branch_only=True,actual_live_state='unresolved')
    (destination/'house-flag-receipt.json').write_text(json.dumps(result,indent=2),encoding='utf-8')
    return result


def main():
    ap=argparse.ArgumentParser();ap.add_argument('--prepare',action='store_true');a=ap.parse_args()
    p=proof((ROOT/'albw-native/build/rom/eu_code.bin').read_bytes())
    fixtures={}
    for name in FIXED_ROOTS:
        root=ROOT/name/SAVE/'savedata';fixtures[name]={}
        for n in SLOTS:
            b=(root/n).read_bytes();fixtures[name][n]=inspect(b,p)
            if not fixtures[name][n]['persisted_flag233']:
                d,diff=change(b,p);assert inspect(d,p)['persisted_flag233'] and diff
    result=dict(proof=p,frozen_fixtures=fixtures)
    if a.prepare:
        destination=ROOT/'native-scene-sweep/house-flag233-private-fixture'
        result['prepared']=prepare(ROOT/'native-resident-acceptance-data',destination,p)
    print(json.dumps(result,indent=2));return 0


if __name__=='__main__':raise SystemExit(main())
