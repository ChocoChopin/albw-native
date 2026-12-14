#!/usr/bin/env python3
"""Compare the production BCH decoder/owned wall asset with source audits.

Uses only the local original ROM, validates its exact SHA-256, and writes
temporary asset bytes outside the repository. Never launches the game.
"""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

from dvr_wall_policy_probe import CASES,checked_planes,geo
from dvr_wall_index_audit import native_index_stream


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--rom',type=Path,default=geo.ROM)
    p.add_argument('--audit',type=Path,default=geo.ROOT/'native-scene-sweep/interior-wall-audit.json')
    p.add_argument('--probe',type=Path,required=True)
    a=p.parse_args()
    audit=json.loads(a.audit.read_text(encoding='utf-8'));files=dict(geo.romfs_files(str(a.rom)))
    for i,case in enumerate(c for c in CASES if c[-1]):
        row,=[r for r in audit if r['scene']==case[0] and r['model']==case[1]]
        raw=geo.sarc_asset(files[row['archive']](),case[2])
        planes,total,mapped=checked_planes(raw,case,row)
        data,count,width,_,mapping,hash_=native_index_stream(raw,case,row)
        with tempfile.TemporaryDirectory(prefix='wall-asset-') as tmp:
            f=Path(tmp)/'source.bch';f.write_bytes(raw)
            r=subprocess.run([str(a.probe.resolve()),str(i),str(f)],text=True,capture_output=True,check=True)
        lines=r.stdout.splitlines();head=lines[0].split()
        assert head[:2]==['asset',case[1]] and tuple(map(int,head[2:5]))==(total,len(planes),1)
        _,offset,n,w,first,h=lines[1].split()
        assert (int(n),int(w),int(first),int(h,16))==(count,width,0,hash_)
        b,_,_=geo.relocated(raw)
        assert geo.span(b,int(offset),count*width)==data
        assert list(map(int,lines[2].split()[1:]))==mapping
        expected=[(p,tuple(v for xyz in t for v in xyz)) for p,(_,_,_,tri) in enumerate(planes) for t in tri]
        actual=[]
        for line in lines[3:]:
            tag,plane,*values=line.split();assert tag=='tri'
            actual.append((int(plane),tuple(map(float,values))))
        assert len(actual)==len(expected)==mapped
        for (pi,vertices),(pj,want) in zip(actual,expected):
            assert pi==pj and max(abs(x-y) for x,y in zip(vertices,want))<.0001
        print(f'{case[1]}: production BCH decoder {mapped}/{total} triangles, exact original index stream, '
              f'{len(planes)} planes; owned copy valid after source free')
    print('Both exact original-asset owned shell decodes passed; live placement/relocation admission still required')


if __name__=='__main__':main()
