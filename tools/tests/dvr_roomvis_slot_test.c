/* Isolated i386 regression: link the actual room visibility registration,
 * retirement, binding and update functions. Fake only the game resource
 * allocator, transform traversal and CriticalSection platform boundary.
 * Mutex handoffs deliberately retire/reuse while the real worker waits. */
#include "../../native/compilefix/roomvis_slot.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

enum { CAP = 48, MODEL_COUNT = 52 };
static _Alignas(8) char manager[0xb940];
static uint32_t data_ignored;
uint32_t data_00715210[1];
typedef struct { uint32_t n; unsigned marker; uint32_t inner; char data[0x90]; char meshes[34 * 0x38]; } Res;
typedef struct { char m[0x170]; Res resource; unsigned heaps[2]; } Model;
static _Alignas(8) Model models[MODEL_COUNT];
static void *allocs[4096];
static unsigned nalloc;
static void *failure_heap;
static _Thread_local void *current_heap = &data_ignored;

typedef struct { void *address; pthread_mutex_t mutex; } Lock;
static Lock locks[2 * CAP + 1];
static _Thread_local int held[2 * CAP + 1];
static pthread_mutex_t rendezvous = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static _Thread_local int worker;
static int requested;
static unsigned calls;
static unsigned initial_ranges;
static uint32_t last_model;

void func_001B7E40(float *view, int cs);
void func_001B7D64(char *buf, int model, uint32_t idx);
void func_001B8048(char *buf, uint32_t model, uint32_t idx);
void func_001B7F54(char *buf, uint32_t idx);
void func_00232C04(int mgr, uint32_t idx);
uint32_t func_002335E0(int mgr, uint32_t model, void *h0, void *h1);

static unsigned lock_index(void *p)
{
    for (unsigned i = 0; i < sizeof locks / sizeof *locks; ++i)
        if (locks[i].address == p) return i;
    assert(!"unexpected lock address"); return 0;
}

void func_0010C0B8(void *p)
{
    unsigned i = lock_index(p);
    if (worker && i == 0) {
        assert(!pthread_mutex_lock(&rendezvous));
        requested = 1;
        assert(!pthread_cond_signal(&cv));
        assert(!pthread_mutex_unlock(&rendezvous));
    }
    assert(!pthread_mutex_lock(&locks[i].mutex));
    ++held[i];
}

int func_0010EEE0(void *p)
{
    unsigned i = lock_index(p);
    assert(held[i] > 0);
    --held[i];
    assert(!pthread_mutex_unlock(&locks[i].mutex));
    return 0;
}

void *func_0010983C(void *mgr, void *heap)
{
    (void)mgr; void *previous = current_heap; current_heap = heap; return previous;
}

static void *allocate(size_t n)
{
    assert(nalloc < sizeof allocs / sizeof *allocs);
    unsigned char *p = malloc(n + 16);
    assert(p); memset(p, 0, n); memset(p + n, 0xa5, 16);
    allocs[nalloc++] = p;
    return p;
}

void *func_0010CEE0(uint32_t n, void *heap, int32_t alignment)
{
    assert(alignment == 4);
    return heap == failure_heap ? NULL : allocate(n);
}

void func_00522FA4(int resource, uint32_t *boxes, uint32_t *ranges,
                  void *heap1, void *heap2)
{
    assert(heap1 == heap2);
    Res *r = GPTR_TO(Res, resource);
    assert(r->n <= 34);
    ranges[0] = GPTR_OF(allocate(r->n * 12)); ranges[1] = r->n;
    boxes[0] = GPTR_OF(allocate(r->n * 8)); boxes[1] = r->n;
    for (unsigned i = 0; i < r->n; ++i) {
        RF(GPTR_TO(char, ranges[0]), i * 12, uint32_t) = r->marker;
        RF(GPTR_TO(char, boxes[0]), i * 8, uint32_t) = r->marker;
    }
}

void func_004CFA28(int model, int *boxes, int *ranges, float *matrix, float *view)
{
    (void)matrix;
    char *e = (char *)ranges;
    assert(held[lock_index(e + RV_SLOT_CS)] > 0);
    if (worker) assert(held[0] > 0);
    assert((char *)view == rv_buffer(manager, 0) || (char *)view == rv_buffer(manager, 1));
    char *m = GPTR_TO(char, model);
    Res *r = (Res *)RP(m, 0x50);
    assert((unsigned)ranges[1] == r->n && (unsigned)boxes[1] == r->n);
    assert(rv_owner_matches(e, (uint32_t)model));
    for (unsigned i = 0; i < r->n; ++i) {
        assert(RF(GPTR_TO(char, ranges[0]), i * 12, uint32_t) == r->marker);
        assert(RF(GPTR_TO(char, boxes[0]), i * 8, uint32_t) == r->marker);
        RF(GPTR_TO(char, ranges[0]), i * 12 + 8, uint8_t) = (i & 1);
    }
    last_model = (uint32_t)model; ++calls;
}

unsigned char *DAT_001b8044;
void *func_00100118(void *arr, void *ctor, uint32_t size, uint32_t n)
{
    (void)ctor; assert(size==0x10 && n==6); memset(arr,0x71,size*n); return arr;
}

void func_005688C0(int mesh, int *ranges, int *boxes, float *view)
{
    unsigned locked=0;
    for(unsigned i=1;i<sizeof locks/sizeof *locks;++i) locked+=held[i]>0;
    assert(locked==1);
    unsigned char *p=(unsigned char *)view;
    assert(p[0x18]==0x71 && p[0x77]==0x71 && p[0x78]==0 && p[0x79]==0);
    for(unsigned i=0;i<MODEL_COUNT;++i) {
        Res *r=&models[i].resource;
        uint32_t addr=(uint32_t)mesh, base=GPTR_OF(r->meshes);
        if(addr>=base && addr-base<sizeof r->meshes) {
            assert((addr-base)%0x38==0 && (addr-base)/0x38<r->n);
            assert((uint32_t)ranges[0]==r->marker && (uint32_t)boxes[0]==r->marker);
            ++initial_ranges; return;
        }
    }
    assert(!"unknown initializer mesh");
}

static void init(void)
{
    data_ignored = 0;
    pthread_mutexattr_t attr;
    assert(!pthread_mutexattr_init(&attr));
    assert(!pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE));
    locks[0].address = manager + RV_MANAGER_CS;
    for (unsigned b = 0; b < 2; ++b) {
        char *buf = rv_buffer(manager, b);
        RSETP(buf, 0x88, buf + 0x8c);
        RF(buf, 0x84, uint32_t) = CAP;
        for (unsigned i = 0; i < CAP; ++i)
            locks[1 + b * CAP + i].address = rv_slot(buf, i) + RV_SLOT_CS;
    }
    for (unsigned i = 0; i < sizeof locks / sizeof *locks; ++i)
        assert(!pthread_mutex_init(&locks[i].mutex, &attr));
    assert(!pthread_mutexattr_destroy(&attr));
}

static void reset(void)
{
    for (unsigned i = 0; i < sizeof locks / sizeof *locks; ++i) {
        assert(held[i] == 0);
        assert(!pthread_mutex_trylock(&locks[i].mutex));
        assert(!pthread_mutex_unlock(&locks[i].mutex));
    }
    for (unsigned i = 0; i < nalloc; ++i) free(allocs[i]);
    nalloc = 0; calls = initial_ranges = 0; last_model = 0; failure_heap = NULL;
    assert(current_heap == &data_ignored);
    for (unsigned b = 0; b < 2; ++b) {
        char *buf = rv_buffer(manager, b);
        RF(buf, 0x80, uint32_t) = 0;
        RF(buf, 0x7c, uint8_t) = RF(buf, 0x7d, uint8_t) = 0;
        memset(RP(buf, 0x88), 0, CAP * RV_SLOT_SIZE);
    }
    memset(models, 0, sizeof models);
    for (unsigned i = 0; i < MODEL_COUNT; ++i) {
        models[i].resource.n = i % 34 + 1;
        models[i].resource.marker = 0xbad00000 + i;
        RSETP(&models[i].resource,8,models[i].resource.data);
        RSETP(models[i].resource.data,0x40,models[i].resource.meshes);
        RSETP(models[i].m, 0x50, &models[i].resource);
        RF(models[i].m, 0x13c, uint32_t) = UINT32_MAX;
    }
}

static uint32_t add(unsigned i)
{
    Model *m = &models[i];
    Res *r=(Res *)RP(m->m,0x50);
    RF(r->data,0x44,uint32_t)=r->n;
    uint32_t idx = func_002335E0((int)GPTR_OF(manager), GPTR_OF(m->m), &m->heaps[0], &m->heaps[1]);
    RF(m->m, 0x13c, uint32_t) = idx;
    return idx;
}

static void retire(unsigned i)
{
    func_00232C04((int)GPTR_OF(manager), i);
}

static void verify_bytes(char *e, unsigned n)
{
    char *vis = RP(e, 0x18);
    for (unsigned i = 0; i < n; ++i) assert((unsigned char)vis[i] == !(i & 1));
    for (unsigned i = 0; i < 16; ++i) assert((unsigned char)vis[n + sizeof(RvOwner) + i] == 0xa5);
}

static void *run_worker(void *ignored)
{
    (void)ignored; worker = 1;
    func_001B7E40((float *)rv_buffer(manager, 1), (int)GPTR_OF(manager + RV_MANAGER_CS));
    for (unsigned i = 0; i < sizeof locks / sizeof *locks; ++i) assert(held[i] == 0);
    return NULL;
}

static pthread_t block_worker(void)
{
    pthread_t t;
    func_0010C0B8(manager + RV_MANAGER_CS);
    assert(!pthread_mutex_lock(&rendezvous)); requested = 0;
    assert(!pthread_create(&t, NULL, run_worker, NULL));
    while (!requested) assert(!pthread_cond_wait(&cv, &rendezvous));
    assert(!pthread_mutex_unlock(&rendezvous));
    return t;
}

static void release_worker(pthread_t t)
{
    func_0010EEE0(manager + RV_MANAGER_CS);
    assert(!pthread_join(t, NULL));
}

int main(void)
{
    init(); reset();
    for (unsigned i = 0; i < CAP; ++i) assert(add(i) == i);
    char before[2][CAP * RV_SLOT_SIZE];
    for (unsigned b = 0; b < 2; ++b) memcpy(before[b], RP(rv_buffer(manager,b),0x88),sizeof before[b]);
    unsigned na = nalloc;
    assert(add(48) == UINT32_MAX && nalloc == na);
    for (unsigned b = 0; b < 2; ++b) assert(!memcmp(before[b], RP(rv_buffer(manager,b),0x88),sizeof before[b]));
    /* Disjoint holes are not a common slot. Neither buffer may alias. */
    RF(rv_slot(rv_buffer(manager,0),1),0x6c,uint8_t)=0;
    RF(rv_slot(rv_buffer(manager,1),2),0x6c,uint8_t)=0;
    assert(add(48) == UINT32_MAX && nalloc == na);
    retire(5); assert(add(48) == 5);
    for (unsigned b=0;b<2;++b) assert(rv_owner_matches(rv_slot(rv_buffer(manager,b),5),GPTR_OF(models[48].m)));
    printf("full 48, disjoint holes, paired reuse PASS\n");

    reset(); assert(add(0)==0 && add(1)==1 && add(2)==2);
    RF(rv_buffer(manager,0),0x80,uint32_t)=1;
    RF(rv_slot(rv_buffer(manager,0),1),0x6c,uint8_t)=0;
    RF(rv_slot(rv_buffer(manager,0),2),0x6c,uint8_t)=0;
    assert(add(3)==3 && rv_count(rv_buffer(manager,0))==4 && rv_count(rv_buffer(manager,1))==4);
    printf("unequal high-water marks PASS\n");

    reset(); failure_heap=&models[0].heaps[1];
    assert(add(0)==UINT32_MAX);
    for(unsigned b=0;b<2;++b) assert(rv_count(rv_buffer(manager,b))==0 && !rv_live(rv_slot(rv_buffer(manager,b),0)));
    failure_heap=NULL; models[1].resource.n=0; assert(add(1)==0);
    for(unsigned b=0;b<2;++b) {
        char *buf=rv_buffer(manager,b), *e=rv_slot(buf,0);
        assert(rv_owner_matches(e,GPTR_OF(models[1].m)));
        func_001B7D64(buf,(int)GPTR_OF(models[1].m),0);
        verify_bytes(e,0);
        assert(!rv_cached_hidden(buf,GPTR_OF(models[1].m),0,0));
    }
    printf("failed second allocation rollback and zero ranges PASS\n");

    reset(); assert(add(0)==0);
    char *back=rv_buffer(manager,1), *e=rv_slot(back,0);
    pthread_t t=block_worker(); retire(0);
    /* The old range storage is now poisoned, mimicking the observed float
     * pointer corruption. The worker must never traverse it. */
    memset(RP(e,0),0xc0,models[0].resource.n*12);
    release_worker(t); assert(calls==0 && RF(back,0x7c,uint8_t)==1);
    func_001B8048(back,GPTR_OF(models[0].m),0);
    func_001B7D64(back,(int)GPTR_OF(models[0].m),0);
    func_001B7F54(back,0);
    assert(!rv_live(e) && calls==0 && initial_ranges==0);
    assert(!rv_cached_hidden(back,GPTR_OF(models[0].m),0,0));
    printf("real blocked worker retirement and stale reactivation PASS\n");

    reset(); assert(add(0)==0); t=block_worker(); retire(0);
    assert(add(9)==0); release_worker(t);
    assert(calls==1 && last_model==GPTR_OF(models[9].m)); verify_bytes(e,models[9].resource.n);
    assert(rv_cached_hidden(back,GPTR_OF(models[9].m),0,0));
    assert(!rv_cached_hidden(back,GPTR_OF(models[9].m),0,1));
    assert(!rv_cached_hidden(back,GPTR_OF(models[9].m),0,models[9].resource.n));
    assert(!rv_cached_hidden(back,GPTR_OF(models[9].m),99,0));
    assert(!rv_cached_hidden(back,GPTR_OF(models[0].m),0,0));
    /* Clear the transient bind as 00232D34 does. Stale pointer can even
     * be unmapped: ownership rejection must precede reading that model. */
    RF(e,0x4c,uint32_t)=0;
    func_001B8048(back,GPTR_OF(models[0].m),0);
    func_001B7D64(back,0x1,0);
    assert(!RF(e,0x4c,uint32_t) && calls==1);
    func_001B7D64(back,(int)GPTR_OF(models[9].m),0);
    assert(calls==2 && last_model==GPTR_OF(models[9].m));
    func_001B7F54(back,0);
    assert(initial_ranges==models[9].resource.n);
    func_001B8048(back,GPTR_OF(models[9].m),99);
    func_001B7D64(back,(int)GPTR_OF(models[9].m),99);
    assert(calls==2);
    printf("real blocked worker reuse, cleared bind, invalid stale pointer/index PASS\n");

    reset(); assert(add(0)==0); t=block_worker(); retire(0);
    /* Same model address/index, different resource incarnation. The
     * worker must take the new allocation, not a pre-lock descriptor. */
    RSETP(models[0].m,0x50,&models[10].resource);
    assert(add(0)==0); release_worker(t);
    assert(calls==1 && last_model==GPTR_OF(models[0].m)); verify_bytes(e,models[10].resource.n);
    RF(e,0x4c,uint32_t)=0;
    RSETP(models[0].m,0x50,&models[11].resource);
    func_001B7D64(back,(int)GPTR_OF(models[0].m),0);
    assert(calls==1 && !RF(e,0x4c,uint32_t));
    printf("same-address reuse and resource ownership PASS\n");

    /* A pre-change entry with no tag must never probe an owner trailer. */
    RF(e,0x14,uint32_t)&=~RV_OWNER_CAP_TAG; RF(e,0x18,uint32_t)=1;
    assert(!rv_cached_hidden(back,GPTR_OF(models[0].m),0,0));
    func_001B8048(back,GPTR_OF(models[0].m),0);
    func_001B7D64(back,(int)GPTR_OF(models[0].m),0);
    assert(calls==1);
    reset(); printf("legacy tag, guard bytes, balanced mutexes PASS\n");
    return 0;
}
