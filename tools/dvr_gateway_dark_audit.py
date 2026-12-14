#!/usr/bin/env python3
"""Verify original Lorule gateway lean, footing, placement and shared LOD."""
import argparse
import hashlib
import math
from pathlib import Path
import re

import dvr_tree_authored_audit as geo
import dvr_tree_boundary_audit as boundary
import dvr_tree_component_scan as scan
import dvr_tree_payload_audit as payload
from dvr_gateway_audit import ground_height, points
from event_catalog import byaml

ASSETS=(
    ('FieldDark16',0xafb8443e,'fld_u_18',46,19,35,35,172,313,12,28.95,
     .34495695,(21.16,25.8),(-96.,0.,0.),'871b0f67a817e44841cae4225124fc54b4c8d8b157f8ce9af1ff8cbedd3de1e9'),
    ('FieldDark9',0x844d6aa7,'fld_u_11',12,11,13,13,242,414,4,11.9,
     .34701116,(.73,5.37),(-80.,0.,-48.),'aacf13e3579cb512ccbf719f16e3e5926e4ec0c244683431f0bd4dc65c392496'),
    ('FieldDark16',0xa1ebcf28,'fld_u_11_low',169,11,13,13,242,414,3,11.9,
     .34701116,(.73,5.37),(-80.,0.,-48.),'0336143ee298fbe37a9ab339b02d7111390cc68f267f684fdeed733f915d0e0a'),
)


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--rom',type=Path,default=geo.ROM)
    args=ap.parse_args()
    files=dict(geo.romfs_files(str(args.rom)))
    tiles=boundary.load_tiles(boundary.REPO/'native/runtime/field_areas.h')
    header=(boundary.REPO/'native/render/dvr_architecture.h').read_text()
    geometry=[]
    for area,key,name,unq,mi,nm,na,nt,nv,ground_idx,pivot,lean,xs,world,digest in ASSETS:
        raw=geo.sarc_asset(files['Archive/'+area+'.szs'](),key)
        assert hashlib.sha256(raw).hexdigest()==digest
        b,c,v=geo.relocated(raw);m=payload.find_model(b,c,name);mesh=geo.u32(b,m+0x40)
        assert v==0x21 and geo.u32(b,m)==4 and not geo.u32(b,m+0x74) and not geo.u32(b,mesh+0x14)
        assert geo.fp(b,m+4,12)==(1.,0.,0.,0.,0.,1.,0.,0.,0.,0.,1.,0.)
        assert (geo.u32(b,m+0x44),geo.u32(b,m+0x38),geo.u16(b,mesh))==(nm,na,mi)
        row=re.search(r'\{"'+name+r'",0,'+str(mi)+','+str(nm)+','+str(na)+r',\{([^}]+)\},([\d.]+)f,\{([^}]+)\},([\d.]+)f\}',header)
        assert row and math.dist(tuple(float(x.rstrip('f')) for x in row[1].split(',')),geo.fp(b,mesh+0x20,3))<1e-6
        assert (float(row[2]),tuple(map(float,row[3].split(','))),float(row[4]))==(pivot,world,lean)
        stage=byaml(files['World/Byaml/'+area+'_stage.byaml']())
        obj,=[x for x in stage['Objs'] if x.get('NME')==name]
        assert obj['UNQ']==unq and tuple(obj['SRT'][:6])==(1.,1.,1.,0.,0.,0.)
        s=obj['SRT'];tile=tiles[area]
        assert math.dist((tile['x']+s[6],s[7],tile['z']+s[8]),world)<1e-5
        tri,n=geo.decode(raw,name,0,'m_sp_arch');assert (len(tri),n)==(nt,nv)
        ground,_=geo.decode(raw,name,ground_idx,'m_o_grassA')
        assert all(any(abs(y)<1e-5 for y in ground_height(ground,x,pivot)) for x in xs)
        axes=[]
        for ts in scan.groups(tri).values():
            edges={tuple(sorted((t[j],t[(j+1)%3]))) for t in ts for j in range(3)}
            for u,w in edges:
                x,y,z=geo.sub(w,u)
                if y<0:x,y,z=-x,-y,-z
                a=math.atan2(-z,y)
                if abs(x)<.01 and y>4.5 and .26<a<.44:axes.append(a)
        assert len(axes)==(2 if name=='fld_u_18' else 4)
        assert abs(sum(axes)/len(axes)-lean)<1e-6
        assert max(abs(a-lean) for a in axes)<math.radians(.12)
        ps=points(tri);feet=[p for p in ps if p[1]<=0];t=math.tan(lean)
        lo=max(p[2]+p[1]/t for p in feet);hi=min(p[2]-p[1]/t for p in feet)
        assert lo+.01<pivot<hi-.01
        for ratio in (0.,.25,.5,1.,1.5,2.):
            a=lean*(1-ratio);co,si=math.cos(a),math.sin(a)
            def f(p):return p[0],co*p[1]-si*(p[2]-pivot),pivot+si*p[1]+co*(p[2]-pivot)
            assert max(f(p)[1] for p in feet)<0.
            assert all(abs(math.dist(u,w)-math.dist(f(u),f(w)))<1e-8 for q in tri for u,w in zip(q,q[1:]+q[:1]))
        geometry.append(tri)
        print(name,'placement',world,'lean',math.degrees(lean),'safe footing interval',lo,hi,flush=True)
    assert geometry[1]==geometry[2]
    print('PASS: exact Lorule source geometry, ground and placements; identical paired LOD triangles, bounded rigid transform.')


if __name__=='__main__':main()
