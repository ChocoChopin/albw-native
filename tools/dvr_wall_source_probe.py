#!/usr/bin/env python3
"""Exercise native source-span partitioning using Compatibility's real audit.

Original bytes are read only from the locally supplied ROM. Mapping a source
span is not proof of live runtime provenance or permission to fade its mesh.
"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess

from dvr_wall_policy_probe import CASES, geo


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--rom',type=Path,default=geo.ROM)
    p.add_argument('--audit',type=Path,default=geo.ROOT/'native-scene-sweep/wall-primitive-audit.json')
    p.add_argument('--probe',type=Path,required=True)
    a=p.parse_args()
    audit=json.loads(a.audit.read_text(encoding='utf-8'))['results']
    files=dict(geo.romfs_files(str(a.rom)))
    admitted={(c[0],c[1],f'{c[2]:08x}',c[3],c[4],c[5],c[6],c[8]) for c in CASES if c[-1]}
    lines=[str(len(audit))]
    total_ranges=0;total_triangles=0
    for row in audit:
        raw=geo.sarc_asset(files[row['archive']](),int(row['member_hash'],16))
        sha=hashlib.sha256(raw).hexdigest()
        if sha!=row['sha256']:raise ValueError('Source identity mismatch')
        b,_,version=geo.relocated(raw)
        if version!=0x21:raise ValueError('Unsupported source version')
        identity=(Path(row['archive']).stem,row['model'],row['member_hash'],row['authored_unq'],
                  row['mesh'],row['node'],row['material_index'],sha)
        eligible=identity in admitted
        planes=row['primitive_planes'];ranges=row['source_ranges'];nt=row['triangles']
        if row['source_ordinal_provenance']!='verified':raise ValueError('Missing source provenance')
        if row['mechanism_excluded'] and eligible:raise ValueError('Mechanism admitted')
        mapping=[len(planes)]*nt;seen=set()
        for j,plane in enumerate(planes):
            for i in plane['source_triangle_ordinals']:
                if i<0 or i>=nt or i in seen:raise ValueError('Ambiguous plane ordinal')
                seen.add(i);mapping[i]=j
        if eligible and len(seen)!=nt:raise ValueError('Incomplete admitted shell')
        lines.extend((f'{len(ranges)} {nt} {len(planes)+1} {int(eligible)}',' '.join(map(str,mapping))))
        total_ranges+=len(ranges);total_triangles+=nt
        for r in ranges:
            offset,n,w,first=(r[x] for x in ('offset','count','index_width','triangle_start'))
            data=geo.span(b,offset,n*w)
            if hashlib.sha256(data).hexdigest()!=r['sha256']:raise ValueError('Source range mismatch')
            lines.extend((f'{offset} {n} {w} {first}',' '.join(map(str,data))))
        print(f"{row['model']} mesh{row['mesh']}: {nt} triangles, {len(ranges)} native source ranges; fade fixture={eligible}")
    result=subprocess.run([str(a.probe.resolve())],input='\n'.join(lines)+'\n',text=True,
                          capture_output=True,check=True)
    print(f'{total_ranges} original ranges, {total_triangles} source triangles: {result.stdout.strip()}')


if __name__=='__main__':main()
