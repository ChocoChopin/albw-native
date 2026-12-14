#!/usr/bin/env python3
"""Verify matched *actual* Light11->10 captures, not visual flash absence.

Read-only. Exit zero requires complete matching receipts, the known baseline
material mismatch, and corrected candidate resident state with native authority
at the crossing. The user's perceived flash needs separate visual acceptance.
"""
import argparse
import collections
import hashlib
import json
from pathlib import Path

from dvr_visual_evidence import PAIR, pam

FIRST, LAST, CROSS = 3635, 3714, 3660
FRAMES = range(FIRST, LAST + 1)
PHASES = ('resident_select', 'resident_submit')
MATCH = ('scene', 'point', 'mode', 'view', 'visual_case', 'save_fixture',
         'fixture_layout_sha256', 'visual_options', 'render_options',
         'visual_room_frames', 'actual', 'stereo')


def require(test, message):
    if not test:
        raise ValueError(message)


def tokens(line):
    return dict(item.split('=', 1) for item in line.split() if '=' in item)


def unique(rows, key):
    out = {}
    for row in rows:
        k = key(row)
        require(k not in out, f'duplicate receipt {k}')
        out[k] = row
    return out


def load(folder, guest):
    r = json.loads((folder / 'result.json').read_text())
    a = json.loads((folder / 'visual-analysis.json').read_text())
    require(r['build']['albw'] == guest, 'guest seal mismatch')
    require(r['status'] == 'smoke_pass' and not r['failures'] and r['exit'] == 0,
            'run failed')
    require((r['scene'], r['point'], r['mode'], r['view'], r['visual_case']) ==
            ('FieldLight10', 1, 'neighbours', 'authored', 'flash-light'), 'wrong case')
    require(r['actual'] == [0, 9] and r['stereo'][0] == r['stereo'][1] and
            r['stereo'][2] == 0 and r['stereo'][0] >= LAST, 'incomplete stereo/route')
    require(r['visual_room_frames'] == [[f, 0, 10 if f < CROSS else 9]
                                        for f in FRAMES], 'wrong room crossing')
    for cap in (r['visual_capture'], a):
        require(cap['window'] == [FIRST, LAST] and cap['capture_complete'] and
                not cap['errors'], 'incomplete capture')
    trace = collections.defaultdict(list)
    pairs = []
    with (folder / 'visual-trace.txt').open(encoding='utf-8') as log:
        for line in log:
            line = line.strip()
            m = PAIR.fullmatch(line)
            if m:
                row = tuple(map(int, m.groups()))
                if row[0] in FRAMES:
                    pairs.append(row)
            elif line.startswith(('DVR_WORLD_VISUAL_FRAME:', 'DVR_WORLD_VISUAL_MODEL:',
                                  'DVR_WORLD_LIGHT_SOURCE:', 'DVR_WORLD_LIGHT_DECISION:',
                                  'DVR_WORLD_LIGHT_LATE:')):
                row = tokens(line)
                if int(row['f']) in FRAMES:
                    trace[line.split(':', 1)[0]].append(row)
    pairs = unique(pairs, lambda row: row[0])
    reports = unique(a['frames'], lambda row: row['frame'])
    require(set(pairs) == set(reports) == set(FRAMES), 'missing frame receipt')
    hashes, previous = {}, None
    for f in FRAMES:
        row = pairs[f]
        _, pair, valid, li, ri, ls, rs, lt, rt, w, h, ld, rd = row
        require(valid == ld == rd == 1 and li != ri and ls > 0 and rs > 0 and
                ls != rs and lt > 0 and rt > 0 and lt != rt, f'invalid stereo {f}')
        if previous:
            require(pair == previous[1] + 1 and ls > previous[5] and rs > previous[6],
                    f'stale stereo {f}')
        previous = row
        report = reports[f]
        require(report['pair'] == pair and report['serial'] == [ls, rs] and
                report['size'] == [w, h], f'analysis mismatch {f}')
        for eye in ('left', 'right'):
            iw, ih, raw = pam(folder / f'dvr-visual-{f:08d}-{eye}.pam')
            digest = hashlib.sha256(raw).hexdigest()
            require((iw, ih) == (w, h) and digest == report['eyes'][eye]['sha256'],
                    f'raw capture mismatch {f}/{eye}')
            hashes[f, eye] = digest
    frame = unique(trace['DVR_WORLD_VISUAL_FRAME'], lambda t: int(t['f']))
    require(set(frame) == set(FRAMES), 'incomplete world frame trace')
    for f in FRAMES:
        require(frame[f]['course'] == '0' and frame[f]['scene'] == str(10 if f < CROSS else 9),
                f'wrong world scene {f}')
    resident = unique((t for t in trace['DVR_WORLD_VISUAL_MODEL'] if t['phase'] in PHASES),
                      lambda t: (int(t['f']), t['phase'], t['name']))
    names = {name for f, phase, name in resident if f == CROSS and phase == PHASES[0]}
    require(len(names) == 37 and len(resident) == len(FRAMES) * len(PHASES) * len(names),
            'incomplete resident inventory')
    for f in FRAMES:
        for phase in PHASES:
            require({n for ff, p, n in resident if (ff, p) == (f, phase)} == names,
                    f'resident inventory mismatch {f}/{phase}')
    return r, frame, resident, names, hashes, trace


def light(t):
    return tuple(t[k] for k in ('env', 'materials', 'light_first', 'light_last', 'light_hash'))


def stable_reference(resident, names):
    ref = {}
    for name in names:
        rows = [resident[f, phase, name] for f in (CROSS - 1, CROSS + 1) for phase in PHASES]
        require(len({light(t) for t in rows}) == 1 and all(t['env'] == '15' for t in rows),
                f'nonstable reference {name}')
        ref[name] = light(rows[0])
    return ref


def authority(trace):
    native = [t for t in trace['DVR_WORLD_VISUAL_MODEL'] if t['f'] == str(CROSS) and
              t['phase'] == 'native_submit' and t['name'] == 'fld_o_12' and
              t['enabled'] == '1' and int(t['added']) > 0 and t['rejected'] == '0']
    require(len(native) == 1 and native[0]['env'] == '15', 'native incoming authority absent')
    decisions = [t for t in trace['DVR_WORLD_LIGHT_DECISION'] if t['f'] == str(CROSS)]
    sources = [t for t in trace['DVR_WORLD_LIGHT_SOURCE'] if t['f'] == str(CROSS) and
               t['accepted'] == '1']
    decision_ok = len(decisions) == 1 and all(decisions[0].get(k) == v for k, v in
                       {'course': '0', 'scene': '9', 'pending': '-1', 'source_course': '0',
                        'source_scene': '9', 'candidate': '15', 'conflict': '0',
                        'resolved': '15'}.items())
    source_ok = bool(sources) and all(t['area'] == 'FieldLight10' and
                   t['model'] == native[0]['model'] and t['centre'] == '1' and
                   t['enabled'] == '1' and t['env'] == '15' and int(t['added']) > 0
                   for t in sources)
    return bool(decision_ok and source_ok)


def compare(baseline, candidate):
    br, bf, bm, bn, bh, bt = baseline
    cr, cf, cm, cn, ch, ct = candidate
    require(all(br[k] == cr[k] for k in MATCH), 'unmatched case/fixture/route')
    require(bn == cn and all(bf[f]['pos'] == cf[f]['pos'] for f in FRAMES),
            'unmatched actual world route or residents')
    require(bf[CROSS]['pending'] == cf[CROSS]['pending'] == '-1', 'pending native room')
    ref = stable_reference(bm, bn)
    require(stable_reference(cm, cn) == ref, 'candidate changed stable material reference')
    authority(bt)  # Requires actual native receipt; old baseline need not have new decision trace.
    authority_ok = authority(ct)
    bad = [n for n in sorted(bn) if all(bm[CROSS, p, n]['env'] == '12' and
           bm[CROSS, p, n]['tracked'] == '15' and light(bm[CROSS, p, n]) != ref[n] for p in PHASES)]
    fixed = [n for n in sorted(cn) if all(light(cm[CROSS, p, n]) == ref[n] and
             cm[CROSS, p, n]['tracked'] == '15' for p in PHASES)]
    # Detect side effects outside the crossing without assuming all authored
    # lighting changes are defects. Compare the observed matched baseline.
    outside_changes = sum(light(bm[k]) != light(cm[k]) for k in bm if k[0] != CROSS)
    equal = sum(bh[k] == ch[k] for k in bh)
    late = [t for t in ct['DVR_WORLD_LIGHT_LATE'] if t['f'] == str(CROSS)]
    return {'comparison_complete': True, 'baseline_mismatch_count': len(bad),
            'candidate_corrected_count': len(fixed), 'resident_count': len(bn),
            'candidate_authority_proven': authority_ok, 'candidate_late_receipts': late,
            'outside_crossing_material_changes': outside_changes,
            'equal_raw_eyes': equal, 'raw_eyes': len(bh),
            'crossing_changed_eyes': [eye for eye in ('left', 'right') if bh[CROSS, eye] != ch[CROSS, eye]],
            'material_correction_pass': len(bad) == len(fixed) == 37 and authority_ok and outside_changes == 0,
            'visual_flash_acceptance': 'not established by material correction; manual matched raster review required'}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('baseline', type=Path)
    p.add_argument('candidate', type=Path)
    p.add_argument('--baseline-guest', required=True)
    p.add_argument('--candidate-guest', required=True)
    args = p.parse_args()
    try:
        out = compare(load(args.baseline, args.baseline_guest), load(args.candidate, args.candidate_guest))
    except (OSError, ValueError, KeyError, TypeError) as exc:
        out = {'comparison_complete': False, 'error': str(exc), 'material_correction_pass': False}
    print(json.dumps(out, indent=2))
    return 0 if out['material_correction_pass'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
