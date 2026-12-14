#!/usr/bin/env python3
"""Verify whole missing crown components at the original FL9/10 boundary.

The source of a crown is established by translated full templates, retained
lower layers, exact subsets in its own authored low LOD, and lack of competing
canonical/adjacent low surfaces. This is not a textured optical comparison.
No original assets or derived vertex payloads are written.
"""
from collections import Counter
from pathlib import Path
import argparse
import hashlib
import math
import re

import dvr_tree_authored_audit as geo
import dvr_tree_boundary_audit as boundary
import dvr_tree_component_scan as scan
import dvr_tree_orphan_audit as orphan
import dvr_tree_payload_audit as payload
from dvr_tree_source_only_recovery import TABLE_SHA, ranges
from event_catalog import byaml

ASSETS = (
    ('FieldLight9',0xf036ddd9,'fld_o_11',0,12,(-80.,0.,-48.)),
    ('FieldLight10',0xf66ab3ca,'fld_o_12',6,15,(-48.,0.,-48.)),
    ('FieldLight10',0x947fdb3a,'fld_o_11_low',0,77,(-80.,0.,-48.)),
    ('FieldLight9',0xd150c81b,'fld_o_12_low',4,81,(-48.,0.,-48.)),
)
CROWNS=((8076,1019,72,8201,8736,-3.),(8873,1159,58,9109,9124,3.))
EPS=.001


def bounds(ts):
    return tuple(tuple(f(p[i] for t in ts for p in t) for i in range(3)) for f in (min,max))


def overlap(a,b,pad):
    return all(a[0][i]<=b[1][i]+pad and b[0][i]<=a[1][i]+pad for i in range(3))


def unit_normal(t):
    n=geo.cross(geo.sub(t[1],t[0]),geo.sub(t[2],t[0]));m=math.sqrt(geo.dot(n,n))
    return tuple(x/m for x in n) if m>1e-7 else None


def cross2(a,b):return a[0]*b[1]-a[1]*b[0]


def clipped_area(t,u):
    """Area in 2D after clipping one triangle by the three half-planes."""
    orientation=1 if cross2(geo.sub(u[1],u[0]),geo.sub(u[2],u[0]))>0 else -1
    poly=list(t)
    for a,b in zip(u,u[1:]+u[:1]):
        if not poly:return 0.
        edge=geo.sub(b,a);out=[]
        for p,q in zip(poly,poly[1:]+poly[:1]):
            dp=orientation*cross2(edge,geo.sub(p,a));dq=orientation*cross2(edge,geo.sub(q,a))
            if dp>=0:out.append(p)
            if (dp>=0)!=(dq>=0):
                w=dp/(dp-dq);out.append(tuple(x+w*(y-x) for x,y in zip(p,q)))
        poly=out
    return abs(sum(cross2(p,q) for p,q in zip(poly,poly[1:]+poly[:1])))*.5


def coincident_area(t,u,n,m):
    # Ignore intentionally intersecting noncoplanar neighboring crowns;
    # reject competing coplanar surfaces even with changed triangulation or
    # reversed winding. Check both planes, not just a normal similarity.
    if abs(geo.dot(n,m))<.99999:return 0.
    if max(abs(geo.dot(geo.sub(p,t[0]),n)) for p in u)>EPS:return 0.
    if max(abs(geo.dot(geo.sub(p,u[0]),m)) for p in t)>EPS:return 0.
    axis=max(range(3),key=lambda i:abs(n[i]));project=lambda q:tuple(x for i,x in enumerate(q) if i!=axis)
    return clipped_area(tuple(map(project,t)),tuple(map(project,u)))/abs(n[axis])


def self_test():
    t=((0.,0.,0.),(1.,0.,0.),(0.,0.,1.));n=unit_normal(t)
    for u in (t,t[::-1],((0.,0.,0.),(.5,0.,0.),(0.,0.,.5))):
        expected=.125 if u[1][0]==.5 else .5
        assert abs(coincident_area(t,u,n,unit_normal(u))-expected)<1e-9
    u=tuple(geo.add(p,(0.,.1,0.)) for p in t)
    assert not coincident_area(t,u,n,unit_normal(u))
    u=tuple(geo.add(p,(2.,0.,0.)) for p in t)
    assert not coincident_area(t,u,n,unit_normal(u))


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--rom',type=Path,default=geo.ROM)
    ap.add_argument('--table',type=Path,default=geo.ROOT/'native-tree-sweep/component-scan/components.tsv')
    ap.add_argument('--print-rule',action='store_true')
    args=ap.parse_args();self_test()
    assert hashlib.sha256(args.table.read_bytes()).hexdigest()==TABLE_SHA
    tiles=boundary.load_tiles(boundary.REPO/'native/runtime/field_areas.h')
    files=dict(geo.romfs_files(str(args.rom)))
    refs=[r.split('\t') for r in geo.TABLE.read_text().splitlines() if r.startswith('mesh\t')]
    loaded=[]
    for area,key,name,mesh,unq,shift in ASSETS:
        arch='Archive/'+area+'.szs';raw=geo.sarc_asset(files[arch](),key)
        row,=[r for r in refs if r[1:5]==[arch,f'{key:08x}',name,str(mesh)]]
        obj,=[o for o in byaml(files['World/Byaml/'+area+'_stage.byaml']())['Objs'] if o.get('NME')==name]
        assert obj['UNQ']==unq and tuple(obj['SRT'][:6])==(1.,1.,1.,0.,0.,0.)
        tile=tiles[area];s=obj['SRT'];assert math.dist(shift,(tile['x']+s[6],s[7],tile['z']+s[8]))<1e-5
        tri,nv=geo.decode(raw,name,mesh,'m_o_TreeLight');groups=scan.groups(tri)
        assert (len(tri),nv,len(groups))==(int(row[9]),int(row[7]),int(row[12]))
        loaded.append((raw,tri,groups,shift,payload.material_state(raw,name,mesh,'m_o_TreeLight')))
    a,b,al,bl=loaded
    assert a[4]==b[4]==al[4]==bl[4]
    world=lambda ts,sh:[tuple(geo.add(p,sh) for p in t) for t in ts if orphan.nondeg(t)]
    ordinal={id(t):i for i,t in enumerate(a[1])};chosen=[]
    other=world(b[1],b[3])+world(bl[1],bl[3])
    # The adjacent-stage fallback inventory can contain low assets from
    # outside the two selected high sources. Check every actual low tree
    # placement in the four landmark-adjacent stages, not a name-only guess.
    # A repeated original member with identical placement is checked once.
    # Own low is the known subset and is subject to existing suppression.
    checked={(ASSETS[3][1],ASSETS[3][2],ASSETS[3][5],hashlib.sha256(bl[0]).digest())}
    for area in ('FieldLight9','FieldLight10','FieldLight16','FieldLight17'):
        tile=tiles[area];arch='Archive/'+area+'.szs'
        for obj in byaml(files['World/Byaml/'+area+'_stage.byaml']())['Objs']:
            name=obj.get('NME','')
            if not name.startswith('fld_o_') or not name.endswith('_low'):continue
            for r in refs:
                if r[1]!=arch or r[3]!=name or r[5]!='m_o_TreeLight':continue
                assert tuple(obj['SRT'][:6])==(1.,1.,1.,0.,0.,0.)
                shift=(tile['x']+obj['SRT'][6],obj['SRT'][7],tile['z']+obj['SRT'][8])
                key=int(r[2],16);raw=geo.sarc_asset(files[arch](),key)
                if name=='fld_o_11_low':
                    assert raw==al[0] and math.dist(shift,al[3])<1e-5
                    continue
                ident=(key,name,shift,hashlib.sha256(raw).digest())
                if ident in checked:continue
                checked.add(ident)
                ts,nv=geo.decode(raw,name,int(r[4]),r[5]);assert (len(ts),nv)==(int(r[9]),int(r[7]))
                other.extend(world(ts,shift))
    print('distinct non-own adjacent low placements checked',len(checked),flush=True)
    other=[(t,bounds([t]),unit_normal(t)) for t in other]
    for group,low_group,low_count,lower,middle,dz in CROWNS:
        ts=a[2][group];d=scan.describe(ts,tiles['FieldLight9']);assert not d['own'] and d['count']==112
        centre=lambda d:tuple((x+y)*.5 for x,y in zip(d['lo'],d['hi']))
        x,y,z=centre(d)
        for g in (lower,middle):
            layer=scan.describe(a[2][g],tiles['FieldLight9']);lx,ly,lz=centre(layer)
            assert layer['own'] and abs(x-lx)<.25 and abs(z-lz)<.25 and ly<y
        assert 16.<(d['lo'][0]+d['hi'][0])*.5<16.05
        key=lambda ts,sh,scale:Counter(scan.oriented_key(t,sh,scale) for t in ts if orphan.nondeg(t))
        for template,dx in ((8457,4.5),(8684,1.5)):
            assert scan.describe(a[2][template],tiles['FieldLight9'])['own']
            assert key(ts,(0,0,0),1000.)==key(a[2][template],(dx,0,dz),1000.)
        full=key(ts,a[3],10000.);low=key(al[2][low_group],al[3],10000.)
        assert sum(low.values())==low_count and low<=full
        for scale in (1000.,10000.):
            assert not(key(ts,a[3],scale)&key(b[1],b[3],scale))
            assert not(key(ts,a[3],scale)&key(bl[1],bl[3],scale))
        wt=world(ts,a[3]);bb=bounds(wt)
        # The complete canonical component inventory proves FL10 is the only
        # OTHER canonical source capable of overlap here. Re-decode it above;
        # the native FL10 low asset is checked separately as well.
        near=set()
        for line in args.table.read_text().splitlines():
            if not line.startswith('component\t'):continue
            r=line.split('\t');area=Path(r[1]).stem;tile=tiles[area]
            if tile['course'] or area=='FieldLight9':continue
            shift=(tile['x'],0.,tile['z']);box=tuple(geo.add(tuple(map(float,r[i:i+3])),shift) for i in (7,10))
            if overlap(bb,box,EPS+.001):near.add(area)
        assert near=={'FieldLight10'},near
        pairs=0;max_area=0.
        for t in wt:
            tb=bounds([t]);n=unit_normal(t)
            for u,ub,m in other:
                if overlap(tb,ub,EPS):
                    pairs+=1;max_area=max(max_area,coincident_area(t,u,n,m))
        assert max_area<1e-7,(group,pairs,max_area)
        chosen.extend(ordinal[id(t)] for t in ts if orphan.nondeg(t))
        print('crown',group,'faces',len(wt),'own low subset',low_count,'other near triangle pairs',pairs,'max coplanar area',max_area,flush=True)
    chosen.sort();assert len(chosen)==len(set(chosen))==224
    rs=ranges(chosen);raw=a[0];fp=orphan.fingerprint(raw)
    if args.print_rule:
        print('ranges',rs,'bytes',len(raw),'fingerprint',hex(fp))
    else:
        source=(boundary.REPO/'native/runtime/neighbour_terrain.c').read_text()
        body=re.search(r'nt_crown_light9\[\]\s*=\s*\{(.*?)\};',source,re.S)[1]
        assert rs==[(int(x),int(y)) for x,y in re.findall(r'\{(\d+),(\d+)\}',body)]
        assert f'{{"FieldLight9","fld_o_11",{len(raw)},UINT64_C(0x{fp:016x}),0,224,' in source
        old=re.search(r'nt_source_only_light9\[\]\s*=\s*\{(.*?)\};',source,re.S)[1]
        assert not set(chosen)&{i for x,y in re.findall(r'\{(\d+),(\d+)\}',old) for i in range(int(x),int(y))}
    spans=orphan.index_spans(raw,'fld_o_11',0);assert len(spans)==len(a[1])
    cut=bytearray(raw)
    for ts in a[2].values():
        d=scan.describe(ts,tiles['FieldLight9'])
        if d and not d['own']:
            for t in ts:
                off,w=spans[ordinal[id(t)]];cut[off+w:off+3*w]=raw[off:off+w]*2
    repaired=bytearray(cut);allowed=set()
    for i in chosen:
        off,w=spans[i];assert cut[off:off+3*w]==raw[off:off+w]*3
        assert len({raw[off+j*w:off+(j+1)*w] for j in range(3)})==3
        repaired[off:off+3*w]=raw[off:off+3*w];allowed.update(range(off,off+3*w))
    changed={i for i,(x,y) in enumerate(zip(cut,repaired)) if x!=y}
    assert changed and changed<=allowed
    print('PASS: 224 exact original crown faces; changed',len(changed),'index bytes, no competing tested canonical/adjacent low surface.')


if __name__=='__main__':main()
