#!/usr/bin/env python3
"""Original flowchart bindings to localized archive members and FEN1 node indices.

Source resource proof, not script execution, event eligibility or a live
archive selection receipt. No game launch, save access, or extraction.
"""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import struct

from extract_code import EU_SHA1
from event_catalog import byaml, romfs_files
from dvr_tree_authored_audit import ROM, ROOT
from dvr_tree_resource_audit import sarc
from gen_field_areas import sarc_hash

LANGUAGES=('EU_English','EU_French','EU_German','EU_Italian','EU_Spanish')


def native_route(code):
    if hashlib.sha1(code).hexdigest()!=EU_SHA1:raise ValueError('Unexpected EU executable')
    words={0x4aee6c:0xe59f115c,0x4aee78:0xeb076a3b,0x4aeec0:0xe59f010c,
           0x4aeef4:0xebf4cbf8,0x4aefd0:0x69e940,0x4aefd4:0x69e934,
           0x4aeffc:0xe59f2130,0x4af008:0xeb02c7b0,0x4af030:0xeb02c7a6,
           0x4af078:0xeb02c861,0x4af0a0:0xe59f1098,0x4af0ac:0xeb0769ae,
           0x4af0e4:0xe59f005c,0x4af11c:0xebf4cb6e,0x4af140:0x69e940,
           0x4af148:0x69e934,0x4af134:0x69e978,
           0x30a0bc:0xeb0a1693,0x30a0d8:0xe28f10c8,0x30a0e0:0xeb0dfda1,
           0x30a0f4:0xebfb5bda,0x30a110:0xeb0627f1,
           0x11e8a4:0xe5901014,0x11e8e4:0xeb00022b,
           0x11f1a8:0xe19c30d2,0x11f1b4:0xe0800300,0x11f1bc:0xe0800180,
           0x11f1c0:0xe0830080,0x11f1cc:0xebffc54f,
           0x11eab8:0xe3a03010,0x11eabc:0xe0831201,0x11eae0:0x11d000b0}
    strings={0x69e934:'World/Flow',0x69e940:'%s.msbf',0x4aec04:'Byaml/FlowChart.byaml',
             0x4aec20:'Table',0x4aec28:'File',0x4aec3c:'Entry',0x4aefc0:'Load',
             0x4aefc8:'Boot',0x69e978:'Load',0x30a1a8:'%s.msbf'}
    for a,v in words.items():
        if struct.unpack_from('<I',code,a-0x100000)[0]!=v:raise ValueError(f'Native event route mismatch {a:x}')
    for a,v in strings.items():
        if code[a-0x100000:].split(b'\0',1)[0]!=v.encode():raise ValueError(f'Native event string mismatch {a:x}')
    return dict(code_sha1=EU_SHA1,words={hex(a):hex(v) for a,v in words.items()},
                strings={hex(a):v for a,v in strings.items()},member_path='World/Flow/%s.msbf',
                boot_request='0x4aee34..0x4aeef4',course_request='0x4aefdc..0x4af128',
                execution_lookup='0x30a080 -> 0x11e898 FEN1',live_execution='unresolved')


def label_hash(label):
    h=0
    for c in label:h=(h*0x492+(c if c<128 else c-256))&0xffffffff
    return h


def flow(data):
    if len(data)<32 or data[:8]!=b'MsgFlwBn':raise ValueError('Not a flow binary')
    if data[8:10]==b'\xff\xfe':e='<'
    elif data[8:10]==b'\xfe\xff':e='>'
    else:raise ValueError('Bad flow byte order')
    sections=struct.unpack_from(e+'H',data,0xe)[0];length=struct.unpack_from(e+'I',data,0x12)[0]
    if not 0<sections<=32 or not 32<=length<=len(data):raise ValueError('Bad flow header')
    p=32;blocks={}
    for _ in range(sections):
        if p+16>length:raise ValueError('Short flow section')
        name=data[p:p+4];size=struct.unpack_from(e+'I',data,p+4)[0]
        if name in blocks or p+16+size>length:raise ValueError('Overlapping or invalid flow section')
        blocks[name]=data[p+16:p+16+size];p=(p+16+size+15)&~15
    if b'FLW3' not in blocks or b'FEN1' not in blocks:raise ValueError('Missing native flow section')
    nodes=blocks[b'FLW3'];labels=blocks[b'FEN1']
    if len(nodes)<16 or len(labels)<4:raise ValueError('Short node/label block')
    count=struct.unpack_from(e+'H',nodes)[0];buckets=struct.unpack_from(e+'I',labels)[0]
    if 16+count*16>len(nodes) or not 0<buckets<=65536 or 4+8*buckets>len(labels):raise ValueError('Invalid node/bucket count')
    found={};spans=[]
    for i in range(buckets):
        n,o=struct.unpack_from(e+'II',labels,4+8*i)
        if not n:continue
        if not 4+8*buckets<=o<len(labels) or n>len(labels)//5:raise ValueError('Invalid label bucket')
        start=o
        for _ in range(n):
            if o>=len(labels):raise ValueError('Short label')
            z=labels[o];end=o+1+z
            if not z or end+4>len(labels):raise ValueError('Short label value')
            raw=labels[o+1:end];name=raw.decode('utf-8');index=struct.unpack_from(e+'I',labels,end)[0]
            if name in found or label_hash(raw)%buckets!=i or index>=count:raise ValueError('Invalid label hash/node identity')
            found[name]=index;o=end+4
        spans.append((start,o))
    spans.sort()
    if any(a[1]>b[0] for a,b in zip(spans,spans[1:])):raise ValueError('Overlapping label buckets')
    return dict(node_count=count,label_count=len(found),labels=found,section_names=[k.decode('ascii') for k in blocks],
                sha256=hashlib.sha256(data).hexdigest(),bytes=len(data))


def audit(files,code):
    proof=native_route(code);raw=files['World/Byaml/FlowChart.byaml']();t=byaml(raw)
    indexed=t['Table']['File'];expected=defaultdict(list)
    for name,i in t['Table']['Entry']:
        if not 0<=i<len(indexed):raise ValueError('Entry file index out of range')
        expected[indexed[i]].append(name)
    rows=[];missing_groups=[];counts=Counter();seen=defaultdict(set);observed={};errors=[]
    for group,names in t['Load'].items():
        paths=['EU/RegionBoot.szs'] if group=='Boot' else [f'{lang}/{group}.szs' for lang in LANGUAGES]
        paths=[p for p in paths if p in files]
        if not paths:
            missing_groups.append(dict(group=group,names=names));continue
        if group!='Boot' and len(paths)!=len(LANGUAGES):raise ValueError('Unexpected partial localized group')
        for p in paths:
            m,es=sarc(files[p]());counts['archives']+=1
            for name in names:
                request=f'World/Flow/{name}.msbf';h=sarc_hash(request,m)
                candidates=[b for x,n,b in es if x==h and (n is None or n==request)]
                row=dict(group=group,archive=p,file=name,member_hash=f'{h:08x}',request=request,live_execution='unresolved')
                counts['requested_members']+=1
                try:
                    if len(candidates)!=1:raise ValueError(f'{len(candidates)} exact member candidates')
                    data=candidates[0];sha=hashlib.sha256(data).hexdigest()
                    if sha not in observed:observed[sha]=flow(data)
                    detail=observed[sha];labels=detail['labels'];seen[name].update(labels)
                    missing=sorted(set(expected[name])-set(labels))
                    row.update(status='source_member_verified' if not missing else 'source_entry_label_missing',
                               payload_sha256=sha,bytes=detail['bytes'],nodes=detail['node_count'],
                               labels=detail['label_count'],entry_nodes={k:labels[k] for k in expected[name] if k in labels},
                               missing_entry_labels=missing)
                    counts['expected_entry_references']+=len(expected[name]);counts['verified_entry_references']+=len(row['entry_nodes'])
                except (ValueError,struct.error,UnicodeError) as e:
                    row.update(status='source_member_unresolved',error=str(e));errors.append(row.copy())
                counts[row['status']]+=1;rows.append(row)
    absent=[n for n in indexed if n not in seen]
    missing_labels=[dict(file=n,entry=x) for n,labels in expected.items() for x in labels if x not in seen[n]]
    counts.update(indexed_files=len(indexed),indexed_entries=len(t['Table']['Entry']),
                  distinct_verified_payloads=len(observed),distinct_files_with_payload=len({r['file'] for r in rows if 'payload_sha256' in r}),
                  absent_load_groups=len(missing_groups),indexed_files_without_payload=len(absent),
                  indexed_entries_without_verified_label=len(missing_labels))
    return dict(proof=proof,flowchart_sha256=hashlib.sha256(raw).hexdigest(),counts=dict(counts),
                rows=rows,missing_groups=missing_groups,indexed_files_without_payload=absent,
                indexed_entries_without_verified_label=missing_labels,errors=errors)


def main():
    ap=argparse.ArgumentParser();ap.add_argument('--rom',type=Path,default=ROM)
    ap.add_argument('--code',type=Path,default=ROOT/'albw-native/build/rom/eu_code.bin')
    ap.add_argument('--output',type=Path,default=ROOT/'native-scene-sweep/event-resource-audit.json')
    a=ap.parse_args();j=audit(dict(romfs_files(str(a.rom))),a.code.read_bytes())
    a.output.write_text(json.dumps(j,indent=2),encoding='utf-8')
    print(json.dumps({k:j[k] for k in ('counts','missing_groups','indexed_files_without_payload','indexed_entries_without_verified_label','errors')},indent=2))
    return int(bool(j['errors']))


if __name__=='__main__':raise SystemExit(main())
