#!/usr/bin/env python3
"""Recognize exact Link House sign producer lineage on the crash-north route.

No image/texture-raster claims follow from native draw records. A missing
off-area probe is incomplete evidence, not evidence that the sign vanished.
"""
import argparse
import json
import re
from pathlib import Path

HALVES = ('Signboard_Upper', 'Signboard_Lower')
POSITION = '10.5000,3.0000,52.0000'


def recognize(log):
    edges = [(int(f), int(a), int(b)) for a, b, f in re.findall(
        r'(?m)^perf: area 0:(\d+)->0:(\d+) f=(\d+)$', log)]
    route = [(f, a, b) for f, a, b in edges if (a, b) in ((32, 26), (26, 32))]
    errors = []
    if [r[1:] for r in route] != [(32, 26), (26, 32), (32, 26)]:
        return dict(status='invalid_route', edges=route, errors=['exact_crossing_missing'])
    enter, leave, reenter = [r[0] for r in route]
    rows, draws = [], []
    for line in log.splitlines():
        if line.startswith('DVR_SIGN_SCENERY:'):
            row = dict(re.findall(r'(\w+)=([^ ]+)', line))
            if (row.get('course'), row.get('scene'), row.get('unq')) == ('0','26','54') or row.get('pos') == POSITION:
                if (row.get('course'), row.get('scene'), row.get('unq'), row.get('profile'), row.get('pos')) != ('0','26','54','277',POSITION) or row.get('model') not in HALVES:
                    errors.append('wrong_sign_identity')
                else:
                    rows.append(row)
        elif line.startswith('DVR_SWEEP_DRAW:'):
            row = dict(re.findall(r'(\w+)=([^ ]+)', line))
            if row.get('model') in HALVES and row.get('pos') == POSITION:
                draws.append(row)

    def frame(r): return int(r.get('f', '-1'))
    def positive(r): return r.get('enabled') == '1' and r.get('allowed') == '1' and int(r.get('added', '0')) > 0
    def drawn(f, name, instance):
        return any(frame(d)==f and d.get('model')==name and d.get('instance')==instance and d.get('mesh')=='0' and d.get('material')=='0' for d in draws)

    lineage = {}
    off_frames = None
    active_frames = None
    for name in HALVES:
        rr = [r for r in rows if r['model']==name]
        native = [r for r in rr if r.get('event')=='observe' and enter<frame(r)<leave and positive(r) and int(r.get('source','0'),0)]
        if not native:
            errors.append('missing_initial_native_'+name)
            continue
        first = native[0]
        copies = [r for r in rr if r.get('event')=='copy' and frame(first)<=frame(r)<leave and r.get('source')==first.get('source') and int(r.get('copy','0'),0) and r.get('copy')!=r.get('source') and r.get('allowed')=='1']
        if len(copies)!=1:
            errors.append('missing_or_ambiguous_copy_'+name)
            continue
        copy = copies[0]['copy']
        off = set()
        for r in rr:
            if r.get('event')!='resident' or not positive(r):
                continue
            f=frame(r)
            if not leave<f<reenter or r.get('current_scene')!='32' or r.get('native_submitted')!='0' or r.get('copy')!=copy:
                errors.append('wrong_resident_submission_'+name)
                continue
            if drawn(f,name,copy):
                if any(frame(d)==f and d['model']==name and d.get('instance')!=copy for d in draws):
                    errors.append('duplicate_offarea_draw_'+name)
                off.add(f)
        active = set()
        returning = [r for r in rr if r.get('event')=='observe' and frame(r)>reenter and positive(r) and r.get('source')!=copy and int(r.get('source','0'),0)]
        for r in returning:
            f=frame(r)
            if drawn(f,name,r['source']):
                if any(frame(d)==f and d['model']==name and d.get('instance')!=r['source'] for d in draws):
                    errors.append('duplicate_reentry_draw_'+name)
                active.add(f)
        off_frames = off if off_frames is None else off_frames & off
        active_frames = active if active_frames is None else active_frames & active
        lineage[name]=dict(initial_frame=frame(first),initial_native=first['source'],copy_frame=frame(copies[0]),copy=copy,
                           returning_native=returning[0]['source'] if returning else None,
                           offarea_draw_frames=sorted(off),reentry_draw_frames=sorted(active))
    status = 'invalid' if errors else ('producer_complete' if off_frames and active_frames else 'native_selection_only' if active_frames else 'incomplete')
    return dict(status=status,edges=route,lineage=lineage,offarea_both_halves=sorted(off_frames or []),
                reentry_both_halves=sorted(active_frames or []),errors=sorted(set(errors)),raster_verified=False)


def self_test(log):
    old=recognize(log)
    assert old['status']=='native_selection_only' and old['reentry_both_halves']==[4199] and not old['offarea_both_halves']
    extra=[]
    for name,v in old['lineage'].items():
        extra.append(f"DVR_SIGN_SCENERY: f=3800 event=resident course=0 scene=26 unq=54 profile=277 model={name} source={v['initial_native']} copy={v['copy']} enabled=1 added=1 allowed=1 pos={POSITION} current_scene=32 epoch=22 native_submitted=0 flags_valid=1")
        extra.append(f"DVR_SWEEP_DRAW: f=3800 model={name} mesh=0 material=0 instance={v['copy']} pos={POSITION}")
    full=log+'\n'+'\n'.join(extra)+'\n'
    assert recognize(full)['status']=='producer_complete'
    assert recognize(full.replace('current_scene=32 epoch=22','current_scene=26 epoch=22'))['status']=='invalid'
    assert recognize(full.replace('epoch=22 native_submitted=0','epoch=22 native_submitted=1'))['status']=='invalid'
    assert recognize(log+'\n'+ '\n'.join(extra[:2]))['status']=='native_selection_only'
    assert recognize(full.replace(extra[1],extra[1].replace('mesh=0','mesh=1')))['status']=='native_selection_only'
    assert recognize(full.replace(extra[0],extra[0].replace('profile=277','profile=278')))['status']=='invalid'
    assert recognize(full+'\n'+extra[1].replace(old['lineage'][HALVES[0]]['copy'],'0x1234'))['status']=='invalid'
    print('PASS: actual archived native-only distinction and six synthetic producer-lineage controls')


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('log',type=Path);p.add_argument('--self-test',action='store_true');p.add_argument('--require-complete',action='store_true')
    args=p.parse_args();log=args.log.read_text(encoding='utf-8',errors='replace')
    if args.self_test:self_test(log)
    result=recognize(log);print(json.dumps(result,indent=2))
    raise SystemExit(1 if result['errors'] or (args.require_complete and result['status']!='producer_complete') else 0)
