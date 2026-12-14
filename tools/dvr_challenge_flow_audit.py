#!/usr/bin/env python3
"""Audit original challenge script control-flow and scene-request provenance.

Conditional graph edges are source possibilities, not executed choices. Stop
at external-flow transfers and scene-request commands rather than pretending
that a changed scene continues in the same runtime state.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
from collections import Counter, deque

from dvr_event_resource_audit import flow, LANGUAGES
from dvr_tree_resource_audit import sarc
from dvr_tree_authored_audit import ROM, ROOT
from event_catalog import byaml, romfs_files
from gen_field_areas import sarc_hash
from extract_code import EU_SHA1
from dvr_special_route_audit import original_route, scene_table

FILE='FieldDark_05_GameTower'
COURSES={'EnemyAttackS':24,'EnemyAttackM':25,'EnemyAttackL':26}
ENTRY_COURSES={'GameColiseum_B':24,'GameColiseum_M':25,'GameColiseum_E':26}


def native_proof(code):
    if hashlib.sha1(code).hexdigest()!=EU_SHA1:raise ValueError('Unexpected EU executable')
    # Interpreter next/branch/external-flow paths, exact action virtual
    # slot, handler jump table case 0x21, packed destination stores, and
    # the consumer's actual scene request call plus accepted-state flag.
    words={0x30bcf8:0xe3520001,0x30bd00:0xe3520002,0x30bd08:0xe3520003,
           0x30bd0c:0x13520004,0x30bd18:0xe1d010ba,0x30bd1c:0xe1d020b8,
           0x30bd28:0xea00002d,0x30bd2c:0xe1d000bc,0x30bd3c:0xe1d41ebe,
           0x30bd4c:0x8bf84a87,0x30bd50:0xe0800085,0x30bd54:0xe1d010b0,
           0x30bd5c:0xe1d010b8,0x30bd60:0xe1510006,0x30bd64:0xe1c41ebe,
           0x11e7b8:0xe1d000be,0x11e7bc:0xe08c1202,0x11e7c0:0xe0830080,
           0x11e7c4:0xe0800001,0x6df7d0:0x0030d360,
           0x30d36c:0xe1d010ba,0x30d3bc:0xea025e2b,0x3a4d80:0xeafd9602,
           0x30a5a4:0xe1d010ba,0x30a5ac:0x379ff101,0x30a638:0x0030abe8,
           0x30abe8:0xe5900004,0x30abec:0xe5d4c0db,0x30abf4:0xe6af2070,
           0x30abf8:0xe6af3071,0x30ac08:0xe6af1071,0x30ac10:0xe3a0c001,
           0x30ac14:0xe5c4c0da,0x30ac18:0xe5c40144,0x30ac1c:0xe5e42138,
           0x30ac20:0xe08c0fc1,0x30ac24:0xe5843004,0x30ac28:0xe1c410b8,
           0x30ac2c:0xe5c4000a,0x230bf0:0xe5d000da,0x230c0c:0xe5d000db,
           0x230c5c:0xe2801f4e,0x230c64:0xe5d52144,0x230c70:0xeb0af9de,
           0x230c74:0xe3500000,0x230c94:0xe5c010db}
    for a,v in words.items():
        if struct.unpack_from('<I',code,a-0x100000)[0]!=v:raise ValueError(f'Native flow route mismatch {a:x}')
    def branch(a):
        v=words[a]&0xffffff
        if v&0x800000:v-=1<<24
        return a+8+4*v
    for a,target in [(0x30bd28,0x30bde4),(0x30bd4c,0x11e770),(0x30d3bc,0x3a4c70),
                     (0x3a4d80,0x30a590),(0x230c70,0x4ef3f0)]:
        if branch(a)!=target:raise ValueError('Native branch target mismatch')
    return dict(code_sha1=EU_SHA1,words={hex(a):hex(v) for a,v in words.items()},
                handler='0x30a590 case 0x21 -> 0x30abe8',consumer='0x230adc -> 0x4ef3f0',
                destination='packed signed course byte, signed scene byte, signed point byte, request-mode byte')


def graph(data):
    detail=flow(data)
    e='<' if data[8:10]==b'\xff\xfe' else '>'
    # Reuse validated section parser above; locate its unique FLW3 section.
    p=32;body=None
    for _ in range(struct.unpack_from(e+'H',data,0xe)[0]):
        size=struct.unpack_from(e+'I',data,p+4)[0]
        if data[p:p+4]==b'FLW3':body=data[p+16:p+16+size]
        p=(p+16+size+15)&~15
    if body is None:raise ValueError('Missing FLW3')
    n,bc=struct.unpack_from(e+'HH',body)
    if n!=detail['node_count'] or 16+16*n+2*bc>len(body):raise ValueError('Invalid branch table')
    branches=struct.unpack_from(e+'H'*bc,body,16+16*n)
    rows=[]
    def target(x):
        if x!=0xffff and not 0<=x<n:raise ValueError(f'Out of range node {x}')
        return x
    for i in range(n):
        node=body[16+16*i:32+16*i]
        typ,category=node[:2]
        next_,opcode,num,start=struct.unpack_from(e+'4H',node,8)
        params=struct.unpack_from(e+'I',node,4)[0]
        edges=[];boundary=None;request=None
        if typ in (1,3,4):
            edges=[target(next_)]
            if typ==3 and category==4 and opcode==0x21:
                # The native action dispatcher receives a type-3 node.
                # These are exact category-4 source matches; no branch
                # condition or request success is simulated here.
                c,s,point,mode=struct.unpack('<bbbB',struct.pack('<I',params))
                request=dict(course_id=c,scene_index=s,point=point,mode=mode)
                boundary='scene_request'
        elif typ==2:
            if not num or start+num>bc:raise ValueError('Invalid branch range')
            edges=[target(x) for x in branches[start:start+num]]
        elif typ==5:
            boundary='external_flow_transfer'
        else:raise ValueError(f'Unresolved node type {typ}')
        rows.append(dict(index=i,type=typ,category=category,opcode=opcode,params=params,
                         next=edges,boundary=boundary,scene_request=request))
    return detail,rows,bc


def reachable(rows,entry):
    q=deque([(entry,[entry])]);seen=set();requests=[];transfers=[]
    while q:
        i,path=q.popleft()
        if i==0xffff or i in seen:continue
        seen.add(i);r=rows[i]
        if r['boundary']=='scene_request':requests.append(dict(node=i,path=path,**r['scene_request']))
        elif r['boundary']=='external_flow_transfer':transfers.append(dict(node=i,path=path,opcode=r['opcode']))
        else:
            q.extend((v,path+[v]) for v in r['next'])
    return dict(reachable_nodes=len(seen),scene_requests=requests,external_transfers=transfers)


def audit(files,code):
    proof=native_proof(code);load=byaml(files['World/Byaml/FlowChart.byaml']())['Load']
    original_route(code)
    _,slots=scene_table(byaml(files['World/Byaml/Mapdata.byaml']()))
    members=[];payloads={}
    request=f'World/Flow/{FILE}.msbf'
    for course in ('FieldDark',*COURSES):
        if FILE not in load[course]:raise ValueError('Missing challenge source load')
        for lang in LANGUAGES:
            path=f'{lang}/{course}.szs';mul,es=sarc(files[path]());h=sarc_hash(request,mul)
            found=[v for a,n,v in es if a==h and (n is None or n==request)]
            if len(found)!=1:raise ValueError(f'Unresolved challenge source {path}')
            data=found[0];sha=hashlib.sha256(data).hexdigest()
            if sha not in payloads:
                d,rows,bc=graph(data);entries={name:reachable(rows,i) for name,i in d['labels'].items()}
                for label,c in ENTRY_COURSES.items():
                    possible=entries[label]['scene_requests']
                    if not any((r['course_id'],r['scene_index'],r['point'])==(c,0,0) for r in possible):
                        raise ValueError(f'No authored first floor path: {label}')
                for row in rows:
                    r=row['scene_request']
                    if not r:continue
                    slot=slots[r['course_id'],r['scene_index']]
                    scene=slot['scene']; stage=byaml(files[f'World/Byaml/{scene}_stage.byaml']())
                    samples=[s for s in stage['System'] if s['ID']==7 and s['ARG'][0]==r['point']]
                    if not samples:raise ValueError(f'Missing authored challenge destination sample: {r}')
                    r['destination']=dict(scene=scene,source_sample_unq=samples[-1]['UNQ'],
                                          source_sample_candidates=len(samples),live_arrival='unresolved')
                for v in entries.values():
                    for r in v['scene_requests']:r['destination']=rows[r['node']]['scene_request']['destination']
                payloads[sha]=dict(nodes=d['node_count'],branches=bc,labels=d['labels'],
                                   entries=entries,all_requests=[r for r in rows if r['scene_request']])
            members.append(dict(archive=path,member_hash=f'{h:08x}',sha256=sha))
    return dict(proof=proof,members=members,payloads=payloads,counts=dict(members=len(members),
                unique_payloads=len(payloads),nodes=sum(p['nodes'] for p in payloads.values()),
                branch_slots=sum(p['branches'] for p in payloads.values()),
                scene_request_nodes=sum(len(p['all_requests']) for p in payloads.values())),
                live_execution='unresolved',scope='source reachability over conditional edges; external transfers and scene request boundaries not simulated')


def main():
    ap=argparse.ArgumentParser();ap.add_argument('--rom',type=Path,default=ROM)
    ap.add_argument('--code',type=Path,default=ROOT/'albw-native/build/rom/eu_code.bin')
    ap.add_argument('--output',type=Path,default=ROOT/'native-scene-sweep/challenge-flow-audit.json')
    a=ap.parse_args();j=audit(dict(romfs_files(str(a.rom))),a.code.read_bytes())
    a.output.write_text(json.dumps(j,indent=2),encoding='utf-8')
    print(json.dumps(dict(counts=j['counts'],entries={sha:{n:v['scene_requests'] for n,v in p['entries'].items()} for sha,p in j['payloads'].items()}),indent=2))
    return 0


if __name__=='__main__':raise SystemExit(main())
