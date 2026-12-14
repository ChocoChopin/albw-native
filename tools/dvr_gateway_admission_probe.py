#!/usr/bin/env python3
"""Exercise the production gateway admission on the exact original assets.

Original relocated BCH data and authored stage translations are fixture
inputs. The test runs the actual h3d.c selector and transform in a bounded
guest-address shim, not the native renderer or a physical headset.
"""
import hashlib
import os
import pathlib
import struct
import subprocess
import tempfile

import dvr_gateway_lod_audit as lod

ROOT = pathlib.Path(__file__).resolve().parents[1]
PREFIX = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "native/render/dvr_architecture.h"
#include "native/render/dvr_adapt.h"
static unsigned char *buf;
static size_t cap;
static void *GA(uint32_t p){assert(p<cap);return buf+p;}
static uint32_t G32(uint32_t p,unsigned off){uint32_t v;memcpy(&v,GA(p+off),4);return v;}
static uint16_t G16(uint32_t p,unsigned off){uint16_t v;memcpy(&v,GA(p+off),2);return v;}
static float GF(uint32_t p,unsigned off){float v;memcpy(&v,GA(p+off),4);return v;}
static void read_mtx(uint32_t p,float *m,int n){memcpy(m,GA(p),(size_t)n*4);}
static const char *mode;
static int full=1;
static float factor=1;
static int zelda_only;
enum { RENV_DVR_GATEWAY_MODE };
static const char *render_env(int e){assert(e==RENV_DVR_GATEWAY_MODE);return mode;}
static int full_active(void){return full;}
static int (*albw_neighbour_full_course_active)(void)=full_active;
static uint32_t albw_dvr_incline_state(void){return dvr_incline_state(factor,zelda_only);}
'''
SUFFIX = r'''
int main(int argc,char **argv){
    assert(argc==4);unsigned id=(unsigned)atoi(argv[1]);assert(id<DVR_GATEWAY_COUNT);
    const DvrGatewaySpec *s=&dvr_gateway_specs[id];
    uint32_t res=(uint32_t)strtoul(argv[2],NULL,0);
    FILE *f=fopen(argv[3],"rb");assert(f);assert(!fseek(f,0,SEEK_END));
    long len=ftell(f);assert(len>0&&!fseek(f,0,SEEK_SET));
    cap=(size_t)len+4096;buf=calloc(1,cap);assert(buf);
    assert(fread(buf,1,(size_t)len,f)==(size_t)len);fclose(f);
    uint32_t model=((uint32_t)len+3)&~3u;
    float world[12]={1,0,0,s->world[0],0,1,0,s->world[1]+.0000052f,0,0,1,s->world[2]};
    memcpy(GA(model+0x104),world,sizeof world);
    uint32_t mesh=G32(res,0x40)+0x38*s->mesh;
    float d[12],expected[12],ratio=-1;
    mode=NULL;assert(!dvr_gateway_local(model,res,mesh,d,&ratio));
    mode="authored";assert(!dvr_gateway_local(model,res,mesh,d,&ratio));
    mode=id==DVR_GATEWAY_PRIMARY?"upright":"paired-upright";
    assert(dvr_gateway_local(model,res,mesh,d,&ratio)==s&&ratio==0);
    assert(dvr_gateway_delta_for(s,0,expected)&&!memcmp(d,expected,sizeof d));
    full=0;assert(!dvr_gateway_local(model,res,mesh,d,&ratio));full=1;
    albw_neighbour_full_course_active=NULL;assert(!dvr_gateway_local(model,res,mesh,d,&ratio));albw_neighbour_full_course_active=full_active;
    assert(!dvr_gateway_local(model,res,mesh+0x38,d,&ratio));
    if(id!=DVR_GATEWAY_PRIMARY){
        mode="upright";assert(!dvr_gateway_local(model,res,mesh,d,&ratio));
        mode="paired-dynamic";assert(!dvr_gateway_local(model,res,mesh,d,&ratio));
        factor=.5f;zelda_only=1;assert(!dvr_gateway_local(model,res,mesh,d,&ratio));zelda_only=0;
        factor=.5f;assert(dvr_gateway_local(model,res,mesh,d,&ratio)==s&&ratio==.5f);
        world[3]+=.01f;memcpy(GA(model+0x104),world,sizeof world);
        assert(!dvr_gateway_local(model,res,mesh,d,&ratio));
        world[3]=s->world[0];memcpy(GA(model+0x104),world,sizeof world);
        uint32_t bad=0;memcpy(GA(res),&bad,4);
        assert(!dvr_gateway_local(model,res,mesh,d,&ratio));
    }
    printf("PASS gateway admission %s mesh %u\n",s->name,s->mesh);free(buf);return 0;
}
'''


def main():
    g=lod.geo
    files=dict(g.romfs_files(str(g.ROM)))
    specs=[('FieldLight16',0x1ba1b770,'775435faebf94d4d54a582a167cf09cdd0c901cb130deff8c3e4d6810ae146fa')]
    specs.extend((s[0],s[1],s[-1]) for s in lod.ASSETS)
    text=(ROOT/'native/sdk/h3d.c').read_text()
    a=text.index('static const DvrGatewaySpec *dvr_gateway_local(')
    b=text.index('static int dvr_gateway_report_once(',a)
    with tempfile.TemporaryDirectory(prefix='dvr-gateway-admit-') as tmp:
        d=pathlib.Path(tmp); c=d/'admission.c';exe=d/('admission.exe' if os.name=='nt' else 'admission')
        c.write_text(PREFIX+text[a:b]+SUFFIX)
        subprocess.run([os.environ.get('CC','gcc'),'-std=c11','-Wall','-Wextra','-Werror','-I',str(ROOT),str(c),'-lm','-o',str(exe)],check=True)
        for i,(area,key,digest) in enumerate(specs):
            raw=g.sarc_asset(files['Archive/'+area+'.szs'](),key)
            assert hashlib.sha256(raw).hexdigest()==digest
            b,content,version=g.relocated(raw);assert version==0x21
            res=g.u32(b,g.u32(b,content))
            p=d/f'fixture-{i}.bin';p.write_bytes(b)
            subprocess.run([str(exe),str(i),hex(res),str(p)],check=True)
    print('Original asset admission passed; actual live selected mesh and raster acceptance remain separate.')


if __name__=='__main__':
    main()
