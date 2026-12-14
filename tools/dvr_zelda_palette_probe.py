#!/usr/bin/env python3
"""Run native Zelda skin-palette producers against exact original BCH data.

The animated poses are controlled inputs, not recordings of the owner's
cutscene. A separately constructed local-pose/actor transform is the oracle.
No game, GPU, save data, or extracted asset is modified or retained.
"""
import hashlib
import math
import os
from pathlib import Path
import struct
import subprocess
import tempfile

import dvr_zelda_bind_audit as audit

ROOT = Path(__file__).resolve().parents[1]

PREFIX = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "native/render/dvr_adapt.h"
static unsigned char *buf;
static size_t cap;
static long g_plat_frames=1234;
static int probe;
static float factor;
static void *GA(uint32_t p){assert(p<cap);return buf+p;}
static uint32_t G32(uint32_t p,unsigned off){uint32_t v;memcpy(&v,GA(p+off),4);return v;}
static uint16_t G16(uint32_t p,unsigned off){uint16_t v;memcpy(&v,GA(p+off),2);return v;}
static uint8_t G8(uint32_t p,unsigned off){return *(uint8_t*)GA(p+off);}
static void read_mtx(uint32_t p,float *m,int n){assert((size_t)p+(size_t)n*4<=cap);memcpy(m,GA(p),(size_t)n*4);}
static uint32_t GPTR_OF(const void *p){assert(!p);return 0;}
static float albw_dvr_incline_factor(void){return factor;}
enum { RENV_DVR_ACTOR_PROBE };
static const char *render_env(int e){assert(e==RENV_DVR_ACTOR_PROBE);return probe?"1":NULL;}
typedef struct {unsigned count;struct {uint32_t index,count;} ranges[1];} DvrRoomvisSnapshot;
static unsigned draws,uploads;
static float actual[20][20*12];
static unsigned rows[20];
static void ctx_floats(uint32_t *ctx,int reg,const float *m,int n){
    (void)ctx;assert(reg==25 && n>0 && n<=60 && n%3==0 && uploads<20);
    rows[uploads]=(unsigned)n;memcpy(actual[uploads++],m,(size_t)n*16);
}
static void ctx_bools(uint32_t *ctx,uint16_t v){(void)ctx;(void)v;}
static void ctx_draw(uint32_t *ctx,uint32_t index,uint32_t count){(void)ctx;assert(index==123&&count==6);++draws;}
static void func_003CC090(uint32_t *ctx,uint32_t a,uint32_t n,uint32_t x){(void)ctx;(void)a;(void)n;(void)x;}
'''

SUFFIX = r'''
/* Independent double-precision affine oracle, including inverse-bind
 * multiplication. Compare exactly the floats passed to the native recorder. */
static void expect(const float *a,const float *b,const float *got){
    for(unsigned r=0;r<3;r++)for(unsigned c=0;c<4;c++){
        double v=a[4*r+c];
        if(b){v=c==3?a[4*r+3]:0;for(unsigned k=0;k<3;k++)v+=(double)a[4*r+k]*b[4*k+c];}
        assert(isfinite(got[4*r+c])&&fabs(v-got[4*r+c])<2e-5*(1+fabs(v)));
    }
}
static unsigned verify_raw(uint32_t mesh,const float (*expected)[12],uint32_t bones){
    unsigned subs=G32(mesh,0x10),nsub=G32(mesh,0x14);assert(nsub&&uploads==nsub);
    unsigned palettes=0;
    for(unsigned s=0;s<nsub;s++){
        unsigned sm=subs+s*0x34,kind=G8(sm,0),nb=(kind&3)?G16(sm,2):1;
        assert(nb&&nb<=20&&rows[s]==3*nb);
        for(unsigned i=0;i<nb;i++){
            unsigned bone=G16(sm,4+2*i);assert(bone<28);
            float ib[12],*bind=NULL;
            if(kind&1){read_mtx(bones+bone*0x64+0x2c,ib,12);bind=ib;}
            expect(expected[bone],bind,actual[s]+12*i);++palettes;
        }
    }
    return palettes;
}
int main(int argc,char **argv){
    assert(argc==4);unsigned res=(unsigned)strtoul(argv[1],NULL,0);
    FILE *f=fopen(argv[2],"rb");assert(f&&!fseek(f,0,SEEK_END));
    long len=ftell(f);assert(len>0&&!fseek(f,0,SEEK_SET));
    cap=(size_t)len+4096;buf=calloc(1,cap);assert(buf);
    assert(fread(buf,1,(size_t)len,f)==(size_t)len);fclose(f);
    unsigned char *original=malloc((size_t)len);assert(original);memcpy(original,buf,(size_t)len);
    unsigned skel=((unsigned)len+3)&~3u,world=skel+0x100,loc=skel+0x80;
    memcpy(GA(skel+0x14),&world,4);*(uint8_t*)GA(loc+2)=25;
    unsigned first=G32(res,0x40),nm=G32(res,0x44),bones=G32(res,0x70);
    assert(G32(res,0x74)==28&&nm==4);
    f=fopen(argv[3],"rb");assert(f);unsigned cases=0,palettes=0,lists=0;
    float row[2],instance[12],authored[28][12],expected[28][12],delta[12];
    while(fread(row,sizeof row,1,f)==1){
        factor=row[0];assert(fread(instance,sizeof instance,1,f)==1);
        assert(fread(authored,sizeof authored,1,f)==1&&fread(expected,sizeof expected,1,f)==1);
        memcpy(GA(world),authored,sizeof authored);
        int corrected=dvr_model_incline(res,instance,delta);
        assert(corrected==(int)row[1]);
        const float *d=corrected?delta:NULL;uint32_t ctx[5]={0};
        DvrZeldaPose pose;
        assert(dvr_zelda_pose_sample(res,skel,instance,d,&pose));
        assert(!memcmp(pose.native[0],instance,sizeof instance));
        assert(!memcmp(pose.native[1],authored[0],sizeof instance));
        assert(!memcmp(pose.native[2],authored[1],sizeof instance));
        expect(pose.native[0],NULL,pose.native[0]);
        if(d)expect(d,instance,pose.uploaded[0]);
        else assert(!memcmp(pose.uploaded[0],instance,sizeof instance));
        expect(expected[0],NULL,pose.uploaded[1]);
        expect(expected[1],NULL,pose.uploaded[2]);
        /* Reject invalid layout and nonfinite pose without writing output. */
        DvrZeldaPose saved=pose;
        assert(!dvr_zelda_pose_sample(res,0,instance,d,&pose));
        uint32_t nb=27;memcpy(GA(res+0x74),&nb,4);
        assert(!dvr_zelda_pose_sample(res,skel,instance,d,&pose));
        nb=28;memcpy(GA(res+0x74),&nb,4);
        float bad=NAN;memcpy(GA(world),&bad,4);
        assert(!dvr_zelda_pose_sample(res,skel,instance,d,&pose));
        assert(!memcmp(&saved,&pose,sizeof pose));
        memcpy(GA(world),authored,sizeof authored);
        if(cases==0){
            /* The same actual receipt formatter used at all selected
             * producers; no output until the explicit trace flag. */
            dvr_zelda_pose_receipt(res,first,loc,skel,instance,0,d);
            probe=1;
            for(unsigned route=0;route<3;route++)
                dvr_zelda_pose_receipt(res,first,loc,skel,instance,route,d);
            probe=0;
        }
        for(unsigned i=0;i<nm;i++){
            unsigned mesh=first+i*0x38;uploads=draws=0;
            dvr_mesh_skin(mesh,ctx,skel,loc,d);
            palettes+=verify_raw(mesh,expected,bones);
            assert(!draws);
            /* Also exercise the production selected-list path with a
             * positive index range and the original mesh culling bone. */
            uploads=draws=0;
            DvrRoomvisSnapshot selected={1,{{123,6}}};
            dvr_mesh_list_skin(mesh,ctx,skel,NULL,loc,d,&selected);
            unsigned bone=G16(mesh_cull(mesh),0x1a);assert(bone<28);
            assert(uploads==1&&rows[0]==3&&draws==1);
            expect(expected[bone],NULL,actual[0]);++lists;
        }
        assert(!memcmp(GA(world),authored,sizeof authored));
        assert(!memcmp(buf,original,(size_t)len));++cases;
    }
    assert(feof(f)&&cases==30&&palettes&&lists==cases*nm);fclose(f);
    printf("PASS %s: %u controlled animated poses, %u palette matrices, %u selected-list uploads\n",
        (const char*)GA(G32(res,0x84)),cases,palettes,lists);
    free(original);free(buf);return 0;
}
'''


def mul(a, b):
    return tuple(tuple(sum(a[i][k] * b[k][j] for k in range(3)) +
                       (a[i][3] if j == 3 else 0) for j in range(4)) for i in range(3))


def actor(pitch, yaw):
    a, b = math.radians(pitch), math.radians(yaw)
    x, y, u, v = math.cos(a), math.sin(a), math.cos(b), math.sin(b)
    return ((u, v*y, v*x, -1.0), (0, x, -y, 6.0), (-v, u*y, u*x, -54.5))


def flatten(matrix):
    return tuple(v for row in matrix for v in row)


def write_cases(path, b, res):
    # Preserve the original resource bytes and change controlled local pose
    # rotations in a separate reference copy. Keep the hierarchy and actual
    # original inverse binds/material/mesh/culling and palette references.
    bo = audit.geo.u32(b, res+0x70)
    with path.open('wb') as f:
        for pose in (-1, 1):
            local = bytearray(b)
            for bone, degrees in ((0, 11*pose), (1, -17*pose), (6, 23*pose)):
                off = bo+bone*0x64+0x14
                a = audit.geo.fp(local, off, 1)[0]
                struct.pack_into('<f', local, off, a+math.radians(degrees))
            animated = audit.geo.bones(local, res)
            for pitch, yaw in ((0, 0), (25, 0), (-25, 170)):
                instance = actor(pitch, yaw)
                authored = [mul(instance, m) for m in animated]
                for ratio in (0., .5, 1., 1.5, 2.):
                    target = actor(pitch*ratio, yaw)
                    expected = [mul(target, m) for m in animated]
                    vals = (ratio, float(pitch != 0 and ratio != 1)) + flatten(instance)
                    vals += tuple(v for m in authored for v in flatten(m))
                    vals += tuple(v for m in expected for v in flatten(m))
                    f.write(struct.pack('<'+'f'*len(vals), *vals))


def main():
    source = (ROOT/'native/sdk/h3d.c').read_text()
    def section(a, b):
        start = source.index(a)
        return source[start:source.index(b, start)]
    native = section('static void mtx34_mul(', '/* Exact draw-producer inventory')
    native += section('static void dvr_correct_matrix(', '/* USA 00568798')
    native += section('static void dvr_mesh_skin(', '/* EU data addresses')
    with tempfile.TemporaryDirectory(prefix='dvr-zelda-palette-') as tmp:
        d = Path(tmp); c = d/'probe.c'; exe = d/('probe.exe' if os.name=='nt' else 'probe')
        c.write_text(PREFIX+native+SUFFIX)
        subprocess.run([os.environ.get('CC','gcc'),'-std=c11','-Wall','-Wextra','-Werror',
                        '-I',str(ROOT),str(c),'-lm','-o',str(exe)],check=True)
        files = dict(audit.geo.romfs_files(audit.geo.ROM))
        for area, key, name in audit.ASSETS[:2]:
            raw = audit.geo.sarc_asset(files[f'Archive/{area}.szs'](), key)
            assert hashlib.sha256(raw).hexdigest()==audit.SHA[name]
            b, content, ver = audit.geo.relocated(raw); assert ver==0x21
            tab, n = struct.unpack_from('<II', b, content)
            res, = (audit.geo.u32(b, tab+4*i) for i in range(n)
                    if audit.geo.cstr(b,audit.geo.u32(b,audit.geo.u32(b,tab+4*i)+0x84))==name)
            asset=d/'asset.bin'; asset.write_bytes(b)
            cases=d/'cases.bin'; write_cases(cases,b,res)
            run=subprocess.run([str(exe),hex(res),str(asset),str(cases)],capture_output=True,text=True)
            if run.returncode:
                print(run.stdout,run.stderr);run.check_returncode()
            receipts=run.stderr.splitlines()
            assert len(receipts)==9,receipts
            for i,line in enumerate(receipts):
                assert line.startswith(f'DVR_ZELDA_POSE: f=1234 name={name} '),line
                assert f' mesh=0 route={i//3} part={("instance","root","spine")[i%3]} ratio=0.0000000 corrected=0 ' in line,line
                assert 'native_up=' in line and 'gpu_up=' in line,line
            print(run.stdout,end='')
    print('Production raw/list palette parity; actual cutscene pose still requires runtime evidence.')


if __name__ == '__main__':
    main()
