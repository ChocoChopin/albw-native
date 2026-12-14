/* Link the real original model ctor/dtor, paired sphere allocator/retire,
 * native render registration and native draw selector. Model resource
 * creation and unrelated material cleanup are fixture boundaries. */
#include "../../native/compilefix/roomvis_sphere.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

enum { CAP=320, COPIES=2250, NATIVE=CAP+2 };
static _Alignas(8) char manager[0xb940], renderer[0x2c00];
static uint32_t nodes[NATIVE][2], node_ptrs[NATIVE];
static _Alignas(8) char models[NATIVE+COPIES][0x190];
static _Alignas(8) char resources[2][0xe0], resmodels[2][0x90], skeleton[0x30], bone[100];
static int render_word, env, manager_word;
static uint32_t env_word, skeleton_flags, model_vtable[8], visibility_mode=UINT32_MAX;
static _Thread_local int detached;
static unsigned lock_calls, regs, sphere_retires, allocs;
static int held_manager,held_renderer;
static void *allocations[2*(NATIVE+COPIES)+16];

int albw_dvr_scenery_detached_build(void){return detached;}
int *DAT_004ce47c=&render_word,*DAT_004ce480=&env,*DAT_004ce494=&manager_word;
unsigned char *DAT_004ce484;
float DAT_004ce488=0;
int DAT_004ce48c=0x80003e,DAT_004ce49c=0x1707;
uint32_t *DAT_004ce490=&visibility_mode,DAT_004ce498=0;
uint32_t DAT_004d0c30=0;
int *DAT_004d0c34=&manager_word;
int *DAT_004cf0dc=&env,*DAT_004cf0e4=&manager_word;
float DAT_004cf0e0=0;
int *func_004CE0BC(int *,int,int,int,int);
uint32_t func_004D0A60(uint32_t *);
unsigned char func_004CEF4C(int *,int);
uint32_t func_0023328C(int,uint32_t);
void *func_00233370(int,uint32_t);
void *__real_func_00233370(int,uint32_t);
void *__wrap_func_00233370(int mgr,uint32_t i)
{
    ++sphere_retires; return __real_func_00233370(mgr,i);
}

void func_0010C0B8(void *p)
{
    if(p==manager+RV_MANAGER_CS){ assert(!held_manager);held_manager=1; }
    else { assert(p==renderer+0x2bc8 && !held_renderer); held_renderer=1; }
    ++lock_calls;
}
int func_0010EEE0(void *p)
{
    if(p==manager+RV_MANAGER_CS){assert(held_manager);held_manager=0;}
    else {assert(p==renderer+0x2bc8 && held_renderer);held_renderer=0;}
    return 0;
}
void interp_model_register(uint32_t n,uint32_t m)
{
    assert(held_renderer && !detached && RF(GPTR_TO(char,n),0,uint32_t)==m);
    ++regs;
}
static void *alloc(unsigned n)
{
    assert(allocs<sizeof allocations/sizeof *allocations);
    void *p=calloc(1,n?n:1); assert(p); allocations[allocs++]=p; return p;
}
void *func_0010BAB4(unsigned n){return alloc(n);}
void *func_0010BA78(unsigned n){return alloc(n);}
void *func_0010DB90(void){assert(0);return NULL;}
int func_00522F44(int r,uint32_t *dst,int *unused)
{ (void)r;(void)dst;assert(!unused);return 0; }
int func_0010B380(uint32_t *p,int n,int *unused,int align)
{ assert(!n&&!unused&&align==4);p[0]=p[1]=p[2]=0;return 0; }
int func_0048C258(int *p,void *cmp){(void)cmp;assert(!p[0]);return 0;}
int func_003FA4B8(uint32_t *p,int buf,int n){p[0]=(uint32_t)buf;p[1]=(uint32_t)n;return 0;}
uint32_t func_002335E0(int a,uint32_t b,int *c,int *d)
{ (void)a;(void)b;(void)c;(void)d;assert(0);return UINT32_MAX; }
int func_001B8048(int a,int b,uint32_t c){(void)a;(void)b;(void)c;assert(0);return 0;}
int func_001B7F54(int a,uint32_t b){(void)a;(void)b;assert(0);return 0;}
int func_00232C04(int a,uint32_t b){(void)a;(void)b;assert(0);return 0;}
int func_004ECF14(int a,int *b){(void)a;(void)b;assert(0);return 0;}
int func_0052FBA0(int a,unsigned b){(void)a;(void)b;assert(0);return 0;}
int func_00584150(int a,int *b){(void)a;(void)b;assert(0);return 0;}
void func_0010F1F8(int *p,float f){(void)p;(void)f;assert(0);}
int func_004CE4C8(int a,uint32_t b,uint32_t c){(void)a;assert(!b&&c==UINT32_MAX);return 0;}
int func_004CF118(int a,uint32_t b){(void)a;assert(!b);return 0;}
int func_004CF294(int a,uint32_t b){(void)a;assert(!b);return 0;}
uint32_t func_004CF864(int a,uint32_t b,uint32_t c,float f){(void)a;(void)f;assert(!b&&c==UINT32_MAX);return 0;}
void *func_004A1520(void *p){return p;}

static char *e(unsigned b,unsigned i){return rv_sphere_entry(rv_buffer(manager,b),i);}
static void init(void)
{
    manager_word=(int)GPTR_OF(manager);render_word=(int)GPTR_OF(renderer);
    for(unsigned b=0;b<2;++b){
        char *buf=rv_buffer(manager,b);
        RF(buf,RV_SPHERE_CAP,uint32_t)=CAP;RSETP(buf,RV_SPHERE_ARRAY,buf+0x1618);
        RF(buf,0x1608,uint8_t)=1;
    }
    RF(renderer,0x60,uint32_t)=NATIVE;
    RSETP(renderer,0x64,node_ptrs);RSETP(renderer,0x68,nodes[0]);
    for(unsigned i=0;i+1<NATIVE;++i)nodes[i][0]=GPTR_OF(nodes[i+1]);
    RSETP(skeleton,0xc,&skeleton_flags);RF(skeleton,0x10,uint32_t)=1;
    for(unsigned t=0;t<2;++t){
        RSETP(resources[t],8,resmodels[t]);RF(resmodels[t],0,uint8_t)=t?2:0;
        RSETP(resmodels[t],0x70,bone);
        const float bounds[4]={1.25f+t,-2.5f,3.75f,4.25f+t};
        memcpy(resources[t]+0xd0,bounds,sizeof bounds);
    }
}
static char *construct(unsigned index,int t)
{
    char *m=models[index],*r=resources[t];
    uint32_t arg[16]={0};
    memset(m,0,0x190);RSETP(m,0,model_vtable);
    RF(m,0x30,uint8_t)=1;RF(m,0x154,float)=1;
    assert(func_004CE0BC((int *)m,(int)GPTR_OF(r),0,(int)GPTR_OF(skeleton),(int)GPTR_OF(arg))==(int *)m);
    return m;
}
static void check_bounds(char *m,int t){assert(!memcmp(m+0x140,resources[t]+0xd0,16));}
static void check_native(unsigned index,unsigned slot,int t)
{
    char *m=construct(index,t);
    assert(RF(m,0x13c,uint32_t)==slot && (RF(m,0x164,uint32_t)&0x4000000));
    assert(RP(m,0x4c));check_bounds(m,t);
    for(unsigned b=0;b<2;++b)assert(rv_sphere_owned(e(b,slot),GPTR_OF(m)));
}
static void *native_thread(void *unused)
{
    (void)unused;assert(!detached);
    check_native(1,1,0);
    return NULL;
}
int main(void)
{
    init();check_native(0,0,0);
    detached=1;
    /* Concurrent thread does not inherit detached construction scope.
     * Synchronous native constructors still acquire real paired slots. */
    pthread_t t;assert(!pthread_create(&t,NULL,native_thread,NULL));assert(!pthread_join(t,NULL));
    assert(detached && regs==2);
    char snapshot[2][CAP*0x38];
    for(unsigned b=0;b<2;++b)memcpy(snapshot[b],e(b,0),sizeof snapshot[b]);
    unsigned locks=lock_calls;
    for(unsigned i=0;i<COPIES;++i){
        char *m=construct(NATIVE+i,i&1);
        assert(RF(m,0x13c,uint32_t)==UINT32_MAX && !(RF(m,0x164,uint32_t)&0x6000000));
        assert(!RP(m,0x4c));check_bounds(m,i&1);
        /* Exact real model draw-pass eligibility, no native sphere read. */
        assert(func_004CEF4C((int *)m,1)==1);
        assert(RF(m,0x168,uint8_t)==(uint8_t)(~RF(m,0x164,uint32_t)&0x7f));
    }
    assert(lock_calls==locks+COPIES && regs==2); /* registry lock only */
    for(unsigned b=0;b<2;++b){assert(rv_sphere_count(rv_buffer(manager,b))==2);assert(!memcmp(snapshot[b],e(b,0),sizeof snapshot[b]));}
    detached=0;
    for(unsigned i=2;i<CAP;++i)check_native(i,i,i&1);
    assert(regs==CAP);
    char *full=construct(CAP,0);
    assert(RF(full,0x13c,uint32_t)==UINT32_MAX && !(RF(full,0x164,uint32_t)&0x4000000));
    assert(regs==CAP+1); /* Native full rejection remains strict. */
    for(unsigned b=0;b<2;++b)memcpy(snapshot[b],e(b,0),sizeof snapshot[b]);
    for(unsigned i=0;i<COPIES;++i)func_004D0A60((uint32_t *)models[NATIVE+i]);
    assert(!sphere_retires);
    for(unsigned b=0;b<2;++b)assert(!memcmp(snapshot[b],e(b,0),sizeof snapshot[b]));
    func_004D0A60((uint32_t *)models[5]);
    assert(sphere_retires==1);
    for(unsigned b=0;b<2;++b)assert(!rv_sphere_owned(e(b,5),GPTR_OF(models[5])));
    check_native(CAP+1,5,1);
    assert(regs==CAP+2);
    for(unsigned i=0;i<allocs;++i)free(allocations[i]);
    puts("actual ctor/dtor + registry + draw selector: 2250 detached (flags0/2), exact bounds, native 320 slots unchanged, concurrent scope, full reject, retire/reuse PASS");
    return 0;
}
