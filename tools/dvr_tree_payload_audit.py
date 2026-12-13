#!/usr/bin/env python3
"""Compare the source render payloads of anomalous cross-tile tree matches.

All resources stay local. Position matching is a quantized, oriented triangle
multiset comparison. Raw and decoded per-corner attributes are checked with
the same cyclic orientation. Identical external names do not establish their
runtime binding identity. This tool never emits a clipping/ownership rule.
"""
import argparse
from collections import defaultdict, Counter
import hashlib
import json
import math
from pathlib import Path
import struct

import dvr_tree_authored_audit as geo
import dvr_tree_boundary_audit as boundary
import dvr_tree_component_scan as scan

ATTRS={1:"normal",2:"tangent",3:"color",4:"uv0"}
def sha(data):
    return hashlib.sha256(data).hexdigest()

def find_model(b,cont,name):
    tab,num=struct.unpack_from("<2I",b,cont)
    models=[geo.u32(b,tab+4*i) for i in range(num)]
    found=[o for o in models if geo.cstr(b,geo.u32(b,o+0x84))==name]
    assert len(found)==1
    return found[0]

def named_resources(b,cont,section,name_off):
    tab,num=struct.unpack_from("<2I",b,cont+12*section)
    return {geo.cstr(b,geo.u32(b,geo.u32(b,tab+4*i)+name_off)) for i in range(num)}

def material_state(raw,model_name,mesh,material):
    b,c,v=geo.relocated(raw)
    model=find_model(b,c,model_name)
    me=geo.u32(b,model+0x40)+mesh*0x38
    mi=geo.u16(b,me)
    assert mi<geo.u32(b,model+0x38)
    mat=geo.u32(b,model+0x34)+mi*(0x2c if v==0x21 else 0x58)
    pp=geo.u32(b,mat)
    names=0x1c if v==0x21 else 0x48
    name=geo.cstr(b,geo.u32(b,mat+names+12))
    assert name==material and pp
    textures=[geo.cstr(b,geo.u32(b,mat+names+4*k)) for k in range(3)]
    luts=[geo.cstr(b,geo.u32(b,pp+0xd4+4*k)) for k in range(8)]
    shader=geo.cstr(b,geo.u32(b,pp+0x104))
    mapper=geo.u32(b,mat+0x18) if v==0x21 else mat+0x18
    # The native parser reads these exact scalar spans. Command lists are
    # compared without masking out register/value differences.
    tex_words=list(geo.commands(b,geo.u32(b,mat+0x10),geo.u32(b,mat+0x14)))
    frag_words=list(geo.commands(b,geo.u32(b,pp+0xc8),geo.u32(b,pp+0xcc)))
    return dict(name=name,texture_names=textures,lut_names=luts,shader_ref=shader,
                local_texture_refs=sorted(set(textures)&named_resources(b,c,3,0x1c)),
                local_shader_ref=shader in named_resources(b,c,2,0x28),
                mapper=geo.span(b,mapper,0x30).hex() if mapper else None,
                texcoords=geo.span(b,pp+0x0c,0x48).hex(),
                light_fog_colors=geo.span(b,pp+0x54,0x38).hex(),
                texture_commands=tex_words,fragment_commands=frag_words)

def load_mesh(files,ref,tile):
    raw=geo.sarc_asset(files[ref[1]](),int(ref[2],16))
    payload={}
    tri,nv=geo.decode(raw,ref[3],int(ref[4]),ref[5],payload=payload)
    stats,nondeg=geo.normal_stats(tri)
    assert nv==int(ref[7]) and len(tri)==int(ref[9])
    assert stats["degenerate"]==int(ref[10]) and stats["open_edges"]==int(ref[17])
    assert max(abs(a-float(b)) for a,b in zip(stats["area_fractions"],ref[21:24]))<.0001
    assert len(payload["faces"])==len(tri)
    assert all(set(p)==set(ATTRS) for face in payload["faces"] for p in face)
    # Use the same union-find implementation and traversal as the full scan.
    groups=scan.groups(tri)
    assert len(groups)==int(ref[12])
    # A triangle with repeated positions may have distinct attribute data.
    # Use the original triangle objects, not position equality, for lookup.
    face_payload={id(t):p for t,p in zip(tri,payload["faces"])}
    return (groups,face_payload,payload,material_state(raw,ref[3],int(ref[4]),ref[5]),sha(raw))

def oriented_faces(component,payloads,shift,scale):
    out=defaultdict(list)
    for t in component:
        n=geo.cross(geo.sub(t[1],t[0]),geo.sub(t[2],t[0]))
        if math.sqrt(geo.dot(n,n))<1e-7:continue
        world=[geo.add(v,shift) for v in t]
        q=[scan.qpoint(v,scale) for v in world]
        # A position collision at this grid would make corner association
        # ambiguous. Treat it as unsupported rather than silently match it.
        assert len(set(q))==3, "quantized triangle corner collision"
        starts=[tuple(q[(i+j)%3] for j in range(3)) for i in range(3)]
        k=min(range(3),key=lambda i:starts[i])
        key=sum(starts[k],())
        attr=payloads[id(t)]
        out[key].append(tuple((world[(k+j)%3],attr[(k+j)%3]) for j in range(3)))
    return out

def raw_key(face):
    return tuple(tuple((s,tuple(a[s][0])) for s in sorted(a)) for _,a in face)

def compare(a,b):
    assert a.keys()==b.keys()
    counts=Counter();maxdiff={name:0. for name in ATTRS.values()}
    unequal=Counter();posdiff=0.
    for key in a:
        assert len(a[key])==len(b[key])
        # Sort by raw attributes within coincident face multiplicities, then
        # compare. If raw sets differ this is a conservative correspondence,
        # not a nearest-neighbour substitution.
        for f,g in zip(sorted(a[key],key=raw_key),sorted(b[key],key=raw_key)):
            counts["faces"]+=1
            for (p,x),(q,y) in zip(f,g):
                counts["corners"]+=1
                posdiff=max(posdiff,max(abs(u-v) for u,v in zip(p,q)))
                for sem,name in ATTRS.items():
                    xr,xd=x[sem];yr,yd=y[sem]
                    assert len(xr)==len(yr) and len(xd)==len(yd)
                    if xr!=yr:unequal[name]+=1
                    maxdiff[name]=max(maxdiff[name],max(abs(u-v) for u,v in zip(xd,yd)))
    return dict(counts=dict(counts),raw_attribute_different_corners=dict(unequal),
                max_decoded_attribute_delta=maxdiff,max_world_position_delta=posdiff)

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--rom",type=Path,default=geo.ROM)
    ap.add_argument("--input",type=Path,default=geo.ROOT/"native-tree-sweep/component-scan/boundary-full.json")
    ap.add_argument("--output",type=Path,default=geo.ROOT/"native-tree-sweep/component-scan/payload-audit.json")
    args=ap.parse_args()
    tiles=boundary.load_tiles(boundary.REPO/"native/runtime/field_areas.h")
    refs={(Path(r[1]).stem,r[3],int(r[4])):r for r in
          (line.split("\t") for line in geo.TABLE.read_text().splitlines() if line.startswith("mesh\t"))
          if r[6]=="1"}
    matches=[m for m in json.loads(args.input.read_text())["candidates"]
             if m["geometry"].startswith("oriented_position_match") and m["retained_count"]!=1]
    assert matches, "No position matches with anomalous ownership"
    files=dict(geo.romfs_files(str(args.rom)))
    # Limit cached decoded assets to the selected canonical meshes.
    # Keep only components used by this report, releasing other face data.
    needed=defaultdict(set)
    for m in matches:
        for k in ("a","b"):
            a=m[k];needed[a["area"],a["model"],a["mesh"]].add(a["group"])
    cache={}
    for key,wanted in needed.items():
        tile=tiles[key[0]]
        groups,face_payload,payload,mat,asset_hash=load_mesh(files,refs[key],tile)
        for group in wanted:
            comp=groups[group]
            keep={id(t):face_payload[id(t)] for t in comp}
            cache[(*key,group)]=(comp,keep,{k:v for k,v in payload.items() if k!="faces"},mat,asset_hash)
    report=[]
    for m in matches:
        a,b=m["a"],m["b"]
        def get(a):
            return cache[a["area"],a["model"],a["mesh"],a["group"]]
        ta,pa,ma,sa,ha=get(a)
        tb,pb,mb,sb,hb=get(b)
        scale=10000. if m["geometry"].endswith("1e4") else 1000.
        shift=lambda x:(tiles[x["area"]]["x"],0.,tiles[x["area"]]["z"])
        for comp,x in ((ta,a),(tb,b)):
            d=scan.describe(comp,tiles[x["area"]])
            assert d["count"]==x["triangles"] and d["own"]==x["own"]
            assert d["hashes"][0 if scale==10000. else 1]==x["fingerprints"]["fine" if scale==10000. else "coarse"]
        fields=compare(oriented_faces(ta,pa,shift(a),scale),oriented_faces(tb,pb,shift(b),scale))
        material_diffs=[k for k in sa if sa[k]!=sb[k]]
        command_diffs={}
        for k in ("texture_commands","fragment_commands"):
            if k in material_diffs:
                command_diffs[k]=dict(lengths=[len(sa[k]),len(sb[k])],
                                      first_differences=[(i,x,y) for i,(x,y) in enumerate(zip(sa[k],sb[k])) if x!=y][:16])
        metadata_diffs=[k for k in ma if ma[k]!=mb[k]]
        item=dict(a=a,b=b,retained_count=m["retained_count"],position_grid=1/scale,
                  asset_sha256=[ha,hb],**fields,material_differing_fields=material_diffs,
                  command_differences=command_diffs,mesh_metadata_differing_fields=metadata_diffs,
                  textures=sa["texture_names"],shader=sa["shader_ref"],luts=sa["lut_names"],
                  local_resource_refs=[sa["local_texture_refs"],sb["local_texture_refs"]],
                  local_shader_ref=[sa["local_shader_ref"],sb["local_shader_ref"]])
        report.append(item)
        print(a["area"],b["area"],"tri",a["triangles"],"owners",m["retained_count"],
              "raw differences",fields["raw_attribute_different_corners"],
              "decoded max",fields["max_decoded_attribute_delta"],
              "material differences",material_diffs,"metadata",metadata_diffs,flush=True)
    args.output.parent.mkdir(parents=True,exist_ok=True)
    tmp=args.output.with_suffix(".tmp")
    tmp.write_text(json.dumps(dict(scope="anomalous quantized geometry matches; original asset render payload, not runtime bindings or visible proof",
        source_sha256=sha(args.input.read_bytes()),pairs=report),indent=2),encoding="utf-8")
    tmp.replace(args.output)
    print("Verified payload correspondence:",len(report),"pairs",flush=True)
if __name__=="__main__":main()
