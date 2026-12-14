#!/usr/bin/env python3
"""Cross-check completed source sidecars and enumerate remaining runtime work.

This is a read-only coverage/scheduling artifact, not a launcher. Historical
smoke observations, exact placement receipts, source proof, and visual
certification are separate denominators. No runtime permission is implied.
"""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path

from dvr_tree_authored_audit import ROOT
from dvr_wall_area_state_audit import source_box, inside


FILES=('coverage-ledger','map-texture-dependency-audit','course-texture-audit',
       'map-animation-audit','map-multimodel-audit','map-texture-pattern-audit',
       'wall-primitive-audit','interior-wall-audit','challenge-flow-audit',
       'nonmap-condition-audit','painted-soldier-audit','painted-pickup-audit','wall-area-state-audit')


def require(ok,message):
    if not ok:raise ValueError(message)


def nonmap_queue(records,condition,soldier,pickup,hashes):
    """Separate exact source coverage from the unresolved live actor state."""
    for side in (condition,soldier,pickup):
        require(side['ledger_sha256']==hashes['coverage-ledger'],'Nonmap sidecar ledger mismatch')
    for side in (soldier,pickup):
        require(side['condition_sha256']==hashes['nonmap-condition-audit'],'Nonmap sidecar condition mismatch')
    candidates={k:r for k,r in records.items() if '/Objs/' in k and 'map_actor_resource' not in r and r.get('factory_candidate')}
    require(len(candidates)==condition['summary']['records']==9076,'Nonmap candidate denominator mismatch')
    flagged={}
    for r in condition['flagged_rows']:
        k=r['key'];o=candidates[k]['original']
        require(k not in flagged and (r['unq'],r['flags'],r['type'],r['profile'],r['local'])==
                (o['UNQ'],o['FLG'],o['TYP'],candidates[k]['factory_candidate'],o['SRT'][6:]),'Nonmap condition record mismatch')
        require(any(o['FLG']) and r['live_eligibility']=='unresolved','Unexpected condition promotion')
        flagged[k]=r
    require(set(flagged)=={k for k,r in candidates.items() if any(r['original']['FLG'])},'Incomplete nonmap flag coverage')
    owned={};families=defaultdict(lambda:dict(records=0,flagged=0,source_resource_verified=0,scenes=set()))
    pickup_archives={(x['scene'],x['profile']):x for x in pickup['archives']}
    require(len(pickup_archives)==len(pickup['archives'])==71,'Pickup archive binding mismatch')
    for profile,rows in ((298,soldier['rows']),(307,soldier['hyrule']['rows']),
                         (299,[r for r in pickup['rows'] if r['profile']==299]),
                         (300,[r for r in pickup['rows'] if r['profile']==300])):
        keys=set()
        for r in rows:
            k=r['key'];scene=k.split('/')[0];o=candidates[k]['original']
            require(k not in owned and candidates[k]['factory_candidate']['profile']==profile,'Nonmap resource record profile mismatch')
            require((r['unq'],r['srt'],r['flags'],r['args'])==(o['UNQ'],o['SRT'],o['FLG'],o['ARG']),'Nonmap resource original fields mismatch')
            if profile==298:
                binding=soldier['archives'][scene]
                require(r['source_resource']==binding and binding['sha256'] in soldier['payloads'],'Soldier source binding mismatch')
            elif profile==307:
                binding=soldier['hyrule']['archives'][scene]
                require([m['name'] for m in soldier['hyrule']['payload']['declaration']['models']]==['SoliderPaintHyrule'],'Hyrule payload name mismatch')
            else:
                binding=pickup_archives[(scene,profile)]
                require(r['source']==binding and binding['sha256'] in pickup['payloads'],'Pickup source binding mismatch')
                require(r['active_state']==r['live_draw']==r['live_collision']=='unresolved','Pickup runtime promoted')
            require(len(binding['sha256'])==64 and binding['bytes']>0,'Invalid source identity')
            if profile in (298,307):require(r['runtime']=='unresolved','Soldier runtime promoted')
            owned[k]=dict(profile=profile,source_sha256=binding['sha256'],source_member=binding['member'],live_state='unresolved')
            keys.add(k)
        require(keys=={k for k,r in candidates.items() if r['factory_candidate']['profile']==profile},'Incomplete exact profile coverage')
    require(len(owned)==501,'Nonmap resource ownership denominator mismatch')
    for k,r in candidates.items():
        p=r['factory_candidate'];f=families[(p['profile'],p['name'])];f['records']+=1;f['flagged']+=k in flagged
        f['source_resource_verified']+=k in owned;f['scenes'].add(k.split('/')[0])
    profiles=[dict(profile=p,name=n,records=f['records'],flagged=f['flagged'],source_resource_verified=f['source_resource_verified'],
                   source_resource_pending=f['records']-f['source_resource_verified'],scenes=sorted(f['scenes']),live_state='unresolved')
              for (p,n),f in families.items()]
    profiles.sort(key=lambda x:(-x['source_resource_pending'],x['profile']))
    return dict(records=len(candidates),flagged=len(flagged),source_resource_verified=len(owned),
                source_resource_pending=len(candidates)-len(owned),profiles=profiles,owned=owned)


def wall_area_queue(records,area,hashes):
    require(area['ledger_sha256']==hashes['coverage-ledger'] and area['condition_sha256']==hashes['nonmap-condition-audit'],'Wall area sidecar inputs differ')
    expected={k for k,r in records.items() if r.get('factory_candidate',{}).get('profile') in (30,31,169)};owned={}
    for r in [*area['rows'],*area['related']['rows']]:
        k=r['key'];o=records[k]['original']
        require(k in expected and k not in owned and r['profile']==records[k]['factory_candidate']['profile'],'Wall area profile mismatch')
        require((r['unq'],r['clp'],r['srt'],r['flags'],r['args'])==(o['UNQ'],o['CLP'],o['SRT'],o['FLG'],o['ARG']),'Wall area source mismatch')
        box=None if r['profile']==169 else source_box(o['SRT'])
        require(r['local_box']==box and r['secondary']==dict(category=o['ARG'][4],id=o['ARG'][6]),'Wall area geometry/predicate mismatch')
        require(r['live_bounds']==r['live_callback']==r['live_store']=='unresolved','Wall area runtime promoted')
        owned[k]=r
    require(set(owned)==expected and Counter(r['profile'] for r in owned.values())==Counter({30:51,31:6,169:18}),'Wall area coverage mismatch')
    require(area['related']['conditional_tag']==owned['FieldLight18/Objs/125'],'Conditional tag identity mismatch')
    candidate=area['candidate'];volumes=[owned[k] for k in owned if k.startswith(candidate['scene']+'/') and owned[k]['profile']==30]
    require(candidate['scene']=='DungeonEast1' and candidate['runtime']=='unresolved' and candidate['volumes']==volumes,'Wall area candidate mismatch')
    for e in candidate['entries']:
        o=records[e['key']]['original']
        require((e['point'],e['unq'],e['clp'],e['position'])==(o['ARG'][0],o['UNQ'],o['CLP'],o['SRT'][6:]) and o['ID']==7 and not any(o['FLG']),'Wall area candidate source entry mismatch')
        require(e['source_membership']==[v['unq'] for v in volumes if inside(v['local_box'],e['position'])],'Wall area candidate geometry mismatch')
    require([(e['point'],e['source_membership']) for e in candidate['entries']]==[(23,[297]),(18,[])],'Wall area candidate pair missing')
    return dict(source_control_verified=len(owned),owned=owned,candidate=candidate,conditional_tag=area['related']['conditional_tag'],live_state='unresolved')


def make_queue(data,hashes):
    l,b,t,a,m,p,w,i,ch,condition,soldier,pickup,area=(data[x] for x in FILES)
    for side,base,field in [('course-texture-audit','map-texture-dependency-audit','base_sha256'),
                            ('map-animation-audit','map-texture-dependency-audit','base_sha256'),
                            ('map-multimodel-audit','map-animation-audit','animation_sha256'),
                            ('map-texture-pattern-audit','map-animation-audit','animation_sha256')]:
        require(data[side][field]==hashes[base],f'Stale sidecar {side}')
    for side in (t,a,m):
        require(side['ledger_sha256']==hashes['coverage-ledger'],'Sidecar bound to different ledger; regenerate/verify before merging')
    records={};counts=Counter();stages=[];entry_jobs=[]
    for scene,s in l['stages'].items():
        for family,rows in s['records'].items():
            for r in rows:
                require(r['key'] not in records,'Duplicate ledger key');records[r['key']]=r
                counts['source_status:'+r['source_audit']]+=1
    require(len(records)==l['summary']['stage_records'],'Record total mismatch')
    nonmap=nonmap_queue(records,condition,soldier,pickup,hashes)
    controls=wall_area_queue(records,area,hashes)
    nonmap['source_gameplay_control_verified']=controls['source_control_verified']
    nonmap['gameplay_controls']=controls
    mapped={};ref_keys=set()
    for row in b['rows']:
        require(row['status']=='source_metadata_verified','Unverified base resource')
        for key in row['records']:
            r=records[key];c,=r['map_actor_resource']['candidates']
            require((c['archive'],c['member_hash'])==(row['archive'],row['member_hash']) and key not in mapped,'MapActor record identity mismatch')
            mapped[key]=row
        for ref in row['texture_references']:
            key=(row['archive'],row['member_hash'],ref['model'],ref['material'],ref['unit'],ref['name'])
            require(key not in ref_keys,'Duplicate source texture reference');ref_keys.add(key)
    require(set(mapped)=={k for k,r in records.items() if 'map_actor_resource' in r},'Incomplete map resource coverage')
    resolved=set();default_counts=Counter()
    for row in t['rows']:
        key=tuple(row[k] for k in ('archive','member_hash','model','material','unit','name'))
        require(key in ref_keys and key not in resolved,'Course reference identity mismatch');resolved.add(key)
        require(row['default_initial_lookup'] in ('local','course_common') and len(row['default_source_identity'])==64,'Default source unresolved')
        default_counts[row['default_initial_lookup']]+=1
    require(resolved==ref_keys,'Incomplete course reference coverage')
    animated={};constructor={r['key']:r for r in m['rows']}
    require(len(constructor)==len(m['rows']),'Duplicate constructor record')
    for row in a['rows']:
        for placement in row['placements']:
            key=placement['key'];source=mapped[key]
            require(key not in animated and (row['archive'],row['member_hash'],row['member_sha256'])==(source['archive'],source['member_hash'],source['member_sha256']),'Animation member mismatch')
            require(placement['source_model'] is not None or key in constructor,'Unresolved source constructor')
            animated[key]=placement
    require(set(constructor)=={key for key,v in animated.items() if v['source_model'] is None},'Constructor coverage mismatch')
    expected_pattern={(r['archive'],r['member_hash'],r['member_sha256']) for r in a['rows'] if any(e['kind']==6 for anim in r['animations'] for e in anim['elements'])}
    actual_pattern={(r['archive'],r['member_hash'],r['member_sha256']) for r in p['rows']}
    require(len(p['rows'])==p['counts']['archives']==len(actual_pattern)==70 and actual_pattern==expected_pattern,'Pattern archive mismatch')
    cases_by_entry=defaultdict(list);bad=0
    for path,c in l['cases'].items():
        if c['smoke_verified']:
            cases_by_entry[(c['scene'],c['point'])].append(dict(path=path,sha256=c['sha256'],guest_sha256=c['guest_sha256'],fixture_sha256=c['fixture_sha256'],mode=c['mode'],view=c['view']))
        else:bad+=1
    exact={k for k,r in records.items() if any(x.get('kind','').startswith('exact_') for x in r['runtime'])}
    require(len(exact)==l['summary']['records_with_exact_runtime'],'Exact runtime denominator mismatch')
    routes=Counter();stage_routes=Counter();flags=Counter();historical_guests=set()
    for scene,s in l['stages'].items():
        n=s['native_mapdata']['slot'];route='debug' if s['debug_warpable'] and n else 'native_slot_no_debug_menu' if n else 'no_native_scene_slot'
        stage_routes[route]+=1;ss=s['native_sample_table']['slots'];stage_keys={r['key'] for rs in s['records'].values() for r in rs}
        stage_smoke=[];entry_count=0
        for point,key in sorted(ss.items(),key=lambda x:int(x[0])):
            point=int(point);r=records[key];require(key in stage_keys and r['original']['ID']==7 and r['original']['ARG'][0]==point,'Initial sample identity mismatch')
            ev=cases_by_entry.get((scene,point),[]);conditional=any(r['original']['FLG'])
            routes[route+(':historical_smoke' if ev else ':no_historical_smoke')]+=1
            flags['flagged' if conditional else 'unflagged']+=1
            for x in ev:historical_guests.add(x['guest_sha256'])
            stage_smoke.extend(ev);entry_count+=1
            entry_jobs.append(dict(scene=scene,point=point,system_key=key,source_unq=r['original']['UNQ'],source_clp=r['original']['CLP'],source_flags=r['original']['FLG'],route=route,native_slot=n,conditional=conditional,historical_smoke=ev,live_entry_proof='unresolved',visual='unresolved'))
        stages.append(dict(scene=scene,route=route,native_slot=n,source_entries=entry_count,
                           stage_records=len(stage_keys),map_actor_records=len(stage_keys&mapped.keys()),
                           animated_map_actor_records=len(stage_keys&animated.keys()),exact_runtime_records=len(stage_keys&exact),
                           nonmap_source_resource_records=len(stage_keys&nonmap['owned'].keys()),
                           nonmap_source_gameplay_control_records=len(stage_keys&controls['owned'].keys()),
                           historical_smoke_cases=len(stage_smoke),visual=s['visual']))
    require(len(entry_jobs)==l['summary']['native_source_sample_slots'],'Source sample denominator mismatch')
    # Priority: actual unresolved runtime checks, not generic scene smoke
    # promoted into record or visual acceptance. Never enqueue a fake warp.
    entry_jobs.sort(key=lambda x:(x['route']!='debug',bool(x['historical_smoke']),x['conditional'],x['scene'],x['point']))
    return dict(scope='Source cross-check and remaining work only; no launch, no permission, no new runtime evidence',input_sha256=hashes,
                summary=dict(stages=len(stages),stage_routes=dict(stage_routes),source_slots=len(entry_jobs),entry_routes=dict(routes),entry_flags=dict(flags),
                             historical_smoke_cases=l['summary']['verified_smoke_cases'],historical_smoke_scenes=l['summary']['scenes_with_verified_smoke'],historical_smoke_guest_count=len(historical_guests),failed_or_unverified_cases=bad,
                             exact_runtime_records=len(exact),visual_certified_records=l['summary']['records_visual_certified'],source_status=dict(counts),
                             map_actor_placements=len(mapped),map_actor_texture_references=len(ref_keys),default_texture_sources=dict(default_counts),
                             animated_map_placements=len(animated),constructor_resolved_multimodel_placements=len(constructor),
                             nonmap_candidates=nonmap['records'],nonmap_flagged=nonmap['flagged'],
                             nonmap_source_resource_verified=nonmap['source_resource_verified'],nonmap_source_resource_pending=nonmap['source_resource_pending'],
                             nonmap_source_gameplay_control_verified=controls['source_control_verified'],
                             pattern_archives=p['counts']['archives'],wall_source_host_checks=w['host_checks'],wall_actual_runtime_receipts=w['actual_runtime_receipts']),
                immediate_runtime_requirements=[
                    dict(task='Alternate house flag branch',route='isolated synthetic fixture',gate='Actual GPU ownership transfer and allowed runner; exact compiled seal; named rental creation/submission at frame4199; not primitive acceptance'),
                    dict(task='Apple flag902 branches',route='existing isolated tree runner',gate='Matched exact seal, frozen false and synthetic true fixture; stage identity, exact native TreeApple producer and texture receipts; live flag/fruit lifetime unresolved'),
                    dict(task='Painted soldier complementary branch',route='FieldLight18 point16',gate='Exact stage UNQ309/491, flag251 and secondary room42, live animator/visibility/collision and primitive; name and position alone ambiguous'),
                    dict(task='Painted pickup ownership',route='native actor/renderer evidence',gate='Original placement and model instance, actual named animator slot/texture and live state; retain separate gameplay ownership, no wall geometry admission'),
                    dict(task='Wall gameplay volume control',route='DungeonEast1 point23 inside / point18 outside (CLP5)',gate='Actual actor UNQ297, live bounds and player state, secondary predicate and 6c7 store; gameplay preserved independently of render fade'),
                    dict(task='Fourth-wall live primitive proof',route='Visual/Main integration',gate='Actual producer index word/count/width, resource allocation and generation, source identity, mesh/material/pose, split submission and stereo raster comparison'),
                    dict(task='Challenge course entry',route='native script',gate='Authored scene request conditional execution; exact destination, source sample, isolated fixture, no ordinary debug warp'),
                    dict(task='Three unindexed assets',route='no native scene slot',gate='Prove alternate route or classify unreachable in the audited path; no synthetic debug index')],
                stages=stages,entry_jobs=entry_jobs,nonmap=nonmap)


def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('--root',type=Path,default=ROOT/'native-scene-sweep');a=ap.parse_args()
    raw={x:(a.root/(x+'.json')).read_bytes() for x in FILES};hashes={k:hashlib.sha256(v).hexdigest() for k,v in raw.items()}
    j=make_queue({k:json.loads(v) for k,v in raw.items()},hashes)
    path=a.root/'coverage-work-queue.json';tmp=path.with_suffix('.json.tmp');tmp.write_text(json.dumps(j,indent=2),encoding='utf-8');tmp.replace(path)
    print(json.dumps(j['summary'],indent=2));return 0


if __name__=='__main__':raise SystemExit(main())
