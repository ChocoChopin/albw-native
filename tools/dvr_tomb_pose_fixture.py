#!/usr/bin/env python3
"""Generate a host-only binary pose fixture from the verified original ROM audit."""
import struct
import argparse
from pathlib import Path

from dvr_tomb_continuity_audit import ROOT, ROM, romfs_files, audit, REPO, load_tiles


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('output',type=Path);args=ap.parse_args()
    # Re-derive rather than trusting a stale report or a hand-entered matrix.
    code=(ROOT/'albw-native/build/rom/eu_code.bin').read_bytes()
    report=audit(code,dict(romfs_files(str(ROM))),load_tiles(REPO/'native/runtime/field_areas.h'))
    payload=bytearray()
    for p in report['graveyard']:
        r=report['resources'][p['model']]
        x,y,z=p['world'];world=(1,0,0,x,0,1,0,y,0,0,1,z)
        pose=tuple(v for m in r['pose_source']['bind_world'] for row in m for v in row)
        assert len(pose)==24 and len(r['pose_source']['mesh_node_material'])==2
        payload+=struct.pack('<HH32s36f',p['unq'],p['profile'],bytes.fromhex(r['sha256']),*world,*pose)
    assert len(payload)==10*180
    args.output.write_bytes(payload)
    print(f'Original-ROM host fixture: {len(report["graveyard"])} placements, {len(payload)} bytes; not a live pose')


if __name__=='__main__':main()
