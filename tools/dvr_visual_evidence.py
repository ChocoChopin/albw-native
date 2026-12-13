#!/usr/bin/env python3
"""Read-only analysis of actual consecutive native stereo capture receipts.

Metrics locate frames for visual inspection; they cannot certify continuity
or infer a clear color from a dominant color. No timing data is consulted.
"""
import argparse
import collections
import hashlib
import json
from pathlib import Path
import re


PAIR = re.compile(r'^DVR_VISUAL_PAIR: f=(\d+) pair=(\d+) valid=(\d+) '
                  r'ids=(\d+)/(\d+) serial=(\d+)/(\d+) tex=(\d+)/(\d+) '
                  r'size=(\d+)x(\d+) dump=(\d+)/(\d+)$')


def pam(path):
    with path.open('rb') as f:
        if f.readline().strip()!=b'P7':raise ValueError(f'{path}: not PAM')
        fields={}
        for _ in range(16):
            line=f.readline().strip()
            if line==b'ENDHDR':break
            k,v=line.split(None,1);fields[k]=v
        else:raise ValueError(f'{path}: missing ENDHDR')
        w,h,d,maximum=(int(fields[k]) for k in (b'WIDTH',b'HEIGHT',b'DEPTH',b'MAXVAL'))
        if not (w>0 and h>0 and w*h<=104000 and d==4 and maximum==255):
            raise ValueError(f'{path}: unsupported native RGBA capture')
        raw=f.read(w*h*d+1)
        if len(raw)!=w*h*d:raise ValueError(f'{path}: wrong payload length')
    return w,h,raw


def metrics(raw,clear):
    n=len(raw)//4
    rgb=collections.Counter(raw[i:i+3] for i in range(0,len(raw),4))
    dominant,count=rgb.most_common(1)[0]
    return dict(sha256=hashlib.sha256(raw).hexdigest(),dominant_rgb=list(dominant),
                dominant_fraction=count/n,alpha_nonzero=sum(x!=0 for x in raw[3::4])/n,
                mean_rgb=[sum(raw[c::4])/n for c in range(3)],
                exact_clear_fraction=rgb.get(bytes(clear),0)/n if clear is not None else None)


def change(a,b):
    if len(a)!=len(b):raise ValueError('image extent changed')
    n=len(a)//4;total=strong=changed=0
    for i in range(0,len(a),4):
        d0,d1,d2=(abs(a[i+c]-b[i+c]) for c in range(3))
        total+=d0+d1+d2;changed+=(d0+d1+d2)!=0;strong+=max(d0,d1,d2)>=32
    return dict(mean_abs_rgb=total/(3*n),changed_fraction=changed/n,strong_fraction=strong/n)


def analyze(folder, log, first,last,clear=None):
    if first<0 or last<first or last-first>=120:raise ValueError('invalid inclusive window')
    receipts={};state=collections.defaultdict(collections.Counter);errors=[]
    for line in log.splitlines():
        m=PAIR.fullmatch(line.strip())
        if m:
            row=tuple(map(int,m.groups()));f=row[0]
            if first<=f<=last:
                if f in receipts:errors.append(f'duplicate pair receipt {f}')
                receipts[f]=row
        elif line.startswith(('DVR_WORLD_VISUAL_','DVR_VISUAL_CLEAR','DVR_VISUAL_TRANSFER','DVR_VISUAL_DRAW','DVR_VISUAL_OVERLAY','DVR_SHADOW_GATE_STATE','DVR_SHADOW_CASTER')):
            tag,_,rest=line.partition(':')
            match=re.search(r'\bf=(\d+)\b',rest)
            if match:state[int(match[1])][tag]+=1
    rows=[];previous=None;previous_raw={};previous_previous={}
    for f in range(first,last+1):
        row=receipts.get(f)
        if row is None:errors.append(f'missing pair receipt {f}');previous=None;previous_raw.clear();previous_previous.clear();continue
        _,pair,valid,li,ri,ls,rs,lt,rt,w,h,ld,rd=row
        if not (valid==ld==rd==1 and li!=ri and ls>0 and rs>0 and ls!=rs and lt>0 and rt>0 and lt!=rt):
            errors.append(f'invalid stereo pair or dump {f}')
        if previous and not (pair==previous[1]+1 and ls>previous[5] and rs>previous[6]):
            errors.append(f'nonconsecutive pair or stale serial at {f}')
        report=dict(frame=f,pair=pair,serial=[ls,rs],size=[w,h],state=dict(state[f]),eyes={})
        current={}
        for eye in ('left','right'):
            path=folder/f'dvr-visual-{f:08d}-{eye}.pam'
            try:
                iw,ih,raw=pam(path)
                if (iw,ih)!=(w,h):raise ValueError('image dimensions disagree with receipt')
                current[eye]=raw
                out=metrics(raw,clear)
                if eye in previous_raw:out['from_previous']=change(previous_raw[eye],raw)
                if eye in previous_previous:out['two_frame_span']=change(previous_previous[eye],raw)
                report['eyes'][eye]=out
            except (ValueError,OSError,KeyError) as exc:errors.append(f'{f} {eye}: {exc}')
        if len(current)==2 and current['left']==current['right']:
            report['eyes_identical']=True # informative, not automatically a failure
        rows.append(report);previous=row;previous_previous=previous_raw;previous_raw=current
    # A one-frame excursion often has two large adjacent changes but a
    # much smaller two-frame span. This is only a candidate ranking;
    # camera movement, animation, and intended transitions can score highly.
    candidates=[]
    for a,b in zip(rows,rows[1:]):
        if b['frame']!=a['frame']+1:continue
        scores={}
        for eye in ('left','right'):
            x=a['eyes'].get(eye,{}).get('from_previous');y=b['eyes'].get(eye,{}).get('from_previous');z=b['eyes'].get(eye,{}).get('two_frame_span')
            if x and y and z:scores[eye]=max(0.,min(x['mean_abs_rgb'],y['mean_abs_rgb'])-z['mean_abs_rgb'])
        if len(scores)==2:candidates.append(dict(frame=a['frame'],scores=scores,both=min(scores.values())))
    candidates.sort(key=lambda r:r['both'],reverse=True)
    return dict(window=[first,last],capture_complete=not errors and len(rows)==last-first+1,
                errors=errors,visual_acceptance='manual review required',clear_rgb=clear,
                frames=rows,transient_candidates=candidates[:12])


def compare_shadow(candidate,legacy):
    """Inspect the two real native-pair A/B runs; never certify from counts."""
    a,b=(json.loads((p/'result.json').read_text(encoding='utf-8')) for p in (candidate,legacy))
    errors=[]
    if (a.get('visual_case'),b.get('visual_case'))!=('shadow-candidate','shadow-legacy'):
        errors.append('expected candidate and legacy cases')
    for key in ('build','save_fixture','fixture_layout_sha256','scene','point','inspection_camera','actors','render_options'):
        if key not in a or key not in b or a[key]!=b[key]:errors.append(f'unmatched {key}')
    for r,expected in ((a,'0'),(b,'1')):
        if r.get('status')!='smoke_pass' or not r.get('inspection_camera_verified'):
            errors.append(f'{r.get("visual_case")}: case or camera not confirmed')
        if r.get('visual_options',{}).get('ALBW_DVR_SHADOW_RANGE_LEGACY')!=expected:
            errors.append(f'{r.get("visual_case")}: wrong range switch')
    rasters={};targets={}
    for name,p in (('candidate',candidate),('legacy',legacy)):
        log=(p/'visual-trace.txt').read_text(encoding='utf-8',errors='replace')
        rasters[name]=[l for l in log.splitlines() if l.startswith('DVR_SHADOW_RASTER: f=3600 ')]
        targets[name]=[l for l in log.splitlines() if l.startswith('DVR_SWEEP_DRAW: f=3600 ') and re.search(r'\bmodel=(Danpei|PriestGirl)\b',l)]
        if len(rasters[name])!=2:errors.append(f'{name}: expected two raster receipts at f3600')
        if not targets[name]:errors.append(f'{name}: target actor draw not observed at f3600')
    eyes={}
    for eye in ('left','right'):
        try:
            aw,ah,ar=pam(candidate/f'dvr-native-{eye}.pam');bw,bh,br=pam(legacy/f'dvr-native-{eye}.pam')
            if (aw,ah)!=(bw,bh):raise ValueError('different dimensions')
            darkened=[]
            for i in range(0,len(ar),4):
                if sum(br[i:i+3])-sum(ar[i:i+3])>=24:darkened.append(i//4)
            box=[min(i%aw for i in darkened),min(i//aw for i in darkened),max(i%aw for i in darkened),max(i//aw for i in darkened)] if darkened else None
            eyes[eye]=dict(change(ar,br),darkened_pixels=len(darkened),darkened_bbox=box,
                           candidate_sha256=hashlib.sha256(ar).hexdigest(),legacy_sha256=hashlib.sha256(br).hexdigest())
        except (ValueError,OSError,KeyError) as exc:errors.append(f'{eye}: {exc}')
    return dict(comparison_complete=not errors,errors=errors,raster_receipts=rasters,target_draws=targets,
                eyes=eyes,visual_acceptance='manual inspection of the actor ground-contact shadow required')


def self_test():
    import tempfile
    with tempfile.TemporaryDirectory() as tmp:
        folder=Path(tmp);lines=[]
        for i,f in enumerate((10,11,12)):
            lines.append(f'DVR_VISUAL_PAIR: f={f} pair={f+1} valid=1 ids=1/4 serial={3*i+1}/{3*i+2} tex=6/7 size=2x1 dump=1/1')
            for eye in ('left','right'):
                p=bytes([0,0,255,255])*2 if i==1 else bytes([10,20,30,255])*2
                (folder/f'dvr-visual-{f:08d}-{eye}.pam').write_bytes(b'P7\nWIDTH 2\nHEIGHT 1\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n'+p)
        log='\n'.join(lines);r=analyze(folder,log,10,12,[0,0,255])
        assert r['capture_complete'] and r['transient_candidates'][0]['frame']==11
        assert r['frames'][1]['eyes']['left']['exact_clear_fraction']==1
        assert not analyze(folder,log+'\n'+lines[0],10,12)['capture_complete']
        assert not analyze(folder,log.replace('serial=4/5','serial=1/2'),10,12)['capture_complete']
        (folder/'dvr-visual-00000011-right.pam').unlink()
        assert not analyze(folder,log,10,12)['capture_complete']
        case_dirs=[]
        for name,switch,pixel in (('shadow-candidate','0',10),('shadow-legacy','1',30)):
            p=folder/name;p.mkdir();case_dirs.append(p)
            case=dict(visual_case=name,status='smoke_pass',inspection_camera_verified=True,
                      build={'albw':'test'},save_fixture={},fixture_layout_sha256='test',scene='FieldLight11',point=1,
                      inspection_camera={'pose':[0,0,1.5],'target':[-9.8,1,-56.5]},actors=[],render_options={},
                      visual_options={'ALBW_DVR_SHADOW_RANGE_LEGACY':switch})
            (p/'result.json').write_text(json.dumps(case))
            (p/'visual-trace.txt').write_text('DVR_SHADOW_RASTER: f=3600 ordinal=0\nDVR_SHADOW_RASTER: f=3600 ordinal=1\nDVR_SWEEP_DRAW: f=3600 model=Danpei mesh=0\n')
            for eye in ('left','right'):
                (p/f'dvr-native-{eye}.pam').write_bytes(b'P7\nWIDTH 2\nHEIGHT 1\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n'+bytes([pixel,pixel,pixel,255])*2)
        pair=compare_shadow(*case_dirs)
        assert pair['comparison_complete'] and pair['eyes']['left']['darkened_pixels']==2
        case['fixture_layout_sha256']='different';(case_dirs[1]/'result.json').write_text(json.dumps(case))
        assert not compare_shadow(*case_dirs)['comparison_complete']
    print('visual evidence self-test: excursion, duplicate/stale/missing eye and matched/unmatched shadow A/B verified')


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--self-test',action='store_true')
    p.add_argument('--folder',type=Path);p.add_argument('--log',type=Path)
    p.add_argument('--frames',type=int,nargs=2);p.add_argument('--clear-rgb',type=int,nargs=3)
    p.add_argument('--shadow-pair',type=Path,nargs=2,metavar=('CANDIDATE','LEGACY'))
    args=p.parse_args()
    if args.self_test:self_test();return 0
    if args.shadow_pair:
        r=compare_shadow(*args.shadow_pair)
        print(json.dumps(r,indent=2));return 0 if r['comparison_complete'] else 1
    if not (args.folder and args.log and args.frames):p.error('folder, log and inclusive frames are required')
    if args.clear_rgb is not None and any(not 0<=x<=255 for x in args.clear_rgb):p.error('clear RGB must be byte values')
    r=analyze(args.folder,args.log.read_text(encoding='utf-8',errors='replace'),*args.frames,args.clear_rgb)
    print(json.dumps(r,indent=2));return 0 if r['capture_complete'] else 1


if __name__=='__main__':raise SystemExit(main())
