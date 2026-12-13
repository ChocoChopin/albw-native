#!/usr/bin/env python3
"""Check original resource fallback guards across all registered field archives.

Read-only. Reproduce the runtime archive/model selection and compare every
matching original tree resource before approving a canonical fallback.
"""
import argparse
from collections import defaultdict
import hashlib
import re
import struct

from event_catalog import byaml
import dvr_tree_authored_audit as geo
import dvr_tree_boundary_audit as boundary
import dvr_tree_orphan_audit as orphan

NAMES=("TreeLight","TreeDark","TreeApple","TreeDark_Red","TreeDark_Yellow",
       "TreeLight_Yellow","TreeStumpDark","TreeStumpLight")

def sarc(data):
    b=geo.yaz0(data)
    assert b[:4]==b"SARC"
    e="<" if b[6:8]==b"\xff\xfe" else ">"
    hlen=struct.unpack_from(e+"H",b,4)[0]
    offset=struct.unpack_from(e+"I",b,12)[0]
    fatlen,count,mult=struct.unpack_from(e+"HHI",b,hlen+4)
    start=hlen+fatlen
    sfnt=start+count*16
    assert b[hlen:hlen+4]==b"SFAT" and b[sfnt:sfnt+4]==b"SFNT"
    strings=sfnt+struct.unpack_from(e+"H",b,sfnt+4)[0]
    entries=[]
    for i in range(count):
        h,attr,a,z=struct.unpack_from(e+"4I",b,start+16*i)
        assert a<=z and offset+z<=len(b)
        name=geo.cstr(b,strings+4*(attr&0xffffff)) if attr>>24 else None
        entries.append((h,name,b[offset+a:offset+z]))
    return mult,entries

def models(raw):
    if len(raw)<0x44 or raw[:4]!=b"BCH\0" or raw[4]!=0x21:
        return ()
    c,strings=struct.unpack_from("<2I",raw,8)
    assert c+8<=len(raw)
    offset,count=struct.unpack_from("<2I",raw,c)
    assert count<=4096 and c+offset+count*4<=len(raw)
    return tuple(geo.cstr(raw,strings+geo.u32(raw,c+geo.u32(raw,c+offset+4*i)+0x84))
                 for i in range(count))

def select(mult,entries,name):
    """Same priority as sc_read_archive, including hash-only SARC entries."""
    def find(path):
        h=0
        for v in path.encode():h=(h*mult+v)&0xffffffff
        return next((entry for entry in entries
                     if entry[0]==h and (entry[1] is None or entry[1]==path)),None)
    candidate=find("World/Actor/"+name+".bch")
    if candidate is None:candidate=find("Actor/"+name+".bch")
    if candidate is not None and name in candidate[3]:return candidate[2]
    return next((raw for _,_,raw,ms in entries if name in ms),None)

def external_textures(raw,name):
    b,c,v=geo.relocated(raw)
    assert v==0x21
    tab,count=struct.unpack_from("<2I",b,c)
    m,=[geo.u32(b,tab+4*i) for i in range(count)
        if geo.cstr(b,geo.u32(b,geo.u32(b,tab+4*i)+0x84))==name]
    mt,nmat=struct.unpack_from("<2I",b,m+0x34)
    tt,nt=struct.unpack_from("<2I",b,c+36)
    local={geo.cstr(b,geo.u32(b,geo.u32(b,tt+4*i)+0x1c)) for i in range(nt)}
    names={geo.cstr(b,geo.u32(b,mt+j*0x2c+k))
           for j in range(nmat) for k in (0x1c,0x20,0x24)}-{""}
    return sorted(names-local)

def audit_embedded_tree_placements(files, tiles, seen):
    # IDs were matched to native stump and colored-tree actor positions;
    # restrict authored pre-seeding to registered course areas, not
    # disconnected stage files. Every eligible original archive contains
    # the exact already-audited, texture-contained model.
    for course,ident,name,expected in ((0,122,"TreeStumpLight",7),
                                       (1,123,"TreeStumpDark",11),
                                       (1,546,"TreeDark_Red",4),
                                       (0,251,"TreeLight_Yellow",3),
                                       (1,545,"TreeDark_Yellow",3)):
        count=0
        for area,tile in tiles.items():
            if tile["course"]!=course:continue
            stage=byaml(files["World/Byaml/"+area+"_stage.byaml"]())
            for obj in stage.get("System",[]):
                if obj.get("TYP")!=9 or obj.get("ID")!=ident:continue
                assert obj.get("FLG")==[0,0,0,0],(area,obj["UNQ"])
                assert len(obj["SRT"])==9 and obj["SRT"][:6]==[1,1,1,0,0,0],(area,obj["UNQ"])
                assert area in seen[name] and not seen[name][area][2],(area,name)
                count+=1
        assert count==expected,(name,count)
        print(name,"verified unconditional registered placements",count)

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--rom",type=geo.Path,default=geo.ROM)
    args=ap.parse_args()
    src=(boundary.REPO/"native/runtime/neighbour_scenery.h").read_text()
    body=re.search(r"static const ScTreeFallback sc_tree_fallbacks\[\]=\{(.*?)\};",src,re.S)[1]
    guards={name:(archive,int(course),int(n),int(h,16))
            for name,archive,course,n,h in re.findall(
                r'\{"([^"]+)","([^"]+)",(\d+),(\d+),UINT64_C\(0x([0-9a-f]+)\)\}',body)}
    assert len(guards)==5 and not set(guards)&{"TreeLight","TreeDark","TreeApple"}
    tiles=boundary.load_tiles(boundary.REPO/"native/runtime/field_areas.h")
    files=dict(geo.romfs_files(str(args.rom)))
    seen=defaultdict(dict)
    canonical={}
    for archive in sorted(set(tiles)|{"ActorCommon"}):
        mult,entries=sarc(files["Archive/"+archive+".szs"]())
        entries=[(h,n,raw,models(raw)) for h,n,raw in entries if raw[:4]==b"BCH\0"]
        for name in NAMES:
            matches=[raw for _,_,raw,ms in entries if name in ms]
            selected=select(mult,entries,name)
            if not matches:
                assert selected is None
                continue
            assert selected is not None and selected in matches
            # Every alternative matching member must also be checked.
            hashes={hashlib.sha256(raw).hexdigest() for raw in matches}
            assert len(hashes)==1,("ambiguous archive",archive,name)
            sha,=hashes
            ext=external_textures(selected,name)
            seen[name][archive]=(len(selected),sha,ext)
            if name in guards:
                origin,course,n,h=guards[name]
                if archive=="ActorCommon" or tiles[archive]["course"]==course:
                    assert len(selected)==n and orphan.fingerprint(selected)==h and not ext, (archive,name)
                    if archive==origin:canonical[name]=selected
        print(archive,"audited",flush=True)
    for name in NAMES:
        variants={v[1] for v in seen[name].values()}
        print(name,"archives",len(seen[name]),"variants",len(variants),
              "external",sorted({n for v in seen[name].values() for n in v[2]}))
        assert seen[name]
        if name in guards:
            assert len(variants)==1
            raw=canonical[name]
            assert orphan.fingerprint(bytes([raw[0]^1])+raw[1:])!=guards[name][3]
    assert set(canonical)==set(guards)
    audit_embedded_tree_placements(files,tiles,seen)
    print("PASS: all five canonical fallback assets match original archive bytes and embedded textures; no green/apple substitution.")
if __name__=="__main__":
    main()
