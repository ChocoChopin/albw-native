#!/usr/bin/env python3
"""Extend the existing scene catalog with original-record and evidence coverage.

Read original ROM data and retained sweep receipts; never launch, compile, copy
the owner profile or modify an existing test result. Name-only draw/actor
observations are deliberately distinct from exact placement or material proof.
"""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import re

from dvr_scene_sweep import ROOT, REPO, ROM, catalog, atomic_json
from event_catalog import byaml, romfs_files
from dvr_tree_boundary_audit import load_tiles
from dvr_tree_resource_audit import sarc
from dvr_tree_profile_audit import original_profiles, dark_assets, apple_asset
from dvr_actor_native_audit import original_code, original_props
from dvr_bch_exception_audit import audit as legacy_bch_audit
from dvr_stage_factory_audit import factory_map, annotate_system
from dvr_map_actor_audit import annotate as annotate_map_actors
from dvr_room_slot_audit import annotate as annotate_room_slots
from dvr_special_route_audit import annotate as annotate_special_routes
from dvr_entry_slot_audit import annotate as annotate_entry_slots
from dvr_event_resource_audit import audit as audit_event_resources
from dvr_challenge_flow_audit import audit as audit_challenge_flow
from dvr_tree_acceptance import exact_positions, placement_audit, records, close
from dvr_tree_texture_cases import CASES, case_key, crossing_audit, authored_dark_audit


EVIDENCE = ('native-scene-sweep', 'native-tree-sweep',
            'native-dev-builds/acceptance-smoke', 'native-fog-regression/scene-evidence')
BASELINE = '359beab5b31a958d9c85e9ec463f85f81b924480ed947e7ec05b0708db2cb347'
CROSSING = 'a40e8a9ad16ef85cd14a0db2ad9c8dfddca3483ebb34ab77452a1ed877a20802'


def sha(data):
    return hashlib.sha256(data).hexdigest()


def read_receipt(path, root):
    raw=path.read_bytes()
    return json.loads(raw),dict(path=path.relative_to(root).as_posix(),sha256=sha(raw))


def stage_inventory(rom, files, tiles):
    inv=catalog(rom)
    stages={}; records_by_unq=defaultdict(list); families=defaultdict(list)
    courses={}
    for path in sorted(p for p in files if p.endswith('_course.byaml')):
        raw=files[path](); name=Path(path).name.removesuffix('_course.byaml')
        data=byaml(raw)
        courses[name]=dict(path=path,sha256=sha(raw),original=data,sections={k:len(v) if isinstance(v,(dict,list)) else None for k,v in data.items()},
                           audit='inventory_only',visual='unresolved')
    for info in inv['scenes']:
        name=info['scene']; raw=files[info['stage']](); data=byaml(raw)
        stage=dict(**info,stage_sha256=sha(raw),resident_tile=tiles.get(name),
                   source_audit='inventory_only',runtime_cases=[],visual='unresolved',records={},rails=[])
        for section in ('Objs','System'):
            out=stage['records'][section]=[]
            for i,record in enumerate(data[section] or []):
                key=f'{name}/{section}/{i}'
                row=dict(key=key,original=record,source_audit='inventory_only',runtime=[],visual='unresolved')
                records_by_unq[name,section,record['UNQ']].append(row)
                families[(section,record['TYP'],record['ID'])].append(key)
                out.append(row)
        for i,rail in enumerate(data['Rails'] or []):
            stage['rails'].append(dict(key=f'{name}/Rails/{i}',original=rail,source_audit='inventory_only',runtime=[],visual='unresolved'))
        stages[name]=stage
    if set(stages)!={Path(p).name.removesuffix('_stage.byaml') for p in files if p.endswith('_stage.byaml')}:
        raise ValueError('Existing catalog did not cover every stage asset')
    return inv,stages,courses,records_by_unq,families


def exact_record(index, area, section, unq):
    matches=index[area,section,unq]
    if len(matches)!=1:
        raise ValueError(f'Nonunique original record: {area}/{section}/{unq}')
    return matches[0]


def annotate_sources(rom, code, tiles, stages, index):
    mapping,condition=original_profiles(code.read_bytes())
    factory,factory_evidence=factory_map(code.read_bytes())
    negative=Counter()
    for stage in stages.values():
        for row in stage['records']['Objs']:
            obj=row['original']; m=factory.get(obj['ID'])
            if obj['ID']<0:
                negative[obj['TYP'],obj['ID']]+=1
                row.update(source_audit='native_negative_id_skipped',
                           source_evidence='original EU 0027b038-0027b044 -> 0027b078',
                           factory_exclusion='signed ID < 0 skips this original Objs loader iteration')
            elif m is not None:
                row.update(source_audit='native_factory_candidate_resolved',factory_candidate=m,
                           source_evidence='dvr_stage_factory_audit.factory_map')
            else:
                row['factory_unresolved']='missing native factory assignment'
    if negative!=Counter({(8,-1):11,(8,-2):14}):
        raise ValueError(f'Unexpected original negative Objs ID inventory {negative}')
    factory_evidence['negative_id_records']={f'{typ}/{ident}':n for (typ,ident),n in sorted(negative.items())}
    prop_mapping,_=original_code(code)
    verified_props=original_props(rom,prop_mapping)
    # Resolve only the specifically audited type-9 families in registered
    # overworld areas, not every occurrence of the same numeric ID elsewhere.
    for area in tiles:
        for section,rows in stages[area]['records'].items():
            for row in rows:
                o=row['original']; m=mapping.get(o['ID'])
                if o['TYP']==9 and m:
                    row.update(source_audit='native_profile_resolved',profile=m['profile'],profile_name=m['name'],
                               source_evidence='dvr_tree_profile_audit.original_profiles')
                    if o['ID']==256:
                        row['unresolved']='native story902/fruit/mesh state; not eligible for authored preseed'
    placements,_=exact_positions(rom)
    dark,_=dark_assets(rom)
    apple=apple_asset(rom)
    for p in placements+dark:
        row=exact_record(index,p['area'],'System',p['unq'])
        row.update(source_audit='exact_unconditional_placement_verified',model=p['model'],world=p['pos'],
                   source_evidence='dvr_tree_acceptance.exact_positions' if p in placements else 'dvr_tree_profile_audit.dark_assets')
    # Original Light regular trees are resolved independently of observed
    # runtime geometry. Verify each original pose/flag before using it as a
    # crossing match, but do not claim all 37 have exact texture evidence.
    light=[]
    for area,t in tiles.items():
        if t['course']!=0:continue
        for row in stages[area]['records']['System']:
            o=row['original']
            if (o['TYP'],o['ID'])!=(9,110):continue
            if o['FLG']!=[0,0,0,0] or o['SRT'][:6]!=[1,1,1,0,0,0]:
                raise ValueError('Conditional or unsupported regular Light placement')
            x,y,z=o['SRT'][6:]
            row.update(source_audit='exact_unconditional_placement_verified',model='TreeLight',world=[x+t['x'],y,z+t['z']],
                       source_evidence='original stage pose/flag and verified native profile; resource audit separate')
            light.append(dict(area=area,unq=o['UNQ'],model='TreeLight',pos=row['world']))
    if len(light)!=37:raise ValueError('Unexpected regular Light placement count')
    for p in apple['placements']:
        row=exact_record(index,'FieldLight26',p['section'],p['unique_id'])
        row.update(source_audit='original_resource_and_condition_verified',model='TreeApple',
                   asset_sha256=apple['sha256'],source_evidence='dvr_tree_profile_audit.apple_asset',
                   unresolved='actual native story902 state and separate fruit actors; no authored preseed')
    for p in verified_props:
        row=exact_record(index,p['area'],'Objs',p['unq'])
        row.update(source_audit='original_resource_verified_state_unresolved',profile=p['profile'],profile_name=p['name'],
                   model=p['model'],world=p['world'],asset_sha256=p['asset_sha256'],
                   source_evidence='dvr_actor_native_audit.original_props',unresolved=p['reason'])
    factory_evidence['system']=annotate_system(code.read_bytes(),stages)
    return placements, dark, light, condition, factory_evidence


def evidence_inventory(root, stages):
    cases={}; actor_names=defaultdict(set); model_names=defaultdict(set); errors=[]
    for folder in EVIDENCE:
        for path in sorted((root/folder/'evidence').glob('*/result.json')):
            try:r,ref=read_receipt(path,root)
            except (OSError,ValueError) as e:
                errors.append(dict(path=str(path),reason=str(e)));continue
            key=ref['path'];scene=r.get('scene');guest=r.get('build',{}).get('albw')
            # Preserve actual receipt status. No implicit upgrade from
            # a success string when the basic target/stereo gates fail.
            stereo=r.get('stereo') or []
            ok=(r.get('status')=='smoke_pass' and r.get('exit')==0 and not r.get('failures')
                and r.get('scene_confirmed') and r.get('actual')==r.get('expected')
                and len(stereo)==3 and stereo[1]>0 and stereo[0]==stereo[1] and stereo[2]==0
                and isinstance(guest,str) and re.fullmatch('[0-9a-f]{64}',guest)
                and bool(r.get('save_fixture')))
            cases[key]=dict(**ref,case_key=r.get('key'),scene=scene,point=r.get('point'),mode=r.get('mode'),view=r.get('view'),
                            guest_sha256=guest,fixture_sha256=sha(json.dumps(r.get('save_fixture'),sort_keys=True).encode()),
                            recorded_status=r.get('status'),smoke_verified=bool(ok),failures=r.get('failures'),
                            visual_review=r.get('visual_review'),images=r.get('images'),
                            actor_roster=r.get('actors',[]),draw_models_by_frame=r.get('draw_models_by_frame',{}))
            if scene in stages:stages[scene]['runtime_cases'].append(key)
            if not ok:continue
            for a in r.get('actors',[]):actor_names[a['name']].add(key)
            for names in r.get('draw_models_by_frame',{}).values():
                for n,c in names.items():
                    if c>0:model_names[n].add(key)
    return cases,actor_names,model_names,errors


def annotate_exact_runtime(root,index,placements,dark,light,cases):
    folder=root/'native-tree-sweep/evidence'
    accepted=[]; rejected=[]
    for scene in ('FieldLight11','FieldDark18'):
        path=folder/f'{scene}-p0-neighbours-authored'
        if not (path/'acceptance.json').is_file():continue
        r,ref=read_receipt(path/'result.json',root);a,ar=read_receipt(path/'acceptance.json',root)
        audit=placement_audit(r,placements,{a:None for a in load_tiles(REPO/'native/runtime/field_areas.h')},BASELINE)
        if not audit['passed'] or not a['placement_audit']['passed'] or a['build']!=r['build'] or a['save_fixture']!=r['save_fixture'] or not cases[ref['path']]['smoke_verified']:
            rejected.append(dict(receipt=ar,reason='historical exact placement replay failed',errors=audit['errors']));continue
        for p in placements:
            if not p['area'].startswith('FieldDark' if scene.startswith('FieldDark') else 'FieldLight'):continue
            frames=sorted({int(d['f']) for d in records(r,'tree_draw_receipts') if d['model']==p['model'] and close(p['pos'],d['pos'].split(','))})
            exact_record(index,p['area'],'System',p['unq'])['runtime'].append(dict(kind='exact_copy_identity_verified',guest_sha256=BASELINE,receipt=ar,result=ref,draw_sample_frames=frames))
        accepted.append(ar)
    for name in ('light','dark','dark-authored'):
        path=folder/case_key(CASES[name]); ap=path/'texture-acceptance.json'
        if not ap.is_file():continue
        a,ar=read_receipt(ap,root);r,ref=read_receipt(path/'result.json',root)
        guest=CROSSING if name!='dark-authored' else a.get('build',{}).get('albw')
        if name=='dark-authored':
            # Reconstruct exact original coverage rather than trusting
            # mutable stored placement coordinates.
            plan=dict(placements=dark,registered=list(load_tiles(REPO/'native/runtime/field_areas.h')),
                      source_point=4,expected_evidence_key=case_key(CASES[name]))
            audit=authored_dark_audit(r,guest,plan)
        else:audit=crossing_audit(r,guest,name)
        if not audit['passed'] or not a['audit']['passed'] or a['build']!=r['build'] or a['save_fixture']!=r['save_fixture'] or not cases[ref['path']]['smoke_verified']:
            rejected.append(dict(receipt=ar,reason='historical exact texture replay failed',errors=audit['errors']));continue
        if name=='dark-authored':
            for p in dark:
                frames=sorted({int(d['f']) for d in records(r,'tree_draw_receipts') if d['model']==p['model'] and close(p['pos'],d['pos'].split(','))})
                exact_record(index,p['area'],'System',p['unq'])['runtime'].append(dict(kind='exact_copy_identity_verified',guest_sha256=guest,receipt=ar,result=ref,draw_sample_frames=frames,texture_roles_case_verified=True))
        else:
            for handoff in audit['handoffs']:
                p,=[p for p in (light if name=='light' else dark) if p['area']==handoff['area'] and close(p['pos'],handoff['pos'])]
                exact_record(index,p['area'],'System',p['unq'])['runtime'].append(dict(kind='exact_three_probe_native_resident_texture_handoff',guest_sha256=guest,receipt=ar,result=ref,direction=handoff['direction']))
        accepted.append(ar)
    return accepted,rejected


def profiles_inventory(files, actor_names):
    _,entries=sarc(files['Archive/ActorProfile.szs']())
    members=[dict(hash=f'{h:08x}',name=n,sha256=sha(raw),original=byaml(raw),source_audit='inventory_only',visual='unresolved') for h,n,raw in entries]
    names_source=(REPO/'native/game/func_005D0FF8.c').read_text()
    names=re.findall(r'"([^"\n]*)"',re.search(r'names_00729028\[\d+\] = \{(.*?)\};',names_source,re.S)[1])
    registry=[dict(index=i,name=n,source_audit='registry_inventory_only',runtime_name_observations=sorted(actor_names.get(n,[])),visual='unresolved') for i,n in enumerate(names)]
    return dict(archive_members=members,native_registry=registry,observed_names_without_registry=sorted(set(actor_names)-set(names)))


def materials_inventory(root, files, model_names):
    path=root/'native-scene-sweep/material-audit.tsv';raw=path.read_bytes()
    material=[];terrain=[];errors=[];by_path=Counter();failed=Counter()
    mat_fields=('name','shader','mesh_uses','cull','alpha_test','alpha_func','alpha_ref','blend','src','dst','depth_test','depth_func','depth_write','color_mask')
    terrain_fields=('material','triangles','components','outside_triangles','small_cross','small_kept','small_dropped','large_clamped','collapsed','other_or_bad','min_area_ratio','skinned')
    for ln,line in enumerate(raw.decode('utf-8').splitlines(),1):
        if not line or line.startswith('#'):continue
        t=line.split('\t');kind=t[0];archive=t[1]
        if kind=='material' and len(t)==19:
            material.append(dict(line=ln,archive=archive,member_hash=t[2],model=t[3],material_index=t[4],fields=dict(zip(mat_fields,t[5:])),source_audit='material_fields_parsed',runtime_exact='unresolved',visual='unresolved'))
            by_path[archive]+=1
        elif kind=='terrain' and len(t)==17:
            terrain.append(dict(line=ln,archive=archive,member_hash=t[2],model=t[3],mesh=t[4],fields=dict(zip(terrain_fields,t[5:])),source_audit='geometry_fields_parsed',runtime_exact='unresolved',visual='unresolved'))
            by_path[archive]+=1
        elif kind=='error':
            errors.append(dict(line=ln,archive=archive,member_hash=t[2],reason=' '.join(t[3:]),source_audit='parser_blocked'));failed[archive]+=1
        else:raise ValueError(f'Unexpected material audit row at line {ln}: {kind}/{len(t)}')
    legacy=legacy_bch_audit(files)
    by_identity={(r['archive'],r['member_hash']):r for r in legacy}
    for err in errors:
        key=(err['archive'],err['member_hash'])
        if key not in by_identity and (key[0],None) in by_identity:
            # Standalone BCH rows use an empty/zero member placeholder.
            if key[1] not in ('','00000000','-','0'):
                raise ValueError(f'Unexpected standalone BCH member: {key}')
            key=(key[0],None)
        if key in by_identity:
            err['legacy_resource_inventory']=by_identity.pop(key)
    if by_identity:
        raise ValueError(f'Legacy BCH inventory has no corresponding parser receipt: {list(by_identity)}')
    # A draw's bare model name is NOT a unique archive/member/material ID.
    candidates=defaultdict(set)
    for m in material:candidates[m['model']].add((m['archive'],m['member_hash']))
    observations={n:dict(cases=sorted(cs),candidate_source_members=[list(x) for x in sorted(candidates[n])],exact_resource_identity='unresolved') for n,cs in sorted(model_names.items())}
    rom_paths=[dict(path=p,material_geometry_rows=by_path[p],parser_errors=failed[p],
                    source_audit='partial_fields_parsed' if by_path[p] else 'parser_blocked' if failed[p] else 'inventory_only',visual='unresolved') for p in sorted(files)]
    return dict(source=dict(path=path.relative_to(root).as_posix(),sha256=sha(raw)),material_rows=material,terrain_rows=terrain,parser_errors=errors,model_name_observations=observations,rom_paths=rom_paths)


def build_ledger(rom,code,root):
    files=dict(romfs_files(str(rom)));tiles=load_tiles(REPO/'native/runtime/field_areas.h')
    inv,stages,courses,index,families=stage_inventory(rom,files,tiles)
    placements,dark,light,condition,factory_evidence=annotate_sources(rom,code,tiles,stages,index)
    cases,actor_names,model_names,errors=evidence_inventory(root,stages)
    for stage in stages.values():
        refs=stage['runtime_cases']
        stage['runtime_status']='historical_smoke_sampled' if any(cases[k]['smoke_verified'] for k in refs) else 'failed_or_blocked_only' if refs else 'unexercised'
    accepted,rejected=annotate_exact_runtime(root,index,placements,dark,light,cases)
    profiles=profiles_inventory(files,actor_names)
    resources=materials_inventory(root,files,model_names)
    map_actor_evidence=annotate_map_actors(files,code.read_bytes(),stages,resources['material_rows'])
    room_slot_evidence=annotate_room_slots(files,code.read_bytes(),stages)
    special_route_evidence=annotate_special_routes(files,code.read_bytes(),stages,courses)
    entry_slot_evidence=annotate_entry_slots(code.read_bytes(),stages)
    event_resource_evidence=audit_event_resources(files,code.read_bytes())
    challenge_flow_evidence=audit_challenge_flow(files,code.read_bytes())
    rows=[r for s in stages.values() for records_ in s['records'].values() for r in records_]
    statuses=Counter(r['source_audit'] for r in rows)
    runtime=Counter(x['kind'] for r in rows for x in r['runtime'])
    summary=dict(stages=len(stages),debug_rooms=inv['debug_warpable'],debug_entries=inv['entry_points'],courses=len(courses),resident_tiles=len(tiles),
                 stage_records=len(rows),object_records=sum(len(s['records']['Objs']) for s in stages.values()),system_records=sum(len(s['records']['System']) for s in stages.values()),
                 object_factory_candidates=sum('factory_candidate' in r for s in stages.values() for r in s['records']['Objs']),
                 named_map_actor_records=map_actor_evidence['counts']['records'],
                 named_map_actor_unique_stage_members=map_actor_evidence['counts']['unique_same_stage_member'],
                 map_dungeon_exact_slots=room_slot_evidence['counts']['exact_source_slot_and_kcl'],
                 native_scene_slots_with_stage_assets=special_route_evidence['counts']['debug_and_native_table']+special_route_evidence['counts']['native_table_not_in_debug_menu'],
                 native_scene_slots_outside_debug=special_route_evidence['counts']['native_table_not_in_debug_menu'],
                 stage_assets_absent_from_native_table=special_route_evidence['counts']['asset_absent_from_native_table'],
                 native_exit_records=special_route_evidence['counts']['exit_records'],
                 native_source_sample_slots=entry_slot_evidence['counts']['source_slots'],
                 native_source_sample_overwrites=entry_slot_evidence['counts']['overwrites'],
                 native_exit_point_fallbacks=entry_slot_evidence['counts']['exit_first_valid_sample_fallback'],
                 event_source_members=event_resource_evidence['counts'].get('source_member_verified',0),
                 event_entry_references=event_resource_evidence['counts']['verified_entry_references'],
                 event_indexed_entries_without_source_label=event_resource_evidence['counts']['indexed_entries_without_verified_label'],
                 challenge_scene_request_nodes=challenge_flow_evidence['counts']['scene_request_nodes'],
                 rails=sum(len(s['rails']) for s in stages.values()),record_families=len(families),record_source_status=dict(statuses),exact_runtime_samples=dict(runtime),
                 records_with_exact_runtime=len([r for r in rows if r['runtime']]),records_visual_certified=0,
                 profile_members=len(profiles['archive_members']),registry_slots=len(profiles['native_registry']),
                 registry_distinct_names=len({r['name'] for r in profiles['native_registry']}),observed_actor_names=len(actor_names),
                 rom_paths=len(files),material_rows=len(resources['material_rows']),terrain_rows=len(resources['terrain_rows']),material_parser_errors=len(resources['parser_errors']),
                 case_results=len(cases),verified_smoke_cases=sum(r['smoke_verified'] for r in cases.values()),
                 scenes_with_verified_smoke=len({r['scene'] for r in cases.values() if r['smoke_verified']}),
                 exact_acceptance_receipts=len(accepted),rejected_exact_receipts=len(rejected),receipt_read_errors=len(errors))
    row_keys=Counter(r['key'] for r in rows)
    if any(n!=1 for n in row_keys.values()) or row_keys!=Counter(k for keys in families.values() for k in keys):
        raise ValueError('Coverage families do not partition exact stage record identities')
    return dict(schema=1,scope='Original inventory and historical sampled evidence; no inferred visual or current-build certification',
                summary=summary,courses=courses,stages=stages,record_families={f'{s}/{t}/{i}':ids for (s,t,i),ids in sorted(families.items())},
                actor_profiles=profiles,stage_factory_evidence=factory_evidence,map_actor_evidence=map_actor_evidence,room_slot_evidence=room_slot_evidence,special_route_evidence=special_route_evidence,entry_slot_evidence=entry_slot_evidence,event_resource_evidence=event_resource_evidence,challenge_flow_evidence=challenge_flow_evidence,resources=resources,cases=cases,exact_acceptance=accepted,exact_acceptance_rejected=rejected,receipt_errors=errors,apple_native_condition=condition)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--rom',type=Path,default=ROM)
    p.add_argument('--code',type=Path,default=ROOT/'albw-native/build/rom/eu_code.bin')
    p.add_argument('--root',type=Path,default=ROOT)
    p.add_argument('--output',type=Path,help='Default: existing scene sweep directory/coverage-ledger.json')
    a=p.parse_args();out=a.output or a.root/'native-scene-sweep/coverage-ledger.json'
    ledger=build_ledger(a.rom,a.code,a.root)
    atomic_json(out,ledger)
    print(json.dumps(ledger['summary'],indent=2))
    print('Ledger:',out,'sha256',sha(out.read_bytes()))
    return int(bool(ledger['receipt_errors'] or ledger['exact_acceptance_rejected'] or ledger['event_resource_evidence']['errors']))


if __name__=='__main__':raise SystemExit(main())
