/* Narrow CPU fixture: actual SDK producer helper, original 005681C0 CALL
 * sequence as a mock, real lifetime table. No claim of actual GL issuance
 * or cross-frame pass/camera authority. */
#include "../../render/dvr_command_native.h"
#include "../../render/dvr_model_lifetime.h"
#include "../dvr_h3d_draw_origin.h"
#include <assert.h>
#include <stdio.h>

static uint8_t model[0x170],node[8],wrapper[12],res[0x90],mesh[0x38];
static uint8_t sub[0x34],elem[0xb4],loc[0x30],mat[4];
static DvrModelLifetime lifetimes;
unsigned dvr_native_observer_enabled=1;
static uint64_t epoch=1;
static unsigned arms,ends,original_calls,ncalls,matched,armed;
static uint32_t targets[3],sizes[3];
static DvrCmdAuthoredCall pending,received;

static uint32_t addr(const void *p) {return (uint32_t)(uintptr_t)p;}
static void put(void *p,unsigned o,uint32_t v){memcpy((uint8_t*)p+o,&v,4);}
static uint32_t get(uint32_t p,unsigned o){uint32_t v;memcpy(&v,(void*)(uintptr_t)(p+o),4);return v;}
uint64_t interp_model_lifetime(uint32_t n,uint32_t m){return dvr_model_lifetime_lookup(&lifetimes,n,m);}
uint64_t dvr_native_author_epoch(void){return epoch;}
int dvr_native_author_arm(const DvrCmdAuthoredCall *a){assert(!armed);pending=*a;armed=1;++arms;return 1;}
void dvr_native_author_end(void){armed=0;++ends;}
static void original_call(uint32_t target,uint32_t bytes){
    assert(ncalls<3);targets[ncalls]=target;sizes[ncalls++]=bytes;
    if(armed&&target==pending.blob&&bytes==pending.bytes){received=pending;armed=0;++matched;assert(ncalls==2);}
}
/* Source-backed original 005681C0: enable, first submesh if count>0,
 * disable. Keep a sentinel context mutation and arguments to prove the
 * producer calls the original helper, not an alternate draw writer. */
void func_005681C0(uint32_t m,uint32_t *ctx,uint32_t x,uint32_t y){
    ++original_calls;assert(m==addr(mesh)&&x==0&&y==0x12345678);
    original_call(get(m,8),get(m,0xc)*4);
    if(get(m,0x14)){uint32_t sm=get(m,0x10);original_call(get(sm,0x2c),get(sm,0x30)*4);}
    original_call(get(m,0x18),get(m,0x1c)*4);++ctx[0];
}
void dvr_h3d_test_record_rigid(uint32_t,uint32_t,uint32_t,uint32_t,uint32_t*,uint32_t,int,enum DvrH3dDrawOrigin);
static enum DvrH3dDrawOrigin origin=DVR_H3D_DRAW_OPAQUE;
static void issue(int ordinary,int expect){
    unsigned a=arms,e=ends,m=matched,o=original_calls;ncalls=0;uint32_t ctx[5]={0};
    dvr_h3d_test_record_rigid(addr(elem),addr(model),addr(mesh),addr(loc),ctx,0x12345678,ordinary,origin);
    assert(ctx[0]==1&&original_calls==o+1&&!armed);
    assert(arms==a+expect&&ends==e+expect&&matched==m+expect);
    if(expect)assert(received.branch==(uint32_t)origin);
    assert(ncalls==(get(addr(mesh),0x14)?3:2)&&targets[0]==get(addr(mesh),8)&&sizes[0]==get(addr(mesh),0xc)*4);
    assert(targets[ncalls-1]==get(addr(mesh),0x18)&&sizes[ncalls-1]==get(addr(mesh),0x1c)*4);
}
int main(void){
    assert(sizeof(void*)==4);model[0x30]=1;put(model,0x4c,addr(node));put(node,0,addr(model));
    put(model,0x50,addr(wrapper));put(wrapper,8,addr(res));put(res,0x40,addr(mesh));put(res,0x44,1);
    put(mesh,0x2c,addr(res));put(mesh,0x10,addr(sub));put(mesh,0x14,1);
    put(mesh,8,0x1000);put(mesh,0xc,4);put(mesh,0x18,0x3000);put(mesh,0x1c,2);
    put(sub,0x2c,0x2000);put(sub,0x30,8);
    put(elem,0x8c,addr(model));put(elem,0x90,addr(mesh));put(elem,0x94,addr(mat));loc[0x1a]=25;
    issue(1,0); /* no actual registration */
    uint64_t first=dvr_model_lifetime_register(&lifetimes,addr(node),addr(model));assert(first);
    issue(1,1);assert(received.lifetime==first&&received.owner==addr(model)&&received.node==addr(node));
    assert(received.mesh==addr(mesh)&&received.material==addr(mat)&&received.submesh==1&&received.submesh_key==addr(sub));
    assert(received.blob==0x2000&&received.bytes==32&&received.first_register==25);
    assert(!received.pass&&!received.camera&&!received.flags&&!received.palette_count&&!received.skeleton);
    dvr_model_lifetime_retire(&lifetimes,addr(node));issue(1,0);
    uint64_t next=dvr_model_lifetime_register(&lifetimes,addr(node),addr(model));assert(next>first);
    issue(1,1);assert(received.lifetime==next);
    for(unsigned b=0;b<=DVR_H3D_DRAW_OTHER_WORLD;b++){origin=(enum DvrH3dDrawOrigin)b;issue(1,1);}
    dvr_native_observer_enabled=0;issue(1,0);dvr_native_observer_enabled=1;
    epoch=0;issue(1,0);epoch=1;
    issue(0,0); /* corrected, batched or gateway path */
    put(model,0x164,0x2000000);issue(1,0);put(model,0x164,0);
    model[0x30]=0;issue(1,0);model[0x30]=1;
    node[4]=1;issue(1,0);node[4]=0;
    put(node,0,addr(wrapper));issue(1,0);put(node,0,addr(model));
    put(elem,0x90,0);issue(1,0);put(elem,0x90,addr(mesh));
    put(elem,0xa0,1);issue(1,0);put(elem,0xa0,0);
    put(mesh,0x2c,addr(wrapper));issue(1,0);put(mesh,0x2c,addr(res));
    put(mesh,0x14,0);issue(1,0);put(mesh,0x14,2);issue(1,0);put(mesh,0x14,1);
    put(sub,0x2c,0x1000);issue(1,0);put(sub,0x2c,0x3000);issue(1,0);put(sub,0x2c,0x2000);
    put(sub,0x30,0);issue(1,0);put(sub,0x30,UINT32_MAX);issue(1,0);put(sub,0x30,8);
    loc[0x1a]=255;issue(1,0);loc[0x1a]=25;
    issue(1,1);assert(received.lifetime==next);
    puts("registered rigid author: original submesh CALL, lifetime reuse and fail-closed ownership/branch/alias negatives PASS");
    return 0;
}
