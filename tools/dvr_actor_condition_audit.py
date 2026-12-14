#!/usr/bin/env python3
"""Original non-MapActor stage gate and persisted-only condition projection.

The native actor constructor, course/story changes, room flags, and actual
runtime visibility remain separate. Read only original executable, verified
ledger/queue and frozen fixtures; the only output is a derived audit sidecar.
"""
import argparse
from collections import Counter, defaultdict
import json
import struct

from dvr_house_fixture_audit import ROOT, SAVE, SLOTS, FIXED_ROOTS, proof as save_proof, sha, inspect


def original_gate(code):
    save=save_proof(code)
    def w(a):return struct.unpack_from('<I',code,a-0x100000)[0]
    words={
        0x279e24:0xeb0003a8,0x279e28:0xe3500000,0x279e30:0x0a0000a7,
        0x279e38:0xeb0b35c4,0x279e3c:0xe3500000,0x279e44:0x1a0000a2,
        0x27ae40:0x69e224,0x27adfc:0xe3540004,0x27ae00:0xbafffff5,
        0x27ae04:0xe59d1008,0x27ae08:0xe5c51036,0x27ae0c:0xe59d1010,
        0x27ae10:0xe1c513b8,0x27ae14:0xe59d100c,0x27ae18:0xe5c51037,
        0x27ae1c:0xe59d0014,0x27ae20:0xe1c503ba,
        0x547558:0xe5900048,0x54755c:0xe3500003,0x547560:0x0a00001c,
        0x547564:0xe59f5098,0x547568:0xe5d42037,0x54756c:0xe1d413ba,
        0x547570:0xe5950000,0x547574:0xeb00eb3f,0x547578:0xe3500000,
        0x54757c:0x13a00001,0x547580:0x1a000015,
        0x547584:0xe5940048,0x547588:0xe3500007,0x54758c:0x1a000013,
        0x547590:0xe5940000,0x547598:0xe5900008,
        0x5475a4:0x0a00000b,0x5475b4:0x0a000007,0x5475c4:0x0a000003,
        0x5475d4:0x1a000001,0x5475d8:0xe3a00000,0x5475dc:0xe8bd8070,
        0x5475e0:0xe1d413b8,0x5475e4:0xe3510000,0x5475e8:0x03a00001,
        0x5475ec:0x0a000002,0x5475f0:0xe5d42036,0x5475f4:0xe5950000,
        0x5475f8:0xeb00eb1e,0x5475fc:0xe2200001,0x547600:0xe8bd8070,
        0x547604:0x70c8e0,0x547608:0x693060,0x54760c:0x693064,
        0x547610:0x693068,0x547614:0x693074,
        0x582278:0xe3510000,0x58227c:0x0a00001c,0x582280:0xe3520005,
        0x582284:0x379ff102,0x582288:0xea000019,
        0x58228c:0x5822a0,0x582290:0x5822c4,0x582294:0x5822cc,
        0x582298:0x5822d4,0x58229c:0x5822dc,
        0x5822a0:0xe2800b1d,0x5822a4:0xe2800fa9,
        0x5822c4:0xe5900040,0x5822c8:0xeafe9f61,
        0x5822cc:0xe5900040,0x5822d0:0xeafe9fad,
        0x5822d4:0xe5900040,0x5822d8:0xeafe9f55,
        0x5822dc:0xe59f0018,0x5822e0:0xe5900000,0x5822e4:0xe3500000,
        0x5822e8:0x0afffff4,0x5822ec:0xe6ff1071,0x5822f0:0xea000a1d,
        0x5822f4:0xe3a00000,0x5822f8:0xe12fff1e,0x5822fc:0x70b728,
        0x52a034:0xe2800f47,0x52a054:0xe5900010,0x52a05c:0xe280001c,
        0x52a18c:0xe2800f4f,
    }
    for a,v in words.items():
        if w(a)!=v:raise ValueError(f'Original flag gate instruction differs at {a:x}')
    if code[w(0x27ae40)-0x100000:w(0x27ae40)-0x100000+4]!=b'FLG\0':
        raise ValueError('Original flag parser key differs')
    if [w(w(a)) for a in range(0x547608,0x547618,4)]!=[0,1,2,5]:
        raise ValueError('Original type7 profile exception list differs')
    return dict(words={hex(a):hex(v) for a,v in words.items()},
                loader='EU 00279e24 parser; 00279e38 gate; nonzero gate returns early',
                field_layout={'positive_category':0x36,'negative_category':0x37,'positive_id':0x38,'negative_id':0x3a},
                type3_bypasses_generic_gate=True,type7_positive_profile_exceptions=[0,1,2,5],
                domains={0:'Flag owner 0070c8e0+0x76a4',1:'child+0x10 dereference then +0x1c',
                         2:'child+0x13c',3:'child+0x11c',4:'EventFlags 0070b728 translated bit at +0x48'},
                zero_id_returns_false=True,save_copy_proof=save)


def gate_projection(typ, flags, lookup):
    if typ==7:raise ValueError('Type7 has separate profile exceptions')
    if typ==3:return 'generic_gate_bypassed'
    p,n,pi,ni=flags
    pv=True if pi==0 else lookup(p,pi)
    nv=False if ni==0 else lookup(n,ni)
    if nv is True or pv is False:return 'excluded_in_projection'
    if nv is None or pv is None:return 'dynamic_domain_unresolved'
    return 'passes_projection'


def self_test():
    for p in (False,True,None):
        for n in (False,True,None):
            lookup=lambda c,i:{1:p,2:n}[i]
            expected='excluded_in_projection' if p is False or n is True else 'dynamic_domain_unresolved' if p is None or n is None else 'passes_projection'
            if gate_projection(1,[4,4,1,2],lookup)!=expected:raise ValueError('Incorrect conjunction')
    if gate_projection(3,[4,4,1,2],lambda *a:None)!='generic_gate_bypassed':
        raise ValueError('TYP3 bypass lost')
    if gate_projection(1,[4,4,0,0],lambda *a:1/0)!='passes_projection':
        raise ValueError('Zero-id condition queried')
    return 11


def audit(code, ledger_raw, queue):
    proof=original_gate(code);ledger=json.loads(ledger_raw)
    digest=sha(ledger_raw)
    if queue['input_sha256']['coverage-ledger']!=digest:raise ValueError('Coverage queue has different ledger')
    records=[r for s in ledger['stages'].values() for r in s['records']['Objs']
             if 'map_actor_resource' not in r and r.get('factory_candidate')]
    if len(records)!=9076 or len({r['key'] for r in records})!=len(records):
        raise ValueError('Unexpected exact non-MapActor records')
    saves={}
    for root in FIXED_ROOTS:
        for name in SLOTS:
            b=(ROOT/root/SAVE/'savedata'/name).read_bytes()
            inspect(b,proof['save_copy_proof'])
            saves[root+'/'+name]=b
    counts=Counter();categories=Counter();event_ids={};rows=[];co_located=defaultdict(list)
    projected=defaultdict(Counter)
    for r in records:
        o=r['original'];f=o['FLG'];typ=o['TYP']
        if len(f)!=4 or any(type(x)!=int for x in f) or any(not 0<=x<=4 for x in f[:2]) or any(not 0<=x<=65535 for x in f[2:]) or typ==7:
            raise ValueError(f'Unverified source condition layout: {r["key"]}')
        counts['flagged' if any(f) else 'zero_flg']+=1
        if typ==3 and any(f):counts['flagged_type3_generic_bypass']+=1
        for c,i in zip(f[:2],f[2:]):
            if not i:continue
            categories[c]+=1
            if c==4:
                bit=struct.unpack_from('<H',code,0x69bc52-0x100000+2*i)[0]
                if not 0<=bit<1024:raise ValueError('Event bit outside original persisted region')
                event_ids[i]=bit
        projections={}
        for key,b in saves.items():
            def lookup(c,i):
                if c!=4:return None
                bit=event_ids[i]
                return bool(b[0x40+bit//8]&(1<<(bit%8)))
            status=gate_projection(typ,f,lookup);projected[key][status]+=1
            projections[key]=status
        row=dict(key=r['key'],unq=o['UNQ'],profile=r['factory_candidate'],type=typ,flags=f,
                 local=o['SRT'][6:],name=o.get('NME'),persisted_only=projections,
                 live_eligibility='unresolved')
        if any(f):
            rows.append(row)
            if typ!=3:co_located[(r['key'].split('/')[0],tuple(o['SRT'][6:]))].append(row)
    if (counts['flagged'],counts['flagged_type3_generic_bypass'],len(event_ids))!=(1504,267,137):
        raise ValueError('Unexpected condition inventory')
    pairs=[]
    for (scene,pos),group in co_located.items():
        for r in group:
            c,n,i,j=r['flags']
            if c!=4 or not i:continue
            for s in group:
                a,b,k,l=s['flags']
                if b==4 and l==i:
                    pairs.append(dict(scene=scene,local=pos,flag=i,positive=r['key'],negative=s['key'],
                                      exact_complementary_generic_gate=not j and not k,
                                      positive_profile=r['profile']['name'],negative_profile=s['profile']['name']))
    return dict(scope='Source generic stage gate and frozen initial-save projection only; constructor eligibility, live flags, resource state and visual unresolved',
                ledger_sha256=digest,proof=proof,fixture_sha256={k:sha(b) for k,b in saves.items()},
                summary=dict(records=len(records),counts=dict(counts),nonzero_id_categories=dict(categories),
                             event_ids=len(event_ids),unique_translated_bits=len(set(event_ids.values())),
                             projections={k:dict(v) for k,v in projected.items()},colocated_opposite_conditions=len(pairs)),
                event_translations=event_ids,flagged_rows=rows,colocated_pairs=pairs)


def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('--self-test',action='store_true');a=ap.parse_args()
    if a.self_test:print(json.dumps(dict(checks=self_test(),game_launched=False)));return 0
    root=ROOT/'native-scene-sweep';code=(ROOT/'albw-native/build/rom/eu_code.bin').read_bytes()
    report=audit(code,(root/'coverage-ledger.json').read_bytes(),json.loads((root/'coverage-work-queue.json').read_text()))
    path=root/'nonmap-condition-audit.json';tmp=path.with_suffix('.json.tmp')
    tmp.write_text(json.dumps(report,indent=2),encoding='utf-8');tmp.replace(path)
    print(json.dumps(dict(summary=report['summary'],pairs=report['colocated_pairs'],sha256=sha(path.read_bytes())),indent=2));return 0


if __name__=='__main__':raise SystemExit(main())
