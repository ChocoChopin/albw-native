#!/usr/bin/env python3
"""Original course-common selection and source texture candidate closure.

No game, build, or renderer mutation. A source candidate never establishes a
live dictionary, resource generation, unit binding, or pixel equivalence.
"""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import struct

from dvr_tree_authored_audit import ROM, ROOT
from dvr_map_texture_dependency_audit import inspect, sha
from dvr_tree_resource_audit import sarc
from event_catalog import romfs_files
from extract_code import EU_SHA1


def original_proof(code):
    if hashlib.sha1(code).hexdigest()!=EU_SHA1:raise ValueError('Unexpected EU executable')
    def word(a):return struct.unpack_from('<I',code,a-0x100000)[0]
    # Input from current scene location (+0x18 course, +0x1c scene index),
    # default empty SafeString, and actual local/global/global/course binder
    # sequence with fall-through on the negative result.
    words={0x4ac178:0xe59f72ac,0x4ac17c:0xe59f42ac,0x4ac180:0xe28d1008,
           0x4ac184:0xe5990004,0x4ac188:0xe8810090,0x4ac18c:0xe1d910d0,
           0x4ac42c:0x006c57e0,0x4ac584:0xe58d000c,
           0x4ac678:0xe59d100c,0x4ac68c:0xe58d1060,
           0x4ac6a0:0xebf4d767,0x4ac6c0:0xeb016196,
           0x4ac6c4:0xe59d1070,0x4ac6c8:0xe5810000,
           0x4abae4:0xe59f02b4,0x4abae8:0xe5906000,0x4abaec:0xe1f691d8,
           0x4abaf0:0xe5967004,0x4abaf4:0xe3590008,0x4abaf8:0x1a000042,
           0x4abafc:0xe284ab1d,0x4abb00:0xe28aafcb,0x4abb04:0xe59f1298,
           0x4abb08:0xe58ab000,0x4abb0c:0xe3570002,0x4abb10:0x028f0e29,
           0x4abb14:0xe58d105c,0x4abb1c:0x0a000007,0x4abb20:0xe3570004,
           0x4abb24:0x028f0fa6,0x4abb28:0x0a000004,0x4abb2c:0xe3570008,
           0x4abb30:0x028f0faa,0x4abb34:0x058d005c,0x4abb38:0xe59d005c,
           0x4abb3c:0xea000000,0x4abb40:0xe58d005c,0x4abb44:0xe5d00000,
           0x4abb48:0xe3500000,0x4abb4c:0x0a000029,0x4abb94:0xe59d005c,
           0x4abba4:0xe58d0040,0x4abbd4:0xebf4da1a,0x4abbf0:0xeb01644a,
           0x4abbf4:0xe58a0000,0x4abbf8:0xe59a0000,0x4abbfc:0xe3500000,
           0x4abc00:0x159f1200,0x4abc04:0x17810004,
           0x4abda0:0x00709df8,0x4abda4:0x006c57e0,0x4abe08:0x7728,
           0x233f20:0x0070bc20,0x504c90:0x0070bc20,
           0x504c84:0xeb0001f2,0x504c88:0xe5860008,
           0x14beac:0xe59f0204,0x14beb0:0xe5900000,0x14beb4:0xeb0ee46c,
           0x14c0b8:0x0070bc28,0x505088:0xe1a08000,
           0x5050b4:0xe28f0f4e,0x5050c8:0xe58d0040,0x505100:0xebffff06,
           0x505104:0xe58800b0,0x50517c:0xe28f009c,0x5051a4:0xe58d0040,
           0x5051e4:0xebfffecd,0x5051e8:0xe58800b4,
           # Unit pointer must be null before lookup; success publishes it.
           # Later dictionary passes skip it instead of overwriting it.
           0x3fc608:0xe7995104,0x3fc60c:0xe5950000,0x3fc610:0xe3500000,
           0x3fc614:0x1a000017,0x3fc618:0xe0870104,0x3fc61c:0xe590001c,
           0x3fc620:0xe3500000,0x3fc624:0x0a000013,0x3fc628:0xe59a1030,
           0x3fc640:0xe2860004,0x3fc644:0xeb05a112,0x3fc648:0xe2401cff,
           0x3fc64c:0xe25110ff,0x3fc650:0x1a000003,0x3fc658:0xe3800122,
           0x3fc664:0xe59a1030,0x3fc66c:0xe5911024,0x3fc670:0xe7910100,
           0x3fc674:0xe5850000,
           0x233d24:0xeb0721c5,0x233d30:0x0a00001e,
           0x233d40:0xe59000b0,0x233d44:0xe59010c4,0x233d4c:0xeb0721bb,
           0x233d58:0x0a000014,0x233d68:0xe59000b4,0x233d6c:0xe59010c4,
           0x233d74:0xeb0721b1,0x233d80:0x0a00000a,
           0x233d84:0xe59a0004,0x233d98:0xe58700e0,0x233d9c:0xe59010c4,
           0x233dac:0xeb0721a3}
    for a,v in words.items():
        if word(a)!=v:raise ValueError(f'Original route mismatch {a:x}')
    if code[0x6c57e0-0x100000]!=0:raise ValueError('Default is not empty')
    for a in (0x233d24,0x233d4c,0x233d74,0x233dac):
        v=word(a)&0xffffff
        if v&0x800000:v-=1<<24
        if a+8+4*v!=0x3fc440:raise ValueError('Binder target mismatch')
    for a,target in [(0x4abbd4,0x1e2444),(0x4abbf0,0x504d20),(0x505100,0x504d20),
                     (0x5051e4,0x504d20),(0x14beb4,0x50506c),(0x504c84,0x505454)]:
        v=word(a)&0xffffff
        if v&0x800000:v-=1<<24
        if a+8+4*v!=target:raise ValueError('Demo resource loader target mismatch')
    for a,expected in [(0x4abda8,b'Course/dgn_EastCommon.bch'),(0x4abdc4,b'Course/Demo050_Common.bch'),(0x4abde0,b'Course/Demo090_Common.bch'),
                       (0x5051f4,b'Shader/nwh3d_DefaultShader.bch'),(0x505220,b'LUT/common_lut.bch')]:
        if code[a-0x100000:a-0x100000+len(expected)+1]!=expected+b'\0':raise ValueError('Demo selector path mismatch')
    return dict(code_sha1=EU_SHA1,selector='0x4ac190..0x4ac594',
                demo_override='0x4abaf4..0x4abc04; course 8 scene0 2/4/8, load +0x772c then publish +0x7728 only on success',
                lookup_order=['local ResFile','global +0xb0 DefaultShader ResFile','global +0xb4 common_lut ResFile','explicit or current course +0x7728 ResFile'],
                null_slot_only='0x3fc608..0x3fc674',
                original_words={hex(a):hex(v) for a,v in words.items()})


def global_resources(files):
    archive='EU/RegionBoot.szs';mult,entries=sarc(files[archive]());result=[]
    for slot,path,want,sections in [(0xb0,'World/Shader/nwh3d_DefaultShader.bch',0x52b0469f,{'shaders':60}),
                                    (0xb4,'World/LUT/common_lut.bch',0xfb3804ff,{'luts':1})]:
        h=0
        for b in path.encode():h=(h*mult+b)&0xffffffff
        if h!=want:raise ValueError('Unexpected global archive member hash')
        rows=[(n,b) for k,n,b in entries if k==h and (n is None or n==path)]
        _,raw=rows[0] if len(rows)==1 else (None,b'')
        info=inspect(raw)
        if info['sections']!=sections or info['textures']:raise ValueError('Unexpected global dictionary content')
        result.append(dict(slot=hex(slot),archive=archive,path=path,member_hash=f'{h:08x}',sha256=sha(raw),sections=sections,texture_count=0))
    return result


def select(code,course,scene):
    """Interpret only the original selector's bounded CMP/ADR/STR/B/table slice.

    Reject every other executed instruction instead of extrapolating a path
    from a decompiler switch or from a scene filename.
    """
    if not 0<=course<64 or not 0<=scene<512:raise ValueError('Selector input outside audit scope')
    def word(a):return struct.unpack_from('<I',code,a-0x100000)[0]
    def immediate(w):
        r=2*((w>>8)&15);x=w&255
        return ((x>>r)|(x<<(32-r)))&0xffffffff if r else x
    r=[scene,course];pc=0x4ac190;selected=0x6c57e0;delta=None;path=[]
    for _ in range(80):
        if pc==0x4ac594:break
        if not (0x4ac190<=pc<=0x4ac1a8 or 0x4ac300<=pc<=0x4ac418 or 0x4ac524<=pc<=0x4ac590):
            raise ValueError(f'Selector left bounded code slice {pc:x}')
        w=word(pc);cond=w>>28;a=pc;pc+=4
        if cond!=14:
            if delta is None or cond not in (0,1,3,12):raise ValueError(f'Unhandled condition {cond} at {a:x}')
            if not {0:delta==0,1:delta!=0,3:delta<0,12:delta>0}[cond]:continue
        path.append(hex(a));w&=0x0fffffff
        if w&0x0ff0f000==0x03500000:
            rn=(w>>16)&15
            if rn not in (0,1):raise ValueError('Unexpected CMP register')
            delta=r[rn]-immediate(w)
        elif w&0x0ffff000 in (0x028f0000,0x024f0000):
            r[0]=a+8+(immediate(w) if w&0x00800000 else -immediate(w))
        elif w==0x058d000c:selected=r[0]
        elif w&0x0ffffff0==0x079ff100:
            rm=w&15
            if rm not in (0,1):raise ValueError('Unexpected table index register')
            pc=word(a+8+4*r[rm])
        elif w&0x0f000000==0x0a000000:
            v=w&0xffffff;pc=a+8+4*(v-(1<<24) if v&0x800000 else v)
        else:raise ValueError(f'Unexpected selector instruction {w:08x} at {a:x}')
    else:raise ValueError('Selector exceeded bounded steps')
    pos=selected-0x100000;end=code.index(0,pos,pos+64);s=code[pos:end].decode('ascii')
    if s and not (s.startswith('Course/') and s.endswith('.bch')):raise ValueError(f'Unexpected selected string {s}')
    normal='World/'+s if s else None
    # Separate original scene loader, not the normal course switch above.
    # Store to +0x772c and publish its nonzero result to +0x7728.
    demo={2:'dgn_EastCommon',4:'Demo050_Common',8:'Demo090_Common'}
    override='World/Course/'+demo[scene]+'.bch' if course==8 and scene in demo else None
    if normal and override:raise ValueError('Unexpected normal and demo selector overlap')
    return dict(path=override or normal,normal_path=normal,demo_override=override,instructions=path)


def audit(files,code,ledger,base):
    proof=original_proof(code);globals_=global_resources(files);counts=Counter();selectors={};suppliers={};rows=[];exceptions=[]
    for scene,s in ledger['stages'].items():
        slot=s['native_mapdata']['slot']
        if slot is None:
            selectors[scene]=dict(path=None,status='no_native_scene_slot');continue
        x=select(code,slot['course'],slot['scene0']);path=x['path']
        x.update(course=slot['course'],scene0=slot['scene0'],status='demo_common_override_selected' if x['demo_override'] else 'course_common_selected' if path else 'empty_original_selection')
        selectors[scene]=x;counts[x['status']]+=1
        if path and path not in suppliers:
            raw=files[path]();item=inspect(raw);index=defaultdict(list)
            for t in item['textures']:index[t['name']].append(dict(path=path,resource_sha256=sha(raw),**t))
            suppliers[path]=index
    expected={}
    for scene,s in ledger['stages'].items():
        for r in s['records']['Objs']:
            if 'map_actor_resource' not in r:continue
            c,=r['map_actor_resource']['candidates'];expected[r['key']]=(scene,c['archive'],c['member_hash'])
    seen=set()
    for row in base['rows']:
        if row['status']!='source_metadata_verified':raise ValueError('Unverified base resource row')
        stages=set()
        for key in row['records']:
            scene,archive,h=expected[key]
            if (archive,h)!=(row['archive'],row['member_hash']) or key in seen:raise ValueError('Base resource identity mismatch')
            seen.add(key);stages.add(scene)
        scene,=stages;selected=selectors[scene];common=suppliers.get(selected['path'],{})
        for ref in row['texture_references']:
            candidates=common.get(ref['name'],[]);prior=ref['embedded']+ref['same_stage_external']+ref['actor_common']
            counts['texture_refs']+=1
            if candidates:counts['course_common_refs']+=1
            if not prior and candidates:counts['new_course_candidates']+=1
            if not prior and not candidates:
                counts['no_candidate_in_scanned_scope']+=1
                exceptions.append(dict(scene=scene,archive=row['archive'],member_hash=row['member_hash'],model=ref['model'],material=ref['material'],unit=ref['unit'],name=ref['name'],selector_status=selected['status']))
            identities={c['identity'] for c in prior+candidates}
            if len(identities)>1:counts['distinct_candidate_payload_refs']+=1
            # For initially null units using this member's original local
            # dictionary and the default course context, the two proven
            # global dictionaries cannot supply any texture. Do NOT treat
            # arbitrary other stage members as implicit native dictionaries.
            preferred=ref['embedded'] or candidates
            if len(preferred)==1:
                priority='local' if ref['embedded'] else 'course_common'
                counts['default_source_'+priority]+=1
                candidate=preferred[0]['identity']
                if len(identities)>1:counts['different_payload_refs_with_default_source']+=1
            else:
                priority='unresolved_or_ambiguous';candidate=None
                counts['default_source_unresolved']+=1
            rows.append(dict(scene=scene,archive=row['archive'],member_hash=row['member_hash'],model=ref['model'],material=ref['material'],unit=ref['unit'],name=ref['name'],course_common=candidates,prior_status=ref['status'],distinct_payloads=len(identities),default_initial_lookup=priority,default_source_identity=candidate,native_binding='unresolved'))
    if seen!=set(expected) or len(rows)!=base['counts']['texture_name_references']:raise ValueError('Incomplete base resource coverage')
    counts['placement_records']=len(seen);counts['course_common_files']=len(suppliers)
    counts['no_native_scene_slot']=sum(x['status']=='no_native_scene_slot' for x in selectors.values())
    return dict(proof=proof,global_resources=globals_,counts=dict(counts),selectors=selectors,rows=rows,exceptions=exceptions,
                scope='Source dictionary priority for initially null units using original local and default course contexts; explicit context, resource generation, active runtime unit bindings remain unresolved')


def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('--rom',type=Path,default=ROM)
    ap.add_argument('--code',type=Path,default=ROOT/'albw-native/build/rom/eu_code.bin')
    ap.add_argument('--ledger',type=Path,default=ROOT/'native-scene-sweep/coverage-ledger.json')
    ap.add_argument('--base',type=Path,default=ROOT/'native-scene-sweep/map-texture-dependency-audit.json')
    ap.add_argument('--output',type=Path,default=ROOT/'native-scene-sweep/course-texture-audit.json');a=ap.parse_args()
    ledger=a.ledger.read_bytes();base=a.base.read_bytes()
    j=audit(dict(romfs_files(str(a.rom))),a.code.read_bytes(),json.loads(ledger),json.loads(base))
    j['ledger_sha256']=sha(ledger);j['base_sha256']=sha(base)
    a.output.write_text(json.dumps(j,indent=2),encoding='utf-8');print(json.dumps(j['counts'],indent=2));return 0


if __name__=='__main__':raise SystemExit(main())
