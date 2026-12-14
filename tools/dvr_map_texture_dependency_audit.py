#!/usr/bin/env python3
"""Source texture identity and available same-stage/common BCH suppliers.

Read-only, no GL, no builds, no game. No source supplier candidate is an
observed native texture binding; never choose a differing texture by name.
"""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import struct
import sys

from dvr_tree_authored_audit import ROM, ROOT, relocated, span, commands, u32
from dvr_tree_resource_audit import sarc
from event_catalog import romfs_files

BPP=(32,24,16,16,16,16,16,8,8,8,4,4,4,8)
SECTIONS=('models','materials','shaders','textures','luts','lights','cameras','fogs',
          'skeletal_animations','material_animations','visibility_animations',
          'light_animations','camera_animations','fog_animations','scenes')


def sha(data):return hashlib.sha256(data).hexdigest()


def inspect(raw):
    """Actual relocated original metadata and exact bounded texture payloads."""
    b,c,v=relocated(raw);s=u32(raw,12);sl=u32(raw,36 if v==0x21 else 32)
    # String references must point inside the original string section.
    def name(ptr):
        if ptr==0:return ''
        if not s<=ptr<s+sl:raise ValueError('String pointer outside source strings')
        end=b.index(0,ptr,s+sl)
        return bytes(b[ptr:end]).decode('utf-8')
    tables=[];counts={}
    for i,key in enumerate(SECTIONS):
        ptr,n=struct.unpack_from('<2I',b,c+12*i)
        if n>65536:raise ValueError('Oversized BCH content table')
        span(b,ptr,4*n);tables.append([u32(b,ptr+4*j) for j in range(n)])
        if n:counts[key]=n
    textures=[]
    for i,t in enumerate(tables[3]):
        span(b,t,0x20);regs={reg:val for reg,val,_ in commands(b,u32(b,t),u32(b,t+4))}
        dim=regs.get(0x82,0);w=(dim>>16)&0x7ff;h=dim&0x7ff
        fmt=b[t+0x18];levels=b[t+0x19] or 1
        if fmt>=len(BPP):fmt=regs.get(0x8e,0)&15
        if fmt>=len(BPP) or w<8 or h<8 or w%8 or h%8:raise ValueError('Unsupported texture dimensions/format')
        size=0;tw,th=w,h
        for _ in range(levels):
            if tw<8 or th<8:break
            size+=tw*th*BPP[fmt]//8;tw>>=1;th>>=1
        if not size or 0x85 not in regs:raise ValueError('Missing source texture data')
        off=regs[0x85]&0x0fffffff;data=span(raw,off,size)
        n=name(u32(b,t+0x1c))
        if not n:raise ValueError('Unnamed texture')
        textures.append(dict(index=i,name=n,format=fmt,width=w,height=h,levels=levels,
                             offset=off,bytes=size,payload_sha256=sha(data),
                             identity=sha(struct.pack('<4I',fmt,w,h,levels)+data)))
    models=[];msz=0x2c if v==0x21 else 0x58;names=0x1c if v==0x21 else 0x48
    for i,m in enumerate(tables[0]):
        span(b,m,0x98);n=name(u32(b,m+0x84));mt,mc=struct.unpack_from('<2I',b,m+0x34)
        if not n or mc>4096:raise ValueError('Invalid model/material table')
        span(b,mt,msz*mc);materials=[]
        for j in range(mc):
            q=mt+msz*j;refs=[name(u32(b,q+names+4*k)) for k in range(3)]
            enabled=0
            for reg,val,mask in commands(b,u32(b,q+0x10),u32(b,q+0x14)):
                if reg==0x80 and mask&1:enabled=val&7
            materials.append(dict(index=j,name=name(u32(b,q+names+12)),
                                  refs=[dict(unit=k,name=x,source_unit_enabled=bool(enabled&(1<<k)))
                                        for k,x in enumerate(refs) if x]))
        models.append(dict(index=i,name=n,materials=materials))
    return dict(version=v,sections=counts,textures=textures,models=models)


def catalog_archive(files,path,cache,errors):
    _,entries=sarc(files[path]());members={};suppliers=defaultdict(list)
    for h,n,raw in entries:
        if raw[:4]!=b'BCH\0':continue
        h=f'{h:08x}'
        if h in members:raise ValueError(f'Ambiguous BCH member hash in {path}/{h}')
        digest=sha(raw)
        try:
            if digest not in cache:cache[digest]=inspect(raw)
            item=cache[digest]
        except (ValueError,AssertionError,IndexError,struct.error,UnicodeError) as e:
            errors.append(dict(archive=path,member_hash=h,sha256=digest,error=str(e),version=raw[4] if len(raw)>4 else None))
            continue
        members[h]=dict(archive=path,member_hash=h,member=n,sha256=digest,**item)
        for t in item['textures']:
            suppliers[t['name']].append(dict(archive=path,member_hash=h,member_sha256=digest,**t))
    return members,suppliers


def audit(files,ledger,*,courses=None,progress=False):
    stages=ledger['stages'];targets=defaultdict(dict);material_rows=defaultdict(list)
    for r in ledger['resources']['material_rows']:
        material_rows[r['archive'],r['member_hash']].append(r)
    for scene,stage in stages.items():
        if courses and stage['course'] not in courses:continue
        for r in stage['records']['Objs']:
            if 'map_actor_resource' not in r:continue
            c,=r['map_actor_resource']['candidates'];targets[c['archive']].setdefault(c['member_hash'],[]).append(r)
    cache={};errors=[];rows=[];counts=Counter();texture_status=Counter()
    _,common=catalog_archive(files,'Archive/ActorCommon.szs',cache,errors)
    for i,(path,requested) in enumerate(sorted(targets.items())):
        members,available=catalog_archive(files,path,cache,errors)
        for h,records in requested.items():
            counts['requested_members']+=1;counts['placement_records']+=len(records)
            source=members.get(h)
            if source is None:
                counts['requested_member_unresolved']+=1
                rows.append(dict(archive=path,member_hash=h,status='unresolved',records=[r['key'] for r in records]))
                continue
            expected=Counter((r['model'],int(r['material_index']),r['fields']['name']) for r in material_rows[path,h])
            actual=Counter((m['name'],r['index'],r['name']) for m in source['models'] for r in m['materials'])
            if expected!=actual:raise ValueError(f'Material source identity mismatch {path}/{h}')
            counts['exact_member_material_identity']+=1
            refs=[]
            for m in source['models']:
                for mat in m['materials']:
                    for ref in mat['refs']:
                        name=ref['name'];local=[x for x in available[name] if x['member_hash']==h]
                        external=[x for x in available[name] if x['member_hash']!=h];fallback=common[name]
                        if len(local)==1:status='embedded_unique'
                        elif local:status='embedded_ambiguous'
                        elif len(external)==1:status='same_stage_external_candidate_unique'
                        elif external:status='same_stage_external_candidates_multiple'
                        elif len(fallback)==1:status='actor_common_candidate_unique'
                        elif fallback:status='actor_common_candidates_multiple'
                        else:status='no_candidate_in_scanned_scope'
                        texture_status[status]+=1;counts['texture_name_references']+=1
                        all_candidates=local+external+fallback
                        identities={x['identity'] for x in all_candidates}
                        if len(identities)>1:counts['references_with_distinct_candidate_payloads']+=1
                        refs.append(dict(model=m['name'],material=mat['index'],**ref,status=status,
                                         embedded=local,same_stage_external=external,actor_common=fallback,
                                         distinct_candidate_payloads=len(identities),live_binding='unresolved'))
            counts['material_rows']+=sum(len(m['materials']) for m in source['models'])
            rows.append(dict(archive=path,member_hash=h,member_sha256=source['sha256'],
                             records=[r['key'] for r in records],status='source_metadata_verified',
                             sections=source['sections'],texture_references=refs,live_binding='unresolved'))
        if progress and ((i+1)%20==0 or i+1==len(targets)):
            print(f'Source archives {i+1}/{len(targets)}',flush=True,file=sys.stderr)
    counts['stage_archives']=len(targets);counts['distinct_bch_payloads_parsed']=len(cache)
    return dict(counts=dict(counts),texture_source_status=dict(texture_status),rows=rows,
                parser_exceptions=errors,scope='Static BCH texture declarations, exact member/material identity, bounded texture payloads, same-stage and ActorCommon availability only; native load priority, runtime substitution and visuals unresolved')


def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('--rom',type=Path,default=ROM)
    ap.add_argument('--ledger',type=Path,default=ROOT/'native-scene-sweep/coverage-ledger.json')
    ap.add_argument('--output',type=Path,default=ROOT/'native-scene-sweep/map-texture-dependency-audit.json')
    ap.add_argument('--course',action='append');a=ap.parse_args()
    j=audit(dict(romfs_files(str(a.rom))),json.loads(a.ledger.read_text(encoding='utf-8')),courses=a.course,progress=True)
    a.output.write_text(json.dumps(j,indent=2),encoding='utf-8')
    print(json.dumps({k:v for k,v in j.items() if k!='rows' and k!='parser_exceptions'},indent=2))
    print('Parser exceptions',len(j['parser_exceptions']),j['parser_exceptions'][:5])
    return int(bool(j['counts'].get('requested_member_unresolved')))


if __name__=='__main__':raise SystemExit(main())
