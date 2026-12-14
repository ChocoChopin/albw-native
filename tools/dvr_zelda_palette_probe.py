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
import sys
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
#include "native/render/dvr_command_authored.h"
static unsigned char *buf;
static size_t cap;
long g_plat_frames=1234;
static int probe;
static void *GA(uint32_t p){assert(p<cap);return buf+p;}
static uint32_t G32(uint32_t p,unsigned off){uint32_t v;memcpy(&v,GA(p+off),4);return v;}
static uint16_t G16(uint32_t p,unsigned off){uint16_t v;memcpy(&v,GA(p+off),2);return v;}
static uint8_t G8(uint32_t p,unsigned off){return *(uint8_t*)GA(p+off);}
static void read_mtx(uint32_t p,float *m,int n){assert((size_t)p+(size_t)n*4<=cap);memcpy(m,GA(p),(size_t)n*4);}
static uint32_t GPTR_OF(const void *p){assert(!p);return 0;}
extern uint32_t albw_dvr_incline_state(void);
extern void fixture_store_incline(float,int);
extern void fixture_update_incline(const float *,const float *,float);
extern int albw_x87_depth(void);
extern void albw_x87_clear(void);
extern void albw_x87_guard(const char *,void *);
static unsigned guard_calls;
static int guard_depth;
void fixture_guard(const char *where,void *ra){++guard_calls;guard_depth=albw_x87_depth();albw_x87_guard(where,ra);}
static __attribute__((noinline)) void dirty_x87(void){
#if defined(__i386__)
    albw_x87_clear();
    __asm__ volatile("fld1\n\tfld1\n\tfld1\n\tfld1\n\tfld1\n\tfld1\n\tfld1\n\tfld1" ::: "memory","st","st(1)","st(2)","st(3)","st(4)","st(5)","st(6)","st(7)");
    assert(albw_x87_depth()==8);
#endif
}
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
static DvrCmdAuthoredCall author_receipts[20];
static unsigned author_count,author_armed,author_consumed;
static int dvr_native_author_arm(const DvrCmdAuthoredCall *a){
    assert(!author_armed&&author_count<20);author_receipts[author_count]=*a;
    author_armed=1;author_consumed=0;return 1;
}
static void func_003CC090(uint32_t *ctx,uint32_t a,uint32_t n,uint32_t x){
    (void)ctx;(void)x;
    if(author_armed){assert(!author_consumed&&author_receipts[author_count].blob==a&&author_receipts[author_count].bytes==n);author_consumed=1;}
}
static void dvr_native_author_end(void){assert(author_armed&&author_consumed);author_armed=0;++author_count;}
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
static void camera_policy(unsigned mode){
    const float v[12]={1,0,0,0,0,.7071067812f,-.7071067812f,0,0,.7071067812f,.7071067812f,0};
    assert(albw_dvr_incline_state()==DVR_INCLINE_NEUTRAL);
    dirty_x87();assert(albw_dvr_incline_state()==DVR_INCLINE_NEUTRAL);
    fixture_update_incline(v,v,0.f);assert(albw_dvr_incline_state()==DVR_INCLINE_NEUTRAL);
    albw_x87_clear();dirty_x87();fixture_update_incline(v,v,-.3926990817f);
    uint32_t state=albw_dvr_incline_state();
    if(mode==1){assert(state==DVR_INCLINE_NEUTRAL);albw_x87_clear();}
    else {
        assert(albw_x87_depth()==0);
        assert(!!(state&DVR_INCLINE_ZELDA_ONLY)==(mode==0));
        uint32_t bits=dvr_incline_selected_bits(state,1);float ratio;memcpy(&ratio,&bits,4);
        assert(fabsf(ratio-(mode==3?.75f:.5f))<1e-5f);
        if(mode==0)assert(dvr_incline_selected_bits(state,0)==DVR_INCLINE_NEUTRAL);
        else assert(dvr_incline_selected_bits(state,0)==bits);
    }
    fixture_update_incline(v,v,0.f);assert(albw_dvr_incline_state()==DVR_INCLINE_NEUTRAL);
    printf("PASS production camera policy mode %u, integer ABI and neutral reset\n",mode);
}
int main(int argc,char **argv){
    if(argc==3&&!strcmp(argv[1],"--camera")){camera_policy((unsigned)atoi(argv[2]));return 0;}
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
    float row[3],instance[12],authored[28][12],expected[28][12],delta[12];
    while(fread(row,sizeof row,1,f)==1){
        fixture_store_incline(row[0],(int)row[2]);assert(fread(instance,sizeof instance,1,f)==1);
        assert(fread(authored,sizeof authored,1,f)==1&&fread(expected,sizeof expected,1,f)==1);
        memcpy(GA(world),authored,sizeof authored);
        int want=(int)row[1];
        int early=row[0]==1.f||(row[2]&&!dvr_zelda_layout(res,1))||(instance[1]==0.f&&instance[9]==0.f);
        unsigned guards=guard_calls;dirty_x87();
        int corrected=dvr_model_incline(res,instance,delta);
        int after_depth=albw_x87_depth();albw_x87_clear();
        if(corrected!=want)fprintf(stderr,"case %u factor %f scoped %f corrected %d expected %d guard %u/%u stack %d\n",cases,row[0],row[2],corrected,want,guard_calls,guards,after_depth);
        assert(corrected==want);
        if(corrected){assert(guard_calls==guards+1&&after_depth==0);
#if defined(__i386__)
            assert(guard_depth>0);
#endif
        }
        else if(early)assert(guard_calls==guards);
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
            DvrCmdAuthoredCall author={.lifetime=42,.owner=1,.node=2,.mesh=mesh,.material=3,.kind=1};
            author_count=0;
            dvr_mesh_skin(mesh,ctx,skel,loc,d,&author);
            unsigned subs=G32(mesh,0x10),nsub=G32(mesh,0x14),receipt=0;
            for(unsigned j=0;j<nsub;j++){
                unsigned sm=subs+j*0x34,kind=G8(sm,0),nb=(kind&3)?G16(sm,2):1;
                if(!G32(sm,0x2c))continue;
                assert(receipt<author_count);
                const DvrCmdAuthoredCall *a=&author_receipts[receipt++];
                assert(a->lifetime==42&&a->owner==1&&a->node==2&&a->mesh==mesh&&a->material==3&&a->kind==1);
                assert(!a->pass&&!a->camera&&a->submesh==j+1&&a->submesh_key==sm&&a->skeleton==skel);
                assert(a->skin_mode==kind&&a->palette_count==nb&&a->first_register==25);
                assert(a->flags==(DVR_CMD_AUTHOR_SKINNED|(d?DVR_CMD_AUTHOR_CORRECTED:0)));
                for(unsigned k=0;k<nb;k++)assert(a->bone[k]==G16(sm,4+2*k));
            }
            assert(receipt==author_count&&!author_armed);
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
    assert(feof(f)&&cases==80&&palettes&&lists==cases*nm);fclose(f);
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


def write_cases(path, b, res, name):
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
            # The observed ordinary Zelda world up is (0,.8386887,-.5445763).
            # Reconstruct that angle and use both scoped and legacy ratios.
            for pitch, yaw in ((0, 0), (25, 0), (-25, 170), (-math.degrees(math.atan2(.5445763,.8386887)), 0)):
                instance = actor(pitch, yaw)
                authored = [mul(instance, m) for m in animated]
                for scoped in (0,1):
                    for ratio in (0., .5, 1., 1.5, 2.):
                        effective=1. if scoped and name!='Zelda' else ratio
                        angle=math.copysign(min(abs(pitch)*effective,60.),pitch) if effective!=1. else pitch
                        target = actor(angle, yaw)
                        expected = [mul(target, m) for m in animated]
                        vals = (ratio, float(pitch != 0 and effective != 1), scoped) + flatten(instance)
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
        c.write_text(PREFIX+'\n#define albw_x87_guard fixture_guard\n'+native+'\n#undef albw_x87_guard\n'+SUFFIX)
        gfx=(ROOT/'native/sdk/gfx.c').read_text()
        camera=gfx[gfx.index('static uint32_t g_dvr_incline_bits='):gfx.index('extern int albw_dvr_dialogue_camera(')]
        camera=camera.replace('#ifdef ALBW_WINDOWS\n','')
        cam=d/'camera.c'
        cam.write_text('#include <stdlib.h>\n#include "native/render/dvr_adapt.h"\n'+camera+
                       '\nvoid fixture_store_incline(float f,int z){dvr_store_incline(f,z);}\n'
                       'void fixture_update_incline(const float *l,const float *r,float p){dvr_update_incline(l,r,p);}\n')
        sources=[c,cam,ROOT/'native/runtime/x87guard.c']
        flags=['-std=gnu11','-O2','-Wall','-Wextra','-Werror','-fno-strict-aliasing']
        if '--i386' in sys.argv:
            assert os.name=='nt'
            def wsl(p):
                p=p.resolve();return '/mnt/'+p.drive[0].lower()+p.as_posix()[2:]
            cmd=['wsl.exe','-d','Ubuntu-24.04','--','i686-w64-mingw32-gcc','-msse2','-mfpmath=sse']+flags
            cmd+=['-I',wsl(ROOT),*(wsl(p) for p in sources),'-lm','-o',wsl(exe)]
        else:
            cmd=[os.environ.get('CC','gcc')]+flags+['-I',str(ROOT),*(str(p) for p in sources),'-lm','-o',str(exe)]
        subprocess.run(cmd,check=True)
        for value,mode in ((None,0),('0',1),('1',2),('0.5',3),('invalid',0)):
            env=os.environ.copy();env.pop('ALBW_DVR_INCLINE_STRENGTH',None);env.pop('ALBW_X87_TRACE',None)
            if value is not None:env['ALBW_DVR_INCLINE_STRENGTH']=value
            subprocess.run([str(exe),'--camera',str(mode)],env=env,check=True)
        files = dict(audit.geo.romfs_files(audit.geo.ROM))
        for area, key, name in audit.ASSETS[:2]:
            raw = audit.geo.sarc_asset(files[f'Archive/{area}.szs'](), key)
            assert hashlib.sha256(raw).hexdigest()==audit.SHA[name]
            b, content, ver = audit.geo.relocated(raw); assert ver==0x21
            tab, n = struct.unpack_from('<II', b, content)
            res, = (audit.geo.u32(b, tab+4*i) for i in range(n)
                    if audit.geo.cstr(b,audit.geo.u32(b,audit.geo.u32(b,tab+4*i)+0x84))==name)
            asset=d/'asset.bin'; asset.write_bytes(b)
            cases=d/'cases.bin'; write_cases(cases,b,res,name)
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
