#!/usr/bin/env python3
"""Original native scene-table/exit targets, distinct from debug-menu exposure.

Source identities and static target references only. No claim of gameplay
reachability, flag eligibility, event execution, or a valid new warp fixture.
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


def original_route(code):
    if hashlib.sha1(code).hexdigest()!=EU_SHA1:
        raise ValueError('Unexpected EU code')
    def word(a):return struct.unpack_from('<I',code,a-0x100000)[0]
    def string(a):return code[a-0x100000:].split(b'\0',1)[0].decode('ascii')
    # Original map table loader, group allocation, index lookup/clamp,
    # stage-name copy/format, and AreaChangeScene location extraction.
    words={0x4ab84c:0xebf4d9a2,0x4ab864:0xe28f2f7d,0x4ab870:0xeb02d596,
           0x4ab8b0:0xe3a0105b,0x4ab8b4:0xe2870044,0x4ab8bc:0xe0800101,
           0x4ab8c4:0xebf43cf1,0x4ab8d4:0xe28f2f63,0x4ab8e0:0xeb02d57a,
           0x4ab954:0xeb02d62a,0x4ab9a4:0xe3a02002,0x4ab9b4:0xeb02d56f,
           0x4ab9c0:0xe3a02003,0x4ab9c8:0xeb02d56a,0x4ab9dc:0xe59d2064,
           0x4ab9ec:0xe0020392,0x4ab9f8:0xe5b120e8,0x4aba04:0x80810280,
           0x4aba1c:0xe5801008,0x1bace4:0x158500ec,0x1bace8:0x158560e8,
           0x1bacec:0xe5854000,0x582238:0xe3510040,0x58223c:0x23a01002,
           0x582244:0xe2800044,0x582248:0xe0010391,0x58224c:0xe3520000,
           0x582250:0xe7b01101,0x582258:0xe1520001,0x582260:0xe3a02000,
           0x582264:0xe59010e8,0x582268:0xe59000ec,0x582270:0x80800282,
           0x4abc60:0xe2840044,0x4abc64:0xe3570000,0x4abc74:0xe1570002,
           0x4abc7c:0xe3a07000,0x4abc80:0xe59020e8,0x4abc84:0xe59000ec,
           0x4abc8c:0x80800287,0x4abc98:0xe5902008,0x4abc9c:0xe5812008,
           0x276220:0xe5942004,0x276224:0xe28f1d0e,0x27622c:0xeb088c95,
           0x27ad50:0xe1c512b8,0x27ada0:0xe1c513be,0x27ada8:0xe1c524b0,
           0x4ed014:0xe2840004,0x4ed018:0xe3a02fb1,0x4ed020:0xebf084e7,
           0x521364:0xe1d034b2,0x521368:0xe1d024f4,0x52136c:0xe1d002fc,
           0x521370:0xe3720001,0x521374:0xe6af3073,0x52137c:0xe5c13000,
           0x521384:0xe5812004,0x52138c:0xe1c100b8,0x521394:0xe3700001,
           0x52139c:0xe5c1c00a,0x120378:0xe0880186,0x120380:0xe5900004,
           0x120384:0xe5850004}
    strings={0x4aba48:'Byaml/Mapdata.byaml',0x4aba60:'numeric',0x4aba68:'scene',
             0x2765ac:'Byaml/%s_stage.byaml'}
    for a,v in words.items():
        if word(a)!=v:raise ValueError(f'Original instruction mismatch {a:x}')
    for a,v in strings.items():
        if string(a)!=v:raise ValueError(f'Original string mismatch {a:x}')
    # Decode ARM ADD r1,pc,#rotated_imm and associated STR r1 into the
    # first 27 SafeString course slots, including 24/25/26 omitted by
    # the current debug catalog. These are all shipping course assets.
    names={}; last=None
    for a in range(0x120058,0x1201a0,4):
        w=word(a)
        if w&0xfffff000==0xe28f1000:
            v=w&255; r=((w>>8)&15)*2
            last=(a,a+8+(((v>>r)|(v<<(32-r)))&0xffffffff))
        if w&0xfffff000 in (0xe5801000,0xe5881000,0xe5871000) and w&7==4:
            if last is None:raise ValueError('Missing course-name ADR')
            i=(w&0xfff)//8
            if i in names:raise ValueError('Duplicate course slot store')
            names[i]=dict(course_id=i,name=string(last[1]),string_address=hex(last[1]),adr=hex(last[0]),store=hex(a))
    if set(names)!=set(range(27)) or [names[i]['name'] for i in (24,25,26)]!=['EnemyAttackS','EnemyAttackM','EnemyAttackL']:
        raise ValueError('Unexpected native course-name table')
    return dict(code_sha1=EU_SHA1,words={hex(a):hex(v) for a,v in words.items()},
                strings={hex(a):v for a,v in strings.items()},course_names=names,
                mapdata_parser='0x4ab7c8',group_lookup='0x582238',stage_loader='0x4aba70 / 0x2761c8',
                exit_location='0x521364',exit_fields=dict(course='ARG10 -> actor+0x42 low s8',
                    scene0='ARG11 -> actor+0x44 s16',point='ARG0 -> actor+0x2c s16'))


def scene_table(data):
    numeric=data['numeric']; rows=data['scene']; slots={}; names=set()
    if len(numeric)!=64 or any(type(n)!=int or n<0 for n in numeric):
        raise ValueError('Invalid native group counts')
    for row in rows:
        name,_,course,scene0,_,tag=row
        key=(course,scene0)
        if not 0<=course<64 or not 0<=scene0<numeric[course] or key in slots or name in names:
            raise ValueError(f'Ambiguous or out-of-range native scene row {key} {name}')
        slots[key]=dict(scene=name,course=course,scene0=scene0,tag=tag)
        names.add(name)
    if set(slots)!={(c,i) for c,n in enumerate(numeric) for i in range(n)}:
        raise ValueError('Native scene table does not fill declared groups')
    return numeric,slots


def target_slot(args,numeric,slots):
    # Source arguments in shipping records are already representable.
    # Model exact original signed reads, including -1 refusal, instead
    # of equating a filename's suffix with a live scene manager index.
    def signed(x,bits):
        if type(x)!=int:raise ValueError('Noninteger exit argument')
        x&=(1<<bits)-1
        return x-(1<<bits) if x&(1<<(bits-1)) else x
    course,scene0,point=signed(args[10],8),signed(args[11],16),signed(args[0],16)
    result=dict(request_course=course,request_scene0=scene0,request_point=point)
    if course==-1 or scene0==-1:return dict(**result,status='native_location_refused')
    if not 0<=course<64 or not numeric[course]:return dict(**result,status='unsupported_or_empty_group')
    slot=scene0 if 0<=scene0<numeric[course] else 0
    return dict(**result,status='exact_table_slot' if slot==scene0 else 'native_index_falls_back_to_zero',
                target=slots[course,slot])


def annotate(files,code,stages,courses):
    proof=original_route(code); raw=files['World/Byaml/Mapdata.byaml'](); numeric,slots=scene_table(byaml(raw))
    by_name={r['scene']:r for r in slots.values()}; counts=Counter(); incoming=defaultdict(list)
    for name,s in stages.items():
        row=by_name.get(name)
        if row:
            if row['course'] not in proof['course_names'] or s['course']!=proof['course_names'][row['course']]['name']:
                raise ValueError(f'Native course mapping mismatch: {name}')
            if s['debug_warpable'] and (s['course_id'],s['room']-1)!=(row['course'],row['scene0']):
                raise ValueError(f'Debug/native identity mismatch: {name}')
            status='debug_and_native_table' if s['debug_warpable'] else 'native_table_not_in_debug_menu'
        else:status='asset_absent_from_native_table'
        s['native_mapdata']=dict(status=status,slot=row,live_reachability='unresolved')
        counts[status]+=1
        for rec in s['records']['Objs']:
            if rec.get('factory_candidate',{}).get('name')!='AreaChangeScene':continue
            o=rec['original']; t=target_slot(o['ARG'],numeric,slots); counts['exit_records']+=1
            counts['exit_'+t['status']]+=1
            target=t.get('target'); candidates=[]
            if target:
                dest=stages.get(target['scene'])
                if dest:
                    candidates=[dict(key=e['key'],unq=e['original']['UNQ'],flags=e['original']['FLG'],srt=e['original']['SRT'])
                                for e in dest['records']['System'] if e['original']['ID']==7 and e['original']['ARG'][0]==t['request_point']]
                    counts[f'exit_point_candidates_{len(candidates)}']+=1
                    incoming[target['scene']].append(dict(key=rec['key'],from_scene=name,unq=o['UNQ'],flags=o['FLG'],target_status=t['status'],point=t['request_point']))
                else:counts['exit_target_asset_absent']+=1
            rec['native_exit_target']=dict(**t,entry_candidates=candidates,source_flags=o['FLG'],source_links=o['LNK'],live_transition='unresolved')
    flow_raw=files['World/Byaml/FlowChart.byaml'](); flow=byaml(flow_raw)
    file_names=flow['Table']['File'];entries=defaultdict(list)
    for name,i in flow['Table']['Entry']:
        if not 0<=i<len(file_names):raise ValueError('Flowchart Entry index out of range')
        entries[file_names[i]].append(name)
    if len(set(file_names))!=len(file_names):raise ValueError('Duplicate flowchart file identity')
    load_only={name:[x for x in names if x not in file_names] for name,names in flow['Load'].items()}
    load_only={name:names for name,names in load_only.items() if names}
    # Original Load includes files without a public Table.Entry binding.
    # Preserve these distinct references; their resource availability and
    # execution are not established merely by the string in Load.
    for name,c in courses.items():
        names=flow['Load'].get(name,[])
        c['native_course']=dict(next(v for v in proof['course_names'].values() if v['name']==name))
        c['native_course']['flowcharts']=[dict(file=n,entries=entries.get(n,[]),
             source_status='table_file' if n in file_names else 'load_only_reference') for n in names]
        c['native_course']['live_execution']='unresolved'
    for name,s in stages.items():s['native_mapdata']['incoming_exit_records']=incoming[name]
    counts['native_table_rows']=len(slots);counts['native_table_rows_without_stage_asset']=len(set(by_name)-set(stages))
    counts['flowchart_files']=len(file_names);counts['flowchart_entries']=sum(map(len,entries.values()))
    counts['flowchart_load_only_distinct_files']=len({x for names in load_only.values() for x in names})
    counts['flowchart_load_only_references']=sum(map(len,load_only.values()))
    if (counts['debug_and_native_table'],counts['native_table_not_in_debug_menu'],counts['asset_absent_from_native_table'])!=(222,70,3):
        raise ValueError('Unexpected shipping scene inventory')
    return dict(**proof,mapdata_sha256=hashlib.sha256(raw).hexdigest(),group_counts=numeric,
                native_slots=list(slots.values()),flowchart_sha256=hashlib.sha256(flow_raw).hexdigest(),
                flowchart_load=flow['Load'],flowchart_entries=dict(entries),flowchart_load_only=load_only,counts=dict(counts))


def self_test():
    d=dict(numeric=[2]+[0]*63,scene=[['A','',0,0,'',0],['B','',0,1,'',0]])
    n,s=scene_table(d); a=[0]*14;a[11]=1
    assert target_slot(a,n,s)['target']['scene']=='B'
    a[11]=2; assert target_slot(a,n,s)['status']=='native_index_falls_back_to_zero'
    a[11]=65535;assert target_slot(a,n,s)['status']=='native_location_refused'
    a[11]=0;a[10]=255;assert target_slot(a,n,s)['status']=='native_location_refused'
    a[10]=1;assert target_slot(a,n,s)['status']=='unsupported_or_empty_group'
    for bad in (d['scene']+[d['scene'][0]],d['scene'][:1]):
        try:scene_table(dict(numeric=d['numeric'],scene=bad))
        except ValueError:pass
        else:raise AssertionError('Accepted invalid native table')


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--rom',type=Path,default=ROM)
    p.add_argument('--code',type=Path,default=ROOT/'albw-native/build/rom/eu_code.bin')
    p.add_argument('--ledger',type=Path,default=ROOT/'native-scene-sweep/coverage-ledger.json')
    a=p.parse_args();self_test();j=json.loads(a.ledger.read_text(encoding='utf-8'))
    e=annotate(dict(romfs_files(str(a.rom))),a.code.read_bytes(),j['stages'],j['courses'])
    print(json.dumps(e['counts'],indent=2));print('self-test: 5 target cases, 2 table rejections')


if __name__=='__main__':main()
