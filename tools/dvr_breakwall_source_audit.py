#!/usr/bin/env python3
"""Original FieldLight33 destruction predicates and exact resource closure.

Read-only original-ROM/source verification. This is not a runtime render
receipt or an assertion about any save's current flag values.
"""
import hashlib
import struct

from dvr_sign_source_audit import (ROM, ROOT, REPO, romfs_files, relocated,
                                   u32, cstr, sarc, models, external_textures,
                                   factory_map, byaml, sarc_hash, fingerprint,
                                   require, original_route, load_tiles)


ROWS = (
    (533,210,321,36,146,'WallBreakO33A',14268,0x895fb07c31a39df9,
     '65cf60b50deb38ca8351b7e30585bc816cec4e6d8206f267db9618e9a4db3439',
     (5.75,0,-23), ((2,0),(0,0),(2,1),(0,1),(1,0),(3,0),(3,1))),
    (534,211,322,37,147,'WallBreakO33B',14356,0xc13a156fd1e14a3,
     '8efde11e9ac958e4ed5db13e3e75c04dadbc02d9d2c7ab9c3bb42c3adee7548d',
     (23.25,-3,13), ((0,0),(2,0),(3,0),(0,1),(2,1),(3,1),(1,0))),
    (239,203,336,49,151,'WallBreakFieldLight',13568,0xb52b51e2080f0fdf,
     '3ba7f7c8f104fc1aa77ad07fe3bcfaf27bbe6dd995d9ce52f3eda7672258dc2d',
     (23.25,0,-23), ((0,0),)),
)
EXTERNAL = {'grassmask','o_cliffA','o_cliffA_nrm','o_cliffAcave',
            'o_cliffAcave_nrm','o_grassA','o_grassA_nrm'}
COMMON = (435020,0x691eb720b6bd0628,
          'a1c882d8ee4b2bd90295a031c9239aa34296d1847121c902f16fb349ab40d799')


def native_proof(code):
    original_route(code)
    mapping,_ = factory_map(code)
    for ident,profile,*_ in ROWS:
        require(mapping[ident]['profile']==profile,'wall factory changed')
    w=lambda a:struct.unpack_from('<I',code,a-0x100000)[0]
    def target(a):
        i=w(a)
        require(i&0x0e000000==0x0a000000,'not original branch')
        return a+8+((i&0xffffff)-((i&0x800000)<<1))*4
    branches={
        0x607abc:0x30982c,0x607ad4:0x30947c,
        0x607b28:0x30982c,0x607b40:0x30947c,
        0x609fb0:0x30982c,0x609fcc:0x30947c,
        0x309488:0x588bc8,0x3094e8:0x309524,0x309508:0x309524,
        0x30955c:0x584bec,0x309584:0x584bec,
        0x30956c:0x4ce9f0,0x309594:0x4ce9f0,0x3095b4:0x4cf450,
        0x584c28:0x564a94,0x588be4:0x582278,0x5822d8:0x52a034,
        0x4ac0b0:0x1bad4c,0x1bad64:0x1bbf3c,
        0x4adab4:0x1bb724,
    }
    require(all(target(a)==b for a,b in branches.items()),'wall constructor/flag branch changed')
    words={
        # Common constructor enables before/after mode, field rock wrapper clears it.
        0x3098e8:0xe3a00001,0x309904:0xe5c40436,0x609f98:0xe3a05000,0x609fc4:0xe5c05436,
        # Secondary condition true disables first collider, selects broken state;
        # false disables second and selects intact. Named node or whole-model gate.
        0x309484:0xe3a01000,0x30948c:0xe3500000,0x309494:0x0a000017,
        0x309498:0xe5940410,0x30949c:0xe5c05044,0x3094e0:0xe3a01001,
        0x3094ec:0xe3a00001,0x3094f0:0xe5c40435,0x3094f8:0xe5940414,
        0x3094fc:0xe3a01000,0x309500:0xe5c05044,
        0x309528:0xe1a05001,0x30952c:0xe5d01436,0x309538:0xe3510000,
        0x309540:0x0a000016,0x309548:0xe28f2068,0x309568:0xe1a01005,
        0x309570:0xe28f004c,0x309590:0xe2251001,0x3095a8:0xe2251001,
        0x3095b8:0x65746661,0x3095bc:0x72,0x3095c4:0x6f666562,0x3095c8:0x6572,
        # ARG4/6 category and ID; category3 dispatch and exact bit address.
        0x588bc8:0xe2802034,0x588bcc:0xe2800036,0x588bd0:0xe0800081,
        0x588bd4:0xe7d22001,0x588bd8:0xe1d010b0,0x588be8:0x70c8e0,
        0x582298:0x5822d4,0x5822d4:0xe5900040,
        0x52a034:0xe2800f47,0x52a038:0xe1a022a1,0x52a03c:0xe7902102,
        0x52a040:0xe201001f,0x52a044:0xe3a01001,0x52a048:0xe0120011,
        # Original owner is an inline map course entry, not scene-local storage.
        0x4ac000:0xe2860044,0x4ac004:0xe2829018,0x4ac008:0xe1d211d8,
        0x4ac00c:0xe1610381,0x4ac010:0xe0800101,0x4ac014:0xe5860040,
        0x4ac0a4:0xe1d910d0,0x4ac0a8:0xe5960040,
        0x1bbf74:0xe2805018,0x1bbf78:0xe2860f47,0x1bbf7c:0xe0851304,
        0x1bbf80:0xe3a02020,0x1bbf84:0xebfd490e,
        # Scene selection only changes course+0x10; setter writes the same bank.
        0x1bbf24:0xe59020e8,0x1bbf2c:0xe59020ec,0x1bbf34:0xe5802010,
        0x1bb724:0xe280cf47,0x1bb730:0xe08c0100,0x1bb74c:0xe5801000,
        0x4adaa8:0xe5940040,
    }
    require(all(w(a)==v for a,v in words.items()),'original wall state/owner instruction changed')


def texture_names(raw):
    b,c,_=relocated(raw)
    table,count=struct.unpack_from('<2I',b,c+36)
    names=[cstr(b,u32(b,u32(b,table+4*i)+0x1c)) for i in range(count)]
    require(len(set(names))==count,'duplicate texture name')
    return set(names)


def main():
    native_proof((ROOT/'albw-native/build/rom/eu_code.bin').read_bytes())
    files=dict(romfs_files(str(ROM)))
    tile=load_tiles(REPO/'native/runtime/field_areas.h')['FieldLight33']
    require((tile['course'],tile['scene'])==(0,32),'wall tile changed')
    origin,=[r['POS'] for r in byaml(files['World/Byaml/FieldLight_course.byaml']())['SET'] if r['NME']=='FieldLight33']
    require(origin==[0.,0.,96.],'wall origin changed')
    stage=byaml(files['World/Byaml/FieldLight33_stage.byaml']())
    common=files['World/Course/fld_o_Common.bch']()
    require((len(common),fingerprint(common),hashlib.sha256(common).hexdigest())==COMMON,'course common differs')
    common_names=texture_names(common)
    require(len(common_names)==40 and EXTERNAL<=common_names,'wall common texture closure differs')
    mult,entries=sarc(files['Archive/FieldLight33.szs']())
    header=(REPO/'native/runtime/dvr_breakwall_policy.h').read_text()
    for ident,profile,unq,serial,bit,name,n,fnv,sha,local,pairs in ROWS:
        o,=[o for o in stage['Objs'] if o['UNQ']==unq]
        require((o['TYP'],o['ID'],o['SER'],o['FLG'],o['ARG'],o['SRT'])==
                (1,ident,serial,[0]*4,[0,0,0,0,3,0,bit,0,0,0,0,0,0,0.],
                 [1.,1.,1.,0.,0.,0.,*local]),'exact wall placement changed')
        path='World/Actor/'+name+'.bch'
        raw,=[r for h,p,r in entries if h==sarc_hash(path,mult) and p in (None,path)]
        require((len(raw),fingerprint(raw),hashlib.sha256(raw).hexdigest())==(n,fnv,sha),'wall asset differs')
        require(models(raw)==(name,),'wall BCH model differs')
        b,c,_=relocated(raw);m=u32(b,u32(b,c));mesh=u32(b,m+0x40)
        nn=2 if profile!=203 else 1;nm=4 if nn==2 else 1
        require((u32(b,m+0x38),u32(b,m+0x44),u32(b,m+0x74),u32(b,m+0x80),u32(b,m+0x88))==
                (nm,len(pairs),0,nn,nn),'wall mesh/material/node layout differs')
        actual=tuple((struct.unpack_from('<H',b,mesh+0x38*i)[0],struct.unpack_from('<H',b,mesh+0x38*i+4)[0]) for i in range(len(pairs)))
        require(actual==pairs,'wall mesh node/material pairing differs')
        p=u32(b,m+0x8c)
        nodes=[cstr(b,u32(b,p+12*i+8)) for i in range(1,nn+1)]
        require(nodes==(['after','before'] if nn==2 else ['WallBreak']),'original named node dictionary differs')
        ext=set(external_textures(raw,name))
        require(ext==(EXTERNAL if nn==2 else set()),'wall external texture requirements differ')
        require(ext<=common_names,'wall texture closure incomplete')
        if nn==1:require(len(texture_names(raw))==2,'rock embedded texture count differs')
        world=tuple(a+b for a,b in zip(local,origin))
        f=lambda x:format(x,'.9g')+('f' if x%1 else '')
        row='{%d,%d,%d,%d,%d,%d,%d,%d,"%s","%s",%d,UINT64_C(0x%x),{%s},{%s}}'%(ident,profile,unq,serial,bit,len(pairs),nm,nn,name,path,n,fnv,','.join(map(f,local)),','.join(map(f,world)))
        require(row in header,'runtime exact placement differs from original')
        print('UNQ',unq,'profile',profile,'bit',bit,'world',world,'nodes',nodes,'external',sorted(ext),'sha',sha)
    print('PASS: exact original wall constructors, category3 course flag ownership, three source placements and BCH states; no live admission claim')


if __name__=='__main__':
    main()
