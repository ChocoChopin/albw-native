#!/usr/bin/env python3
"""Original named MapActor resource requests; no game, build or asset extraction."""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import struct

from extract_code import EU_SHA1
from event_catalog import romfs_files
from dvr_tree_authored_audit import ROM, ROOT
from dvr_tree_resource_audit import sarc
from gen_field_areas import sarc_hash


def native_route(code):
    if hashlib.sha1(code).hexdigest()!=EU_SHA1:
        raise ValueError('Unexpected original EU executable')
    def word(a):return struct.unpack_from('<I',code,a-0x100000)[0]
    # Original TYP check, ADR NME, stage resource group+0x7728, request
    # type 7, path formatter and resource loader; all before actual spawn.
    expected={0x279e48:0xe5940048,0x279e50:0xe3500007,0x279e54:0x1a000032,
              0x279e58:0xe28f2c01,0x279e68:0xeb0b9c9f,
              0x279eac:0xe5980000,0x279eb0:0xe59fb0ac,
              0x279eb8:0xe2800b1d,0x279ebc:0xe2800fca,
              0x279ec0:0xe5900000,0x279ec4:0xe58b0000,
              0x279ef4:0xe28f1070,0x279efc:0xeb103d93,
              0x279f0c:0xe3a00007,0x279f10:0xe5cd00f6,
              0x279f1c:0xeb0a2b7f,0x279f20:0xe58ba000,
              0x279f58:0x00505954,0x279f60:0x00454d4e,
              0x279f64:0x0070bc24,0x279f7c:0x0070bc28}
    if any(word(a)!=v for a,v in expected.items()) or code[0x179f6c:0x179f7c]!=b'MapActor/%s.bch\0':
        raise ValueError('Original TYP7 resource route changed')
    return dict(executable_sha1=EU_SHA1, words={hex(a):hex(v) for a,v in expected.items()},
                request='MapActor/%s.bch', type=7, name_field='NME', stage_resource_group_offset='0x7728',
                scope='Original request branch; actual native admission, loaded producer, mesh selection and state unresolved')


def expanded_size(raw):
    return struct.unpack_from('>I',raw,4)[0] if raw[:4]==b'Yaz0' else len(raw)


def prefix(raw,n):
    """Read only enough Yaz0 output to cover the original SARC index."""
    if not 0<n<=min(expanded_size(raw),2*1024*1024):
        raise ValueError('SARC prefix outside bounded archive metadata')
    if raw[:4]!=b'Yaz0':return raw[:n]
    out=bytearray();i=16;size=expanded_size(raw)
    while len(out)<n:
        flag=raw[i];i+=1
        for k in range(8):
            if len(out)>=n:break
            if flag&(128>>k):out.append(raw[i]);i+=1;continue
            x,y=raw[i:i+2];i+=2;dist=((x&15)<<8|y)+1;count=x>>4
            if count:count+=2
            else:count=raw[i]+18;i+=1
            if dist>len(out) or len(out)+count>size:
                raise ValueError('Invalid Yaz0 backreference')
            count=min(count,n-len(out));seed=out[-dist:]
            out.extend((seed*((count+dist-1)//dist))[:count])
    return bytes(out)


def sarc_index(raw):
    h=prefix(raw,0x20)
    if h[:4]!=b'SARC' or h[6:8] not in (b'\xff\xfe',b'\xfe\xff'):
        raise ValueError('Not a SARC archive')
    e='<' if h[6:8]==b'\xff\xfe' else '>'
    hlen=struct.unpack_from(e+'H',h,4)[0];size,data=struct.unpack_from(e+'2I',h,8)
    if not hlen+12<=data<=size<=expanded_size(raw):raise ValueError('Invalid SARC size/header')
    b=prefix(raw,data)
    if b[hlen:hlen+4]!=b'SFAT':raise ValueError('Missing SFAT')
    fatlen,count,mult=struct.unpack_from(e+'HHI',b,hlen+4)
    start=hlen+fatlen;sfnt=start+16*count
    if fatlen<12 or sfnt+8>data or b[sfnt:sfnt+4]!=b'SFNT':raise ValueError('Invalid SFAT/SFNT')
    strings=sfnt+struct.unpack_from(e+'H',b,sfnt+4)[0]
    if not sfnt+8<=strings<=data:raise ValueError('Invalid SFNT size')
    entries=[]
    for i in range(count):
        h,attr,a,z=struct.unpack_from(e+'4I',b,start+16*i)
        if not a<=z<=size-data:raise ValueError('Member outside SARC')
        name=None
        if attr>>24:
            off=strings+4*(attr&0xffffff)
            if off>=data:raise ValueError('Name outside SARC metadata')
            name=b[off:b.index(0,off)].decode('utf-8')
        entries.append((h,name,z-a))
    return mult,entries


def annotate(files,code,stages,material_rows,*,verify_full=()):
    evidence=native_route(code);by_member=defaultdict(list);counts=Counter();requests=set()
    for r in material_rows:by_member[r['archive'],int(r['member_hash'],16)].append(r)
    exceptions=[]
    for stage_name,stage in stages.items():
        rows=[r for r in stage['records']['Objs'] if r['original']['TYP']==7]
        if not rows:continue
        archive=f'Archive/{stage_name}.szs';raw=files[archive]();mult,entries=sarc_index(raw)
        if stage_name in verify_full:
            key,full=sarc(raw)
            if mult!=key or entries!=[(h,n,len(v)) for h,n,v in full]:
                raise ValueError(f'Prefix index/full archive mismatch {stage_name}')
        by_hash=defaultdict(list)
        for h,n,z in entries:by_hash[h].append((n,z))
        counts['stages']+=1
        for row in rows:
            o=row['original'];n=o['NME']
            if not n or not n.isascii() or '/' in n or '\\' in n:raise ValueError('Unexpected named actor request')
            request=f'MapActor/{n}.bch';requests.add((archive,request));candidates=[]
            # Archive candidates, not a claim about native load fallback order.
            for path in ('World/'+request,request):
                h=sarc_hash(path,mult)
                for name,size in by_hash[h]:
                    if name is not None and name!=path:continue
                    materials=by_member[archive,h]
                    candidates.append(dict(archive=archive,path=path,member_hash=f'{h:08x}',bytes=size,
                                           named_sarc_entry=name is not None,
                                           model_names=sorted({m['model'] for m in materials}),
                                           material_rows=len(materials)))
            status='unique_same_stage_member' if len(candidates)==1 else 'missing_same_stage_member' if not candidates else 'ambiguous_same_stage_member'
            counts[status]+=1
            if len(candidates)!=1:exceptions.append(dict(stage=stage_name,unq=o['UNQ'],request=request,status=status))
            elif not candidates[0]['material_rows']:counts['unique_member_without_material_rows']+=1
            counts['records']+=1
            for field,key in (('FLG','nonzero_flags'),('LNK','explicit_links'),('RIL','rail_links')):
                counts[key]+=int(any(o[field]))
            row['map_actor_resource']=dict(request=request,status=status,candidates=candidates,
                                           actual_native_producer='unresolved',mesh_state='unresolved')
    counts['distinct_stage_requests']=len(requests)
    if counts['records']!=1025 or counts['stages']!=288 or counts['distinct_stage_requests']!=638:
        raise ValueError(f'Unexpected original named MapActor record inventory {counts}')
    evidence.update(counts=dict(counts),exceptions=exceptions,full_index_comparisons=list(verify_full))
    return evidence


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--rom',type=Path,default=ROM)
    p.add_argument('--code',type=Path,default=ROOT/'albw-native/build/rom/eu_code.bin')
    p.add_argument('--ledger',type=Path,default=ROOT/'native-scene-sweep/coverage-ledger.json')
    a=p.parse_args();j=json.loads(a.ledger.read_text(encoding='utf-8'))
    e=annotate(dict(romfs_files(str(a.rom))),a.code.read_bytes(),j['stages'],j['resources']['material_rows'],
               verify_full=('IndoorDark1','CaveLight1','DungeonEast1'))
    print(json.dumps(e,indent=2));return 0


if __name__=='__main__':raise SystemExit(main())
