/* Source-grounded lifecycle fixture: actual production wrappers, actual
 * translated 0026EC7C reset body, stubbed allocator/ctor/disposer transport.
 * No journal scopes, GL or fabricated cross-tick world authority. */
#include "../../render/dvr_h3d_lifetime.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint32_t renderer[0x2c34/4],camera[6][0x820/4],vt[11],view_vt[5];
static DvrH3dLifetimeProof before_reset;
static unsigned constructed,destroyed,base_calls,camera_dtor_calls,reset_calls,bad_ctor;
static uint32_t addr(const void *p){return (uint32_t)(uintptr_t)p;}
static uint32_t view_of(unsigned role,unsigned eye){
    return addr(camera[(role==2?3:0)+eye])+(role==0?0x6d0:role==1?0x734:0x10);
}
static uint32_t projection_of(unsigned role,unsigned eye){
    return role==2?addr(camera[3+eye])+0x68:addr(renderer)+0x2a00;
}
static int current(unsigned role,unsigned eye,DvrH3dLifetimeProof p){
    return dvr_h3d_lifetime_current(addr(renderer),role,eye,addr(camera[(role==2?3:0)+eye]),
        view_of(role,eye),projection_of(role,eye),&p);
}
static DvrH3dLifetimeProof select_slot(unsigned role,unsigned eye){
    DvrH3dLifetimeProof p={0};
    assert(dvr_h3d_lifetime_select(addr(renderer),role,eye,addr(camera[(role==2?3:0)+eye]),
        view_of(role,eye),projection_of(role,eye),&p));
    assert(p.renderer&&p.pass&&p.camera&&p.projection&&current(role,eye,p));
    return p;
}
static int same(DvrH3dLifetimeProof a,DvrH3dLifetimeProof b){
    return a.renderer==b.renderer&&a.pass==b.pass&&a.camera==b.camera&&a.projection==b.projection;
}
static void unknown(unsigned role,unsigned eye){
    DvrH3dLifetimeProof p={1,2,3,4};
    assert(!dvr_h3d_lifetime_select(addr(renderer),role,eye,addr(camera[(role==2?3:0)+eye]),
        view_of(role,eye),projection_of(role,eye),&p));
    assert(!p.renderer&&!p.pass&&!p.camera&&!p.projection);
}

uint32_t *func_00132A20(uint32_t *);
int func_00133410(uint32_t *);
uint32_t *func_0026ED38(uint32_t *);
uint32_t *func_0026EEA8(uint32_t *);
uint32_t func_003882C0(uint32_t *);
uint32_t func_0026EC7C(int *);

/* Original constructor loop owns the six outputs; test wrapper delegation
 * and reject missing/duplicate returns without scanning live guest memory. */
uint32_t *func_00132A20__decomp(uint32_t *r){
    assert(r==renderer);++constructed;unknown(0,0);
    for(unsigned i=0;i<6;i++)r[0x28d0/4+i]=addr(func_0026ED38(camera[i]));
    if(bad_ctor)r[0x28d0/4+5]=r[0x28d0/4];
    return r;
}
uint32_t *func_0026ED38__decomp(uint32_t *c){
    ++base_calls;c[0]=addr(vt);c[4]=addr(view_vt);return c;
}
int func_00133410__decomp(uint32_t *r){assert(r==renderer);unknown(1,1);++destroyed;return 0x1234;}
uint32_t *func_0026EEA8__decomp(uint32_t *c){assert(c==camera[4]);unknown(2,1);++camera_dtor_calls;return c;}
uint32_t func_003882C0__decomp(uint32_t *c){assert(c==camera[0]);unknown(0,0);++camera_dtor_calls;return 0x4321;}

/* Only 0026EC7C's math helpers/virtual updates are stubbed. The original
 * translated reset executes its own stores and both virtual calls. */
static float axis[3]={0,0,1};
float *DAT_0026ed50=axis,DAT_0026ed54=2.f;
static int origin[3]={0},up[3]={0,1,0};
int *DAT_0026ed58=origin,*DAT_0026ed5c=up;
int func_00115D70(float *d,float *v,float s){for(unsigned i=0;i<3;i++)d[i]=v[i]*s;return 0;}
float func_00115DC8(float *v){(void)v;return 1.f;}
int func_001151EC(uint32_t *d,uint32_t *s){memcpy(d,s,48);return 0;}
int func_0011558C(float *d,float *s){memcpy(d,s,48);return 0;}
static void reset_view(uint32_t *v,uint32_t *m){assert(v==camera[0]+4&&m==camera[0]+5&&!current(0,0,before_reset));}
static uint32_t reset_update(int *c){
    assert(c==(int*)camera[0]&&!current(0,0,before_reset));
    assert(camera[0][0x13]==0x40000000);++reset_calls;return 0xabcd;
}

int main(void){
    assert(sizeof(void*)==4);unknown(0,0);
    vt[0x28/4]=addr(reset_update);view_vt[0x10/4]=addr(reset_view);
    assert(func_00132A20(renderer)==renderer&&constructed==1&&base_calls==6);
    DvrH3dLifetimeProof p[3][3];
    for(unsigned role=0;role<3;role++)for(unsigned eye=0;eye<3;eye++){
        p[role][eye]=select_slot(role,eye);
        assert(same(p[role][eye],select_slot(role,eye)));
        for(unsigned r=0;r<=role;r++)for(unsigned e=0;e<(r==role?eye:3);e++){
            assert(p[r][e].renderer==p[role][eye].renderer);
            assert(p[r][e].pass!=p[role][eye].pass&&p[r][e].camera!=p[role][eye].camera&&p[r][e].projection!=p[role][eye].projection);
        }
    }
    /* Actual pose values may change while the same selected original
     * subobjects remain alive. This is not a new projection space. */
    camera[0][0x6d4/4]=0x3f800000;renderer[(0x2a00+0x48)/4]=0x40000000;
    assert(same(p[0][0],select_slot(0,0)));
    DvrH3dLifetimeProof other;
    assert(dvr_h3d_lifetime_select(addr(renderer),2,0,addr(camera[3]),addr(camera[3])+0x190,
        addr(camera[3])+0x1f4,&other)&&!current(2,0,p[2][0]));
    DvrH3dLifetimeProof returned=select_slot(2,0);
    assert(!same(returned,p[2][0])&&!same(returned,other));
    assert(!dvr_h3d_lifetime_select(addr(renderer),0,0,addr(camera[1]),view_of(0,0),projection_of(0,0),&other));
    assert(!current(0,0,p[0][0]));before_reset=select_slot(0,0);
    assert(func_0026EC7C((int*)camera[0])==0xabcd&&reset_calls==1);
    assert(!current(0,0,before_reset)&&!current(1,0,p[1][0])&&current(0,1,p[0][1]));
    DvrH3dLifetimeProof reset=select_slot(0,0);
    assert(reset.renderer==before_reset.renderer&&!same(reset,before_reset));
    assert(func_003882C0(camera[0])==0x4321);unknown(0,0);unknown(1,0);
    assert(func_0026EEA8(camera[4])==camera[4]&&camera_dtor_calls==2);unknown(2,1);
    assert(func_0026ED38(camera[2])==camera[2]);unknown(0,2);unknown(1,2);
    assert(func_00133410(renderer)==0x1234&&destroyed==1);unknown(0,1);
    assert(func_00132A20(renderer)==renderer);DvrH3dLifetimeProof recreated=select_slot(0,0);
    assert(recreated.renderer!=reset.renderer&&!same(recreated,reset));
    dvr_h3d_pass_lifetime_reset();unknown(0,0); /* restored addresses do not rehydrate */
    bad_ctor=1;assert(func_00132A20(renderer)==renderer);unknown(0,0);
    bad_ctor=0;assert(func_00132A20(renderer)==renderer);assert(!same(recreated,select_slot(0,0)));
    puts("Original renderer/camera lifecycle wrappers + translated reset, role/eye identity, pose change, subobject switch, destruction, reuse and restore PASS");
    return 0;
}
