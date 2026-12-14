/* Link actual native sphere-list paths, including the port's frustum test
 * and draw-pass selector. Replace only the platform lock, matrix primitive,
 * unrelated environment calls and range-worker boundary. */
#include "../../native/compilefix/roomvis_sphere.h"
#include "../../native/compilefix/dvr_indoor_world_view.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

enum { CAP=320, MODEL_COUNT=CAP+2 };
static _Alignas(8) char manager[0xb940], models[MODEL_COUNT][0x170];
static _Alignas(8) char skeleton[0x18], skinned_matrix[0x30];
static int env, manager_word;
int albw_dvr_scenery_detached_build(void) { return 0; }
int *DAT_004cf0dc=&env, *DAT_004cf0e4=&manager_word;
float DAT_004cf0e0=0;

uint32_t func_0023328C(int manager,uint32_t model);
void *func_00233370(int manager,uint32_t idx);
uint32_t func_002333F4(int manager,int model,uint32_t idx);
void func_00233450(int manager,int model,uint32_t idx);
uint32_t func_00232F40(int manager);
unsigned char func_004CEF4C(int *model,int frame);

static pthread_mutex_t locks[2], rendezvous=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv=PTHREAD_COND_INITIALIZER;
static _Thread_local int held[2], worker;
static int requested;
static unsigned culls, range_calls;
static uint32_t last_model;

static unsigned lock_index(void *p)
{
    if(p==manager+RV_MANAGER_CS) return 0;
    assert(p==manager+0xb8e8);
    return 1;
}

void func_0010C0B8(void *p)
{
    unsigned i=lock_index(p);
    if(worker && i==0) {
        assert(!pthread_mutex_lock(&rendezvous));
        requested=1;
        assert(!pthread_cond_signal(&cv));
        assert(!pthread_mutex_unlock(&rendezvous));
    }
    assert(!pthread_mutex_lock(&locks[i]));
    ++held[i];
}
int func_0010EEE0(void *p)
{
    unsigned i=lock_index(p);
    assert(held[i]>0);
    --held[i];
    assert(!pthread_mutex_unlock(&locks[i]));
    return 0;
}

/* Transform a centre by the copied matrix. Assert that the actual culler
 * cannot run with a stale owner, outside the manager lifetime lock. */
int func_00115074(float *out,float *matrix,float *centre)
{
    assert(held[0]>0);
    char *m=(char *)centre-0x140, *e=(char *)matrix;
    uint32_t idx=RF(m,0x13c,uint32_t);
    assert(idx<CAP && RF(e,0x30,uint32_t)==GPTR_OF(m));
    assert(RF(e,0x34,uint8_t)==RV_SPHERE_BOUND && !RF(e,0x36,uint8_t));
    assert(e==rv_sphere_entry(rv_buffer(manager,0),idx) ||
           e==rv_sphere_entry(rv_buffer(manager,1),idx));
    for(unsigned r=0;r<3;++r)
        out[r]=matrix[4*r]*centre[0]+matrix[4*r+1]*centre[1]+
               matrix[4*r+2]*centre[2]+matrix[4*r+3];
    last_model=GPTR_OF(m);
    ++culls;
    return 0;
}
void func_001B7E40(float *view,int cs)
{
    assert(!held[0] && !held[1]);
    assert(cs==(int)GPTR_OF(manager+RV_MANAGER_CS));
    assert((char *)view==rv_buffer(manager,1-RF(manager,0xb848,uint8_t)));
    RF(view,0x7c,uint8_t)=1;
    RF(view,0x7d,uint8_t)=0;
    ++range_calls;
}
int func_004ECF14(int a,int *b) { (void)a; (void)b; assert(0); return 0; }
int func_0052FBA0(int a,unsigned b) { (void)a; (void)b; assert(0); return 0; }
static int owner_admitted;
int func_00584150(int a,int *b) { assert(a==env);(void)b;return owner_admitted; }

static char *entry(unsigned b,unsigned i)
{ return rv_sphere_entry(rv_buffer(manager,b),i); }
static void set_matrix(char *m,float x)
{
    memset(m,0,0x30);
    RF(m,0,float)=RF(m,0x14,float)=RF(m,0x28,float)=1;
    RF(m,0xc,float)=x;
}
static void ready(unsigned b)
{
    char *buf=rv_buffer(manager,b);
    RF(buf,0x7c,uint8_t)=RF(buf,0x1608,uint8_t)=1;
    RF(buf,0x7d,uint8_t)=RF(buf,0x1609,uint8_t)=0;
}
static void pending(void)
{
    char *buf=rv_buffer(manager,1-RF(manager,0xb848,uint8_t));
    RF(buf,0x7c,uint8_t)=RF(buf,0x1608,uint8_t)=0;
    RF(buf,0x7d,uint8_t)=RF(buf,0x1609,uint8_t)=1;
}
static void reset(void)
{
    for(unsigned i=0;i<2;++i) {
        assert(!held[i]);
        assert(!pthread_mutex_trylock(&locks[i]));
        assert(!pthread_mutex_unlock(&locks[i]));
    }
    memset(manager,0,sizeof manager);
    memset(models,0,sizeof models);
    culls=range_calls=last_model=0;
    for(unsigned b=0;b<2;++b) {
        char *buf=rv_buffer(manager,b);
        RF(buf,RV_SPHERE_CAP,uint32_t)=CAP;
        RSETP(buf,RV_SPHERE_ARRAY,buf+0x1618);
        /* One x-facing frustum plane at x=0; cull x > radius. */
        RF(buf,RV_SPHERE_VIEW+0x18,float)=1;
        RF(buf,RV_SPHERE_VIEW+0x79,uint8_t)=1;
        ready(b);
    }
    for(unsigned i=0;i<MODEL_COUNT;++i) {
        char *m=models[i];
        RF(m,0x13c,uint32_t)=UINT32_MAX;
        RF(m,0x74,float)=RF(m,0x78,float)=RF(m,0x7c,float)=1;
        RF(m,0x14c,float)=1;
        RF(m,0x154,float)=1;
        RF(m,0x30,uint8_t)=1;
        set_matrix(m+0x104,10);
    }
}
static uint32_t add(unsigned m)
{
    uint32_t idx=func_0023328C(manager_word,GPTR_OF(models[m]));
    RF(models[m],0x13c,uint32_t)=idx;
    if(idx!=UINT32_MAX) RF(models[m],0x164,uint32_t)|=0x4000000;
    return idx;
}
static void retire(unsigned i) { assert(func_00233370(manager_word,i)==manager); }
static void sync_bind(unsigned m,unsigned i)
{ func_00233450(manager_word,(int)GPTR_OF(models[m]),i); }
static void async_bind(unsigned m,unsigned i)
{ func_002333F4(manager_word,(int)GPTR_OF(models[m]),i); }
static void *run_worker(void *unused)
{
    (void)unused; worker=1;
    func_00232F40(manager_word);
    assert(!held[0] && !held[1]);
    return NULL;
}
static pthread_t block_worker(void)
{
    pthread_t t;
    func_0010C0B8(manager+RV_MANAGER_CS);
    assert(!pthread_mutex_lock(&rendezvous)); requested=0;
    assert(!pthread_create(&t,NULL,run_worker,NULL));
    while(!requested) assert(!pthread_cond_wait(&cv,&rendezvous));
    assert(!pthread_mutex_unlock(&rendezvous));
    return t;
}
static void release_worker(pthread_t t)
{
    func_0010EEE0(manager+RV_MANAGER_CS);
    assert(!pthread_join(t,NULL));
}
int main(void)
{
    assert(!setenv("ALBW_CULL_MARGIN","0",1));
    manager_word=(int)GPTR_OF(manager);
    pthread_mutexattr_t attr;
    assert(!pthread_mutexattr_init(&attr));
    assert(!pthread_mutexattr_settype(&attr,PTHREAD_MUTEX_RECURSIVE));
    for(unsigned i=0;i<2;++i) assert(!pthread_mutex_init(&locks[i],&attr));
    assert(!pthread_mutexattr_destroy(&attr));
    reset();
    for(unsigned i=0;i<CAP;++i) assert(add(i)==i);
    char snapshot[2][CAP*0x38];
    for(unsigned b=0;b<2;++b) memcpy(snapshot[b],entry(b,0),sizeof snapshot[b]);
    assert(add(CAP)==UINT32_MAX);
    for(unsigned b=0;b<2;++b) assert(!memcmp(snapshot[b],entry(b,0),sizeof snapshot[b]));
    RF(entry(0,1),0x34,uint8_t)=0; RF(entry(1,2),0x34,uint8_t)=0;
    assert(add(CAP)==UINT32_MAX);
    retire(5); assert(add(CAP)==5);
    for(unsigned b=0;b<2;++b) assert(rv_sphere_owned(entry(b,5),GPTR_OF(models[CAP])));
    retire(UINT32_MAX); retire(CAP);
    assert(rv_sphere_owned(entry(0,0),GPTR_OF(models[0])));
    puts("full 320, disjoint holes, paired reuse, invalid retire PASS");

    reset(); assert(add(0)==0 && add(1)==1 && add(2)==2);
    RF(rv_buffer(manager,0),RV_SPHERE_COUNT,uint32_t)=1;
    RF(entry(0,1),0x34,uint8_t)=RF(entry(0,2),0x34,uint8_t)=0;
    assert(add(3)==3);
    assert(rv_sphere_count(rv_buffer(manager,0))==4 && rv_sphere_count(rv_buffer(manager,1))==4);
    puts("unequal high-water marks PASS");

    reset(); assert(add(0)==0);
    /* Reservation is not eligible until its native submit supplies a matrix. */
    pending(); func_00232F40(manager_word);
    assert(culls==0 && range_calls==1);
    assert(RF(entry(1,0),0x34,uint8_t)==RV_SPHERE_RESERVED);
    sync_bind(0,0);
    assert(culls==1 && RF(entry(0,0),0x35,uint8_t)==1);
    assert(func_004CEF4C((int *)models[0],1)==1);
    assert(!RF(models[0],0x168,uint8_t) && (RF(models[0],0x164,uint32_t)&0x20000));
    DvrVisibility current={.box={8,-3,-3,12,3,3},.box_enabled=1};
    assert(dvr_world_cull_kind(1,1,0,0,RF(models[0],0x164,uint32_t))==DVR_WORLD_SPHERE);
    assert(dvr_world_apply_sphere(models[0],&current));
    assert(RF(models[0],0x168,uint8_t)==0x7f);
    RF(models[0],0x30,uint8_t)=0;
    assert(!func_004CEF4C((int *)models[0],2));
    assert(!dvr_world_cull_kind(1,0,0,0,RF(models[0],0x164,uint32_t)));
    RF(models[0],0x30,uint8_t)=1;env=1;owner_admitted=0;
    assert(!func_004CEF4C((int *)models[0],2));
    assert(!dvr_world_cull_kind(1,0,0,0,RF(models[0],0x164,uint32_t)));
    env=0;
    set_matrix(models[0]+0x104,-10); sync_bind(0,0);
    RF(models[0],0x164,uint32_t)|=0x5;
    assert(func_004CEF4C((int *)models[0],2)==1);
    assert(RF(models[0],0x168,uint8_t)==0x7a && !(RF(models[0],0x164,uint32_t)&0x20000));
    set_matrix(skinned_matrix,10); RSETP(skeleton,0x14,skinned_matrix);
    RSETP(models[0],0x24,skeleton); RF(models[0],0x16b,uint8_t)=1;
    sync_bind(0,0); assert(RF(entry(0,0),0x35,uint8_t)==1);
    /* The actor selector must follow the same native first-bone sphere
     * transform. A root-only test would wrongly reject this live pose. */
    assert(!dvr_sphere_matrix_in_view(models[0],(float *)(models[0]+0x104),&current,0));
    assert(!memcmp(entry(0,0),skinned_matrix,0x30));
    char unchanged[0x170]; memcpy(unchanged,models[0],sizeof unchanged);
    assert(dvr_model_sphere_in_view(models[0],&current));
    assert(!memcmp(unchanged,models[0],sizeof unchanged));
    DvrVisibility root_view={.box={-12,-3,-3,-8,3,3},.box_enabled=1};
    assert(!dvr_model_sphere_in_view(models[0],&root_view));
    RF(models[0],0x16b,uint8_t)=0;
    assert(dvr_model_sphere_in_view(models[0],&root_view));
    assert(!dvr_model_sphere_in_view(models[0],&current));
    RF(models[0],0x16b,uint8_t)=1;
    RF(models[0],0x74,float)=8.f;
    DvrVisibility scale_edge={.box={20,-3,-3,22,3,3},.box_enabled=1};
    assert(dvr_model_sphere_in_view(models[0],&scale_edge)); /* native scale floor */
    RF(models[0],0x74,float)=1.f;
    assert(!dvr_model_sphere_in_view(models[0],&scale_edge));
    RF(skeleton,0x14,uint32_t)=0;
    assert(dvr_model_sphere_in_view(models[0],&root_view)); /* no live matrix */
    RSETP(skeleton,0x14,skinned_matrix);
    RF(models[0],0x164,uint32_t)|=0x40000000u;
    assert(dvr_model_sphere_in_view(models[0],&root_view)); /* dirty transform */
    RF(models[0],0x164,uint32_t)&=~0x40000000u;
    assert(dvr_model_sphere_in_view(models[0],NULL)); /* no optical packet */
    RF(models[0],0x164,uint32_t)&=~0x4000000u;
    assert(dvr_model_sphere_in_view(models[0],&root_view)); /* no authored sphere */
    RF(models[0],0x164,uint32_t)|=0x4000000u;
    assert(dvr_world_apply_sphere(models[0],&current)); /* native bone matrix, not stale root */
    assert(RF(models[0],0x168,uint8_t)==0x7a);
    RF(models[0],0x13c,uint32_t)=CAP;
    assert(func_004CEF4C((int *)models[0],3)==1);
    assert(RF(models[0],0x168,uint8_t)==0x7a);
    puts("actual frustum cull, skinned matrix, authored draw mask, invalid cache index PASS");

    reset(); assert(add(0)==0);
    RF(manager,0xb904,uint8_t)=1;
    async_bind(0,0);
    assert(RF(entry(0,0),0x34,uint8_t)==RV_SPHERE_RESERVED);
    assert(RF(entry(1,0),0x34,uint8_t)==RV_SPHERE_BOUND);
    RF(manager,0xb8c8,uint32_t)=12345; pending();
    pthread_t t=block_worker(); retire(0);
    release_worker(t);
    assert(!culls && range_calls==1);
    assert(RF(rv_buffer(manager,1),0x1608,uint8_t)==1);
    assert(!RF(rv_buffer(manager,1),0x1609,uint8_t));
    assert(RF(rv_buffer(manager,1),0x5c18,uint32_t)==12345);
    sync_bind(0,0); async_bind(0,0);
    assert(!culls && !RF(entry(0,0),0x34,uint8_t) && !RF(entry(1,0),0x34,uint8_t));
    puts("actual blocked worker retirement, stale submissions, completion flags/stamp PASS");

    reset(); assert(add(0)==0);
    RF(manager,0xb904,uint8_t)=1; async_bind(0,0); pending();
    t=block_worker(); retire(0); assert(add(1)==0);
    /* Producer may only bind the new owner when the back buffer is ready. */
    ready(1); set_matrix(models[1]+0x104,-10); async_bind(1,0); pending();
    release_worker(t);
    assert(culls==1 && last_model==GPTR_OF(models[1]));
    assert(!RF(entry(1,0),0x35,uint8_t));
    func_00233450(manager_word,1,0);
    func_002333F4(manager_word,1,0);
    sync_bind(0,0); async_bind(0,0);
    assert(culls==1 && rv_sphere_owned(entry(1,0),GPTR_OF(models[1])));
    set_matrix(models[1]+0x104,10); sync_bind(1,0);
    assert(RF(entry(0,0),0x35,uint8_t));
    assert(func_004CEF4C((int *)models[0],1)==1 && RF(models[0],0x168,uint8_t)==0x7f);
    assert(func_004CEF4C((int *)models[1],1)==1 && !RF(models[1],0x168,uint8_t));
    puts("actual blocked worker reuse, stale/unmapped model, owner-authenticated draw selection PASS");

    reset(); assert(add(0)==0);
    RF(manager,0xb904,uint8_t)=1; async_bind(0,0); pending();
    t=block_worker(); retire(0); assert(add(0)==0);
    /* Same address reused, but no new submitted matrix: never test old pose. */
    release_worker(t); assert(!culls);
    set_matrix(models[0]+0x104,-10); async_bind(0,0); pending();
    func_00232F40(manager_word);
    assert(culls==1 && !RF(entry(1,0),0x35,uint8_t));
    reset();
    puts("same-address reincarnation, fresh pose, balanced lifetime locks PASS");
    return 0;
}
