#!/usr/bin/env python3
"""Independently reproduce the isolated-tree recovery table and its byte edits.

First run dvr_tree_retained_coverage.py on the same ROM and topology table.
No extracted assets or index buffers are written out; the runtime table holds
only guarded triangle ordinal ranges.
"""
import argparse
from collections import defaultdict, Counter
import hashlib
import json
from pathlib import Path
import re
import struct

import dvr_tree_authored_audit as geo
import dvr_tree_boundary_audit as boundary
import dvr_tree_component_scan as scan
import dvr_tree_orphan_audit as orphan

OWNERS={"FieldLight3","FieldDark3","FieldLight31","FieldDark31"}

def no_tree_owner(area,tile,files):
    # Audit the actual owner terrain resource, not its name alone.
    name="World/MapActor/"+tile["model"]+".bch"
    h=0
    for c in name.encode():h=(h*0x65+c)&0xffffffff
    raw=geo.sarc_asset(files["Archive/"+area+".szs"](),h)
    b,c,v=geo.relocated(raw)
    tab,n=struct.unpack_from("<2I",b,c)
    model,=[geo.u32(b,tab+4*i) for i in range(n)
            if geo.cstr(b,geo.u32(b,geo.u32(b,tab+4*i)+0x84))==tile["model"]]
    ma,nmat=struct.unpack_from("<2I",b,model+0x34)
    me,nmesh=struct.unpack_from("<2I",b,model+0x40)
    size,noff=(0x2c,0x28) if v==0x21 else (0x58,0x54)
    names=[geo.cstr(b,geo.u32(b,ma+j*size+noff)) for j in range(nmat)]
    assert all(not any(s in names[geo.u16(b,me+i*0x38)].lower()
                       for s in ("tree","stump")) for i in range(nmesh))
    return hashlib.sha256(raw).hexdigest()

def overlaps(a,b,pad=.25):
    return all(a["lo"][j]<=b["hi"][j]+pad and b["lo"][j]<=a["hi"][j]+pad
               for j in range(3))

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--rom",type=Path,default=geo.ROM)
    ap.add_argument("--coverage",type=Path,default=geo.ROOT/"native-tree-sweep/component-scan/retained-coverage.json")
    args=ap.parse_args()
    report=json.loads(args.coverage.read_text())
    assert report["position_grid"]==.001 and report["nearby_bbox_margin"]==.25
    records=report["components"]
    assert len(records)==1060 and sum(x["triangles"] for x in records)==41806
    selected=defaultdict(dict)
    for a in records:
        if a["classification"]!="isolated_inside_registered_world":continue
        if len(a["nominal_owners"])!=1 or a["nominal_owners"][0] not in OWNERS:continue
        assert not a["matched_faces"] and not a["nearby_retained_count"]
        if any(b["course"]==a["course"] and b["area"]!=a["area"] and overlaps(a,b)
               for b in records):continue
        selected[a["area"]][a["group"]]=a
    assert sum(map(len,selected.values()))==70
    tiles=boundary.load_tiles(boundary.REPO/"native/runtime/field_areas.h")
    files=dict(geo.romfs_files(str(args.rom)))
    rows=[l.split("\t") for l in geo.TABLE.read_text().splitlines() if l.startswith("mesh\t")]
    for area in sorted(OWNERS):
        assert not any(Path(r[1]).stem==area for r in rows)
        print(area,"no audited tree records; owner mesh material check",no_tree_owner(area,tiles[area],files))
    source=(boundary.REPO/"native/runtime/neighbour_terrain.c").read_text()
    rule_table=re.search(r"static const NtOrphanRule nt_gap_rules\[\]=\{(.*?)\};",source,re.S)[1]
    assert len(re.findall(r'\{"Field',rule_table))==len(selected)==6
    total=0
    for area,groups in sorted(selected.items()):
        row,=[r for r in rows if Path(r[1]).stem==area and r[6]=="1"]
        raw=geo.sarc_asset(files[row[1]](),int(row[2],16))
        tri,nv=geo.decode(raw,row[3],int(row[4]),row[5])
        assert len(tri)==int(row[9]) and nv==int(row[7])
        allg=scan.groups(tri);ordinals={id(t):i for i,t in enumerate(tri)}
        tile=tiles[area];shift=(tile["x"],0.,tile["z"])
        chosen=[]
        dropped=set()
        for group,ts in allg.items():
            d=scan.describe(ts,tile)
            if d is None:continue
            if not d["own"]:dropped.update(ordinals[id(t)] for t in ts)
            if group not in groups:continue
            rec=groups[group]
            assert not d["own"] and d["count"]==rec["triangles"]
            assert all(abs(x-y)<1e-6 for x,y in zip(geo.add(d["lo"],shift),rec["lo"]))
            assert all(abs(x-y)<1e-6 for x,y in zip(geo.add(d["hi"],shift),rec["hi"]))
            chosen.extend(ordinals[id(t)] for t in ts if orphan.nondeg(t))
        chosen.sort()
        assert len(chosen)==len(set(chosen)) and set(chosen)<=dropped
        name="nt_gap_"+area[5:].lower()
        body=re.search(r"static const NtOrphanRange "+name+r"\[\]=\{(.*?)\};",source,re.S)[1]
        ranges=[(int(a),int(b)) for a,b in re.findall(r"\{(\d+),(\d+)\}",body)]
        c_selection=[i for a,b in ranges for i in range(a,b)]
        assert c_selection==chosen
        model,size,hash_,mesh,count,range_name=re.search(
            r'\{"'+area+r'","([^"]+)",(\d+),UINT64_C\(0x([0-9a-f]+)\),(\d+),(\d+),\s*(\w+),',
            rule_table).groups()
        assert (model,int(size),int(hash_,16),int(mesh),int(count),range_name)==(
            row[3],len(raw),orphan.fingerprint(raw),int(row[4]),len(chosen),name)
        assert orphan.fingerprint(bytes([raw[0]^1])+raw[1:])!=int(hash_,16)
        spans=orphan.index_spans(raw,model,int(mesh))
        assert len(spans)==len(tri)
        baseline=bytearray(raw)
        for i in dropped:
            off,w=spans[i]
            baseline[off+w:off+3*w]=raw[off:off+w]*2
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
        print(area,len(groups),"isolated components;",len(chosen),"faces;",len(changes),"changed index bytes")
    assert total==2201
    print("PASS: all six content guards and 2,201 restored original face ordinals; no attribute or material edits.")
if __name__=="__main__":
    main()
