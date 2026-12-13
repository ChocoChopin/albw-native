#!/usr/bin/env python3
"""Read-only, position-only inspection of selected original tree assets.

Independent narrow BCH decoder checked against the native topology table.
It supports the selected triangle-list, unskinned/rigid, single-buffer meshes;
unsupported input fails rather than guessing. Orthographic coverage is a
geometry diagnostic, not a textured game-rendering or headset acceptance test.
"""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
import math
from pathlib import Path
import struct
import zlib

from event_catalog import romfs_files

ROOT = Path(__file__).resolve().parents[2]
ROM = Path(r"C:\Emulation\ROMs\3DS\00040000000EC400 The Legend of Zelda - A Link Between Worlds (Europe).cci")
TABLE = ROOT / "native-scene-sweep/tree-topology-candidate.tsv"
EXAMPLES = (
    ("FieldLight10", "TreeLight"),
    ("FieldDark17", "TreeDark"),
    ("FieldLight26", "TreeApple"),
    ("FieldLight25", "TreeStumpLight"),
    ("FieldDark1", "TreeStumpDark"),
)
def u32(b,o): return struct.unpack_from("<I",b,o)[0]
def u16(b,o): return struct.unpack_from("<H",b,o)[0]
def fp(b,o,n): return struct.unpack_from("<"+"f"*n,b,o)
def f32(x): return struct.unpack("<f",struct.pack("<f",x))[0]
def add(a,b): return tuple(x+y for x,y in zip(a,b))
def sub(a,b): return tuple(x-y for x,y in zip(a,b))
def dot(a,b): return sum(x*y for x,y in zip(a,b))
def cross(a,b): return (a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0])
def span(b,o,n):
    if o<0 or n<0 or o+n>len(b): raise ValueError("range outside asset")
    return b[o:o+n]
def cstr(b,o):
    if not o:return ""
    return bytes(b[o:b.index(0,o)]).decode("utf-8","replace")
def yaz0(b):
    if b[:4]!=b"Yaz0":return b
    n=struct.unpack_from(">I",b,4)[0]
    assert 0<n<=64*1024*1024
    out=bytearray();i=16
    while len(out)<n:
        flags=b[i];i+=1
        for k in range(8):
            if len(out)==n:break
            if flags&(128>>k):
                out.append(b[i]);i+=1
            else:
                x,y=b[i:i+2];i+=2
                d=((x&15)<<8|y)+1;count=x>>4
                if count:count+=2
                else:count=b[i]+18;i+=1
                assert d<=len(out) and len(out)+count<=n
                seed=out[-d:]
                out.extend((seed*((count+d-1)//d))[:count])
    return bytes(out)
def sarc_asset(b,h):
    b=yaz0(b);assert b[:4]==b"SARC"
    e="<" if b[6:8]==b"\xff\xfe" else ">"
    hlen=struct.unpack_from(e+"H",b,4)[0]
    data=struct.unpack_from(e+"I",b,12)[0]
    assert b[hlen:hlen+4]==b"SFAT"
    count=struct.unpack_from(e+"H",b,hlen+6)[0]
    entries=[]
    for i in range(count):
        hash_,_,a,z=struct.unpack_from(e+"4I",b,hlen+12+i*16)
        if hash_==h:entries.append(span(b,data+a,z-a))
    assert len(entries)==1,("SARC hash not unique",hex(h),len(entries))
    return entries[0]
def relocated(data):
    b=bytearray(data);assert b[:4]==b"BCH\0" and b[4] in (0x20,0x21)
    ver=b[4];cont,strings,cmd,raw=struct.unpack_from("<4I",b,8)
    ext=u32(b,24) if ver==0x21 else raw
    rel=u32(b,28 if ver==0x21 else 24)
    rel_len=u32(b,52 if ver==0x21 else 44)
    bases=(cont,strings,cmd,cmd,raw,raw,raw,raw,raw,ext,ext,ext,ext,ext,raw,raw)
    srcs=(cont,strings,cmd,cmd,raw,raw,raw,raw)
    assert rel_len%4==0
    span(b,rel,rel_len)
    for o in range(rel,rel+rel_len,4):
        v=u32(b,o);loc=v&0x1ffffff;t=(v>>25)&15;s=v>>29
        addr=srcs[s]+(loc if t==1 else loc*4)
        w=u32(b,addr)+bases[t]
        if t in (7,12):w|=0x80000000
        struct.pack_into("<I",b,addr,w)
    return b,cont,ver
def commands(b,off,n):
    span(b,off,n*4);i=0
    while i+1<n:
        val,h=struct.unpack_from("<2I",b,off+4*i)
        reg=h&65535;mask=(h>>16)&15;extra=(h>>20)&255
        assert i+2+extra<=n
        yield reg,val,mask
        for k in range(extra):
            yield reg+(k+1 if h>>31 else 0),u32(b,off+4*(i+2+k)),mask
        i=(i+2+extra+1)&~1
def f24(v):
    v&=0xffffff
    if not v&0x7fffff:return -0.0 if v>>23 else 0.0
    s=v>>23;e=(v>>16)&127;m=v&65535
    return struct.unpack("<f",struct.pack("<I",(s<<31)|((255 if e==127 else e+64)<<23)|(m<<7)))[0]
def mesh_regs(b,off,n):
    regs={};uniform={};index=0;mode=0;buf=[]
    for reg,val,_ in commands(b,off,n):
        regs[reg]=val
        if reg==0x2c0:index=val&255;mode=val>>31;buf=[]
        elif 0x2c1<=reg<=0x2c8:
            buf.append(val)
            if len(buf)==(4 if mode else 3):
                if mode: x=struct.unpack("<4f",struct.pack("<4I",*buf))[::-1]
                else:
                    a,c,d=buf
                    x=(f24(d),f24((c&65535)<<8|d>>24),f24((a&255)<<16|c>>16),f24(a>>8))
                uniform[index]=x;index+=1;buf=[]
    return regs,uniform
def bones(b,model):
    off,n=struct.unpack_from("<2I",b,model+0x70);span(b,off,n*0x64)
    world=[]
    for i in range(n):
        q=off+0x64*i;parent=struct.unpack_from("<h",b,q+4)[0]
        s=fp(b,q+8,3);rx,ry,rz=fp(b,q+0x14,3);t=fp(b,q+0x20,3)
        cx,cy,cz=map(math.cos,(rx,ry,rz));sx,sy,sz=map(math.sin,(rx,ry,rz))
        rr=((cy*cz,sx*sy*cz-cx*sz,cx*sy*cz+sx*sz),(cy*sz,sx*sy*sz+cx*cz,cx*sy*sz-sx*cz),(-sy,sx*cy,cx*cy))
        loc=tuple(tuple(rr[row][col]*s[col] for col in range(3))+(t[row],) for row in range(3))
        if 0<=parent<i:
            p=world[parent]
            loc=tuple(tuple(sum(p[row][k]*loc[k][col] for k in range(3))+(p[row][3] if col==3 else 0) for col in range(4)) for row in range(3))
        world.append(loc)
    return world
def decode(data,name,mesh_no,material,*,payload=None):
    b,cont,ver=relocated(data);tab,count=struct.unpack_from("<2I",b,cont)
    models=[u32(b,tab+4*i) for i in range(count)]
    model,=[o for o in models if cstr(b,u32(b,o+0x84))==name]
    mo,mn=struct.unpack_from("<2I",b,model+0x34)
    so,sn=struct.unpack_from("<2I",b,model+0x40);assert mesh_no<sn
    off=so+mesh_no*0x38;mi=u16(b,off);assert mi<mn
    mat=mo+mi*(0x2c if ver==0x21 else 0x58)
    assert cstr(b,u32(b,mat+(0x28 if ver==0x21 else 0x54)))==material
    r,u=mesh_regs(b,*struct.unpack_from("<2I",b,off+8))
    fmt=r.get(0x201,0)|(r.get(0x202,0)&65535)<<32
    map_=r.get(0x2bb,0)|(r.get(0x2bc,0)&65535)<<32
    hi=r.get(0x202,0);count=(hi>>28)+1;fixed=(hi>>16)&4095
    attrs=[((map_>>(4*i))&15,(fmt>>(4*i))&3,((fmt>>(4*i+2))&3)+1,bool(fixed&(1<<i))) for i in range(count)]
    buffers=[k for k in range(12) if 0x203+3*k in r and r.get(0x205+3*k,0)>>28]
    assert len(buffers)==1, "multiple vertex buffers unsupported"
    k=buffers[0];bh=r[0x205+3*k];comps=r[0x204+3*k]|(bh&65535)<<32
    base=r[0x203+3*k]&0xfffffff;stride=(bh>>16)&255
    pos=None;o=0;layout=[]
    for j in range(bh>>28):
        ci=(comps>>(4*j))&15
        if ci>=12:o+=4*(ci-11);continue
        if ci>=count:continue
        sem,typ,n,is_fixed=attrs[ci]
        if is_fixed:typ,n=3,4
        size=(1,1,2,4)[typ];o=(o+size-1)&~(size-1)
        layout.append((sem,typ,n,is_fixed,o))
        if sem==0:
            assert not is_fixed and n>=3
            pos=(o,typ,n)
        o+=n*size
    assert pos and o<=stride
    po,typ,n=pos;scale=u.get(7,(0,0,0,0))[0] or 1.0
    offset=u.get(6,(0,0,0,0))
    ss,ns=struct.unpack_from("<2I",b,off+0x10)
    lists=[]
    if not ns:
        co,cn=struct.unpack_from("<2I",b,model+0x68);assert mesh_no<cn
        q=co+mesh_no*0x1c
        arr,cnt,flag=struct.unpack_from("<3I",b,q+16)
        bi=flag>>16;bi=-1 if bi==65535 else bi
        lists=[(*struct.unpack_from("<2I",b,arr+8*j),bi) for j in range(cnt)]
    else:
        for i in range(ns):
            q=ss+i*0x34;sk=b[q];assert sk in (0,2)
            bi=u16(b,q+4) if sk==2 else -1
            if sk==2:assert u16(b,q+2)>0
            regs={};prim=0
            for reg,val,mask in commands(b,*struct.unpack_from("<2I",b,q+0x2c)):
                regs[reg]=val
                if reg==0x25e and mask&2:prim=(val>>8)&3
            assert prim==0
            lists.append((regs[0x227],regs[0x228],bi))
    bone=bones(b,model);points={};tri=[];maxindex=-1
    vertex_payload={}
    if payload is not None:
        # Only the audited static canonical tree path. Never silently use
        # local normals for a skinned mesh or guess a fixed attribute.
        assert not bone and all(bi==-1 for _,_,bi in lists)
        assert not fixed and len(layout)==count
        assert len({a[0] for a in layout})==count
        s0=u.get(7,(0,0,0,0));s1=u.get(8,(0,0,0,0))
        scales=(*s0,*s1[:3],1.,s1[3],1.,1.,1.,1.,1.,1.,1.)
        payload["layout"]=[(sem,typ,n) for sem,typ,n,_,_ in layout]
        payload["scales"]={str(sem):scales[sem] or 1. for sem,_,_,_,_ in layout}
        payload["faces"]=[]
        payload["mesh_flags"]=[b[off+2],b[off+6],b[off+7]]
        payload["model_world"]=fp(b,model+4,12)
        payload["layer"]=[i for i in range(4) if u32(b,model+0x48+8*i)<=off<u32(b,model+0x4c+8*i)]

    for addr,num,bi in lists:
        assert num%3==0 and bi<len(bone)
        idx=struct.unpack_from("<"+("H" if addr>>31 else "B")*num,b,addr&0xfffffff)
        for i in set(idx):
            maxindex=max(i,maxindex)
            if (i,bi) not in points:
                vals=struct.unpack_from("<"+("b","B","h","f")[typ]*n,b,base+stride*i+po)
                p=tuple(f32(f32(vals[j]*scale)+offset[j]) for j in range(3))
                if bi>=0:p=tuple(f32(dot(row[:3],p)+row[3]) for row in bone[bi])
                assert all(math.isfinite(v) for v in p)
                points[i,bi]=p
                if payload is not None:
                    attrs={}
                    for sem,ty,n,_,at in layout:
                        if sem==0:continue
                        raw=struct.unpack_from("<"+("b","B","h","f")[ty]*n,b,base+stride*i+at)
                        decoded=tuple(f32(x*(scales[sem] or 1.)) for x in raw)
                        assert all(math.isfinite(x) for x in decoded)
                        attrs[sem]=(raw,decoded)
                    vertex_payload[i,bi]=attrs
        for k in range(0,num,3):
            tri.append(tuple(points[i,bi] for i in idx[k:k+3]))
            if payload is not None:payload["faces"].append(tuple(vertex_payload[i,bi] for i in idx[k:k+3]))

    return tri,maxindex+1

def normal_stats(tri):
    areas=[0.,0.,0.];nondeg=[];edges=Counter()
    for p in tri:
        n=cross(sub(p[1],p[0]),sub(p[2],p[0]));a=math.sqrt(dot(n,n))
        if a<1e-7:continue
        nondeg.append(p)
        areas[0 if n[1]/a>.6 else 1 if n[1]/a<-.6 else 2]+=a
        q=[tuple(math.floor(x*10000+.5) if x>=0 else math.ceil(x*10000-.5) for x in v) for v in p]
        for x,y in zip(q,q[1:]+q[:1]):
            if x!=y:edges[tuple(sorted((x,y)))]+=1
    low=min(p[1] for t in nondeg for p in t);high=max(p[1] for t in nondeg for p in t)
    boundary=[e for e,n in edges.items() if n==1]
    # Count source-open edges by height, not merely by normal. Base openings
    # are commonly hidden by ground; elevated openings need separate review.
    bands=Counter()
    for a,b in boundary:
        y=(a[1]+b[1])/20000
        h=(y-low)/max(high-low,1e-8)
        bands["base" if h<.10 else "lower" if h<.50 else "upper"]+=1
    return dict(area_fractions=[a/sum(areas) for a in areas],degenerate=len(tri)-len(nondeg),
                open_edges=len(boundary),open_edge_height_bands=dict(bands),y_range=[low,high]),nondeg

def raster(tri,elevation,azimuth,size=128):
    e,a=map(math.radians,(elevation,azimuth))
    view=(math.cos(e)*math.sin(a),math.sin(e),math.cos(e)*math.cos(a))
    right=(math.cos(a),0,-math.sin(a));up=cross(view,right)
    projected=[tuple((dot(v,right),dot(v,up),dot(v,view)) for v in t) for t in tri]
    xmin=min(p[0] for t in projected for p in t);xmax=max(p[0] for t in projected for p in t)
    ymin=min(p[1] for t in projected for p in t);ymax=max(p[1] for t in projected for p in t)
    scale=(size-4)/max(xmax-xmin,ymax-ymin,1e-9)
    front=[-math.inf]*(size*size);both=front.copy();back=front.copy()
    for t in projected:
        p=[((v[0]-(xmin+xmax)/2)*scale+size/2,(v[1]-(ymin+ymax)/2)*scale+size/2,v[2]) for v in t]
        x0,y0,z0=p[0];x1,y1,z1=p[1];x2,y2,z2=p[2]
        det=(x1-x0)*(y2-y0)-(y1-y0)*(x2-x0)
        if abs(det)<1e-10:continue
        side=front if det>0 else back
        for y in range(max(0,math.floor(min(y0,y1,y2))),min(size,math.ceil(max(y0,y1,y2)))):
            for x in range(max(0,math.floor(min(x0,x1,x2))),min(size,math.ceil(max(x0,x1,x2)))):
                dx=x+.5-x0;dy=y+.5-y0
                u=(dx*(y2-y0)-dy*(x2-x0))/det
                v=((x1-x0)*dy-(y1-y0)*dx)/det
                if min(u,v,1-u-v)<-1e-8:continue
                z=z0+u*(z1-z0)+v*(z2-z0);i=y*size+x
                if z>side[i]:side[i]=z
                if z>both[i]:both[i]=z
    f=sum(math.isfinite(z) for z in front);b=sum(math.isfinite(z) for z in both)
    uncovered=b-f;near_back=sum(math.isfinite(z) and z>front[i]+1e-5 for i,z in enumerate(back))
    # Mask for review: white nearest front, orange backface-only hole,
    # blue backface occludes a deeper front, black outside.
    mask=bytearray()
    for i,z in enumerate(both):
        mask.extend((0,0,0) if not math.isfinite(z) else (255,128,0) if not math.isfinite(front[i]) else (0,150,255) if back[i]>front[i]+1e-5 else (230,230,230))
    return dict(elevation=elevation,azimuth=azimuth,front_pixels=f,two_sided_pixels=b,
                missing_with_backface_cull=uncovered,nearest_backface_pixels=near_back,
                missing_fraction=uncovered/max(b,1),nearest_backface_fraction=near_back/max(b,1)),bytes(mask)

def png(path,w,h,raw):
    def chunk(tag,b):return struct.pack(">I",len(b))+tag+b+struct.pack(">I",zlib.crc32(tag+b)&0xffffffff)
    scan=b"".join(b"\0"+raw[y*w*3:(y+1)*w*3] for y in reversed(range(h)))
    path.write_bytes(b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR",struct.pack(">2I5B",w,h,8,2,0,0,0))+chunk(b"IDAT",zlib.compress(scan,9))+chunk(b"IEND",b""))

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--rom",type=Path,default=ROM)
    ap.add_argument("--canonical",action="store_true",help="Inspect four high-risk canonical terrain meshes instead")
    ap.add_argument("--output",type=Path)
    args=ap.parse_args()
    if args.output is None:
        args.output=ROOT/"native-tree-sweep/authored-geometry"
        if args.canonical:args.output=args.output/"canonical"
    examples=(("FieldLight16","fld_o_18"),("FieldLight25","fld_o_2A"),
              ("FieldLight26","fld_o_2B"),("FieldDark12","fld_u_14")) if args.canonical else EXAMPLES
    views=[(25,0),(0,0),(-25,0),(-25,90)] if args.canonical else [(90,0),(60,0),(25,0),(0,0),(-25,0),(-60,0),(25,90),(0,90),(-25,90)]
    size=192 if args.canonical else 128
    # A single upward-facing plane must disappear when viewed from below.
    plane=[((0,0,0),(0,0,1),(1,0,0))]
    assert raster(plane,90,0)[0]["missing_fraction"]==0
    assert raster(plane,-90,0)[0]["missing_fraction"]==1
    rows=[x.split("\t") for x in TABLE.read_text().splitlines() if x.startswith("mesh\t")]
    files=dict(romfs_files(str(args.rom)))
    args.output.mkdir(parents=True,exist_ok=True)
    result=[]
    for area,model in examples:
        path="Archive/"+area+".szs"
        row,=[r for r in rows if r[1]==path and r[3]==model and r[6]==("1" if args.canonical else "0")]
        data=sarc_asset(files[path](),int(row[2],16))
        tri,nv=decode(data,model,int(row[4]),row[5])
        stats,nondeg=normal_stats(tri)
        assert nv==int(row[7]) and len(tri)==int(row[9]),(model,nv,len(tri),row[7],row[9])
        assert stats["degenerate"]==int(row[10])
        assert max(abs(a-float(b)) for a,b in zip(stats["area_fractions"],row[21:24]))<.0001,(model,stats,row[21:24])
        # Quantization ties in an independent decoder can move individual
        # welded edges; report discrepancy instead of pretending byte proof.
        stats["native_open_edges"]=int(row[17]);stats["open_edge_delta"]=stats["open_edges"]-int(row[17])
        stats.update(area=area,model=model,material=row[5],asset_sha256=hashlib.sha256(data).hexdigest(),triangles=len(tri),vertices=nv,cull=int(row[24]))
        stats["views"]=[]
        for elev,az in views:
            m,mask=raster(nondeg,elev,az,size)
            stats["views"].append(m)
            png(args.output/f"{model}-e{elev}-a{az}.png",size,size,mask)
        result.append(stats)
        print(model,"tri",len(tri),"open",stats["open_edges"],"native",row[17],"height bands",stats["open_edge_height_bands"],"missing %",[(v["elevation"],v["azimuth"],round(100*v["missing_fraction"],1)) for v in stats["views"]],flush=True)
    (args.output/"report.json").write_text(json.dumps(dict(scope=("selected canonical terrain tree meshes" if args.canonical else "selected original standalone tree meshes")+"; position-only orthographic coverage, not material or headset validation",native_reference_sha256=hashlib.sha256(TABLE.read_bytes()).hexdigest(),models=result),indent=2),encoding="utf-8")
if __name__=="__main__":main()
