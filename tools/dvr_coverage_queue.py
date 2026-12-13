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


FILES=('coverage-ledger','map-texture-dependency-audit','course-texture-audit',
       'map-animation-audit','map-multimodel-audit','map-texture-pattern-audit',
       'wall-primitive-audit','interior-wall-audit','challenge-flow-audit')


def require(ok,message):
    if not ok:raise ValueError(message)


def make_queue(data,hashes):
    l,b,t,a,m,p,w,i,ch=(data[x] for x in FILES)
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
                             pattern_archives=p['counts']['archives'],wall_source_host_checks=w['host_checks'],wall_actual_runtime_receipts=w['actual_runtime_receipts']),
                immediate_runtime_requirements=[
                    dict(task='Alternate house flag branch',route='isolated synthetic fixture',gate='Actual GPU ownership transfer and allowed runner; exact compiled seal; named rental creation/submission at frame4199; not primitive acceptance'),
                    dict(task='Fourth-wall live primitive proof',route='Visual/Main integration',gate='Actual producer index word/count/width, resource allocation and generation, source identity, mesh/material/pose, split submission and stereo raster comparison'),
                    dict(task='Challenge course entry',route='native script',gate='Authored scene request conditional execution; exact destination, source sample, isolated fixture, no ordinary debug warp'),
                    dict(task='Three unindexed assets',route='no native scene slot',gate='Prove alternate route or classify unreachable in the audited path; no synthetic debug index')],
                stages=stages,entry_jobs=entry_jobs)


def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('--root',type=Path,default=ROOT/'native-scene-sweep');a=ap.parse_args()
    raw={x:(a.root/(x+'.json')).read_bytes() for x in FILES};hashes={k:hashlib.sha256(v).hexdigest() for k,v in raw.items()}
    j=make_queue({k:json.loads(v) for k,v in raw.items()},hashes)
    path=a.root/'coverage-work-queue.json';tmp=path.with_suffix('.json.tmp');tmp.write_text(json.dumps(j,indent=2),encoding='utf-8');tmp.replace(path)
    print(json.dumps(j['summary'],indent=2));return 0


if __name__=='__main__':raise SystemExit(main())
