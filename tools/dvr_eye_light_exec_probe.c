#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "fraglight.h"

typedef unsigned GLuint;
static RFragState frag;
RFragState *render_frag_state(void){return &frag;}
void render_frag_dirty(void){}

/* The production state layout, op encoder and executor, not a copy. */
#include "fl_eye_exact.inc"

long g_plat_frames=10;
int dvr_visual_trace_frame(long f){(void)f;return 0;}
static uint8_t mem[4096];
static uint32_t cmd[64];
static ROp last;
static unsigned calls;

int albw_mem_ss_region(int i,uint8_t **base,uint32_t *committed){
    if(i)return -1;
    *base=mem;*committed=sizeof mem;return 0;
}
uint32_t *render_rec(uint32_t *p,const ROp *op){
    assert(p==cmd);last=*op;calls++;return p+2;
}
extern void func_003FC2F8(int32_t *,uint16_t *,int32_t);
static uint32_t va(unsigned off){return (uint32_t)(uintptr_t)(mem+off);}
static void put(unsigned off,uint32_t v){memcpy(mem+off,&v,4);}

static void fixture(void){
    memset(mem,0,sizeof mem);
    put(0,va(0x300));put(4,2);
    for(unsigned b=0;b<2;b++){
        unsigned dir=0x100+b*0x20;
        put(8+b*0x20,va(dir));put(dir+4,(48u<<16)|16);
        put(16+b*0x20,va(0x500+b*0x200));put(20+b*0x20,va(0x600+b*0x200));put(24+b*0x20,64);
        for(unsigned e=0;e<2;e++){
            unsigned off=0x510+b*0x200+e*0x100;
            /* Distinct x values across bank/eye; point z=2, spot z=3. */
            static const unsigned x[4]={0x3c00,0x4000,0x4200,0x4400};
            put(off,0x3c000000|x[2*b+e]);put(off+4,0x801f0144);put(off+8,0x4000);
            put(off+16,0x44004000);put(off+20,0x804f0164);put(off+24,0x4200);
            put(off+28,0x18000800);put(off+32,0x1fff);put(off+40,1);put(off+44,0xf023d);
        }
    }
}
static void bind_initial(void){
    memset(&S,0,sizeof S);
    FLEnv env={.enable=1,.nlights=2,.perm={0,2},.ambient={13,27,39},.spot_mask=4,.da_mask=5};
    ROp op=fraglight_op(FL_ENV,&env,sizeof env);fraglight_exec(&op);
    for(unsigned id=0;id<8;id++){
        FLLight l={.id=(uint8_t)id,.parts=FLL_COLOR|FLL_CONFIG|FLL_DIST,
                   .directional=(uint8_t)(id==0),.two_sided=1,.geo0=1,.diffuse={7,8,9},
                   .ambient={4,5,6},.spec0={10,11,12},.spec1={13,14,15},.da_bias=0.25f,.da_scale=0.5f};
        op=fraglight_op(FL_LIGHT,&l,sizeof l);fraglight_exec(&op);
        FLPos p={0};p.n=1;p.l[0].id=(uint8_t)id;p.l[0].directional=l.directional;
        for(int k=0;k<3;k++){p.l[0].pos[k]=(float)(20+id+k);p.l[0].spot[k]=(float)(30+id+k);}
        op=fraglight_op(FL_POS,&p,sizeof p);fraglight_exec(&op);
    }
    FLLutCfg cfg={.abs=3,.sel={1,2,3},.scale={1,2,3},.set=7};
    op=fraglight_op(FL_LUTCFG,&cfg,sizeof cfg);fraglight_exec(&op);
    FLLutBind b={.id=3,.lut=17};op=fraglight_op(FL_LUT,&b,sizeof b);fraglight_exec(&op);
}
static int invoke(unsigned set,unsigned lit){
    uint16_t state[0x11]={0};state[0]=(uint16_t)lit;state[0x10]=(uint16_t)set;
    int32_t ctx=(int32_t)(uintptr_t)cmd;unsigned n=calls;
    func_003FC2F8(&ctx,state,(int32_t)va(0));
    assert(calls-n<=1);
    assert((uint32_t)ctx==(uint32_t)(uintptr_t)(cmd+(calls-n)*2));
    return calls!=n;
}

int main(int argc,char **argv){
    assert(argc==2&&sizeof(void*)==4);
    int enabled=argv[1][0]=='1';
    fixture();bind_initial();
    if(!enabled){
        __typeof__(S) before=S;
        assert(!invoke(1,1)&&!memcmp(&S,&before,sizeof S));
        puts("default path: no selected-block override, native command and lighting state unchanged");return 0;
    }
    for(unsigned bank=0;bank<2;bank++)for(unsigned eye=0;eye<2;eye++){
        put(0x48,bank);mem[0x4c]=(uint8_t)eye;
        __typeof__(S) expected=S;
        assert(invoke(1,1)&&last.type==ROP_FL&&last.u.fl.kind==FL_EYE_POS);
        expected.light[0].pos[0]=(float)(1+2*bank+eye);
        expected.light[0].pos[1]=1.0f;expected.light[0].pos[2]=2.0f;
        expected.light[2].pos[0]=2.0f;expected.light[2].pos[1]=4.0f;expected.light[2].pos[2]=3.0f;
        expected.light[2].spot[0]=1.0f;expected.light[2].spot[1]=-1.0f;expected.light[2].spot[2]=-1.0f/2048.0f;
        expected.gen++;
        fraglight_exec(&last);
        assert(!memcmp(&S,&expected,sizeof S));
    }
    __typeof__(S) before=S;
    assert(!invoke(0,1)&&!invoke(1,0)&&!invoke(2,1));
    fixture();put(0x528,1); /* ambiguous nonzero exponent-0 position */
    assert(!invoke(1,1));
    fixture();put(0x53c,0); /* missing original terminator */
    assert(!invoke(1,1)&&!memcmp(&S,&before,sizeof S));
    FLEyePos bad={0};bad.n=2;bad.l[0].id=0;bad.l[0].pos[0]=777.0f;bad.l[1].id=0;
    ROp op=fraglight_op(FL_EYE_POS,&bad,sizeof bad);fraglight_exec(&op);
    assert(!memcmp(&S,&before,sizeof S));
    bad.l[1].id=1;bad.l[1].pos[1]=NAN;op=fraglight_op(FL_EYE_POS,&bad,sizeof bad);fraglight_exec(&op);
    assert(!memcmp(&S,&before,sizeof S));
    puts("actual i386 producer/executor: both eyes/banks, direction/config/LUT/non-spot preservation and atomic rejection passed");
    return 0;
}
