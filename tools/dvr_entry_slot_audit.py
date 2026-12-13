#!/usr/bin/env python3
"""Reproduce the original 64-slot System ID7 sample table, without warping.

Scope: native initial stage parsing and requested nonnegative sample selection.
No claim that an exit is enabled, a scene transition occurs, or the player
arrives at a source position. Course offsets, subsequent events and physics
are separate from the source sample identity.
"""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import struct

from extract_code import EU_SHA1
from dvr_tree_authored_audit import ROOT


def original_route(code):
    if hashlib.sha1(code).hexdigest()!=EU_SHA1:raise ValueError('Unexpected EU code')
    def w(a):return struct.unpack_from('<I',code,a-0x100000)[0]
    # Constructor marks sample+0x20 invalid; source-order System loop,
    # sample index = signed ARG0, CLP and UNQ copied, direct overwrite.
    # Native loader then scans from slot zero for a missing positive point.
    words={0x27736c:0x234bec,0x234c10:0xe3e01000,0x234c1c:0xe1c012b0,
           0x27af14:0xe1a02004,0x27af20:0xeb0b9856,0x27af54:0xeb0002f2,
           0x27af58:0xe2844001,0x27af60:0xbaffffe9,0x27bbb8:0xe3550007,
           0x27bd08:0xebfffbef,0x27bd20:0xebfffe23,0x27bd2c:0xe28f2f59,
           0x27bd44:0xeb0b9440,0x27bd50:0x0affffdf,0x27bd54:0xe1dd55fc,
           0x27bdcc:0xe59d1318,0x27bdd4:0xe1cd11be,0x27bdd8:0xe59d1308,
           0x27bddc:0xe1cd12b0,0x27be38:0xe1a01005,0x27be40:0xebffeacc,
           0x276978:0xe0811101,0x27697c:0xe2800b03,0x276980:0xe2800f8f,
           0x276984:0xe0800181,0x276988:0xe5921000,0x27698c:0xe5801000,
           0x2769d0:0xe1d212b0,0x2769d4:0xe1c012b0,0x2769fc:0xe5801014,
           0x276388:0xba000039,0x27638c:0xe0801100,0x276390:0xe2880b03,
           0x276394:0xe2800f8f,0x276398:0xe0801181,0x27639c:0xe3e02000,
           0x2763a0:0xe1d112f0,0x2763a4:0xe1520fc1,0x2763a8:0x1a000010,
           0x2763ac:0xe3a01000,0x2763b0:0xe3a02040,0x2763c0:0xe1dcc2f0,
           0x2763c4:0xe35c0000,0x2763cc:0xe5863000,0x2763e0:0x1afffff4,
           0x2763f0:0xe5961000,0x2763fc:0xe1d001fe,0x27641c:0xeb000178}
    for a,v in words.items():
        if w(a)!=v:raise ValueError(f'Original instruction mismatch {a:x}')
    for a,s in ((0x27be8c,b'UNQ\0'),(0x27be98,b'CLP\0')):
        if code[a-0x100000:a-0x100000+len(s)]!=s:raise ValueError('Original field literal mismatch')
    return dict(code_sha1=EU_SHA1,words={hex(k):hex(v) for k,v in words.items()},
                sample=dict(constructor='0x234bec',table='owner+0xe3c',stride=0x28,count=64,
                            validity='signed s16 UNQ at +0x20, default -1',room='signed s16 CLP at +0x1e',
                            store='0x276978',select='0x276388',source_order_loop='0x27af0c-0x27af60'))


def table(rows):
    slots={};overwritten=[]
    for row in rows:
        r=row['original']
        if r['ID']!=7:continue
        if r['TYP']!=5 or len(r['ARG'])!=14 or len(r['SRT'])!=9 or len(r['FLG'])!=4:
            raise ValueError(f'Unexpected sample record {row["key"]}')
        point,unq=r['ARG'][0],r['UNQ']
        if type(point)!=int or not 0<=point<64 or not 0<=unq<32768 or 'CLP' not in r:
            raise ValueError(f'Unsupported native sample slot {row["key"]}')
        if point in slots:overwritten.append(dict(point=point,earlier=slots[point],later=row['key']))
        slots[point]=row['key']
    if not slots:raise ValueError('No valid source samples')
    return slots,overwritten


def select(slots,point):
    if not 0<=point<64:return dict(status='negative_special_or_out_of_table',selected=None)
    actual=point if point in slots else min(slots)
    return dict(status='requested_sample' if actual==point else 'first_valid_sample_fallback',
                selected=slots[actual],selected_point=actual)


def annotate(code,stages):
    proof=original_route(code);counts=Counter();duplicates=[];fallback=[]
    for name,s in stages.items():
        rows=s['records']['System'];slots,overwritten=table(rows)
        counts['sample_records']+=sum(r['original']['ID']==7 for r in rows)
        counts['source_slots']+=len(slots);counts['overwrites']+=len(overwritten)
        counts['nonzero_sample_flags']+=sum(r['original']['ID']==7 and r['original']['FLG']!=[0,0,0,0] for r in rows)
        for x in overwritten:duplicates.append(dict(scene=name,**x))
        for row in rows:
            r=row['original']
            if r['ID']!=7:continue
            row['native_sample_slot']=dict(point=r['ARG'][0],room_clp=r['CLP'],
                status='last_source_write' if slots[r['ARG'][0]]==row['key'] else 'overwritten_by_later_source_record',
                selected_source=slots[r['ARG'][0]],live_arrival='unresolved')
        s['native_sample_table']=dict(slots=slots,source_overwrites=overwritten,
                                    first_valid=min(slots),live_arrival='unresolved')
    for name,s in stages.items():
        for row in s['records']['Objs']:
            exit=row.get('native_exit_target');target=(exit or {}).get('target')
            if not target or target['scene'] not in stages:continue
            slots=stages[target['scene']]['native_sample_table']['slots'];r=select(slots,exit['request_point'])
            exit['native_sample_selection']=dict(**r,live_arrival='unresolved')
            counts['exit_'+r['status']]+=1
            if r['status']=='first_valid_sample_fallback':
                fallback.append(dict(source=row['key'],target=target['scene'],request=exit['request_point'],**r))
    if counts['sample_records']!=1357 or counts['source_slots']!=1355 or counts['overwrites']!=2:
        raise ValueError('Unexpected original sample inventory')
    return dict(**proof,counts=dict(counts),duplicate_slots=duplicates,missing_point_fallbacks=fallback)


def self_test():
    def row(key,p):return dict(key=key,original=dict(ID=7,TYP=5,ARG=[p]+[0]*13,SRT=[0]*9,FLG=[0]*4,UNQ=1,CLP=0))
    s,d=table([row('first',1),row('later',1),row('upper',63)])
    assert s=={1:'later',63:'upper'} and len(d)==1
    assert select(s,1)['selected']=='later' and select(s,2)['selected']=='later'
    assert select(s,63)['selected']=='upper' and select(s,-1)['selected'] is None
    assert select(s,64)['selected'] is None
    for invalid in (-1,64):
        try:table([row('bad',invalid)])
        except ValueError:pass
        else:raise AssertionError('Invalid slot accepted')


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--code',type=Path,default=ROOT/'albw-native/build/rom/eu_code.bin')
    p.add_argument('--ledger',type=Path,default=ROOT/'native-scene-sweep/coverage-ledger.json')
    a=p.parse_args();self_test();j=json.loads(a.ledger.read_text(encoding='utf-8'))
    e=annotate(a.code.read_bytes(),j['stages']);print(json.dumps(e,indent=2));print('sample table self-tests passed')


if __name__=='__main__':main()
