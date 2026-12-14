#!/usr/bin/env python3
"""Source-only detached pose reference for three exact Kakariko wait assets.

No guest pointers, actor calls, native animator writes, flag evaluation or
material changes. Source name binding and bind SRT are reference inputs, not
observations of the live selected animation or native skinning matrices.
"""
import bisect
import argparse
import hashlib
import json
import math
import struct
from dataclasses import dataclass

from dvr_tree_authored_audit import ROM, ROOT, bones, fp, relocated, span, u16, u32
from dvr_tree_resource_audit import sarc
from dvr_map_animation_audit import declarations
from dvr_map_texture_dependency_audit import inspect
from dvr_stage_factory_audit import factory_map
from dvr_tomb_continuity_audit import identity_proof, require
from event_catalog import byaml, romfs_files


# profile: source model, exact archive member, bytes, SHA256, duration,
# bones, materials, channels, name-unmatched channels, dynamic curves
ASSETS = {
    442: ('KakarikoGirl', 0x2a96c451, 98196, '0f1787da5dea711a47fc98092d388c5c3841751f048de9fd530cdb1474337173', 59, 18, 3, 18, 1, 45),
    443: ('KakarikoBoy', 0x8fd7de55, 88064, '0933d69f34edea0bc7f9a10efeaf3ca3f5aad7ce6ffb45f6ad56a493e97b7632', 100, 16, 2, 22, 6, 39),
    403: ('NpcSoldier', 0x91d5dab5, 141720, 'e5083d1426a5214b43b83ee26039bf916be12152441f7ca3eb4f0b9cb1a1a81b', 72, 16, 3, 24, 8, 32),
}
PLACEMENTS = {260:(442,(4,4,310,235)), 288:(442,(4,0,235,0)),
              415:(442,(4,4,210,310)), 255:(443,(4,0,210,0)),
              286:(403,(4,0,210,0))}
GROUPS = ((0x70000,0x40,0x0c),(0x380000,0x200,0x18),(0x1c00000,0x2000,0x24))


def finite(values):
    require(all(math.isfinite(x) for x in values), 'Non-finite source value')


@dataclass(frozen=True)
class Curve:
    keys: tuple

    def value(self, frame):
        require(math.isfinite(frame), 'Non-finite sample time')
        if frame <= self.keys[0][0]: return self.keys[0][1]
        if frame >= self.keys[-1][0]: return self.keys[-1][1]
        i = bisect.bisect_right(self.keys, (frame, math.inf, math.inf))-1
        t0,v0,s0 = self.keys[i]; t1,v1,s1 = self.keys[i+1]
        dt = frame-t0; u = dt/(t1-t0)
        # Mathematical form of EU003E1A04, not native float32 cache parity.
        return v0+(v0-v1)*(2*u-3)*u*u+dt*(u-1)*((u-1)*s0+u*s1)

    def verify(self):
        for t,v,_ in self.keys:
            require(self.value(t)==v, 'Authored key mismatch')
        for (t0,v0,s0),(t1,v1,s1) in zip(self.keys,self.keys[1:]):
            for u in (0.125,0.5,0.875):
                d=t1-t0
                expected=(2*u**3-3*u*u+1)*v0+(u**3-2*u*u+u)*d*s0+(-2*u**3+3*u*u)*v1+(u**3-u*u)*d*s1
                require(math.isclose(self.value(t0+u*d),expected,rel_tol=1e-10,abs_tol=1e-10), 'Hermite basis mismatch')


def read_curve(b,p,duration):
    span(b,p,0x24)
    require(fp(b,p,2)==(0.,float(duration)) and tuple(b[p+8:p+10])==(0,0)
            and tuple(b[p+0x0c:p+0x0e])==(2,3), 'Unsupported curve interval or mode')
    n=u16(b,p+0xe); require(2<=n<=1024,'Unsupported key count')
    off=u32(b,p+0x20); span(b,off,12*n)
    k=tuple(fp(b,off+12*i,3) for i in range(n))
    finite(x for row in k for x in row)
    require(k[0][0]==0 and k[-1][0]==duration and all(a[0]<z[0] for a,z in zip(k,k[1:])), 'Unexpected key domain')
    curve=Curve(k); curve.verify(); return curve


def rejected(fn):
    try: fn()
    except ValueError: return
    raise ValueError('Negative control unexpectedly admitted')


def curve_rejections(b,p,duration):
    """Exercise decoder rejection with copies of actual relocated curve bytes."""
    keys=u32(b,p+0x20)
    controls=((p+0xd,b'\xff'),(p+8,b'\x01'),(p,struct.pack('<f',1.)),
              (p+0xe,b'\x00\x00'),(p+0x20,struct.pack('<I',len(b))),
              (keys+4,struct.pack('<f',math.nan)),(keys+12,struct.pack('<f',0.)))
    for off,value in controls:
        bad=bytearray(b); bad[off:off+len(value)]=value
        rejected(lambda:read_curve(bad,p,duration))
    return len(controls)


def matrices(parents,srts):
    world=[]
    for i,(parent,srt) in enumerate(zip(parents,srts)):
        s=srt[:3]; rx,ry,rz=srt[3:6]; t=srt[6:9]
        cx,cy,cz=map(math.cos,(rx,ry,rz)); sx,sy,sz=map(math.sin,(rx,ry,rz))
        r=((cy*cz,sx*sy*cz-cx*sz,cx*sy*cz+sx*sz),
           (cy*sz,sx*sy*sz+cx*cz,cx*sy*sz-sx*cz),(-sy,sx*cy,cx*cy))
        loc=tuple(tuple(r[row][col]*s[col] for col in range(3))+(t[row],) for row in range(3))
        if parent>=0:
            require(parent<i,'Unsupported skeleton order')
            p=world[parent]
            loc=tuple(tuple(sum(p[row][k]*loc[k][col] for k in range(3))+(p[row][3] if col==3 else 0) for col in range(4)) for row in range(3))
        else: require(parent==-1,'Unsupported parent sentinel')
        finite(v for row in loc for v in row); world.append(loc)
    return tuple(world)


@dataclass(frozen=True)
class Pose:
    duration: int
    parents: tuple
    bind: tuple
    channels: tuple  # (bone index, nine immutable optional scalar values/curves)

    def sample(self,frame):
        require(math.isfinite(frame) and 0<=frame<=self.duration,'Invalid sample time')
        s=[list(r) for r in self.bind]
        for i,tracks in self.channels:
            if i is None: continue  # source-only unmatched channel; never guess
            for j,v in enumerate(tracks):
                if v is not None: s[i][j]=v.value(frame) if isinstance(v,Curve) else v
        return matrices(self.parents,s)

    def frame_for_tick(self,tick):
        # Unit-rate source loop: advance past end, then subtract duration.
        # This is an illustrative independent clock, not native slot time.
        require(isinstance(tick,int) and not isinstance(tick,bool) and tick>=0,'Invalid detached tick')
        return 0 if tick==0 else (tick-1)%self.duration+1


def maxdiff(a,b):
    return max(abs(x-y) for m,n in zip(a,b) for r,s in zip(m,n) for x,y in zip(r,s))


def mul(a,b):
    return tuple(tuple(sum(a[i][k]*b[k][j] for k in range(3))+(a[i][3] if j==3 else 0) for j in range(4)) for i in range(3))


def palette_reference(b,m,sk,pose,raw):
    """Exact source palette indices; numeric source matrices, not live state.

    Follows the ordinary 005683D0 path (not a live visible-list decision).
    Uses the original inverse-bind bytes for smooth palettes; rigid uses the
    composed source pose. Reports bind residual rather than assuming identity.
    """
    nb=len(pose.bind); ib=[]
    for i in range(nb):
        v=fp(b,sk+i*0x64+0x2c,12); finite(v)
        ib.append(tuple(v[j:j+4] for j in (0,4,8)))
    bind=matrices(pose.parents,pose.bind)
    ident=((1.,0.,0.,0.),(0.,1.,0.,0.),(0.,0.,1.,0.))
    mesh,n=struct.unpack_from('<2I',b,m+0x40); span(b,mesh,0x38*n)
    mats=inspect(raw); src=mats['models'][0]['materials']; tex=mats['textures']
    rows=[]; smooth_bones=set(); all_bones=set()
    for i in range(n):
        q=mesh+0x38*i; mi=u16(b,q); require(mi<len(src),'Invalid mesh material')
        subs,count=struct.unpack_from('<2I',b,q+0x10); span(b,subs,count*0x34)
        for j in range(count):
            sm=subs+j*0x34; kind=b[sm]; nn=u16(b,sm+2)
            require(kind in (0,1,2,3) and nn<=20,'Unsupported palette')
            nn=nn if kind&3 else 1
            require(nn>0,'Empty palette'); ids=tuple(u16(b,sm+4+2*k) for k in range(nn))
            require(all(k<nb for k in ids),'Palette bone outside skeleton')
            all_bones.update(ids)
            if kind&1: smooth_bones.update(ids)
            rows.append(dict(mesh=i,submesh=j,node=u16(b,q+4),material=mi,kind=kind,bones=ids))
    require(rows,'Missing mesh palette inventory')
    def palettes(frame):
        w=pose.sample(frame)
        return tuple(mul(w[k],ib[k]) if r['kind']&1 else w[k] for r in rows for k in r['bones'])
    first=palettes(0); delta=0.
    for frame in range(1,pose.duration+1):
        a=palettes(frame); require(a==palettes(frame),'Eye palette mismatch')
        finite(v for mat in a for row in mat for v in row)
        delta=max(delta,maxdiff(first,a))
    require(delta>0.001,'No source palette motion')
    # Name closure is static only; native draw may use substituted units.
    refs=[]
    for mat in src:
        for r in mat['refs']:
            candidates=[dict(name=t['name'],identity=t['identity']) for t in tex if t['name']==r['name']]
            refs.append(dict(material=mat['index'],unit=r['unit'],name=r['name'],source_unit_enabled=r['source_unit_enabled'],local_candidates=candidates))
    residual=max((maxdiff((mul(bind[k],ib[k]),),(ident,)) for k in smooth_bones),default=0.)
    return dict(meshes=n,submeshes=rows,referenced_bones=sorted(all_bones),smooth_bones=sorted(smooth_bones),
                bind_times_original_inverse_bind_max_residual=residual,
                max_source_palette_component_delta=delta,material_refs=refs,
                all_source_material_refs_local=all(len(r['local_candidates'])==1 for r in refs),
                scope='Numerical source palette reference for ordinary draw path; not live skinning, draw lists, texture overrides or raster')


def read_pose(raw,spec):
    name,_,size,digest,duration,nb,nm,nch,unmatched,ncurves=spec
    require(len(raw)==size and hashlib.sha256(raw).hexdigest()==digest,'Unexpected resource bytes')
    info=declarations(raw)
    require(info['models']==[dict(name=name,material_count=nm,bone_count=nb)],'Unexpected model')
    waits=[a for a in info['animations'] if a['section']=='skeletal_animations' and a['name']=='wait']
    require(len(waits)==1,'Missing unique source wait'); a=waits[0]
    require(a['frame_extent']==duration and int(a['header_flags'],16)&1 and len(a['elements'])==nch,'Unexpected wait declaration')
    b,c,_=relocated(raw); m=u32(b,u32(b,c)); sk,n=struct.unpack_from('<2I',b,m+0x70)
    require(n==nb,'Unexpected bone count'); span(b,sk,n*0x64)
    parents=tuple(struct.unpack_from('<h',b,sk+0x64*i+4)[0] for i in range(n))
    bind=tuple(fp(b,sk+0x64*i+8,9) for i in range(n))
    finite(v for row in bind for v in row)
    require(maxdiff(matrices(parents,bind),bones(b,m))<1e-12,'Bind reconstruction mismatch')
    tab=u32(b,c+8*12); p=u32(b,tab+4*a['index']); table,count=struct.unpack_from('<2I',b,p+0xc)
    require(count==nch,'Channel count mismatch'); span(b,table,4*count)
    channels=[]; used=set(); seen_names=set(); curves=[]; missing=[]; rejection_count=0
    for i,e in enumerate(a['elements']):
        q=u32(b,table+4*i); span(b,q,0x30); flags=int(e['flags'],16)
        require(e['kind']==4 and e['target'] not in seen_names,'Unsupported or duplicate channel')
        seen_names.add(e['target']); options=e['candidates']; idx=None
        if options:
            require(len(options)==1 and options[0]['model']==name and len(options[0]['indices'])==1,'Ambiguous source binding')
            idx=options[0]['indices'][0]; require(idx not in used and 0<=idx<n,'Duplicate or invalid bone index'); used.add(idx)
        else: missing.append(e['target'])
        tracks=[]
        for mask,const,off in GROUPS:
            for j in range(3):
                if flags&mask: v=None
                elif flags&(const<<j): v=fp(b,q+off+j*4,1)[0]; finite((v,))
                else:
                    ptr=u32(b,q+off+4*j); v=read_curve(b,ptr,duration)
                    if not curves: rejection_count+=curve_rejections(b,ptr,duration)
                    curves.append(v)
                tracks.append(v)
        channels.append((idx,tuple(tracks)))
    require(len(missing)==unmatched and len(curves)==ncurves,'Unexpected channel coverage')
    pose=Pose(duration,parents,bind,tuple(channels)); before=repr(pose); first=pose.sample(0)
    max_motion=0.; max_nonroot=0.
    for t in range(2*duration+1):
        frame=pose.frame_for_tick(t); left=pose.sample(frame); right=pose.sample(frame)
        require(left==right,'Eye sample divergence')
        max_motion=max(max_motion,maxdiff(first,left))
        max_nonroot=max(max_nonroot,maxdiff(first[1:],left[1:]))
        if t<duration: pose.sample(t+.5)
    require(pose.frame_for_tick(duration)==duration and pose.frame_for_tick(duration+1)==1,'Loop boundary error')
    require(repr(pose)==before and max_nonroot>0.001,'Pose mutation or no measured motion')
    for invalid in (-1.,duration+1.,math.nan,math.inf):
        rejected(lambda:pose.sample(invalid)); rejection_count+=1
    for invalid in (-1,0.5,True):
        rejected(lambda:pose.frame_for_tick(invalid)); rejection_count+=1
    rejected(lambda:read_pose(raw[:-1],spec)); rejection_count+=1
    return dict(model=name,sha256=digest,duration=duration,bones=nb,materials=nm,channels=nch,
                source_bound_bones=len(used),unmatched_channels=missing,curves=len(curves),keys=sum(len(k.keys) for k in curves),
                max_matrix_component_delta=max_motion,max_nonroot_matrix_component_delta=max_nonroot,
                loop_endpoint_matrix_delta=maxdiff(first,pose.sample(duration)),
                max_curve_endpoint_delta=max(abs(k.keys[0][1]-k.keys[-1][1]) for k in curves),
                sampled_tick_count=2*duration+1,eye_samples_equal=True,source_immutable=True,
                negative_controls=rejection_count,
                other_animations=[dict(name=x['name'],section=x['section']) for x in info['animations'] if x!=a],
                material_state='not sampled; requires actual live material and resource identity',
                palette_reference=palette_reference(b,m,sk,pose,raw),
                runtime_admitted=False)


def native_proof(code):
    w=lambda a:u32(code,a-0x100000)
    branches={0x4bc904:0x169a80,0x4bc914:0x168e9c,0x4bc934:0x169a80,0x4bc944:0x168e9c,
              0x4bc94c:0x4bf3f0,0x4bc958:0x4ceac8,0x4bc968:0x4bf84c,0x4bc974:0x4bdb84,
              0x169c50:0x10dbb4,0x169d04:0x10e3c4,0x169e1c:0x169344}
    for a,target in branches.items():
        v=w(a); require(v&0x0f000000==0x0b000000 and a+8+((v&0xffffff)-((v&0x800000)<<1))*4==target,'Native call mismatch')
    for v in (0x6dcf28,0x6d90fc):
        require(all(w(v+k)==x for k,x in {0x18:0x627d74,0x20:0x4bc9c0,0x24:0x4ecdc0,0x34:0x4bfcec,0x5c:0x4bcbb8}.items()),'NPC vtable mismatch')
    return dict(identity=identity_proof(code),calls={hex(a):hex(v) for a,v in branches.items()},
                listener_dispatch='00169A80 pending animation request can dispatch 0010DBB4; native clock is not render-only')


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--fixture',action='store_true',help='write source-derived identity/length fixture, not live admission proof')
    args=parser.parse_args()
    code=(ROOT/'albw-native/build/rom/eu_code.bin').read_bytes(); mapping,_=factory_map(code)
    files=dict(romfs_files(str(ROM))); stage=byaml(files['World/Byaml/FieldLight16_stage.byaml']())
    rows=[]
    for r in stage['Objs']:
        p=mapping.get(r['ID'],{}).get('profile'); unq=r['UNQ']
        if p not in ASSETS: continue
        require(PLACEMENTS.get(unq)==(p,tuple(r['FLG'])),'Unexpected source placement/predicate')
        rows.append(dict(unq=unq,profile=p,id=r['ID'],ser=r['SER'],srt=r['SRT'],flags=r['FLG'],active='unresolved'))
    require(len(rows)==len(PLACEMENTS) and {r['unq'] for r in rows}==set(PLACEMENTS),'Incomplete placement inventory')
    _,entries=sarc(files['Archive/FieldLight16.szs']()); results=[]
    for p,spec in ASSETS.items():
        raw,=[b for h,_,b in entries if h==spec[1]]
        results.append(dict(profile=p,member_hash=f'{spec[1]:08x}',**read_pose(raw,spec)))
    report=dict(scene='FieldLight16',placements=rows,native=native_proof(code),assets=results,
                scope='Numerical source pose reference only; no active animation, material binding, native skinning, raster or gameplay acceptance')
    out=ROOT/'native-scene-sweep/npc-detached-pose-audit.json'; data=json.dumps(report,indent=2)+'\n'
    tmp=out.with_suffix('.tmp'); tmp.write_text(data,encoding='utf-8'); tmp.replace(out)
    if args.fixture:
        # Explicit little-endian fields, no native pointers or live pose flags.
        payload=b''.join(struct.pack('<4H32s',r['profile'],r['unq'],r['ser'],ASSETS[r['profile']][4],bytes.fromhex(ASSETS[r['profile']][3])) for r in rows)
        fixture=out.with_name('npc-detached-pose-fixture.bin')
        fixture.write_bytes(payload); print('fixture SHA256',hashlib.sha256(payload).hexdigest(),len(payload))
    print(json.dumps(report,indent=2)); print('report SHA256',hashlib.sha256(out.read_bytes()).hexdigest())


if __name__=='__main__': main()
