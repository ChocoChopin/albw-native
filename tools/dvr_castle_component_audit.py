#!/usr/bin/env python3
"""Derive necessary constraints for an exterior castle inclination transform.

Exact original high/low placements, all mesh triangles, cross-material
position welds, and bidirectional point-on-triangle contacts. This is a
geometric rejection test, not evidence of a desired optical correction.
Contacts are lower-bound witnesses, not an exhaustive intersection test.
"""
from collections import Counter, defaultdict
import hashlib
import math
import argparse

import dvr_tree_authored_audit as geo
import dvr_tree_component_scan as scan
import dvr_tree_payload_audit as payload
import dvr_tree_boundary_audit as boundary
from dvr_tree_crown_recovery import bounds, overlap
from event_catalog import byaml

ASSETS=(
    ('FieldLight18',0x59a812da,'fld_o_1B',20,'50b55e1ac1fc10a0d2a5ef53c472811d02d2cb659844edbd408878b93c45fab8'),
    ('FieldLight17',0x9e5f962b,'fld_o_1B_low',12,'9c16356923f8e4be85bcde172a0410212dd7bb53fad856ac06a661ccf926c6e1'),
)
PLACEMENTS=(('FieldLight18','fld_o_1B',15),('FieldLight17','fld_o_1B_low',77),
            ('FieldLight19','fld_o_1B_low',40),('FieldLight21','fld_o_1B_low',151),('FieldLight22','fld_o_1B_low',39))
# Five principal components containing long inclined edges. Component IDs
# are from a single weld over ALL original meshes, not per-material groups.
GROUPS=((891,96,26.565,8),(1666,96,26.565,8),(1717,79,26.565,10),
        (1983,79,26.565,14),(2451,68,33.690,8))
EPS=.001


def point_contact(v,t):
    a,b,c=t;u=geo.sub(b,a);w=geo.sub(c,a);d=geo.sub(v,a);n=geo.cross(u,w);nn=geo.dot(n,n)
    if nn<1e-14 or abs(geo.dot(d,n))>EPS*math.sqrt(nn):return False
    uu=geo.dot(u,u);uw=geo.dot(u,w);ww=geo.dot(w,w);du=geo.dot(d,u);dw=geo.dot(d,w)
    det=uu*ww-uw*uw
    if det<=1e-14:return False
    x=(ww*du-uw*dw)/det;y=(uu*dw-uw*du)/det
    return min(x,y,1-x-y)>=-.0002


def self_test():
    t=((0.,0.,0.),(1.,0.,0.),(0.,0.,1.))
    assert point_contact((.2,0.,.3),t) and point_contact((0.,0.,0.),t)
    assert not point_contact((.8,0.,.8),t) and not point_contact((.2,.002,.3),t)
    # Under nonzero rigid rotation about X, the difference of displacement
    # vectors of two anchors with Y/Z separation d has magnitude
    # 2*d*sin(theta/2), independent of pivot or translation.
    for a in (.1,.46,.59):
        c,s=math.cos(a),math.sin(a);d=5.
        assert abs(math.hypot(-s*d,(c-1)*d)-2*d*math.sin(a/2))<1e-12


def load(raw,name,count):
    b,c,v=geo.relocated(raw);m=payload.find_model(b,c,name)
    assert v==0x21 and geo.u32(b,m+0x44)==count and not geo.u32(b,m+0x74)
    assert geo.fp(b,m+4,12)==(1.,0.,0.,0.,0.,1.,0.,0.,0.,0.,1.,0.)
    mt,me=geo.u32(b,m+0x34),geo.u32(b,m+0x40);tri=[];meta={};materials=[]
    for j in range(count):
        q=me+j*0x38;mat=geo.cstr(b,geo.u32(b,mt+geo.u16(b,q)*0x2c+0x28))
        ts,_=geo.decode(raw,name,j,mat);materials.append((mat,len(ts)))
        for t in ts:meta[id(t)]=(j,mat)
        tri.extend(ts)
    return tri,meta,materials


def edges(ts):
    out=Counter()
    for u,w in {tuple(sorted((t[j],t[(j+1)%3]))) for t in ts for j in range(3)}:
        x,y,z=geo.sub(w,u)
        if y<0:x,y,z=-x,-y,-z
        if abs(x)<.01 and y>.5:out[round(math.degrees(math.atan2(-z,y)),2)]+=1
    return out


def main():
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('--rom',type=geo.Path,default=geo.ROM)
    args=ap.parse_args();self_test();files=dict(geo.romfs_files(str(args.rom)))
    tiles=boundary.load_tiles(boundary.REPO/'native/runtime/field_areas.h')
    for area,name,unq in PLACEMENTS:
        o,=[o for o in byaml(files['World/Byaml/'+area+'_stage.byaml']())['Objs'] if o.get('NME')==name]
        assert o['UNQ']==unq and tuple(o['SRT'][:6])==(1.,1.,1.,0.,0.,0.)
        assert geo.add((tiles[area]['x'],0,tiles[area]['z']),o['SRT'][6:])==(0.,0.,0.)
        print('placement',area,name,unq,'world identity',flush=True)
    loaded=[]
    for area,key,name,count,digest in ASSETS:
        raw=geo.sarc_asset(files['Archive/'+area+'.szs'](),key);assert hashlib.sha256(raw).hexdigest()==digest
        loaded.append(load(raw,name,count))
    tri,meta,materials=loaded[0];low,_,low_materials=loaded[1]
    assert materials[2]==('m_sp_castlehyrule',2396)
    # All four low stage records use the same original low member, which
    # lacks the castle structure, not an alternative upright high mesh.
    for area,_,_ in PLACEMENTS[1:]:
        raw=geo.sarc_asset(files['Archive/'+area+'.szs'](),ASSETS[1][1]);assert hashlib.sha256(raw).hexdigest()==ASSETS[1][-1]
    assert not any(n in ('m_sp_castlehyrule','m_sp_casedge','m_sp_casfioor','m_sp_casroof','m_sp_caswall','m_sp_hyrulebridge') for n,_ in low_materials)
    print('high meshes',len(materials),'low meshes',len(low_materials),'low structural castle materials absent')
    groups=scan.groups(tri);assert len(groups)==553
    joined=groups[10868];jm=Counter(meta[id(t)][0] for t in joined)
    assert len(joined)==3156 and {0,1,2,3,5,6,8,18}<=set(jm)
    assert edges(joined)[0.]>=58
    roof=groups[2917];assert {meta[id(t)][0] for t in roof}=={4,5}
    print('joined terrain/castle group',len(joined),'faces',dict(jm),'vertical edges',edges(joined)[0.], 'roof/wall shared group',len(roof))
    bb={id(t):bounds([t]) for t in tri}
    for group,count,lean,expected_feet in GROUPS:
        ts=groups[group];assert len(ts)==count and {meta[id(t)][0] for t in ts}=={2}
        box=bounds(ts);base=box[0][1];vs={p for t in ts for p in t};used=set(map(id,ts))
        others=[t for t in tri if id(t) not in used and overlap(box,bb[id(t)],EPS)]
        contacts=defaultdict(set)
        for p in vs:
            for t in others:
                if point_contact(p,t):contacts[meta[id(t)]].add(p)
        for t in others:
            for p in t:
                if any(point_contact(p,u) for u in ts):contacts[meta[id(t)]].add(p)
        pts=set().union(*contacts.values());feet={p for p in pts if abs(p[1]-base)<EPS};upper={p for p in pts if p[1]>base+EPS}
        assert len(feet)==expected_feet
        span=max(p[2] for p in feet)-min(p[2] for p in feet)
        rigid_bound=math.sin(math.radians(lean)*.5)*span
        # The best possible pivot/translation cannot make this displacement
        # vanish for all contacts. An anchored shear can leave the base in
        # place, but is not a rigid authored transform and can displace
        # upper contact points and true vertical edges. Measure both.
        shear=math.tan(math.radians(lean));shear_upper=max((shear*(p[1]-base) for p in upper),default=0.)
        ax=edges(ts);vertical=ax[0.]
        assert rigid_bound>.04
        if group in (891,1666,2451):assert vertical>0
        if group in (1717,1983):assert shear_upper>1.5
        print('component',group,'faces',count,'base y',round(base,5),'fixed base contacts',len(feet),
              'z span',round(span,5),'min worst rigid displacement',round(rigid_bound,5),
              'vertical long edges',vertical,'upper contacts',len(upper),'max anchored-shear movement',round(shear_upper,5),
              'contact meshes',sorted((m,len(v)) for m,v in contacts.items()),flush=True)
    print('PASS: source constraints reject rotating these five structures independently; base-anchored shear also violates upright/attachment invariants. No production transform authorized by this audit.')


if __name__=='__main__':main()
