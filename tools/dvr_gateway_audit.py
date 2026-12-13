#!/usr/bin/env python3
"""Reproduce the calibrated Kakariko gateway transform from original assets."""
import argparse
import hashlib
import math
import re
import struct

import dvr_tree_authored_audit as geo
import dvr_tree_component_scan as scan
import dvr_tree_boundary_audit as boundary

def points(ts):
    return {p for t in ts for p in t}

def ground_height(ts,x,z):
    heights=[]
    for a,b,c in ts:
        u,v=geo.sub(b,a),geo.sub(c,a)
        det=u[0]*v[2]-u[2]*v[0]
        if abs(det)<1e-8:continue
        s=((x-a[0])*v[2]-(z-a[2])*v[0])/det
        t=(u[0]*(z-a[2])-u[2]*(x-a[0]))/det
        if min(s,t)>=-1e-5 and s+t<=1.00001:
            heights.append(a[1]+s*u[1]+t*v[1])
    return heights

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--rom",type=geo.Path,default=geo.ROM)
    args=ap.parse_args()
    header=(boundary.REPO/"native/render/dvr_architecture.h").read_text()
    lean=float(re.search(r"#define DVR_GATEWAY_LEAN_RAD ([0-9.]+)f",header)[1])
    pivot=float(re.search(r"#define DVR_GATEWAY_FOOT_Z ([0-9.]+)f",header)[1])
    files=dict(geo.romfs_files(str(args.rom)))
    raw=geo.sarc_asset(files["Archive/FieldLight16.szs"](),0x1ba1b770)
    assert hashlib.sha256(raw).hexdigest()=="775435faebf94d4d54a582a167cf09cdd0c901cb130deff8c3e4d6810ae146fa"
    b,c,v=geo.relocated(raw)
    m=geo.u32(b,geo.u32(b,c));me=geo.u32(b,m+0x40)
    assert v==0x21 and geo.u32(b,m+0x44)==34 and geo.u32(b,m+0x38)==32
    assert geo.cstr(b,geo.u32(b,m+0x84))=="fld_o_18"
    assert not geo.u32(b,m+0x74) and not geo.u32(b,me+0x14)
    assert geo.u16(b,me)==20
    assert max(abs(a-b) for a,b in zip(struct.unpack_from("<3f",b,me+0x20),
                                      (23.4809971,2.1903579,27.6535168)))<1e-5
    tri,nv=geo.decode(raw,"fld_o_18",0,"m_sp_arch")
    assert len(tri)==142 and nv==257
    pillars=[]
    for group,ts in scan.groups(tri).items():
        edges={tuple(sorted((t[j],t[(j+1)%3]))) for t in ts for j in range(3)}
        axes=[]
        for a,b in edges:
            x,y,z=geo.sub(b,a)
            if abs(x)<.01 and abs(y)>4.5 and 1.6<abs(z)<1.7:
                if y<0:x,y,z=-x,-y,-z
                axes.append((x,y,z))
        if axes:pillars.append((points(ts),axes))
    assert len(pillars)==2 and sum(len(a) for _,a in pillars)==2
    ground,_=geo.decode(raw,"fld_o_18",6,"m_o_grassA")
    measured=[]
    for ps,axes in pillars:
        foot=[p for p in ps if p[1]<=0]
        center=tuple(sum(p[j] for p in foot)/len(foot) for j in range(3))
        assert any(abs(y)<1e-5 for y in ground_height(ground,center[0],pivot))
        for x,y,z in axes:
            a=math.atan2(-z,y)
            measured.append(a)
            assert abs(a-lean)<1e-5
        # Extrapolated centre of the embedded footing to ground level.
        assert abs(center[2]+math.tan(lean)*center[1]-pivot)<.1
    print("Pillar angles:",[math.degrees(a) for a in measured],"ground y=0")
    ps=points(tri)
    for ratio in (0.,.25,.5,1.,1.5,2.):
        a=lean*(1-ratio);co,si=math.cos(a),math.sin(a)
        def transform(p):
            x,y,z=p
            return x,co*y-si*(z-pivot),pivot+si*y+co*(z-pivot)
        # Anchor and triangle lengths are preserved exactly up to rounding.
        assert math.dist(transform((0.,0.,pivot)),(0.,0.,pivot))<1e-10
        if ratio==1:assert all(math.dist(transform(p),p)<1e-10 for p in ps)
        for t in tri:
            for j in range(3):
                p,q=t[j],t[(j+1)%3]
                assert abs(math.dist(p,q)-math.dist(transform(p),transform(q)))<1e-8
        for _,axes in pillars:
            for x,y,z in axes:
                yy=co*y-si*z;zz=si*y+co*z
                assert abs(math.atan2(-zz,yy)-lean*ratio)<1e-5
        # Every authored below-grade footing vertex stays below grade.
        maxfoot=max(transform(p)[1] for p in ps if p[1]<=0)
        assert maxfoot<=.0001
        maxshift=max(math.dist(p,transform(p)) for p in ps)
        print("ratio",ratio,"tilt",round(math.degrees(lean*ratio),5),
              "max displacement",round(maxshift,5),"highest embedded vertex",round(maxfoot,5))
    print("PASS: exact source identity, both measured pillar axes, level footing and rigid geometry at six ratios.")
if __name__=="__main__":
    main()
