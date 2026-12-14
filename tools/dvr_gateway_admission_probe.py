#!/usr/bin/env python3
"""Exercise the production gateway admission on the exact original assets.

Original relocated BCH data and authored stage translations are fixture
inputs. The test runs the actual h3d.c selector and transform in a bounded
guest-address shim, plus the real ordinary/alternate producer composition
and uniform restoration against a mocked command sink, not a physical headset.
"""
import hashlib
import os
import pathlib
import struct
import subprocess
import sys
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
static uint8_t G8(uint32_t p,unsigned off){return *(uint8_t*)GA(p+off);}
static float GF(uint32_t p,unsigned off){float v;memcpy(&v,GA(p+off),4);return v;}
static void read_mtx(uint32_t p,float *m,int n){memcpy(m,GA(p),(size_t)n*4);}
static const char *mode;
static int full=1;
static uint32_t state=DVR_INCLINE_NEUTRAL;
long g_plat_frames=4199;
extern int albw_x87_depth(void);
extern void albw_x87_clear(void);
extern void albw_x87_guard(const char *,void *);
static unsigned guards;
static int guard_depth;
static void fixture_guard(const char *where,void *ra){
    ++guards;guard_depth=albw_x87_depth();albw_x87_guard(where,ra);
}
static __attribute__((noinline)) void dirty_x87(void){
#if defined(__i386__)
    albw_x87_clear();
    __asm__ volatile("fld1\n\tfld1\n\tfld1\n\tfld1\n\tfld1\n\tfld1\n\tfld1\n\tfld1" ::: "memory","st","st(1)","st(2)","st(3)","st(4)","st(5)","st(6)","st(7)");
    assert(albw_x87_depth()==8);
#endif
}
enum { RENV_DVR_GATEWAY_MODE, RENV_DVR_GATEWAY_PROBE_AT };
static const char *render_env(int e){
    if(e==RENV_DVR_GATEWAY_MODE)return mode;
    assert(e==RENV_DVR_GATEWAY_PROBE_AT);return "4199";
}
static int full_active(void){return full;}
static int (*albw_neighbour_full_course_active)(void)=full_active;
static uint32_t albw_dvr_incline_state(void){return state;}
'''
PRODUCER_STUBS = r'''
/* Mock only the external command/actor boundaries. Both production
 * gateway producers below are extracted verbatim from the live TU. */
static float sink[12],base_expected[12],corrected_expected[12];
static uint32_t target_mesh,draw_mesh;
static unsigned writes,draws,corrected_draws,expect_corrected;
static void ctx_floats(uint32_t *ctx,int reg,const float *m,int count){
    assert(reg==9&&count==3);memcpy(sink,m,sizeof sink);++writes;++ctx[0];
}
static void record_draw(uint32_t mesh,uint32_t *ctx){
    const float *expected=expect_corrected&&mesh==target_mesh?corrected_expected:base_expected;
    for(unsigned i=0;i<12;i++)assert(fabsf(sink[i]-expected[i])<1e-5f);
    if(expect_corrected&&mesh==target_mesh)++corrected_draws;
    ++draws;++ctx[0];
}
static void func_005681C0(uint32_t mesh,uint32_t *ctx,uint32_t x,uint32_t y){
    (void)x;(void)y;record_draw(mesh,ctx);
}
typedef struct {unsigned count;struct {uint32_t index,count;} ranges[2];} DvrRoomvisSnapshot;
static void dvr_mesh_list_unskinned(uint32_t mesh,uint32_t *ctx,uint32_t *list,uint32_t x,const DvrRoomvisSnapshot *snapshot){
    assert(!list&&!x&&snapshot->count==1&&snapshot->ranges[0].count==3);
    record_draw(mesh,ctx);
}
static int (*albw_neighbour_skip_low)(uint32_t)=NULL;
static int dvr_model_incline(uint32_t r,const float *m,float *delta){(void)r;(void)m;(void)delta;return 0;}
static int dvr_sweep_trace(uint32_t a,uint32_t b,uint32_t c,const float *m,uint32_t d){
    (void)a;(void)b;(void)c;(void)m;(void)d;return 0;
}
static void dvr_zelda_pose_receipt(uint32_t a,uint32_t b,uint32_t c,uint32_t d,const float *m,unsigned e,const float *f){
    (void)a;(void)b;(void)c;(void)d;(void)m;(void)e;(void)f;abort();
}
static unsigned data_007270F4=1;
static float data_007AF2A4[12];
static int func_00100174(unsigned *a){(void)a;abort();}
static int temporal_scope(uint32_t a,uint32_t b,uint32_t c,unsigned d,const float *m,uint32_t e,int f){
    (void)a;(void)b;(void)c;(void)d;(void)m;(void)e;(void)f;return 0;
}
static void interp_temporal_record_end(void){abort();}
static void dvr_mesh_skin(uint32_t a,uint32_t *b,uint32_t c,uint32_t d,const float *e,const void *author){
    (void)a;(void)b;(void)c;(void)d;(void)e;(void)author;abort();
}
'''
SUFFIX = r'''
static void expect_foot(const DvrGatewaySpec *s,const float d[12],float ratio){
    const float foot[3]={3.f,0,s->pivot};
    for(unsigned r=0;r<3;r++){
        double v=d[4*r+3];for(unsigned c=0;c<3;c++)v+=(double)d[4*r+c]*foot[c];
        assert(fabs(v-foot[r])<5e-6);
    }
    /* Independent measured pillar vector, original LOD geometry. */
    const double lean=s==&dvr_gateway_specs[DVR_GATEWAY_DARK_PRIMARY]?.344956885636533:
        s>=&dvr_gateway_specs[DVR_GATEWAY_DARK_PAIR_HIGH]?( .34906531023491916+.3449570098395396)*.5:
        atan2(1.647650,4.590199);
    const double y=cos(lean),z=-sin(lean);
    double a=atan2(-(d[9]*y+d[10]*z),d[5]*y+d[6]*z);
    assert(fabs(a-atan2(-z,y)*ratio)<2e-6);
}
static void put32(uint32_t p,unsigned off,uint32_t v){memcpy(GA(p+off),&v,4);}
static void probe_producers(const DvrGatewaySpec *s,uint32_t model,uint32_t res){
    uint32_t obj=model+0x200,holder=model+0x300,loc=model+0x400;
    put32(obj,0xA8,model);put32(model,0x50,holder);put32(holder,8,res);
    *(uint8_t*)GA(model+0x30)=1;*(uint8_t*)GA(loc+0x1A)=9;
    read_mtx(model+0x104,base_expected,12);
    target_mesh=G32(res,0x40)+s->mesh*0x38;
    /* Independent analytic world-matrix oracle for the authored unit
     * basis, measured lean and shared pivot. */
    double lean=s==&dvr_gateway_specs[DVR_GATEWAY_DARK_PRIMARY]?.344956885636533:
        s>=&dvr_gateway_specs[DVR_GATEWAY_DARK_PAIR_HIGH]?( .34906531023491916+.3449570098395396)*.5:
        atan2(1.647650,4.590199);
    double a=lean*.5,c=cos(a),z=sin(a);
    memcpy(corrected_expected,base_expected,sizeof base_expected);
    corrected_expected[5]=(float)c;corrected_expected[6]=(float)-z;
    corrected_expected[9]=(float)z;corrected_expected[10]=(float)c;
    corrected_expected[7]+=(float)(s->pivot*z);
    corrected_expected[11]+=(float)(s->pivot*(1-c));
    state=dvr_incline_state(.5f,s!=&dvr_gateway_specs[DVR_GATEWAY_PRIMARY]);
    for(unsigned active=0;active<2;active++){
        mode=active?"world-dynamic":"authored";
        expect_corrected=active;
        for(unsigned route=0;route<3;route++){
            uint32_t ctx[1]={0};
            writes=draws=corrected_draws=0;
            if(route==2)func_00387E58(obj,ctx,loc,0);
            else{
                /* Ordinary same-model path already has its base uniform.
                 * Repeated sibling meshes exercise the restore rule. */
                memcpy(sink,base_expected,sizeof sink);
                for(unsigned i=0;i<s->meshes;i++){
                    draw_mesh=G32(res,0x40)+i*0x38;
                    ordinary_tail(model,draw_mesh,ctx,loc,route==0);
                }
            }
            assert(draws==s->meshes&&corrected_draws==active);
            assert(writes==(route==2?1:0)+2*active);
            assert(!memcmp(sink,base_expected,sizeof sink));
        }
    }
    state=DVR_INCLINE_NEUTRAL;mode=NULL;
}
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
    probe_producers(s,model,res);
    uint32_t mesh=G32(res,0x40)+0x38*s->mesh;
    float d[12],expected[12],ratio=-1;
    mode=NULL;assert(!dvr_gateway_local(model,res,mesh,d,&ratio));
    mode="authored";assert(!dvr_gateway_local(model,res,mesh,d,&ratio));
    state=dvr_incline_state(.5f,1);
    unsigned before=guards;
    mode=NULL;dirty_x87();assert(!dvr_gateway_local(model,res,mesh,d,&ratio));
    albw_x87_clear();assert(guards==before);
    mode="dynamic";dirty_x87();assert(!dvr_gateway_local(model,res,mesh,d,&ratio));
    albw_x87_clear();assert(guards==before);
    mode="authored";assert(!dvr_gateway_local(model,res,mesh,d,&ratio));
    state=DVR_INCLINE_NEUTRAL;
    mode="world-upright";
    assert(dvr_gateway_local(model,res,mesh,d,&ratio)==s&&ratio==0);
    assert(dvr_gateway_delta_for(s,0,expected)&&!memcmp(d,expected,sizeof d));
    full=0;assert(!dvr_gateway_local(model,res,mesh,d,&ratio));full=1;
    albw_neighbour_full_course_active=NULL;assert(!dvr_gateway_local(model,res,mesh,d,&ratio));albw_neighbour_full_course_active=full_active;
    assert(!dvr_gateway_local(model,res,mesh+0x38,d,&ratio));
    if(id!=DVR_GATEWAY_PRIMARY){
        mode="upright";assert(!dvr_gateway_local(model,res,mesh,d,&ratio));
        mode="world-dynamic";assert(!dvr_gateway_local(model,res,mesh,d,&ratio));
        state=dvr_incline_state(.5f,1);
        before=guards;dirty_x87();
        const DvrGatewaySpec *got=dvr_gateway_local(model,res,mesh,d,&ratio);
        int depth=albw_x87_depth();albw_x87_clear();
        assert(got==s&&ratio==.5f&&guards==before+1&&depth==0);
#if defined(__i386__)
        assert(guard_depth==8);
#endif
        expect_foot(s,d,.5f);
        state=dvr_incline_state(.5f,0);assert(dvr_gateway_local(model,res,mesh,expected,&ratio)==s&&ratio==.5f);
        assert(!memcmp(d,expected,sizeof d));
        /* Reject scope expansion to nearby mesh/name or an altered centre. */
        before=guards;assert(!dvr_gateway_local(model,res,mesh+0x38,d,&ratio)&&guards==before);
        uint32_t np=G32(res,0x84);char *name=GA(np),ch=*name;*name='X';
        assert(!dvr_gateway_local(model,res,mesh,d,&ratio)&&guards==before);*name=ch;
        float centre=GF(mesh,0x20),bad_centre=centre+.01f;
        memcpy(GA(mesh+0x20),&bad_centre,4);
        assert(!dvr_gateway_local(model,res,mesh,d,&ratio));memcpy(GA(mesh+0x20),&centre,4);
        world[3]+=.01f;memcpy(GA(model+0x104),world,sizeof world);
        assert(!dvr_gateway_local(model,res,mesh,d,&ratio));
        world[3]=s->world[0];memcpy(GA(model+0x104),world,sizeof world);
        uint32_t bad=0;memcpy(GA(res),&bad,4);
        assert(!dvr_gateway_local(model,res,mesh,d,&ratio));
    }else{
        state=dvr_incline_state(.5f,1);mode="paired-dynamic";
        assert(!dvr_gateway_local(model,res,mesh,d,&ratio));
        state=dvr_incline_state(.5f,0);mode="dynamic";
        assert(dvr_gateway_local(model,res,mesh,d,&ratio)==s&&ratio==.5f);
        expect_foot(s,d,.5f);
    }
    printf("PASS gateway admission %s mesh %u\n",s->name,s->mesh);free(buf);return 0;
}
'''


def main():
    g=lod.geo
    files=dict(g.romfs_files(str(g.ROM)))
    specs=[('FieldLight16',0x1ba1b770,'775435faebf94d4d54a582a167cf09cdd0c901cb130deff8c3e4d6810ae146fa')]
    specs.extend((s[0],s[1],s[-1]) for s in lod.ASSETS)
    specs.extend([
        ('FieldDark16',0xafb8443e,'871b0f67a817e44841cae4225124fc54b4c8d8b157f8ce9af1ff8cbedd3de1e9'),
        ('FieldDark9',0x844d6aa7,'aacf13e3579cb512ccbf719f16e3e5926e4ec0c244683431f0bd4dc65c392496'),
        ('FieldDark16',0xa1ebcf28,'0336143ee298fbe37a9ab339b02d7111390cc68f267f684fdeed733f915d0e0a'),
    ])
    text=(ROOT/'native/sdk/h3d.c').read_text()
    a=text.index('static const DvrGatewaySpec *dvr_gateway_local(')
    b=text.index('static int dvr_gateway_report_once(',a)
    end_helpers=text.index('/* mesh -> its culling entry',b)
    normal=text.index('void func_00170558(')
    g0=text.index('    float gate_base[12]',normal)
    g1=text.index('    unsigned bn=',g0)
    d0=text.index('        if(gateway)ctx_mtx34(ctx,G8(loc,0x1A),gate_world);',g1)
    d1=text.index('\n    }\n    if(temporal)',d0)
    alt0=text.index('void func_00387E58(')
    alt1=text.index('/* USA 002C3870',alt0)
    ordinary=r'''
static void ordinary_tail(uint32_t model,uint32_t mesh,uint32_t *ctx,uint32_t loc,int lists){
    const float *correction=NULL;uint32_t y=0;
    DvrRoomvisSnapshot snapshot={1,{{0,3}}};
'''+text[g0:g1]+text[d0:d1]+'\n}\n'
    with tempfile.TemporaryDirectory(prefix='dvr-gateway-admit-') as tmp:
        d=pathlib.Path(tmp); c=d/'admission.c';exe=d/('admission.exe' if os.name=='nt' else 'admission')
        c.write_text(PREFIX+PRODUCER_STUBS+'\n#define albw_x87_guard fixture_guard\n'+text[a:b]+
                     '\n#undef albw_x87_guard\n'+text[b:end_helpers]+ordinary+text[alt0:alt1]+SUFFIX)
        flags=['-std=gnu11','-O2','-Wall','-Wextra','-Werror','-fno-strict-aliasing']
        sources=[c,ROOT/'native/runtime/x87guard.c']
        if '--i386' in sys.argv:
            assert os.name=='nt'
            def wsl(p):
                p=p.resolve();return '/mnt/'+p.drive[0].lower()+p.as_posix()[2:]
            cmd=['wsl.exe','-d','Ubuntu-24.04','--','i686-w64-mingw32-gcc','-msse2','-mfpmath=sse']+flags
            cmd+=['-I',wsl(ROOT),*(wsl(p) for p in sources),'-lm','-o',wsl(exe)]
        else:
            cmd=[os.environ.get('CC','gcc')]+flags+['-I',str(ROOT),*(str(p) for p in sources),'-lm','-o',str(exe)]
        subprocess.run(cmd,check=True)
        for i,(area,key,digest) in enumerate(specs):
            raw=g.sarc_asset(files['Archive/'+area+'.szs'](),key)
            assert hashlib.sha256(raw).hexdigest()==digest
            b,content,version=g.relocated(raw);assert version==0x21
            res=g.u32(b,g.u32(b,content))
            p=d/f'fixture-{i}.bin';p.write_bytes(b)
            subprocess.run([str(exe),str(i),hex(res),str(p)],check=True)
    print('Original asset admission and producer composition/restore passed; actual live selected mesh and raster acceptance remain separate.')


if __name__=='__main__':
    main()
