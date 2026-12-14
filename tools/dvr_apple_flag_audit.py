#!/usr/bin/env python3
"""Verify the original apple-tree story predicate and a private test fixture.

The persisted bit is not a live actor observation. A synthetic true fixture
does not represent valid story progression, and never grants authored seeding.
No game launch, owner profile access, or existing fixture replacement.
"""
import argparse
import json
import struct
import zlib

from dvr_house_fixture_audit import ROOT, SAVE, SLOTS, LAYOUT, FIXED_ROOTS, inventory, proof as save_proof, sha
from dvr_tree_profile_audit import original_profiles, apple_asset
from dvr_tree_authored_audit import ROM
from event_catalog import byaml, romfs_files

FIXTURE = ROOT/'native-scene-sweep/apple-flag902-private-fixture'
SOURCE = ROOT/'native-resident-acceptance-data'
RECEIPT_SHA = 'cb6d8ff85fe3c4fe89a29180198fb67611ea4d8f2c2845ab4cd057f62b16926f'


def proof(code):
    save = save_proof(code)
    _, apple = original_profiles(code)
    # Both constructor eligibility and fruit count query the same EventFlags
    # object and flag ID. The original course exceptions short-circuit the bit.
    words = {
        0x584460:0xe59f0028, 0x584464:0xe5900000, 0x584468:0xe1d001d8,
        0x58446c:0xe3500007, 0x584470:0x13500025, 0x584474:0x03a00001,
        0x584478:0x0a000003, 0x58447c:0xe59f0014, 0x584480:0xe59f100c,
        0x584484:0xe5900000, 0x584488:0xea0001b7, 0x58448c:0xe12fff1e,
        0x584490:0x709df8, 0x584494:0x386, 0x584498:0x70b728,
        0x584348:0xe59f0068, 0x58434c:0xe5900000, 0x584350:0xe1d001d8,
        0x584354:0xe3500007, 0x584358:0x13500025, 0x58435c:0x0a000005,
        0x584360:0xe59f0058, 0x584364:0xe59f1050, 0x584368:0xe5900000,
        0x58436c:0xeb0001fe, 0x584370:0xe3500000, 0x584374:0x0a00000e,
        0x584378:0xe2844b01, 0x58437c:0xe2844f5f, 0x584384:0xe8940003,
        0x584388:0xe3a02014, 0x584390:0xe3a01003, 0x584394:0xe0c03093,
        0x584398:0xe0400fc0, 0x58439c:0xe2800003, 0x5843a0:0xe3500003,
        0x5843ac:0xe3500014, 0x5843b8:0x709df8, 0x5843bc:0x386,
        0x5843c0:0x70b728, 0x5843c4:0x55555556,
    }
    for a, v in words.items():
        if struct.unpack_from('<I', code, a-0x100000)[0] != v:
            raise ValueError(f'Original apple predicate instruction mismatch {a:x}')
    bit = struct.unpack_from('<H', code, 0x69bc52-0x100000+902*2)[0]
    if bit != 902:
        raise ValueError('Unexpected native flag902 translation')
    return dict(apple=apple, words={hex(a):hex(v) for a,v in words.items()},
                save_copy_proof=save, translated_bit=bit, save_byte=0x40+bit//8,
                save_mask=1<<(bit%8), checksum_offset=save['checksum_offset'],
                native_word_offset=0x48+(bit//32)*4,
                native_word_mask=1<<(bit%32), fruit_count_bounds=[3,20],
                scope='Persisted eligibility only; actual runtime flag, model and child lifetimes unresolved')


def inspect(data, p):
    end=p['checksum_offset']
    if len(data)!=0x1604 or struct.unpack_from('<I',data,end)[0]!=zlib.crc32(data[:end]):
        raise ValueError('Unexpected save size or checksum')
    return dict(sha256=sha(data), crc32=f'{zlib.crc32(data[:end]):08x}',
                flag902=bool(data[p['save_byte']]&p['save_mask']))


def set_flag(data,p):
    if inspect(data,p)['flag902']:
        raise ValueError('Expected frozen false fixture')
    changed=bytearray(data);end=p['checksum_offset'];off=p['save_byte']
    changed[off]|=p['save_mask']
    struct.pack_into('<I',changed,end,zlib.crc32(changed[:end]))
    diff=[i for i,(a,b) in enumerate(zip(data,changed)) if a!=b]
    if not inspect(changed,p)['flag902'] or off not in diff or not set(diff)<={off,*range(end,end+4)}:
        raise ValueError('Unexpected flag/checksum change')
    return bytes(changed),diff


def fixture_plan(p):
    before=inventory(SOURCE/SAVE);layout=(SOURCE/LAYOUT).read_bytes()
    after=dict(before);slots={};new={}
    for n in SLOTS:
        raw=(SOURCE/SAVE/'savedata'/n).read_bytes();updated,diff=set_flag(raw,p)
        new[n]=updated;after[str((SAVE/'savedata'/n).relative_to(SAVE))]=sha(updated)
        slots[n]=dict(before=inspect(raw,p),after=inspect(updated,p),changed_offsets=diff)
    return dict(source=str(SOURCE),private_fixture=str(FIXTURE),original_archive_hashes=before,
                private_archive_hashes=after,layout_sha256=sha(layout),slots=slots,
                synthetic_branch_only=True,actual_live_state='unresolved'),new,layout


def prepare(p):
    import shutil
    result,new,layout=fixture_plan(p)
    if FIXTURE.exists() or FIXTURE.is_symlink() or FIXTURE.parent.resolve()!=(ROOT/'native-scene-sweep').resolve():
        raise ValueError('Fresh private fixture required')
    FIXTURE.mkdir();(FIXTURE/LAYOUT).parent.mkdir(parents=True)
    (FIXTURE/LAYOUT).write_bytes(layout);shutil.copytree(SOURCE/SAVE,FIXTURE/SAVE)
    if inventory(FIXTURE/SAVE)!=result['original_archive_hashes']:
        raise ValueError('Fixture copy mismatch')
    for n,data in new.items():(FIXTURE/SAVE/'savedata'/n).write_bytes(data)
    if inventory(FIXTURE/SAVE)!=result['private_archive_hashes'] or inventory(SOURCE/SAVE)!=result['original_archive_hashes'] or (SOURCE/LAYOUT).read_bytes()!=layout:
        raise ValueError('Frozen fixture changed or unexpected output')
    (FIXTURE/'apple-flag-receipt.json').write_text(json.dumps(result,indent=2),encoding='utf-8')
    return result


def entry_plan(rom=ROM):
    source=apple_asset(rom)
    files=dict(romfs_files(str(rom)))
    stage=byaml(files['World/Byaml/FieldLight26_stage.byaml']())
    point,=[r for r in stage['System'] if r['ID']==7 and r['ARG'][0]==0 and r['FLG']==[0,0,0,0]]
    if point['SRT'][6:]!=[5.,0.,7.]:raise ValueError('Original entry changed')
    return dict(scene='FieldLight26',course=0,room=26,point=0,entry_unq=point['UNQ'],
                original_apple=source,required_checks=['exact guest and fixture identity',
                'same-course native TreeApple observation at (-9,3,46.5)',
                'both original mesh/material pairs and native common texture provenance',
                'no authored-only apple copy', 'separate native fruit actor state',
                'matched false control and exact live flag receipt before attributing difference to predicate'])


def verified_fixtures(p):
    """Recompute the exact synthetic plan; never repair an altered fixture."""
    expected,_,_=fixture_plan(p)
    raw=(FIXTURE/'apple-flag-receipt.json').read_bytes()
    if sha(raw)!=RECEIPT_SHA or json.loads(raw)!=expected:
        raise ValueError('Apple fixture receipt differs from original verified plan')
    if inventory(FIXTURE/SAVE)!=expected['private_archive_hashes'] or sha((FIXTURE/LAYOUT).read_bytes())!=expected['layout_sha256']:
        raise ValueError('Synthetic fixture bytes changed')
    for n in SLOTS:
        if inspect((FIXTURE/SAVE/'savedata'/n).read_bytes(),p)!=expected['slots'][n]['after']:
            raise ValueError('Synthetic flag or CRC changed')
    return {False:dict(expected['original_archive_hashes'],**{'layout.cfg':expected['layout_sha256']}),
            True:dict(expected['private_archive_hashes'],**{'layout.cfg':expected['layout_sha256']})}


def branch_audit(result, guest, hashes, enabled, probes, boot=3300):
    from dvr_tree_acceptance import base_errors, records, number, close, texture_audit, PAIRS
    import re
    errors=base_errors(result,guest)
    pos=(-9,3,46.5)
    if result.get('scene')!='FieldLight26' or result.get('point')!=0 or result.get('view')!='authored' or result.get('actual') not in ([0,25],(0,25)):
        errors.append('wrong apple test entry')
    if result.get('save_fixture')!=hashes:
        errors.append('wrong frozen fixture')
    if result.get('draw_probe_frames')!=','.join(map(str,probes)) or result.get('render_options',{}).get('ALBW_DVR_TREE_BIND_TRACE')!='1':
        errors.append('missing exact probes')
    stage_starts=[int(r['f']) for r in records(result,'authored_stage_receipts') if r['areas']=='1']
    if not stage_starts or not boot<=max(stage_starts)<min(probes):
        errors.append('unverified final course generation')
    start=max(stage_starts,default=boot)
    route=[tuple(map(int,m.groups())) for line in result.get('route_scene_receipts',[])
           if (m:=re.fullmatch(r'route: f=(\d+) course (-?\d+) scene (-?\d+) \(file \d+\)',line))]
    target_logs=[f for f,c,s in route if f>=start and (c,s)==(0,25)]
    if len(target_logs)<3 or min(target_logs,default=0)>probes[0] or max(target_logs,default=0)<probes[-1]-4 or any((c,s)!=(0,25) for f,c,s in route if f>=min(target_logs,default=start)):
        errors.append('target scene not sustained through all probe windows')
    events=[r for r in records(result,'tree_instance_receipts') if r['model']=='TreeApple' and int(r['f'])>=start-1]
    draws=[r for r in records(result,'tree_draw_receipts') if r['model']=='TreeApple' and int(r['f'])>=start]
    draw_inventory=result.get('draw_models_by_frame',{})
    if any(not draw_inventory.get(str(f)) for f in probes):
        errors.append('missing nonempty sampled draw inventory')
    if any(r['area']!='FieldLight26' or not close(r['pos'].split(','),pos) or number(r,'authored') or (r['event']=='copy' and not number(r,'observed')) for r in events):
        errors.append('unexpected or unobserved authored apple placement')
    native={number(r,'source') for r in events if r['event']=='observe' and number(r,'observed') and number(r,'source')}
    if any(not close(r['pos'].split(','),pos) for r in draws):
        errors.append('apple draw at unexpected position')
    actors=result.get('actors',[])
    controllers=[a for a in actors if a['name']=='MassTreeApple']
    fruit=[a for a in actors if a['name'] in ('ObjAppleRed','ObjAppleGreen')]
    tex=None
    if enabled:
        if len(native)!=1 or len(controllers)!=1 or not close(controllers[0]['position'],pos):
            errors.append('exact native apple controller/observation missing or ambiguous')
        for f in probes:
            rows=[r for r in draws if int(r['f'])==f]
            if {(int(r['mesh']),int(r['material'])) for r in rows}!=PAIRS or {number(r,'instance') for r in rows}!=native:
                errors.append(f'wrong native apple mesh producer at frame {f}')
        tex=texture_audit(result,guest)
        if not tex['passed'] or 'native' not in tex['verified_roles'].get('TreeApple',[]):
            errors.append('actual native apple common texture proof missing')
    elif events or draws or controllers or any(draw_inventory.get(str(f),{}).get('TreeApple') for f in probes):
        errors.append('apple observed/submitted in false branch')
    return dict(passed=not errors,errors=errors,synthetic_persisted_flag=enabled,
                native_instances=sorted(native),controller_roster=controllers,
                child_actor_roster=fruit,mesh_samples=len(draws),texture_audit=tex,
                live_predicate_verified=False,child_parent_lifetime_verified=False,
                visual_review_pending=True)


def pair_audit(control, enabled, guest, hashes, probes):
    cases=[branch_audit(r,guest,hashes[state],state,probes) for state,r in ((False,control),(True,enabled))]
    same_options=control.get('render_options')==enabled.get('render_options')
    same_build=control.get('build')==enabled.get('build')
    return dict(passed=same_options and same_build and all(r['passed'] for r in cases),
                same_options=same_options,same_build=same_build,branches=cases,
                scope='Observed native branch difference under exact synthetic persisted flag change; live constructor predicate, fruit ownership, crossing and pixels remain unresolved')


def self_test():
    from copy import deepcopy
    from dvr_tree_acceptance import ORIGINAL_TEXTURE_LAYOUT, PAIRS
    guest='a'*64; hashes={False:{'fixture':'false'},True:{'fixture':'true'}}
    probes=(3602,3820,3899); pos='-9,3,46.5'
    control=dict(scene='FieldLight26',point=0,view='authored',build={'albw':guest},
                 status='smoke_pass',exit=0,failures=[],stereo=[3840,3840,0],
                 scene_confirmed=True,actual=[0,25],expected=[0,25],
                 save_fixture=hashes[False],images={f'dvr-native-{e}.pam':{'sha256':'synthetic'} for e in ('left','right')},
                 render_options={'ALBW_DVR_TREE_BIND_TRACE':'1'},draw_probe_frames=','.join(map(str,probes)),
                 route_scene_receipts=[f'route: f={f} course 0 scene 25 (file 26)' for f in (3600,3800,3896)],
                 authored_stage_receipts=['DVR_AUTHORED_STAGE: f=3351 area=FieldLight26 areas=1'],
                 tree_instance_receipts=[],tree_draw_receipts=[],tree_texture_receipts=[],
                 draw_models_by_frame={str(f):{'fld_o_26':1} for f in probes},actors=[])
    true=deepcopy(control);true['save_fixture']=hashes[True]
    true['actors']=[dict(name='MassTreeApple',position=[-9,3,46.5]),dict(name='ObjAppleRed',position=[-9,4,46.5])]
    true['tree_instance_receipts']=[f'DVR_SCENERY_TREE_INSTANCE: f=3350 event=observe area=FieldLight26 model=TreeApple source=0x1000 copy=0 authored=0 observed=1 pos={pos}']
    true['tree_texture_receipts']=['DVR_TREE_COMMON: f=3340 path=Course/fld_o_Common.bch file=0x10 hdr=0x20']
    for i,(mat,unit,wanted) in enumerate(((0,0,'shadow'),(1,0,'TreeLight'),(1,1,'TreeLight_nrm')),1):
        size,fmt=ORIGINAL_TEXTURE_LAYOUT[wanted]
        true['tree_texture_receipts'].append(f'DVR_TREE_TEX_BIND: f=3350 model=TreeApple res=0x500 material={mat} unit={unit} wanted={wanted} actual={wanted} tex={i} file=0x10 hdr=0x20 blob=0x30 payload=1 ops=1 addr={i*4096} size={size} fmt={fmt}')
    for f in probes:
        true['draw_models_by_frame'][str(f)]['TreeApple']=2
        for mesh,mat in PAIRS:
            true['tree_draw_receipts'].append(f'DVR_SWEEP_DRAW: f={f} model=TreeApple mesh={mesh} material={mat} instance=0x1000 pos={pos}')
            for i,unit,wanted in ([(1,0,'shadow')] if mat==0 else [(2,0,'TreeLight'),(3,1,'TreeLight_nrm')]):
                size,fmt=ORIGINAL_TEXTURE_LAYOUT[wanted]
                true['tree_texture_receipts'].append(f'DVR_TREE_TEX_DRAW: f={f} model=TreeApple res=0x500 mesh={mesh} material={mat} instance=0x1000 unit={unit} wanted={wanted} tex={i} mat=0x700 canonical=0x700 state=0x800 blob=0x900 payload=1 ops=1 addr={i*4096} size={size} fmt={fmt} unit_blob=0 unit_payload=0 unit_ops=0 unit_addr=0 unit_size=0 unit_fmt=0')
    good=pair_audit(control,true,guest,hashes,probes)
    if not good['passed'] or any(b['live_predicate_verified'] for b in good['branches']):
        raise ValueError(f'Valid synthetic branch pair rejected or overpromoted: {good}')
    failures=[]
    for label,field,value in (
        ('wrong fixture','save_fixture',hashes[False]),
        ('wrong scene','actual',[0,24]),
        ('missing mesh','tree_draw_receipts',true['tree_draw_receipts'][:-1]),
        ('wrong native position','tree_instance_receipts',[true['tree_instance_receipts'][0].replace(pos,'0,0,0')]),
        ('authored apple','tree_instance_receipts',[true['tree_instance_receipts'][0].replace('authored=0','authored=1')]),
        ('missing texture','tree_texture_receipts',true['tree_texture_receipts'][:-1]),
        ('reset','authored_stage_receipts',true['authored_stage_receipts']+['DVR_AUTHORED_STAGE: f=3700 area=FieldLight26 areas=1']),
        ('missing probe','draw_models_by_frame',{}),
        ('no controller','actors',[]),
        ('wrong options','render_options',{'ALBW_DVR_TREE_BIND_TRACE':'0'})):
        altered=deepcopy(true);altered[field]=value
        if pair_audit(control,altered,guest,hashes,probes)['passed']:
            raise ValueError(f'Rejected branch variation accepted: {label}')
        failures.append(label)
    altered=deepcopy(control);altered['tree_instance_receipts']=true['tree_instance_receipts']
    if pair_audit(altered,true,guest,hashes,probes)['passed']:
        raise ValueError('False branch native apple accepted')
    return dict(synthetic_positive=1,rejections=failures+['false branch apple'],game_launched=False)


def main():
    ap=argparse.ArgumentParser(description=__doc__);mode=ap.add_mutually_exclusive_group();mode.add_argument('--prepare',action='store_true');mode.add_argument('--verify-prepared',action='store_true');mode.add_argument('--self-test',action='store_true');a=ap.parse_args()
    if a.self_test:print(json.dumps(self_test(),indent=2));return 0
    p=proof((ROOT/'albw-native/build/rom/eu_code.bin').read_bytes())
    frozen={n:{s:inspect((ROOT/n/SAVE/'savedata'/s).read_bytes(),p) for s in SLOTS} for n in FIXED_ROOTS}
    if any(v['flag902'] for slots in frozen.values() for v in slots.values()):raise ValueError('Unexpected frozen baseline flag')
    report=dict(proof=p,frozen=frozen,entry=entry_plan(),fixture_plan=fixture_plan(p)[0])
    if a.prepare:report['prepared']=prepare(p)
    if a.verify_prepared:report['verified_fixtures']=verified_fixtures(p)
    print(json.dumps(report,indent=2));return 0


if __name__=='__main__':raise SystemExit(main())
