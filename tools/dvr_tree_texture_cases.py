#!/usr/bin/env python3
"""Exact texture/producer crossing cases; no build or deployment.

Plan/check/self-test are read-only. Run one case only in the assigned serial
private GPU window, through the existing desktop and tree-sweep guards.
The earlier 28-placement acceptance is not rerun. A texture/pointer receipt
is sampled evidence, not proof of pixels or allocation liveness at all times.
"""
import argparse
from collections import defaultdict
import copy
import json
import os
from pathlib import Path
import re
import tempfile

from dvr_tree_acceptance import (ORIGINAL_TEXTURE_LAYOUT, PAIRS, close, number, receipt, records,
                                texture_audit, texture_payload)

# The Light route has already executed an ordinary crossing on the previous
# guest. Dark's reciprocal original exit/entry is verified in ROM; its actual
# movement and no-reset lifetime are still hypotheses, not accepted results.
CASES = {
    "light": dict(course=0, source="FieldLight11", source_point=1,
                  exit_unq=104, dest="FieldLight10", dest_point=2,
                  goto=(-36,-47), model="TreeLight",
                  outgoing=[(-24,3,-51.25)], incoming=[(-42.5,3,-55.5)]),
    "dark": dict(course=1, source="FieldDark18", source_point=4,
                 exit_unq=76, dest="FieldDark21", dest_point=3,
                 goto=(-36,26), model="TreeDark",
                 outgoing=[(-11.5,0,8),(11.5,0,8),(23,0,14),(24,0,25)],
                 incoming=[]),
    "dark-authored": dict(course=1, source="FieldDark18", source_point=4,
                          dest="FieldDark18", dest_point=4, model="TreeDark"),
    "apple-branches": dict(course=0, source="FieldLight26", source_point=0,
                           dest="FieldLight26", dest_point=0, model="TreeApple"),
}
PROBES = (3602, 3820, 3899)
BOOT, CAMERA_START, CAPTURE, END = 3300, 3500, 3900, 3950


def scene_index(name):
    return int(re.search(r"\d+$",name).group())-1


def case_key(spec):
    return f"{spec['dest']}-p{spec['source_point']}-neighbours-authored"


def route(spec):
    room=scene_index(spec['source'])+1
    if 'goto' not in spec:
        return (f"at {BOOT};scene {spec['course']} {room} {spec['source_point']} 0;"
                f"at 3600;log;at 3800;log;at {CAPTURE-4};log;actors;at {END};quit")
    x,z=spec['goto']
    return (f"at {BOOT};scene {spec['course']} {room} {spec['source_point']} 0;"
            f"at 3600;log;at 3640;goto {x} {z};at 3800;log;"
            f"at 3850;log;at {CAPTURE-4};log;actors;at {END};quit")


def original_plan(name, rom):
    """Check exact original entry, exit destination, reciprocal and placements."""
    from event_catalog import byaml, romfs_files
    from dvr_tree_boundary_audit import load_tiles, REPO
    s=CASES[name]
    if name=='apple-branches':
        from dvr_apple_flag_audit import proof, entry_plan, verified_fixtures, ROOT, RECEIPT_SHA
        p=proof((ROOT/'albw-native/build/rom/eu_code.bin').read_bytes())
        return dict(case=name,**s,entry=entry_plan(rom),route=route(s),
                    draw_probe_frames=list(PROBES),fixture_hashes=verified_fixtures(p),
                    fixture_receipt_sha256=RECEIPT_SHA,expected_evidence_key=case_key(s),
                    evidence_root_pattern='native-tree-sweep/apple-flag902-<guest12>-<false|true>',
                    plan_launches_game=False,live_constructor_flag_probe_available=False)
    if name=='dark-authored':
        from dvr_tree_profile_audit import dark_assets
        placements,registered=dark_assets(rom)
        files=dict(romfs_files(str(rom)))
        stage=byaml(files['World/Byaml/FieldDark18_stage.byaml']())
        entries=[r for r in stage['System'] if r['ID']==7 and r['ARG'][0]==s['source_point'] and r['FLG']==[0,0,0,0]]
        if len(entries)!=1 or sum(p['area']==s['dest'] for p in placements)!=4:
            raise ValueError('Unexpected Dark authored acceptance entry or current-area placements')
        return dict(case=name,**s,route=route(s),draw_probe_frames=list(PROBES),
                    placements=placements,registered=list(registered),
                    expected_evidence_key=case_key(s),plan_launches_game=False)
    tiles=load_tiles(REPO/'native/runtime/field_areas.h')
    files=dict(romfs_files(str(rom)))
    src,dst=s['source'],s['dest']
    stages={a:byaml(files[f"World/Byaml/{a}_stage.byaml"]()) for a in (src,dst)}
    def world(area,obj):
        x,y,z=obj['SRT'][6:]
        return x+tiles[area]['x'],y,z+tiles[area]['z']
    def point(area,entry):
        out=[r for r in stages[area]['System'] if r['ID']==7 and r['ARG'][0]==entry and r['FLG']==[0,0,0,0]]
        if len(out)!=1:raise ValueError(f"Unverified entry {area} p{entry}")
        return world(area,out[0])
    entry=point(src,s['source_point']);arrival=point(dst,s['dest_point'])
    ex,=[r for r in stages[src]['Objs'] if r['ID']==8 and r['UNQ']==s['exit_unq']]
    a=ex['ARG'];expected=(s['course'],scene_index(dst),s['dest_point'])
    if ex['FLG']!=[0,0,0,0] or (a[10],a[11],a[0])!=expected:
        raise ValueError(f"Unverified source exit {src}/{ex['UNQ']}")
    exits=[r for r in stages[dst]['Objs'] if r['ID']==8 and r['FLG']==[0,0,0,0]
           and (r['ARG'][10],r['ARG'][11],r['ARG'][0])==(s['course'],scene_index(src),s['source_point'])]
    if len(exits)!=1:raise ValueError("Unverified reciprocal exit")
    exitpos=world(src,ex);reverse=world(dst,exits[0]);gx,gz=s['goto']
    # Both chosen routes cross the west edge. Confirm the short input route
    # lies within the original trigger's Z interval, not just nearby on map.
    if not (entry[0]>exitpos[0]>gx and abs(gz-exitpos[2])<=ex['SRT'][2]/2
            and close(exitpos,reverse)):
        # Dark reciprocal trigger differs slightly in Z; verify the shared
        # boundary and overlapping trigger extents instead of equal centres.
        rev=exits[0]
        if not (entry[0]>exitpos[0]>gx and abs(gz-exitpos[2])<=ex['SRT'][2]/2
                and abs(exitpos[0]-reverse[0])<.001
                and abs(gz-reverse[2])<=rev['SRT'][2]/2):
            raise ValueError("Unverified adjacent trigger geometry")
    ident=110 if name=='light' else 111
    for area,key in ((src,'outgoing'),(dst,'incoming')):
        ps=[world(area,r) for r in stages[area]['System'] if r['TYP']==9 and r['ID']==ident
            and r['FLG']==[0,0,0,0] and r['SRT'][:6]==[1,1,1,0,0,0]]
        if any(sum(close(p,q) for q in ps)!=1 for p in s[key]):
            raise ValueError(f"Original tree placement not unique in {area}")
    return dict(case=name,**s,entry=entry,exit=exitpos,arrival=arrival,
                reverse_exit=reverse,route=route(s),draw_probe_frames=list(PROBES),
                expected_evidence_key=case_key(s),plan_launches_game=False)


def crossing_audit(result, guest, name):
    s=CASES[name];model=s['model'];errors=[]
    tex=texture_audit(result,guest)
    if not tex['passed']:errors.extend(tex['errors'])
    if result.get('key')!=case_key(s) or result.get('view')!='authored':
        errors.append('wrong case/pose')
    if str(result.get('draw_probe_frames'))!=','.join(map(str,PROBES)):
        errors.append('wrong configured probe frames')
    pre,*post=PROBES
    timeline=[]
    for line in result.get('route_scene_receipts',[]):
        m=re.match(r'^route: f=(\d+) course (-?\d+) scene (-?\d+) \(file (\d+)\)',line)
        if m:timeline.append(tuple(map(int,m.groups()[:3])))
    want_src=(s['course'],scene_index(s['source']));want_dst=(s['course'],scene_index(s['dest']))
    for frame,want in [(pre,want_src),*((f,want_dst) for f in post)]:
        observed=[r for r in timeline if r[0]<=frame]
        if not observed or observed[-1][1:]!=want:
            errors.append(f'no verified expected scene at probe {frame}')
    if any(r[1:] not in (want_src,want_dst) for r in timeline if pre<=r[0]<=post[-1]):
        errors.append('unexpected course/scene inside crossing')
    starts=[r for r in records(result,'authored_stage_receipts') if r['areas']=='1']
    prior=[r for r in starts if int(r['f'])<=pre]
    if not prior or prior[-1]['area']!=s['source']:
        errors.append('source scenery epoch not verified')
        start=pre
    else:start=int(prior[-1]['f'])-1
    if any(pre<int(r['f'])<=post[-1] for r in starts):
        errors.append('scenery epoch reset during handoff')
    loads=[r for tag,r in (receipt(l) for l in result.get('tree_texture_receipts',[])) if tag=='DVR_TREE_COMMON']
    before=[r for r in loads if int(r['f'])<=pre]
    if not before or not before[-1]['path'].endswith('fld_o_Common.bch' if s['course']==0 else 'fld_u_Common.bch'):
        errors.append('course common not established before crossing')
    if any(pre<int(r['f'])<=post[-1] for r in loads):
        errors.append('course common reloaded during handoff')
    events=[r for r in records(result,'tree_instance_receipts') if r['model']==model and start<=int(r['f'])<=post[-1]]
    draws=[r for r in records(result,'tree_draw_receipts') if r['model']==model and int(r['f']) in PROBES]
    td=defaultdict(list)
    for tag,r in (receipt(l) for l in result.get('tree_texture_receipts',[])):
        if tag=='DVR_TREE_TEX_DRAW' and r['model']==model:
            td[int(r['f']),number(r,'instance')].append(r)
    details=[]
    for direction,area,positions in [('outgoing',s['source'],s['outgoing']),('incoming',s['dest'],s['incoming'])]:
        for pos in positions:
            hist=[r for r in events if r['area']==area and close(pos,r['pos'].split(','))]
            copies={number(r,'copy') for r in hist if r['event']=='copy' and int(r['f'])<=pre and number(r,'copy')}
            all_copies={number(r,'copy') for r in hist if r['event']=='copy' and number(r,'copy')}
            if direction=='incoming':
                # The already-authorable Light tree must be an actual remote,
                # never-observed original copy before the crossing.
                unvisited=[r for r in hist if r['event']=='copy' and int(r['f'])<=pre and number(r,'copy') and r['authored']=='1' and r['observed']=='0' and not number(r,'source')]
                if not unvisited or any(r['event']=='observe' and int(r['f'])<=pre for r in hist):copies.clear()
            good=len(copies)==1 and copies==all_copies
            native=set();resident=set();signatures={}
            for frame in PROBES:
                sample=[r for r in draws if int(r['f'])==frame and close(pos,r['pos'].split(','))]
                ids={number(r,'instance') for r in sample}
                pairs={(int(r['mesh']),int(r['material'])) for r in sample}
                observed={number(r,'source') for r in hist if r['event']=='observe' and int(r['f'])<=frame and number(r,'source')}
                want_native=(frame==pre)==(direction=='outgoing')
                if len(ids)!=1 or pairs!=PAIRS or not (ids<=observed if want_native else ids==copies):
                    good=False;continue
                instance=next(iter(ids))
                (native if want_native else resident).add(instance)
                # Compare exact producer identity and effective address/size/
                # format in repeated samples of each role. Native and detached
                # model resources need not share their material-object address.
                slots={}
                for r in td[frame,instance]:
                    k=(int(r['material']),int(r['unit']))
                    p=texture_payload(r,'unit_' if number(r,'unit_blob') else '')
                    sig=(number(r,'res'),number(r,'mat'),number(r,'tex'),p)
                    if k in slots and slots[k]!=sig:good=False
                    slots[k]=sig
                if set(slots)!={(0,0),(1,0),(1,1)} or any(x[-1] is None for x in slots.values()):good=False
                role='native' if want_native else 'resident'
                if role in signatures and signatures[role]!=slots:good=False
                signatures[role]=slots
            good=good and len(native)==len(resident)==1 and native.isdisjoint(resident)
            # Successful native/resident binds for the same original texture
            # must resolve to the same supplying common texture object and
            # effective pixel address, even though their materials differ.
            if good:
                for k in signatures['native']:
                    if signatures['native'][k][2:]!=signatures['resident'][k][2:]:good=False
            details.append(dict(direction=direction,area=area,pos=pos,passed=good,
                                native=[hex(v) for v in sorted(native)],resident=[hex(v) for v in sorted(resident)]))
    if not all(r['passed'] for r in details):
        errors.append('one or more exact handoff placements lack full three-probe identity/texture evidence')
    return dict(passed=not errors,errors=errors,texture_audit=tex,handoffs=details,
                visual_review_pending=True,continuous_liveness_unproven=True)


def authored_dark_audit(result, guest, plan):
    from dvr_tree_acceptance import placement_audit
    place=placement_audit(result,plan['placements'],plan['registered'],guest,point=plan['source_point'])
    tex=texture_audit(result,guest)
    errors=place['errors']+tex['errors']
    if result.get('key')!=plan['expected_evidence_key'] or result.get('draw_probe_frames')!=','.join(map(str,PROBES)):
        errors.append('wrong authored case or probes')
    if place.get('verified')!=16 or place.get('unvisited_copies')!=12:
        errors.append('not all 16 original Dark placements / 12 unvisited copies verified')
    if set(tex['verified_roles'].get('TreeDark',[]))!={'native','resident'}:
        errors.append('missing actual Dark native or resident texture producer')
    return dict(passed=not errors,errors=errors,placement_audit=place,texture_audit=tex,
                visual_review_pending=True,continuous_liveness_unproven=True)


def run_case(name,guest,rom):
    # No alternate guard or package path. Reuse the already accepted runner
    # controls; a hash mismatch or missing probe fails before any game launch.
    # In particular, Main's benchmark switches are read at module import.
    for k in list(os.environ):
        if k.startswith(('ALBW_','DVR_SWEEP_')):os.environ.pop(k)
    import dvr_tree_sweep as t
    sweep=t.sweep;spec=CASES[name]
    print('Tree guard:',json.dumps(t.require_private_isolation()),flush=True)
    plan=original_plan(name,rom)
    if name=='apple-branches':
        return run_apple_pair(t,guest,rom,plan)
    key=plan['expected_evidence_key']
    with (t.WORK/'tree-sweep.lock').open('a+b') as lock:
        lock.seek(0);t.msvcrt.locking(lock.fileno(),t.msvcrt.LK_NBLCK,1)
        if (t.WORK/'evidence'/key).exists():raise RuntimeError('case evidence already exists; do not overwrite')
        if sum(p.stat().st_size for p in (t.WORK/'evidence').rglob('*') if p.is_file())>t.CAP:
            raise RuntimeError('Tree evidence budget reached')
        accepted=json.loads((t.WORK/'latest-placement-acceptance.json').read_text())
        if len(accepted)!=2 or any(not r['placement_audit']['passed'] for r in accepted):raise RuntimeError('placement baseline not accepted')
        frozen=accepted[0]['save_fixture']
        if any(r['save_fixture']!=frozen for r in accepted) or t.fixture_hashes(sweep.PROFILE)!=frozen:
            raise RuntimeError('frozen fixture differs from accepted placement baseline')
        build=t.verify_package('staged','scenery',False,guest,True)
        sweep.WORK=t.WORK
        sweep.BOOT,sweep.CAMERA_START,sweep.CAPTURE,sweep.END=BOOT,CAMERA_START,CAPTURE,END
        os.environ.update(DVR_SWEEP_ALBW_DVR_TREE_BIND_TRACE='1',
                          DVR_SWEEP_TRANSITION_ROUTE=route(spec),
                          DVR_SWEEP_TRANSITION_FRAMES=','.join(map(str,PROBES)))
        dest,=[s for s in sweep.catalog(rom)['scenes'] if s['scene']==spec['dest'] and s['debug_warpable']]
        with tempfile.TemporaryDirectory(prefix='fixture-',dir=t.WORK) as tmp:
            fixture=sweep.fixture(Path(tmp),sweep.PROFILE)
            if t.fixture_hashes(fixture)!=frozen or t.fixture_hashes(sweep.PROFILE)!=frozen:
                raise RuntimeError('fixture changed during snapshot')
            r=sweep.run_case(dest,spec['source_point'],'neighbours','authored',rom,build,frozen,fixture,None)
            if t.fixture_hashes(fixture)!=frozen:raise RuntimeError('frozen fixture changed')
        audit=authored_dark_audit(r,guest,plan) if name=='dark-authored' else crossing_audit(r,guest,name)
        report=dict(plan=plan,build=build,save_fixture=frozen,audit=audit,capture_quality=t.capture_quality(r))
        sweep.atomic_json(t.WORK/'evidence'/key/'texture-acceptance.json',report)
        print(json.dumps(report,indent=2),flush=True)
        return 0 if audit['passed'] else 1


def run_apple_pair(t,guest,rom,plan):
    """Explicit bounded tree experiment; reuse the same private runner/lock."""
    from dvr_apple_flag_audit import FIXTURE,SOURCE,proof,verified_fixtures,pair_audit
    sweep=t.sweep;spec=CASES['apple-branches'];hashes=plan['fixture_hashes']
    p=proof((t.ROOT/'albw-native/build/rom/eu_code.bin').read_bytes())
    roots={state:t.WORK/f'apple-flag902-{guest[:12]}-{str(state).lower()}' for state in (False,True)}
    with (t.WORK/'tree-sweep.lock').open('a+b') as lock:
        lock.seek(0);t.msvcrt.locking(lock.fileno(),t.msvcrt.LK_NBLCK,1)
        if any(root.exists() or root.is_symlink() for root in roots.values()):
            raise RuntimeError('Apple evidence already exists; preserve prior results')
        if verified_fixtures(p)!=hashes:
            raise RuntimeError('Apple fixture changed')
        accepted=json.loads((t.WORK/'latest-placement-acceptance.json').read_text())
        if len(accepted)!=2 or any(not r['placement_audit']['passed'] or r['save_fixture']!=hashes[False] for r in accepted):
            raise RuntimeError('Frozen false fixture does not match accepted placement baseline')
        manifest_path=t.SOURCE/'build-provenance.json';raw=manifest_path.read_bytes();manifest=json.loads(raw)
        if manifest.get('state')!='compiled' or manifest.get('package',{}).get('albw')!=guest:
            raise RuntimeError('Expected compiled sealed guest')
        build=t.verify_package('staged','scenery',False,guest,True)
        if manifest_path.read_bytes()!=raw or any(manifest['package'].get(k)!=v for k,v in build.items()):
            raise RuntimeError('Seal changed before snapshot')
        sweep.BOOT,sweep.CAMERA_START,sweep.CAPTURE,sweep.END=BOOT,CAMERA_START,CAPTURE,END
        os.environ.update(DVR_SWEEP_ALBW_DVR_TREE_BIND_TRACE='1',
                          DVR_SWEEP_TRANSITION_ROUTE=route(spec),
                          DVR_SWEEP_TRANSITION_FRAMES=','.join(map(str,PROBES)))
        scene,=[s for s in sweep.catalog(rom)['scenes'] if s['scene']==spec['dest'] and s['debug_warpable']]
        results={}
        for state,source in ((False,SOURCE),(True,FIXTURE)):
            evidence_roots=[t.WORK/'evidence',*t.WORK.glob('apple-flag902-*/evidence')]
            if sum(f.stat().st_size for root in evidence_roots for f in root.rglob('*') if f.is_file())>t.CAP:
                raise RuntimeError('Tree evidence budget reached')
            if verified_fixtures(p)!=hashes:raise RuntimeError('Apple fixtures changed before case')
            work=roots[state];work.mkdir();sweep.WORK=work
            with tempfile.TemporaryDirectory(prefix='fixture-',dir=work) as tmp:
                fixture=sweep.fixture(Path(tmp),source)
                if t.fixture_hashes(fixture)!=hashes[state]:raise RuntimeError('Apple snapshot differs')
                results[state]=sweep.run_case(scene,0,'neighbours','authored',rom,build,hashes[state],fixture,None)
                if t.fixture_hashes(fixture)!=hashes[state] or verified_fixtures(p)!=hashes:
                    raise RuntimeError('Apple source or snapshot changed')
            print(json.dumps(dict(branch=state,status=results[state]['status'],evidence=str(work)),sort_keys=True),flush=True)
            if results[state]['status']!='smoke_pass':
                return 1
        report=dict(plan=plan,receipt=manifest.get('receipt'),build=build,
                    audit=pair_audit(results[False],results[True],guest,hashes,PROBES),
                    capture_quality={str(s):t.capture_quality(r) for s,r in results.items()},
                    evidence_roots={str(s):str(root) for s,root in roots.items()})
        sweep.atomic_json(roots[True]/'branch-acceptance.json',report)
        print(json.dumps(report,indent=2),flush=True)
        return 0 if report['audit']['passed'] else 1


def self_test(name):
    """Synthetic controls only; never substitute for real runtime receipts."""
    if name=='dark-authored':return self_test_authored_dark()
    if name=='apple-branches':
        from dvr_apple_flag_audit import self_test as apple_self_test
        print(json.dumps(apple_self_test(),indent=2));return 0
    spec=CASES[name];model=spec['model'];guest='a'*64
    src,dst=spec['source'],spec['dest'];course=spec['course']
    expected=[course,scene_index(dst)]
    common='fld_o_Common.bch' if course==0 else 'fld_u_Common.bch'
    r=dict(key=case_key(spec),view='authored',build={'albw':guest},
           status='smoke_pass',exit=0,failures=[],stereo=[3840,3840,0],
           scene_confirmed=True,actual=expected,expected=expected,save_fixture={'save':'fixture'},
           images={f'dvr-native-{eye}.pam':{'sha256':'synthetic'} for eye in ('left','right')},
           render_options={'ALBW_DVR_TREE_BIND_TRACE':'1'},draw_probe_frames=','.join(map(str,PROBES)),
           route_scene_receipts=[f'route: f=3601 course {course} scene {scene_index(src)} (file {scene_index(src)+1})',
                                 f'route: f=3801 course {course} scene {scene_index(dst)} (file {scene_index(dst)+1})'],
           authored_stage_receipts=[f'DVR_AUTHORED_STAGE: f=3351 area={src} areas=1'],
           tree_texture_receipts=[f'DVR_TREE_COMMON: f=3340 path=Course/{common} file=0x10 hdr=0x20'],
           tree_instance_receipts=[],tree_draw_receipts=[])
    for i,(mat,unit,wanted) in enumerate(((0,0,'shadow'),(1,0,model),(1,1,model+'_nrm')),1):
        size,fmt=ORIGINAL_TEXTURE_LAYOUT[wanted]
        for res in (0x500,0x600):
            r['tree_texture_receipts'].append(f'DVR_TREE_TEX_BIND: f=3350 model={model} res={res} material={mat} unit={unit} wanted={wanted} actual={wanted} tex={i} file=0x10 hdr=0x20 blob=0x30 payload=1 ops=1 addr={i*4096} size={size} fmt={fmt}')
    serial=0
    for direction,area,positions in [('outgoing',src,spec['outgoing']),('incoming',dst,spec['incoming'])]:
        for pos in positions:
            serial+=1;native=0x1000+serial;resident=0x2000+serial
            p=','.join(map(str,pos));out=direction=='outgoing'
            r['tree_instance_receipts'].extend([
                f'DVR_SCENERY_TREE_INSTANCE: f={3350 if out else 3661} event=observe area={area} model={model} source={native} copy={resident if not out else 0} authored={int(not out)} observed=1 pos={p}',
                f'DVR_SCENERY_TREE_INSTANCE: f=3352 event=copy area={area} model={model} source={native if out else 0} copy={resident} authored={int(not out)} observed={int(out)} pos={p}'])
            for f in PROBES:
                is_native=(f==PROBES[0])==out
                instance=native if is_native else resident;res=0x500 if is_native else 0x600
                for mesh,mat in PAIRS:
                    r['tree_draw_receipts'].append(f'DVR_SWEEP_DRAW: f={f} model={model} mesh={mesh} material={mat} instance={instance} pos={p}')
                    for i,unit,wanted in ([(1,0,'shadow')] if mat==0 else [(2,0,model),(3,1,model+'_nrm')]):
                        size,fmt=ORIGINAL_TEXTURE_LAYOUT[wanted]
                        r['tree_texture_receipts'].append(f'DVR_TREE_TEX_DRAW: f={f} model={model} res={res} mesh={mesh} material={mat} instance={instance} unit={unit} wanted={wanted} tex={i} mat=0x700 canonical=0x700 state=0x800 blob=0x900 payload=1 ops=1 addr=0xdead size={size} fmt={fmt} unit_blob=0xA00 unit_payload=2 unit_ops=1 unit_addr={i*4096} unit_size={size} unit_fmt={fmt}')
    ok=crossing_audit(r,guest,name)
    assert ok['passed'],ok
    tests=[]
    b=copy.deepcopy(r);b['authored_stage_receipts'].append(f'DVR_AUTHORED_STAGE: f=3700 area={dst} areas=1');tests.append(('reset',b))
    b=copy.deepcopy(r);b['tree_texture_receipts'].append(f'DVR_TREE_COMMON: f=3700 path=Course/{common} file=0x10 hdr=0x20');tests.append(('common reload',b))
    b=copy.deepcopy(r);b['route_scene_receipts'].pop();tests.append(('missing destination',b))
    b=copy.deepcopy(r);b['tree_draw_receipts'].pop();tests.append(('missing mesh',b))
    b=copy.deepcopy(r);b['tree_texture_receipts'][-1]=b['tree_texture_receipts'][-1].replace('unit_ops=1','unit_ops=-1');tests.append(('unresolved effective payload',b))
    b=copy.deepcopy(r);b['tree_instance_receipts'].append(b['tree_instance_receipts'][1].replace('f=3352','f=3700').replace('copy=8193','copy=9999'));tests.append(('recreated copy after crossing',b))
    if spec['incoming']:
        b=copy.deepcopy(r);b['tree_instance_receipts'][-1]=b['tree_instance_receipts'][-1].replace('observed=0','observed=1');tests.append(('not unvisited',b))
    for label,b in tests:
        out=crossing_audit(b,guest,name)
        assert not out['passed'],(label,out)
    print(json.dumps(dict(case=name,synthetic_positive=len(ok['handoffs']),rejected=[label for label,_ in tests],game_launched=False)))
    return 0


def self_test_authored_dark():
    guest='a'*64;model='TreeDark';scene='FieldDark18';spec=CASES['dark-authored']
    other='FieldDark29';key=case_key(spec)
    # Four current and twelve remote placements; exercise the complete
    # identity/provenance gate without accessing the ROM or launching a game.
    placements=[dict(area=scene if i<4 else other,model=model,unq=i,pos=[i,0,0]) for i in range(16)]
    plan=dict(placements=placements,registered=[scene,other],source_point=4,expected_evidence_key=key)
    r=dict(key=key,scene=scene,point=4,view='authored',build={'albw':guest},status='smoke_pass',exit=0,failures=[],
           stereo=[3840,3840,0],scene_confirmed=True,actual=[1,17],expected=[1,17],save_fixture={'save':'fixture'},
           images={f'dvr-native-{eye}.pam':{'sha256':'synthetic'} for eye in ('left','right')},
           render_options={'ALBW_DVR_TREE_BIND_TRACE':'1'},draw_probe_frames=','.join(map(str,PROBES)),
           route_scene_receipts=['route: f=3601 course 1 scene 17 (file 18)'],
           authored_stage_receipts=[f'DVR_AUTHORED_STAGE: f=3351 area={scene} areas=1',f'DVR_AUTHORED_STAGE: f=3352 area={other} areas=2'],
           tree_texture_receipts=['DVR_TREE_COMMON: f=3340 path=Course/fld_u_Common.bch file=0x10 hdr=0x20'],
           tree_instance_receipts=[],tree_draw_receipts=[])
    for i,(mat,unit,wanted) in enumerate(((0,0,'shadow'),(1,0,model),(1,1,model+'_nrm')),1):
        size,fmt=ORIGINAL_TEXTURE_LAYOUT[wanted]
        for res in (0x500,0x600):
            r['tree_texture_receipts'].append(f'DVR_TREE_TEX_BIND: f=3350 model={model} res={res} material={mat} unit={unit} wanted={wanted} actual={wanted} tex={i} file=0x10 hdr=0x20 blob=0x30 payload=1 ops=1 addr={i*4096} size={size} fmt={fmt}')
    for i,p in enumerate(placements):
        native=0x1000+i;resident=0x2000+i;local=i<4;pos=f'{i},0,0';area=p['area']
        if local:r['tree_instance_receipts'].append(f'DVR_SCENERY_TREE_INSTANCE: f=3350 event=observe area={area} model={model} source={native} copy=0 authored=0 observed=1 pos={pos}')
        r['tree_instance_receipts'].append(f'DVR_SCENERY_TREE_INSTANCE: f=3353 event=copy area={area} model={model} source={native if local else 0} copy={resident} authored=1 observed={int(local)} pos={pos}')
        for f in PROBES:
            instance=native if local else resident;res=0x500 if local else 0x600
            for mesh,mat in PAIRS:
                r['tree_draw_receipts'].append(f'DVR_SWEEP_DRAW: f={f} model={model} mesh={mesh} material={mat} instance={instance} pos={pos}')
                for t,unit,wanted in ([(1,0,'shadow')] if mat==0 else [(2,0,model),(3,1,model+'_nrm')]):
                    size,fmt=ORIGINAL_TEXTURE_LAYOUT[wanted]
                    r['tree_texture_receipts'].append(f'DVR_TREE_TEX_DRAW: f={f} model={model} res={res} mesh={mesh} material={mat} instance={instance} unit={unit} wanted={wanted} tex={t} mat=0x700 canonical=0x700 state=0x800 blob=0x900 payload=1 ops=1 addr=0xdead size={size} fmt={fmt} unit_blob=0xA00 unit_payload=2 unit_ops=1 unit_addr={t*4096} unit_size={size} unit_fmt={fmt}')
    positive=authored_dark_audit(r,guest,plan)
    assert positive['passed'],positive
    tests=[]
    b=copy.deepcopy(r);b['tree_instance_receipts'].pop();tests.append(('missing remote copy',b))
    b=copy.deepcopy(r);b['tree_instance_receipts'][-1]=b['tree_instance_receipts'][-1].replace('observed=0','observed=1');tests.append(('visited remote',b))
    b=copy.deepcopy(r);b['tree_texture_receipts'][-1]=b['tree_texture_receipts'][-1].replace('unit_ops=1','unit_ops=-1');tests.append(('invalid texture payload',b))
    b=copy.deepcopy(r);b['tree_draw_receipts'][-1]=b['tree_draw_receipts'][-1].replace('instance=8207','instance=8196');tests.append(('wrong producer',b))
    for label,b in tests:
        rejected=authored_dark_audit(b,guest,plan)
        assert not rejected['passed'],(label,rejected)
    print(json.dumps(dict(case='dark-authored',synthetic_positive=16,rejected=[label for label,_ in tests],game_launched=False)))
    return 0


def main():
    from dvr_tree_authored_audit import ROM
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('mode',choices=('plan','check','run','self-test'))
    ap.add_argument('case',choices=tuple(CASES))
    ap.add_argument('--guest-sha256');ap.add_argument('--result',type=Path)
    ap.add_argument('--control-result',type=Path)
    ap.add_argument('--rom',type=Path,default=ROM)
    a=ap.parse_args()
    if a.mode=='plan':print(json.dumps(original_plan(a.case,a.rom),indent=2));return 0
    if a.mode=='self-test':return self_test(a.case)
    if not re.fullmatch('[0-9a-f]{64}',a.guest_sha256 or ''):ap.error('exact authorized sealed guest hash required')
    if a.mode=='run':return run_case(a.case,a.guest_sha256,a.rom)
    if a.result is None:ap.error('check requires --result')
    r=json.loads(a.result.read_text())
    if a.case=='apple-branches':
        if a.control_result is None:ap.error('apple check requires --control-result and --result (true)')
        from dvr_apple_flag_audit import pair_audit
        report=pair_audit(json.loads(a.control_result.read_text()),r,a.guest_sha256,original_plan(a.case,a.rom)['fixture_hashes'],PROBES)
        print(json.dumps(report,indent=2));return 0 if report['passed'] else 1
    report=authored_dark_audit(r,a.guest_sha256,original_plan(a.case,a.rom)) if a.case=='dark-authored' else crossing_audit(r,a.guest_sha256,a.case)
    print(json.dumps(report,indent=2));return 0 if report['passed'] else 1


if __name__=='__main__':raise SystemExit(main())
