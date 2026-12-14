#!/usr/bin/env python3
"""Read-only evidence joins for the native visual crossing fixture.

Queue co-submission, coincident producer identity, and an applied clipped
viewport are distinct observations. None establishes actual pixel overlap,
occlusion, a flash, or the cause of the owner's visual report.
"""
import argparse
from collections import defaultdict
import json
from pathlib import Path


def fields(line):
    return dict(word.split('=', 1) for word in line.split() if '=' in word)


def integer(row, key, base=10):
    return int(row[key], base)


def rect(value):
    r = tuple(map(int, value.split(',')))
    if len(r) != 4 or min(r[2:]) < 0:
        raise ValueError('invalid rectangle')
    return r


def scissor(value):
    enabled, r = value.split(':', 1)
    if enabled not in ('0', '1'):
        raise ValueError('invalid scissor enable')
    return enabled == '1', rect(r)


def extent(value):
    w, h = map(int, value.split('x'))
    if min(w, h) < 0:
        raise ValueError('invalid extent')
    return w, h


def region_clip(row):
    addr, tex, fmt, logical, physical = row['color'].split('/')
    depth_addr, _, _, _, depth_physical = row['depth'].split('/')
    w, h = extent(physical)
    if not w or not h:
        raise ValueError('empty color target')
    vp = rect(row['gl_vp'])
    enabled, sc = scissor(row['gl_sc'])
    # UI can be intentionally routed to a different actual FBO. Do not
    # apply the logical color target's dimensions to such a draw.
    actual = integer(row, 'gl_fbo') == integer(row, 'fbo') and row['routed'] == '0'
    if int(addr, 16) != 0x1f000080 or not actual:
        return None
    x0, y0, x1, y1 = 0, 0, w, h
    for x, y, rw, rh in (vp, sc) if enabled else (vp,):
        x0, y0 = max(x0, x), max(y0, y)
        x1, y1 = min(x1, x + rw), min(y1, y + rh)
    x0, y0 = min(w, x0), min(h, y0)
    x1, y1 = max(x0, x1), max(y0, y1)
    # Native surface is rotated: low GL X is bottom of the LCD. This is
    # the native raster's excluded rectangle, not a headset-space mask.
    excluded = [x0, y0, w - x1, h - y1]
    mismatch = bool(int(depth_addr, 16) and extent(depth_physical) != (w, h))
    return dict(frame=integer(row, 'f'), eye=integer(row, 'eye_order'),
                ordinal=integer(row, 'ordinal'), draw=integer(row, 'draws'),
                logical=extent(logical), physical=(w, h), excluded_gl=excluded,
                lcd_bottom_band=x0, depth_extent_mismatch=mismatch,
                gl_vp=vp, gl_sc_enabled=enabled, gl_sc=sc)


def queue_summary(row):
    before, after, cap, n, m = [integer(row, k) for k in
        ('before', 'after', 'cap', 'primary', 'secondary')]
    p, s, shared, unknown, duplicate, missing_p, missing_s = [integer(row, k) for k in
        ('primary_only', 'secondary_only', 'shared', 'unknown', 'duplicate',
         'primary_missing', 'secondary_missing')]
    added = after - before
    if not (0 <= before <= after <= cap <= 4096 and 0 <= n <= 512 and 0 <= m <= 512 and
            min(p, s, shared, unknown, duplicate, missing_p, missing_s) >= 0 and
            p + s + shared + unknown == added and duplicate <= added and
            missing_p <= n and missing_s <= m and int(row['saturated']) == (after == cap)):
        raise ValueError('inconsistent queue counts')
    return dict(added=added, primary=n, secondary=m, primary_only=p, secondary_only=s,
                shared=shared, unknown=unknown, duplicate=duplicate,
                primary_missing=missing_p, secondary_missing=missing_s,
                saturated=after == cap)


def eye_light_summary(row):
    f, set_id, valid, bank, eye, size, requested, override = [integer(row, k) for k in
        ('f', 'set', 'valid', 'bank', 'eye', 'bytes', 'exact_requested', 'native_override')]
    table, block, digest = [integer(row, k, 16) for k in ('table', 'block', 'hash')]
    lights, known, match0, match1, diff = [integer(row, k, 16) for k in
        ('lights', 'raw_known', 'raw_match0', 'raw_match1', 'raw_pair_diff')]
    if not (f >= 0 and 0 <= set_id <= 65535 and valid in (-1, 0, 1) and
            bank in (0, 1) and eye in (0, 1) and requested in (0, 1) and override in (0, 1) and
            all(0 <= v <= 0xffffffff for v in (table, block, digest)) and
            all(0 <= v <= 0xff for v in (lights, known, match0, match1, diff)) and
            not (known & ~lights or (match0 | match1 | diff) & ~known) and
            not ((match0 ^ match1) & ~diff or match0 & match1 & diff)):
        raise ValueError('inconsistent eye light receipt')
    if valid == 1:
        if not (table and block and lights and set_id < 51 and 32 <= size <= 208 and size % 16 == 0):
            raise ValueError('invalid nonempty eye light block')
        n = lights.bit_count()
        sizes = {((n * 16 + spots * 8 + 8 + 15) // 16) * 16 for spots in range(n + 1)}
        if size not in sizes:
            raise ValueError('eye light block size inconsistent with unique records')
    elif block or size or lights or known or match0 or match1 or diff:
        raise ValueError('invalid empty or rejected eye light receipt')
    if override and (not requested or valid != 1):
        raise ValueError('override without selected nonempty block and opt-in')
    selected, other = (match0, match1) if eye == 0 else (match1, match0)
    return dict(frame=f, table=table, set=set_id, valid=valid, bank=bank, eye=eye,
                block=block, bytes=size, hash=digest, lights=lights, raw_mapped=known,
                selected_only=selected & ~other, other_only=other & ~selected,
                both_match=selected & other, mapped_neither=known & ~(selected | other),
                unmapped=lights & ~known, scratch_eye_difference=diff,
                exact_requested=requested, override_recorded=override)


def eye_light_pairs(rows):
    # Join only within a run, a frame, the same directory, set and bank.
    # Multiple observations can reflect different calls/material state.
    pairs = defaultdict(lambda: [[], []])
    for r in rows:
        if r['valid'] == 1:
            pairs[r['frame'], r['table'], r['set'], r['bank']][r['eye']].append(r)
    return [dict(frame=k[0], table=k[1], set=k[2], bank=k[3],
                 observations=[len(v[0]), len(v[1])],
                 hashes=[sorted({r['hash'] for r in a}) for a in v],
                 recorded_overrides=[sum(r['override_recorded'] for r in a) for a in v])
            for k, v in sorted(pairs.items()) if all(v)]


def require_eye_light(report, requested, frames=None):
    rows = report['eye_light_selections']
    pairs = report['eye_light_pairs']
    expected_frames = set(frames) if frames else {r['frame'] for r in rows}
    if not rows:
        report['errors'].append('missing eye light selection receipts')
    if any(r['exact_requested'] != requested for r in rows):
        report['errors'].append('unexpected eye light opt-in mode')
    if any(r['valid'] == -1 for r in rows):
        report['errors'].append('rejected or unreadable eye light blocks')
    if requested and any(r['valid'] == 1 and not r['override_recorded'] for r in rows):
        report['errors'].append('nonempty eye light block without recorded override')
    for f in sorted(expected_frames - {p['frame'] for p in pairs}):
        report['errors'].append(f'{f}: missing matched directory/set/bank eye light pair')


def analyze(log, selected=None):
    models, sources, producers = defaultdict(list), defaultdict(list), defaultdict(set)
    queues, player_frames, slots, player_draws = {}, {}, defaultdict(list), defaultdict(list)
    regions, invalid, overflow, errors, lights = [], [], [], [], []
    count = defaultdict(int)
    for line in log.splitlines():
        tag, _, _ = line.partition(':')
        if not tag.startswith(('DVR_WORLD_VISUAL_', 'DVR_WORLD_LIGHT_SOURCE',
                               'DVR_SWEEP_DRAW', 'DVR_VISUAL_REGION', 'DVR_VISUAL_OVERLAY_OVERFLOW',
                               'DVR_VISUAL_LIGHT_')):
            continue
        row = fields(line)
        try:
            f = integer(row, 'f')
            if selected is not None and f not in selected:
                continue
            count[tag] += 1
            if tag == 'DVR_WORLD_VISUAL_QUEUE':
                key = f, integer(row, 'model', 16)
                if key in queues:
                    raise ValueError('duplicate queue identity')
                queues[key] = (row, queue_summary(row))
            elif tag == 'DVR_WORLD_VISUAL_QUEUE_INVALID':
                invalid.append(row)
            elif tag == 'DVR_WORLD_VISUAL_MODEL' and row['phase'] in ('native_submit', 'resident_submit'):
                integer(row, 'model', 16)
                integer(row, 'added')
                tuple(row[k] for k in ('name', 'alpha', 'env'))
                models[f].append(row)
            elif tag == 'DVR_WORLD_LIGHT_SOURCE' and row['centre'] == '1':
                integer(row, 'model', 16)
                integer(row, 'added')
                row['area']
                sources[f].append(row)
            elif tag == 'DVR_SWEEP_DRAW':
                # Address is a within-run join only. A matching name, mesh,
                # material and pose is still not equality of clipped primitives.
                producers[f, integer(row, 'instance', 16)].add(tuple(row[k] for k in
                    ('model', 'mesh', 'material', 'pos', 'up')))
            elif tag == 'DVR_WORLD_VISUAL_PLAYER_FRAME':
                if f in player_frames:
                    raise ValueError('duplicate player frame')
                if row['actor_valid'] not in ('0', '1'):
                    raise ValueError('invalid player mapping flag')
                for k in ('actor', 'handle', 'primary', 'secondary'):
                    integer(row, k, 16)
                player_frames[f] = row
            elif tag == 'DVR_WORLD_VISUAL_PLAYER_SLOT':
                integer(row, 'slot')
                integer(row, 'model', 16)
                tuple(row[k] for k in ('model_valid', 'handle_match', 'registered'))
                slots[f].append(row)
            elif tag == 'DVR_WORLD_VISUAL_PLAYER':
                for k in ('actor', 'handle', 'pair0', 'pair1', 'model'):
                    integer(row, k, 16)
                integer(row, 'added')
                row['optical_rejected']
                player_draws[f].append(row)
            elif tag == 'DVR_VISUAL_REGION':
                clip = region_clip(row)
                if clip is not None:
                    regions.append(clip)
            elif tag == 'DVR_VISUAL_LIGHT_SELECT':
                lights.append(eye_light_summary(row))
            elif tag.endswith('_OVERFLOW'):
                overflow.append(dict(tag=tag, frame=f))
        except (KeyError, ValueError) as exc:
            errors.append(f'{tag}: {exc}: {line[:180]}')

    candidates = []
    for f, rows in sorted(models.items()):
        native = {integer(r, 'model', 16): r for r in rows if r['phase'] == 'native_submit'}
        resident = defaultdict(list)
        for r in rows:
            if r['phase'] == 'resident_submit':
                resident[r['name']].append(r)
            q = queues.get((f, integer(r, 'model', 16)))
            if q and (q[1]['added'] != integer(r, 'added') or
                      q[0]['pass'] != ('0' if r['phase'] == 'native_submit' else '1')):
                errors.append(f'{f}/{r["model"]}: inconsistent queue/model receipt')
        for source in sources[f]:
            mid = integer(source, 'model', 16)
            nr = native.get(mid)
            if not nr or integer(nr, 'added') <= 0 or integer(source, 'added') <= 0:
                continue
            for rr in resident[source['area']]:
                rid = integer(rr, 'model', 16)
                if rid == mid or integer(rr, 'added') <= 0:
                    continue
                matched = producers[f, mid] & producers[f, rid]
                qn, qr = queues.get((f, mid)), queues.get((f, rid))
                candidates.append(dict(frame=f, area=source['area'], native=nr['model'],
                    resident=rr['model'], native_added=integer(nr, 'added'),
                    resident_added=integer(rr, 'added'), native_alpha=nr['alpha'],
                    resident_alpha=rr['alpha'], native_light=nr['env'], resident_light=rr['env'],
                    exact_queue_receipts=bool(qn and qr),
                    coincident_producer_keys=sorted(matched)))

    players = []
    for f, pf in sorted(player_frames.items()):
        if pf['actor_valid'] != '1':
            players.append(dict(frame=f, state='unreadable live actor'))
            continue
        if sorted(integer(s, 'slot') for s in slots[f]) != [0, 1]:
            errors.append(f'{f}: missing or duplicate player slots')
        for s in slots[f]:
            slot = integer(s, 'slot')
            ptr = integer(s, 'model', 16)
            if slot not in (0, 1) or ptr != integer(pf, ('primary', 'secondary')[slot], 16):
                errors.append(f'{f}: inconsistent player slot')
                continue
            drawn = [d for d in player_draws[f] if integer(d, 'model', 16) == ptr]
            if len(drawn) > 1:
                errors.append(f'{f}/{ptr:x}: duplicate player submission')
            d = drawn[0] if drawn else None
            if d and (d['actor'] != pf['actor'] or d['handle'] != pf['handle'] or
                      d['pair1'] != pf['handle'] or int(d['pair0'], 16) == 0):
                errors.append(f'{f}/{ptr:x}: contradictory player ownership')
            state = ('empty slot' if not ptr else 'unreadable model' if s['model_valid'] != '1' else
                     'owner handle unproven' if s['handle_match'] != '1' else
                     'optical rejected' if d and d['optical_rejected'] == '1' else
                     'queued' if d and integer(d, 'added') > 0 else
                     'traversed without append' if d else
                     'registration node absent' if s['registered'] == '0' else
                     'registration node unverified' if s['registered'] != '1' else
                     'registered node, submission unobserved')
            players.append(dict(frame=f, slot=slot, model=s['model'], state=state,
                                registration=s['registered'], submission=d))

    return dict(receipts=dict(count), errors=errors, invalid_queue_receipts=invalid,
        overflow=overflow, queue_membership_frames=sorted({f for f, _ in queues}),
        exact_queue_missing_secondary=sum(q['secondary_missing'] > 0 for _, q in queues.values()),
        exact_queue_duplicates=sum(q['duplicate'] > 0 for _, q in queues.values()),
        co_submitted_same_area=candidates,
        coincident_producer_candidates=sum(bool(r['coincident_producer_keys']) for r in candidates),
        region_frames=sorted({r['frame'] for r in regions}),
        region_eye_pairs=sorted({(r['frame'], r['eye']) for r in regions}),
        player_frame_receipts=sorted(player_frames),
        clipped_regions=[r for r in regions if any(r['excluded_gl']) or r['depth_extent_mismatch']],
        player_slots=players,
        eye_light_selections=lights, eye_light_pairs=eye_light_pairs(lights),
        eye_light_cause='not established; scratch may be newer than selected bank; recorded override is not raster execution',
        visual_cause='not established; match actual primitive/raster evidence and headset framing')


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('log', type=Path)
    p.add_argument('--frame', type=int, action='append')
    p.add_argument('--require-new', action='store_true', help='require new queue, region and player frame markers')
    p.add_argument('--require-eye-light', type=int, choices=(0, 1),
                   help='require complete matched eye-light selection pairs and this opt-in mode (receipt gate, not raster acceptance)')
    a = p.parse_args()
    report = analyze(a.log.read_text(encoding='utf-8', errors='replace'), set(a.frame) if a.frame else None)
    if a.require_new:
        for tag in ('DVR_WORLD_VISUAL_QUEUE', 'DVR_VISUAL_REGION', 'DVR_WORLD_VISUAL_PLAYER_FRAME'):
            if not report['receipts'].get(tag):
                report['errors'].append(f'missing required {tag}')
        for f in a.frame or ():
            if f not in report['queue_membership_frames']:
                report['errors'].append(f'{f}: missing exact queue membership')
            if f not in report['player_frame_receipts']:
                report['errors'].append(f'{f}: missing player frame receipt')
            if not all((f, e) in report['region_eye_pairs'] for e in (0, 1)):
                report['errors'].append(f'{f}: missing applied region receipt for both eyes')
    if a.require_eye_light is not None:
        require_eye_light(report, a.require_eye_light, a.frame)
    print(json.dumps(report, indent=2))
    return 1 if report['errors'] or report['invalid_queue_receipts'] or report['overflow'] else 0


if __name__ == '__main__':
    raise SystemExit(main())
