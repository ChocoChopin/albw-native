#!/usr/bin/env python3
"""One bounded synthetic rental-house branch test, using the private sweep.

Default is read-only preflight. --run requires the actual isolated desktop,
an exact sealed guest hash, and a fresh dedicated evidence directory. Do not
run while another GPU/stage consumer is active. Never touches owner data.
"""
import argparse
import json
import msvcrt
import os
from pathlib import Path
import re
import tempfile

import dvr_scene_sweep as sweep
import dvr_tree_sweep as tree
from dvr_house_fixture_audit import inspect, proof, sha, SLOTS, SAVE, LAYOUT

ROOT=sweep.ROOT
FIXTURE=ROOT/'native-scene-sweep/house-flag233-private-fixture'
RECEIPT='3ffebd88eb48fa41dd25f3f6e9221cbecba2942c761b0d4651bf0706e9d1d7ab'


def fixture_preflight():
    raw=(FIXTURE/'house-flag-receipt.json').read_bytes()
    if sha(raw)!=RECEIPT:raise ValueError('Unexpected branch fixture receipt')
    r=json.loads(raw);expected=dict(r['private_archive_hashes'],**{'layout.cfg':r['layout_sha256']})
    if tree.fixture_hashes(FIXTURE)!=expected:raise ValueError('Private fixture changed')
    p=proof((ROOT/'albw-native/build/rom/eu_code.bin').read_bytes())
    for n in SLOTS:
        v=inspect((FIXTURE/SAVE/'savedata'/n).read_bytes(),p)
        if not v['persisted_flag233'] or v!=r['slots'][n]['after']:
            raise ValueError(f'Invalid synthetic slot {n}')
    return expected


def branch_result(result,frame):
    """Named submission proof at the designated frame, not primitive proof."""
    models=result.get('draw_models_by_frame',{}).get(str(frame),{})
    failures=[]
    if result.get('scene')!='IndoorLight1' or result.get('point')!=0 or not result.get('scene_confirmed'):
        failures.append('scene_identity')
    if result.get('status')!='smoke_pass' or result.get('exit')!=0 or result.get('failures'):
        failures.append('smoke_acceptance')
    if 'idr_Rental' not in result.get('named_models_seen',[]):failures.append('rental_not_created')
    if not isinstance(models.get('idr_Rental'),int) or models['idr_Rental']<=0:
        failures.append('rental_not_submitted_at_probe')
    if models.get('idr_Link',0):failures.append('link_also_submitted_at_probe')
    stereo=result.get('stereo')
    if not stereo or len(stereo)!=3 or stereo[2]!=0 or stereo[1]<=0:failures.append('stereo')
    return dict(status='pass' if not failures else 'fail',failures=failures,probe_frame=frame,
                submitted_models=models,named_creation='idr_Rental' in result.get('named_models_seen',[]),
                scope='Synthetic persisted branch, actual named model creation/submission; exact resource allocation, native primitive ranges and visual eligibility not certified')


def selftest():
    r=dict(scene='IndoorLight1',point=0,scene_confirmed=True,status='smoke_pass',exit=0,failures=[],
           named_models_seen=['idr_Rental'],draw_models_by_frame={'4199':{'idr_Rental':5}},stereo=[4260,3840,0])
    if branch_result(r,4199)['status']!='pass':raise ValueError('Positive parser rejected')
    cases=[dict(scene='IndoorLight2'),dict(point=1),dict(scene_confirmed=False),dict(status='fail'),
           dict(exit=1),dict(failures=['other']),dict(named_models_seen=['idr_Link']),
           dict(draw_models_by_frame={'4198':{'idr_Rental':5}}),
           dict(draw_models_by_frame={'4199':{'idr_Rental':0}}),
           dict(draw_models_by_frame={'4199':{'idr_Rental':5,'idr_Link':1}}),
           dict(stereo=[4260,3840,1])]
    for changes in cases:
        if branch_result(dict(r,**changes),4199)['status']!='fail':raise ValueError(f'Negative parser accepted {changes}')
    return len(cases)+1


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--guest-sha256',required=True)
    ap.add_argument('--run',action='store_true');a=ap.parse_args()
    if not re.fullmatch('[0-9a-f]{64}',a.guest_sha256):raise ValueError('Exact sealed guest SHA256 required')
    if sweep.BENCHMARK or sweep.BENCHMARK_PROFILE:raise ValueError('Not a benchmark')
    checks=selftest();hashes=fixture_preflight();sweep.STAGE=tree.SOURCE
    build=sweep.stage_package()
    if build['albw']!=a.guest_sha256:raise ValueError('Sealed guest changed')
    manifest_path=tree.SOURCE/'build-provenance.json'
    manifest_bytes=manifest_path.read_bytes();manifest=json.loads(manifest_bytes)
    if manifest.get('state')!='compiled' or any(manifest.get('package',{}).get(k)!=v for k,v in build.items()):
        raise ValueError('Package not bound to compiled manifest')
    guest=(tree.SOURCE/'albw').read_bytes()
    if sha(guest)!=a.guest_sha256 or b'DVR_SWEEP_DRAW:' not in guest:raise ValueError('Draw probe unavailable or source changed')
    inventory=sweep.catalog(sweep.ROM)
    scene,=[s for s in inventory['scenes'] if s['scene']=='IndoorLight1' and s['debug_warpable']]
    if not any(e['point']==0 for e in scene['entries']):raise ValueError('Missing exact house entry')
    work=ROOT/'native-scene-sweep'/('house-flag233-branch-'+a.guest_sha256[:12])
    info=dict(status='preflight_pass',checks=checks,build=build,receipt=manifest.get('receipt'),
              fixture=hashes,scene=scene['scene'],course_id=scene['course_id'],room=scene['room'],point=0,
              evidence_root=str(work),run_requested=a.run,actual_branch='unresolved')
    print(json.dumps(info,indent=2),flush=True)
    if not a.run:return 0
    isolation=tree.require_private_isolation()
    # Reuse the established shared snapshot/lock; dedicated fresh evidence
    # prevents overwriting the baseline or another previous branch run.
    if work.exists():raise ValueError('Branch evidence already exists')
    with (tree.WORK/'tree-sweep.lock').open('a+b') as lock:
        lock.seek(0);msvcrt.locking(lock.fileno(),msvcrt.LK_NBLCK,1)
        try:
            for k in list(os.environ):
                if k.startswith(('ALBW_','DVR_SWEEP_')):os.environ.pop(k)
            build=tree.verify_package('staged',expected_guest=a.guest_sha256)
            if manifest_path.read_bytes()!=manifest_bytes or any(manifest['package'].get(k)!=v for k,v in build.items()):
                raise ValueError('Seal changed before private snapshot')
            work.mkdir();sweep.WORK=work
            with tempfile.TemporaryDirectory(prefix='fixture-',dir=work) as tmp:
                snapshot=sweep.fixture(Path(tmp),FIXTURE)
                if tree.fixture_hashes(snapshot)!=hashes or fixture_preflight()!=hashes:raise ValueError('Fixture snapshot differs')
                r=sweep.run_case(scene,0,'neighbours','authored',sweep.ROM,build,hashes,snapshot,None)
            result=branch_result(r,sweep.CAPTURE-1)
            result.update(build=build,receipt=manifest.get('receipt'),fixture=hashes,isolation=isolation,
                          fixture_unchanged=fixture_preflight()==hashes,case_key=r['key'])
            sweep.atomic_json(work/'branch-acceptance.json',result)
            print(json.dumps(result,indent=2),flush=True)
            return int(result['status']!='pass')
        finally:
            lock.seek(0);msvcrt.locking(lock.fileno(),msvcrt.LK_UNLCK,1)


if __name__=='__main__':raise SystemExit(main())
