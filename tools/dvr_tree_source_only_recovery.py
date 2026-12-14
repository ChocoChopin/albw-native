#!/usr/bin/env python3
"""Reproduce source-only foliage recovery near the reported Hyrule sites.

The prior full canonical component audit was independently reconciled against
the native reference for all 41 meshes. Use its content-identified table,
then re-decode the affected originals and verify exact selection and edits.
Other components in the SAME source can overlap: that is authored geometry.
Reject any component with a nearby component from ANY other canonical source,
including ones whose centre policy drops them. Not a screenshot proof.
"""
from pathlib import Path
import argparse
import hashlib
import re

import dvr_tree_authored_audit as geo
import dvr_tree_boundary_audit as boundary
import dvr_tree_component_scan as scan
import dvr_tree_orphan_audit as orphan

TARGETS={
    'FieldLight9':{'FieldLight10','FieldLight16'},
    'FieldLight16':{'FieldLight23','FieldLight24'},
    'FieldLight23':{'FieldLight24'},
}
TABLE_SHA='6aa4d92ba1ebc74071c63152537c45794d0f7f70f8e17d94d5b2f6b67c66b45b'


def overlap(a,b):
    # The audited table rounds bounds to 1e-4. Add a conservative extra
    # .001 margin to the existing .25 nearby exclusion.
    return all(a[0][j]<=b[1][j]+.251 and b[0][j]<=a[1][j]+.251 for j in range(3))


def ranges(ids):
    out=[]
    for i in ids:
        if out and out[-1][1]==i:out[-1]=(out[-1][0],i+1)
        else:out.append((i,i+1))
    return out


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--rom',type=Path,default=geo.ROM)
    ap.add_argument('--table',type=Path,default=geo.ROOT/'native-tree-sweep/component-scan/components.tsv')
    ap.add_argument('--print-rules',action='store_true')
    args=ap.parse_args()
    assert hashlib.sha256(args.table.read_bytes()).hexdigest()==TABLE_SHA
    tiles=boundary.load_tiles(boundary.REPO/'native/runtime/field_areas.h')
    refs={Path(r[1]).stem:r for r in (line.split('\t') for line in geo.TABLE.read_text().splitlines() if line.startswith('mesh\t')) if r[6]=='1'}
    records=[]
    for l in args.table.read_text().splitlines():
        if not l.startswith('component\t'):continue
        r=l.split('\t');area=Path(r[1]).stem;tile=tiles[area]
        if tile['course']!=0:continue
        shift=(tile['x'],0.,tile['z'])
        box=tuple(geo.add(tuple(map(float,r[i:i+3])),shift) for i in (7,10))
        records.append((area,int(r[6]),box,int(r[13]),int(r[14]),r[15]))
    source=(boundary.REPO/'native/runtime/neighbour_terrain.c').read_text()
    files=dict(geo.romfs_files(str(args.rom)))
    total=0
    for area,owners in TARGETS.items():
        ref=refs[area];tile=tiles[area];shift=(tile['x'],0.,tile['z'])
        raw=geo.sarc_asset(files[ref[1]](),int(ref[2],16))
        tri,nv=geo.decode(raw,ref[3],int(ref[4]),ref[5]);groups=scan.groups(tri)
        assert len(tri)==int(ref[9]) and nv==int(ref[7]) and len(groups)==int(ref[12])
        ordinals={id(t):i for i,t in enumerate(tri)}
        dropped=set();chosen=[];chosen_groups=[]
        for a,g,box,count,owned,digest in records:
            if a!=area or owned:continue
            ts=groups[g];d=scan.describe(ts,tile)
            assert d and not d['own'] and d['count']==count and d['hashes'][0]==digest
            dropped.update(ordinals[id(t)] for t in ts)
            exact=geo.add(d['lo'],shift),geo.add(d['hi'],shift)
            x,z=(geo.f32(geo.f32(d['lo'][j]+d['hi'][j])*.5)+shift[j] for j in (0,2))
            nominal={k for k,t in tiles.items() if t['course']==0 and abs(x-t['x'])<=t['hx'] and abs(z-t['z'])<=t['hz']}
            if len(nominal)!=1 or not nominal<=owners:continue
            if any(other!=area and overlap(exact,other_box) for other,_,other_box,*_ in records):continue
            chosen_groups.append(g)
            chosen.extend(ordinals[id(t)] for t in ts if orphan.nondeg(t))
        chosen.sort();assert chosen and len(chosen)==len(set(chosen)) and set(chosen)<=dropped
        name='nt_source_only_'+area[5:].lower();rs=ranges(chosen)
        row=(f'    {{"{area}","{ref[3]}",{len(raw)},UINT64_C(0x{orphan.fingerprint(raw):016x}),'
             f'{ref[4]},{len(chosen)},{name},sizeof {name}/sizeof *{name}}},')
        if args.print_rules:
            print('static const NtOrphanRange '+name+'[]={'+','.join('{%d,%d}'%r for r in rs)+'};')
            print(row)
        else:
            body=re.search(r'static const NtOrphanRange '+name+r'\[\]=\{(.*?)\};',source,re.S)[1]
            assert rs==[(int(a),int(b)) for a,b in re.findall(r'\{(\d+),(\d+)\}',body)]
            assert row.strip() in source
        spans=orphan.index_spans(raw,ref[3],int(ref[4]));assert len(spans)==len(tri)
        baseline=bytearray(raw)
        for i in dropped:
            off,w=spans[i];baseline[off+w:off+3*w]=raw[off:off+w]*2
        restored=bytearray(baseline);allowed=set()
        for i in chosen:
            off,w=spans[i];original=raw[off:off+3*w]
            assert len({original[j*w:(j+1)*w] for j in range(3)})==3
            assert baseline[off:off+3*w]==original[:w]*3
            restored[off:off+3*w]=original;allowed.update(range(off,off+3*w))
        changes={i for i,(a,b) in enumerate(zip(baseline,restored)) if a!=b}
        assert changes and changes<=allowed
        assert all(restored[off:off+3*w]==raw[off:off+3*w] for off,w in (spans[i] for i in chosen))
        total+=len(chosen)
        print(area,'groups',chosen_groups,'faces',len(chosen),'index bytes changed',len(changes),flush=True)
    print('PASS: exact source-only component selection,',total,'original faces; no new vertices or duplicate cross-source components.')


if __name__=='__main__':main()
