#define _GNU_SOURCE
/* Exercise the checked-in original-derived descriptor allocator and actual
 * range/box traversal through the new admission and lifetime functions.
 * Resource objects have the original 32-bit layout; only heap/CS/vec ctor
 * and Mtx34 application are host fixtures. No ROM/state/stage is modified. */
#include "../../native/compilefix/roomvis_slot.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <signal.h>
#include <sys/wait.h>
#include <ucontext.h>
#include <unistd.h>

enum { SLOTS=48, MODELS=49, SHAPES=27, GUARD=16 };
typedef struct { uint32_t vtable; } Heap;
typedef struct {
    _Alignas(8) char model[0x170], wrapper[0xb0], res[0x90];
    char meshes[SHAPES][0x38], culls[SHAPES][0x1c];
    uint8_t nodes[SHAPES][8];
    float source_boxes[SHAPES][6];
    uint32_t source_ranges[SHAPES][2];
    Heap heap[2];
    unsigned count;
} Model;
typedef struct { unsigned char *ptr; size_t n; Heap *owner; } Allocation;
static Model models[MODELS];
static Allocation allocations[MODELS*6+8];
static unsigned nalloc, depth;
static uint32_t vtable[7], data_ignored;
uint32_t data_00715210[1];
static void *current_heap=&data_ignored;
static _Alignas(8) char manager[0xb940];
static int retire_at_manager_lock;

/* Exact EU literals from eu_code.bin SHA1 2aeee593a695f2ce1196b844026567f227472f0b. */
uint32_t DAT_00566dfc=UINT32_C(0xaaaaaaab), DAT_00566f44=UINT32_C(0xaaaaaaab);
int32_t DAT_00568988=(int32_t)UINT32_C(0x92492493);
float DAT_005674d4=0.f;
unsigned char *DAT_00523090, *DAT_001b8044;
uint32_t DAT_0052308c;

void func_001B7E40(float *view,int cs);
void original_roomvis_update(float *view,int cs);
void func_001B7D64(char *buf,int model,uint32_t idx);
void func_001B8048(char *buf,uint32_t model,uint32_t idx);
void func_001B7F54(char *buf,uint32_t idx);
void func_00232C04(int mgr,uint32_t idx);
uint32_t func_002335E0(int mgr,uint32_t model,void *h0,void *h1);

void func_0010C0B8(void *obj)
{
    assert(obj);
    if(retire_at_manager_lock && obj==manager+RV_MANAGER_CS) {
        /* Original worker has already admitted the entry here. Emulate
         * the original retire stores and a reclaimed descriptor whose
         * first word now contains a float -3.0, as in the archived AV.
         * This is a controlled mechanism test, not recovered crash memory. */
        char *e=rv_slot(rv_buffer(manager,1),0);
        RF(e,0x6d,uint8_t)=1; RF(e,0x6c,uint8_t)=0;
        RF(RP(e,0),0,uint32_t)=UINT32_C(0xc0400000);
        retire_at_manager_lock=0;
    }
    ++depth;
}
int func_0010EEE0(void *obj) { assert(obj && depth); --depth; return 0; }
void *func_0010983C(void *mgr,void *heap) { (void)mgr; void *p=current_heap; current_heap=heap; return p; }
void *func_0010DB90(void) { return current_heap; }

static void *heap_alloc(void *heap,uint32_t n,int alignment)
{
    assert(heap && alignment==4 && nalloc<sizeof allocations/sizeof *allocations);
    unsigned char *p=malloc((size_t)n+GUARD);
    assert(p && !((uintptr_t)p&3));
    memset(p,0xcc,n); memset(p+n,0xa5,GUARD);
    allocations[nalloc++]=(Allocation){p,n,heap};
    return p;
}

void *func_0010CEE0(uint32_t n,void *heap,int32_t alignment)
{ return heap_alloc(heap?heap:current_heap,n,alignment); }

void *func_00100118(void *arr,void *ctor,uint32_t size,uint32_t n)
{ (void)ctor; assert(size==16 && n==6); memset(arr,0,size*n); return arr; }

void func_00115074(float *out,float *mat,float *vec)
{
    for(unsigned r=0;r<3;++r)
        out[r]=mat[4*r]*vec[0]+mat[4*r+1]*vec[1]+mat[4*r+2]*vec[2]+mat[4*r+3];
}

static Allocation *find_alloc(const void *p)
{
    for(unsigned i=0;i<nalloc;++i) if(allocations[i].ptr==p) return &allocations[i];
    assert(!"not allocation base"); return NULL;
}

static void check_guards(void)
{
    for(unsigned i=0;i<nalloc;++i) if(allocations[i].ptr)
        for(unsigned j=0;j<GUARD;++j)
            assert(allocations[i].ptr[allocations[i].n+j]==0xa5);
}

static void release_heap(Heap *h)
{
    check_guards();
    for(unsigned i=0;i<nalloc;++i) if(allocations[i].ptr && allocations[i].owner==h) {
        memset(allocations[i].ptr,0xc0,allocations[i].n);
        free(allocations[i].ptr); allocations[i].ptr=NULL;
    }
}

static void fixture(Model *m,unsigned n,unsigned id)
{
    m->count=n;
    RSETP(m->model,0x50,m->wrapper); RF(m->model,0x13c,uint32_t)=UINT32_MAX;
    RSETP(m->wrapper,8,m->res);
    RF(m->wrapper,0x5c,uint32_t)=n*(8+24);
    RF(m->wrapper,0x60,uint32_t)=n*(12+8);
    RF(m->wrapper,0xa0,uint32_t)=n*8;
    RF(m->wrapper,0xa8,uint32_t)=n*12;
    RSETP(m->res,0x40,m->meshes); RF(m->res,0x44,uint32_t)=n;
    RSETP(m->res,0x68,m->culls); RF(m->res,0x6c,uint32_t)=n;
    float matrix[12]={1,0,0,16,0,1,0,-5,0,0,1,64};
    memcpy(m->model+0x104,matrix,sizeof matrix);
    for(unsigned i=0;i<n;++i) {
        RSETP(m->meshes[i],0x2c,m->res);
        RSETP(m->culls[i],0,m->nodes[i]); RF(m->culls[i],4,uint32_t)=1;
        RSETP(m->culls[i],8,m->source_boxes[i]);
        RSETP(m->culls[i],0x10,m->source_ranges[i]); RF(m->culls[i],0x14,uint32_t)=2;
        m->nodes[i][4]=1; /* one leaf, one range, self terminates traversal */
        m->source_ranges[i][0]=0x1000+id*0x1000+i*32;
        m->source_ranges[i][1]=6;
        float b[6]={(float)i,2,3,1,2,3}; memcpy(m->source_boxes[i],b,sizeof b);
    }
    m->heap[0].vtable=m->heap[1].vtable=GPTR_OF(vtable);
}

static uint32_t add(Model *m)
{
    uint32_t idx=func_002335E0((int)GPTR_OF(manager),GPTR_OF(m->model),&m->heap[0],&m->heap[1]);
    RF(m->model,0x13c,uint32_t)=idx; assert(!depth && current_heap==&data_ignored);
    return idx;
}

static void check_model(Model *m,unsigned idx,unsigned b,int transformed)
{
    char *buf=rv_buffer(manager,b),*e=rv_slot(buf,idx);
    unsigned n=m->count;
    assert(rv_owner_matches(e,GPTR_OF(m->model)));
    assert(RF(e,4,uint32_t)==n && RF(e,0xc,uint32_t)==n);
    Allocation *ranges=find_alloc(RP(e,0)),*boxes=find_alloc(RP(e,8)),*vis=find_alloc(RP(e,0x18));
    assert(ranges->owner==&m->heap[b] && boxes->owner==&m->heap[b] && vis->owner==&m->heap[b]);
    assert(ranges->n==n*(12+8) && boxes->n==n*(8+24) && vis->n==n+sizeof(RvOwner));
    for(unsigned i=0;i<n;++i) {
        char *r=RP(e,0)+12*i,*x=RP(e,8)+8*i;
        assert(RP(r,0)==(char *)ranges->ptr+n*12+i*8);
        assert(RP(x,0)==(char *)boxes->ptr+n*8+i*24);
        assert(RF(r,4,uint32_t)==1 && RF(x,4,uint32_t)==1);
        assert(RF(r,8,uint8_t)==1);
        assert(RF(RP(r,0),0,uint32_t)==m->source_ranges[i][0]);
        assert(RF(RP(r,0),4,uint32_t)==6);
        if(transformed) {
            const float *box=(const float *)RP(x,0);
            assert(box[0]==(float)i+15 && box[1]==-5 && box[2]==64);
            assert(box[3]==(float)i+17 && box[4]==-1 && box[5]==70);
            assert(!rv_cached_hidden(buf,GPTR_OF(m->model),idx,i));
        }
    }
    check_guards(); assert(!depth);
}

static void fault_handler(int sig,siginfo_t *info,void *context)
{
    ucontext_t *uc=context;
    /* x86 page-fault error bit 1 means write; require the exact bad base. */
    if(sig==SIGSEGV && (uintptr_t)info->si_addr==UINT32_C(0xc0400000) &&
       (uc->uc_mcontext.gregs[REG_ERR]&2)) _exit(77);
    _exit(78);
}

static void check_retirement_negative_control(void)
{
    for(unsigned old=0;old<2;++old) {
        pid_t pid=fork(); assert(pid>=0);
        if(!pid) {
            struct sigaction sa={0}; sa.sa_sigaction=fault_handler; sa.sa_flags=SA_SIGINFO;
            assert(!sigemptyset(&sa.sa_mask) && !sigaction(SIGSEGV,&sa,NULL));
            retire_at_manager_lock=1;
            float *view=(float *)rv_buffer(manager,1); int cs=(int)GPTR_OF(manager+RV_MANAGER_CS);
            if(old) original_roomvis_update(view,cs); else func_001B7E40(view,cs);
            assert(!retire_at_manager_lock && !depth);
            _exit(0);
        }
        int status; assert(waitpid(pid,&status,0)==pid && WIFEXITED(status));
        assert(WEXITSTATUS(status)==(old?77:0));
    }
    puts("original pre-lock admission writes 0xc0400000 after controlled retirement; repaired worker skips retired descriptor PASS");
}

int main(void)
{
    vtable[6]=GPTR_OF(heap_alloc);
    for(unsigned b=0;b<2;++b) {
        char *buf=rv_buffer(manager,b); RSETP(buf,0x88,buf+0x8c); RF(buf,0x84,uint32_t)=SLOTS;
    }
    for(unsigned i=0;i<MODELS;++i) fixture(&models[i],i%2?24:27,i);
    for(unsigned i=0;i<SLOTS;++i) assert(add(&models[i])==i);
    for(unsigned b=0;b<2;++b) check_model(&models[47],47,b,0);
    unsigned old=nalloc; assert(add(&models[48])==UINT32_MAX && old==nalloc);
    for(unsigned b=0;b<2;++b) check_model(&models[47],47,b,0);
    func_00232C04((int)GPTR_OF(manager),47);
    release_heap(&models[47].heap[0]); release_heap(&models[47].heap[1]);
    assert(add(&models[48])==47);
    for(unsigned b=0;b<2;++b) {
        char *buf=rv_buffer(manager,b),*e=rv_slot(buf,47);
        RF(e,0x4c,uint32_t)=0;
        func_001B8048(buf,GPTR_OF(models[47].model),47);
        func_001B7D64(buf,(int)GPTR_OF(models[47].model),47);
        assert(!RF(e,0x4c,uint32_t));
        func_001B8048(buf,GPTR_OF(models[48].model),47);
        func_001B7F54(buf,47);
        check_model(&models[48],47,b,0);
        func_001B7D64(buf,(int)GPTR_OF(models[48].model),47);
        check_model(&models[48],47,b,1);
    }
    func_001B7E40((float *)rv_buffer(manager,1),(int)GPTR_OF(manager+RV_MANAGER_CS));
    check_model(&models[48],47,1,1);
    check_retirement_negative_control();
    check_guards();
    for(unsigned i=0;i<nalloc;++i) free(allocations[i].ptr);
    puts("original 00522FA4/00566D08/00566E28/005688C0/00567198/004CFA28: full48, 24->27 reuse, exact native range/box writes, owner heap and guard bytes PASS");
    return 0;
}
