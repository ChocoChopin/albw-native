/* Real manager/buffer/entry constructors, destructor, frame clearing and
 * paired consumers; real pmem allocator/restore. Only platform heap/CS and
 * shape producer primitives are modeled. Original EU literals in fixture. */
#include "../../native/compilefix/roomvis_capacity.h"
#include <assert.h>
#include <stdlib.h>
#include <stdarg.h>
#include <sys/mman.h>

enum { MANAGER_SIZE=0xb908, CS_MAGIC=0x43534c56 };
static int singleton[2], heap_token, fail_extension;
static unsigned constructed, destroyed, extension_calls, extension_frees, updates;
static RvRangeStorage *extension;
static char *manager;
static unsigned visibility_allocs;
uint32_t data_00715210[1];

void func_002330F8(int *);
uint32_t *func_00233214(uint32_t *);
void *func_002334E0(int);
int func_002335B8(int);
uint64_t func_00232D34(int,uint32_t *,int);
uint32_t func_002335E0(int,uint32_t,void *,void *);
void func_00232C04(int,uint32_t);
void func_001B8048(char *,uint32_t,uint32_t);
void func_001B7D64(char *,int,uint32_t);
void func_001B7E40(float *,int);

static void plane(void *p) { memset(p,0,0x10); }
static void sphere(void *p) { memset(p,0,0x38); }
int *DAT_002331cc=singleton,*DAT_00233280=singleton;
uint32_t DAT_002331d0=MANAGER_SIZE,DAT_002331d4=0x6ef67c,DAT_0023327c=0x6ef67c;
int DAT_002331d8=RV_STRIDE,DAT_002331e0=0xb838,DAT_002331e8=0xb8c8,
    DAT_002331ec=0xb904,DAT_00233284=RV_STRIDE,DAT_002335b4=0x5c18;
unsigned char *DAT_002331dc=(void *)func_002334E0,*DAT_002331e4=(void *)plane,
    *DAT_00233288=(void *)func_002335B8,*DAT_002335a8=(void *)plane,
    *DAT_002335ac=(void *)func_001B80C0,*DAT_002335b0=(void *)sphere,
    *DAT_002335dc=(void *)func_001B8100;
int DAT_00232f30=0xb904,DAT_00232f34=0x5c28,DAT_00232f38=0xb844;
uint32_t DAT_00232f3c=0x1707;

_Noreturn void runtime_fatal(const char *fmt, ...)
{
    va_list ap; va_start(ap,fmt); vfprintf(stderr,fmt,ap); va_end(ap); abort();
}
void *albw_low_map(size_t n,int prot,int flags)
{
    void *p=mmap(NULL,n,prot,MAP_PRIVATE|MAP_ANONYMOUS|flags,-1,0);
    return p==MAP_FAILED?NULL:p;
}
static void guard(char *p,size_t n) { for(unsigned i=0;i<16;++i) assert((unsigned char)p[n+i]==0xa5); }
void *__real_pmem_try_alloc(size_t,size_t);
void __real_pmem_free(void *);
void *__wrap_pmem_try_alloc(size_t n,size_t reserve)
{
    assert(n==sizeof(RvRangeStorage) && reserve==(40u<<20));
    assert(!singleton[0] && singleton[1]==(int)GPTR_OF(manager));
    assert(constructed-destroyed==98);
    for(unsigned b=0;b<2;++b) assert(rv_is_empty_inline(rv_buffer(manager,b)));
    ++extension_calls;
    if(fail_extension) return NULL;
    extension=__real_pmem_try_alloc(n+16,reserve);
    assert(extension);
    memset((char *)extension+n,0xa5,16);
    return extension;
}
void __wrap_pmem_free(void *p)
{
    if(p==extension && extension) {
        assert(constructed-destroyed==98);
        assert(!extension->magic);
        for(unsigned b=0;b<2;++b) assert(rv_is_empty_inline(rv_buffer(manager,b)));
        guard(p,sizeof *extension);
        ++extension_frees; extension=NULL;
    }
    __real_pmem_free(p);
}
void *func_0010CEE0(uint32_t n,void *heap,int32_t align)
{
    assert(heap==&heap_token && align==4);
    if(n==MANAGER_SIZE) {
        assert(!singleton[0] && !singleton[1]);
        manager=pmem_calloc(1,n+16);
        memset(manager+n,0xa5,16);
        return manager;
    }
    ++visibility_allocs;
    return pmem_calloc(1,n);
}
void *func_0010DA7C(void *p,void *heap,int type)
{
    assert(p==manager && heap==&heap_token && type==3);
    return p;
}
void *func_0010B830(void *cs)
{
    assert(RF(cs,0,uint32_t)!=CS_MAGIC);
    RF(cs,0,uint32_t)=CS_MAGIC; RF(cs,0x18,uint32_t)=0;
    ++constructed; return cs;
}
void *func_0049116C(void *cs)
{
    assert(RF(cs,0,uint32_t)==CS_MAGIC && RF(cs,0x18,uint32_t)==0);
    if(extension) {
        uintptr_t p=(uintptr_t)cs, base=(uintptr_t)extension->data;
        assert(p>=base && p<base+2*RV_EXT_BYTES);
        /* Exact reverse construction order across both external arrays. */
        assert(p==base+(1024-1-(destroyed%1122))*RV_SLOT_SIZE+RV_SLOT_CS);
    }
    RF(cs,0,uint32_t)=0; ++destroyed; return cs;
}
void *func_004A1520(void *p)
{
    if(p==manager) assert(!singleton[0] && !singleton[1]);
    return p;
}
void func_0010C0B8(void *cs)
{
    assert(RF(cs,0,uint32_t)==CS_MAGIC);
    ++RF(cs,0x18,uint32_t);
}
int func_0010EEE0(void *cs)
{
    assert(RF(cs,0,uint32_t)==CS_MAGIC && RF(cs,0x18,uint32_t));
    --RF(cs,0x18,uint32_t); return 0;
}
void *func_0010983C(void *mgr,void *heap)
{
    (void)mgr; assert(heap==&heap_token); return (void *)1;
}
uint64_t func_0010E3C4(void *p,void *q,uint32_t n) { memcpy(p,q,n); return 0; }
void func_00522FA4(int r,uint32_t *boxes,uint32_t *ranges,void *h0,void *h1)
{
    assert(h0==&heap_token && h1==&heap_token);
    uint32_t n=RF(GPTR_TO(char,r),0,uint32_t);
    ranges[0]=GPTR_OF(pmem_calloc(n,12)); ranges[1]=n;
    boxes[0]=GPTR_OF(pmem_calloc(n,8)); boxes[1]=n;
}
void func_004CFA28(int m,int *boxes,int *ranges,float *matrix,float *view)
{
    char *e=(char *)ranges;
    assert((char *)boxes==e+8 && (char *)matrix==e+0x1c);
    assert(RF(e,RV_SLOT_CS+0x18,uint32_t)==1);
    assert(rv_owner_matches(e,(uint32_t)m));
    unsigned n=RF(RP(GPTR_TO(char,m),0x50),0,uint32_t);
    assert((unsigned)ranges[1]==n && (unsigned)boxes[1]==n);
    assert((char *)view==rv_buffer(manager,0)||(char *)view==rv_buffer(manager,1));
    for(unsigned i=0;i<n;++i) RF(GPTR_TO(char,ranges[0]),12*i+8,uint8_t)=1;
    ++updates;
}
static char *new_model(unsigned n)
{
    char *m=pmem_calloc(1,0x170),*r=pmem_calloc(1,4);
    RF(r,0,uint32_t)=n; RSETP(m,0x50,r); return m;
}
static uint32_t add(char *m)
{
    uint32_t i=func_002335E0((int)GPTR_OF(manager),GPTR_OF(m),&heap_token,&heap_token);
    RF(m,0x13c,uint32_t)=i; return i;
}
static void assert_pair(unsigned idx,char *m)
{
    for(unsigned b=0;b<2;++b) {
        char *buf=rv_buffer(manager,b),*e=rv_slot(buf,idx);
        assert(idx<rv_count(buf) && rv_owner_matches(e,GPTR_OF(m)));
    }
}
static void assert_headers(unsigned cap)
{
    for(unsigned b=0;b<2;++b) {
        char *buf=rv_buffer(manager,b);
        assert(RF(buf,0x84,uint32_t)==cap);
        assert(RP(buf,0x88)==(cap==RV_EXT_CAP?(char *)extension->data[b]:buf+0x8c));
        assert(RF(buf,0x1610,uint32_t)==0x140 && RP(buf,0x1614)==buf+0x1618);
    }
    guard(manager,MANAGER_SIZE);
}
static void destroy(void)
{
    assert(func_00233214((uint32_t *)manager)==(uint32_t *)manager);
    assert(!singleton[0]&&!singleton[1]&&!extension&&constructed==destroyed);
    guard(manager,MANAGER_SIZE);
    __real_pmem_free(manager);
    manager=NULL;
}
int main(void)
{
    pmem_init(); assert(pmem_fixed());
    fail_extension=1;
    func_002330F8(&heap_token);
    assert_headers(RV_INLINE_CAP);
    for(unsigned i=0;i<RV_INLINE_CAP;++i) assert(add(new_model(1))==i);
    assert(add(new_model(1))==UINT32_MAX);
    assert(extension_calls==1&&!extension_frees);
    destroy(); puts("actual ctor/dtor: OOM preserves both 48 headers");

    constructed=destroyed=0; fail_extension=0;
    func_002330F8(&heap_token);
    assert_headers(RV_EXT_CAP);
    assert(constructed==1122);
    func_002330F8(&heap_token);
    assert(extension_calls==2 && constructed==1122);
    uint32_t other=0;
    func_00233214(&other);
    assert(singleton[0]==(int)GPTR_OF(manager) && !destroyed);

    char *models[RV_EXT_CAP];
    for(unsigned i=0;i<RV_EXT_CAP;++i) {
        models[i]=new_model(1+i%3);
        assert(add(models[i])==i); assert_pair(i,models[i]);
    }
    char *rebind=new_model(4);
    unsigned before=visibility_allocs;
    assert(add(rebind)==UINT32_MAX && visibility_allocs==before);
    assert_pair(48,models[48]); assert_pair(511,models[511]);
    printf("actual paired allocation: 48->49->512, full reject without overwrite\n");

    /* Actual original synchronous and asynchronous frame-clear consumers
     * must use the redirected array, not the embedded 48 entries. */
    uint32_t view[0x7c/4]={0}; view[0x7c/4-1]=0x401;
    RF(manager,0xb848,uint8_t)=0;
    assert((uint32_t)func_00232D34((int)GPTR_OF(manager),view,0)==1);
    for(unsigned i=0;i<RV_EXT_CAP;++i) {
        assert(!RF(rv_slot(rv_buffer(manager,0),i),0x4c,uint32_t));
        assert(RF(rv_slot(rv_buffer(manager,1),i),0x4c,uint32_t)==GPTR_OF(models[i]));
    }
    for(unsigned b=0;b<2;++b) {
        RF(rv_buffer(manager,b),0x7c,uint8_t)=1;
        RF(rv_buffer(manager,b),0x1608,uint8_t)=1;
    }
    RF(manager,0x5c28,uint32_t)=2; RF(manager,0xb844,uint32_t)=1;
    assert((uint32_t)func_00232D34((int)GPTR_OF(manager),view,1)==1);
    for(unsigned i=0;i<RV_EXT_CAP;++i) assert(!RF(rv_slot(rv_buffer(manager,1),i),0x4c,uint32_t));
    for(unsigned b=0;b<2;++b) for(unsigned i=0;i<RV_EXT_CAP;++i)
        func_001B8048(rv_buffer(manager,b),GPTR_OF(models[i]),i);
    func_001B7D64(rv_buffer(manager,0),(int)GPTR_OF(models[48]),48);
    func_001B7E40((float *)rv_buffer(manager,1),(int)GPTR_OF(manager+RV_MANAGER_CS));
    assert(updates==513); assert_headers(RV_EXT_CAP); guard((char *)extension,sizeof *extension);
    puts("actual frame clear, bind and traversal through both 512-entry buffers");

    /* Same-build arena snapshot restores both owner data and allocator
     * metadata, after retirement/reuse and destruction of the sidecar. */
    size_t used=pmem_arena_used();
    void *saved=malloc(used); assert(saved);
    memcpy(saved,pmem_area(PMEM_ARENA,NULL),used);
    RvRangeStorage *saved_extension=extension;
    char *saved_manager=manager;
    int saved_singleton[2]; memcpy(saved_singleton,singleton,sizeof singleton);
    func_00232C04((int)GPTR_OF(manager),48);
    assert(add(rebind)==48); assert_pair(48,rebind);
    func_001B8048(rv_buffer(manager,1),GPTR_OF(models[48]),48);
    assert_pair(48,rebind);
    destroy();
    pmem_arena_restore(saved,used); free(saved);
    manager=saved_manager; extension=saved_extension;
    memcpy(singleton,saved_singleton,sizeof singleton); constructed=1122; destroyed=0;
    assert(pmem_arena_used()==used); assert_headers(RV_EXT_CAP);
    assert_pair(48,models[48]); assert_pair(511,models[511]);
    assert(!rv_owner_matches(rv_slot(rv_buffer(manager,0),48),GPTR_OF(rebind)));
    func_001B7D64(rv_buffer(manager,0),(int)GPTR_OF(models[48]),48);
    destroy();
    assert(extension_frees==2);
    /* Recreate after teardown; no dangling owner, copied lock, or old counts. */
    constructed=destroyed=0;
    func_002330F8(&heap_token); assert_headers(RV_EXT_CAP);
    assert(add(new_model(1))==0); destroy();
    assert(extension_calls==3 && extension_frees==3);
    puts("actual pmem round-trip + retire/rebind + destructor/reset/recreate PASS");
    return 0;
}
