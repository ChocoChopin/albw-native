/* Manager-lifetime range storage. The original embedded 48 entries and
 * both 0x5c1c-byte view objects remain intact. Only range-array headers
 * (+80 count, +84 capacity, +88 pointer) are redirected, before the
 * singleton manager is published. No initialized lock is ever copied.
 *
 * 512 matches TaskRender's native model registry cap (+60), including
 * 37 resident terrain models. The detached scenery BCHs use flag 0/2,
 * not the flag-4 range-list path (74-archive original ROM audit).
 * 2*512*0x70 = 114688 bytes. pmem arena and its allocator are saved by
 * the native save-state machinery; no host-only pointer/owner state.
 */
#ifndef ALBW_ROOMVIS_CAPACITY_H
#define ALBW_ROOMVIS_CAPACITY_H
#include "roomvis_slot.h"
#include "../runtime/runtime.h"
#include <stdio.h>

enum { RV_INLINE_CAP=48, RV_EXT_CAP=512, RV_INLINE_ARRAY=0x8c,
       RV_EXT_BYTES=RV_EXT_CAP*RV_SLOT_SIZE };
typedef struct {
    uint32_t magic, owner, capacity, reserved;
    unsigned char data[2][RV_EXT_BYTES];
} RvRangeStorage;
#define RV_STORAGE_MAGIC UINT32_C(0x52564350)

uint32_t *func_001B80C0(uint32_t *entry);
int func_001B8100(int entry);

static inline int rv_is_empty_inline(char *buf)
{
    return rv_count(buf)==0 && RF(buf,0x84,uint32_t)==RV_INLINE_CAP &&
           RP(buf,0x88)==buf+RV_INLINE_ARRAY;
}

static inline void rv_expand_unpublished(char *mgr)
{
    char *b0=rv_buffer(mgr,0),*b1=rv_buffer(mgr,1);
    if(!rv_is_empty_inline(b0)||!rv_is_empty_inline(b1)) return;
    RvRangeStorage *s=pmem_try_alloc(sizeof *s,40u<<20);
    if(!s) {
        fprintf(stderr,"DVR_ROOMVIS_CAPACITY: manager=%08x inline=%d allocation_failed\n",
                GPTR_OF(mgr),RV_INLINE_CAP);
        return;
    }
    memset(s,0,sizeof *s);
    s->magic=RV_STORAGE_MAGIC; s->owner=GPTR_OF(mgr); s->capacity=RV_EXT_CAP;
    for(unsigned b=0;b<2;++b)
        for(unsigned i=0;i<RV_EXT_CAP;++i)
            func_001B80C0((uint32_t *)(s->data[b]+i*RV_SLOT_SIZE));
    /* Both buffers are now fully constructed and still unpublished.
     * Keep original inline objects for the original buffer destructor. */
    RSETP(b0,0x88,s->data[0]); RSETP(b1,0x88,s->data[1]);
    RF(b0,0x84,uint32_t)=RF(b1,0x84,uint32_t)=RV_EXT_CAP;
    fprintf(stderr,"DVR_ROOMVIS_CAPACITY: manager=%08x paired=%d bytes=%zu\n",
            GPTR_OF(mgr),RV_EXT_CAP,sizeof *s);
}

/* Called only in the original singleton destructor, before its manager
 * locks and inline buffer objects are destroyed. The original lifecycle
 * has already stopped consumers (the inline destructor requires this).
 * Descriptor allocations belong to model heaps, not to the range array.
 */
static inline void rv_destroy_extension(char *mgr)
{
    char *b0=rv_buffer(mgr,0),*b1=rv_buffer(mgr,1);
    char *p0=RP(b0,0x88),*p1=RP(b1,0x88);
    if(RF(b0,0x84,uint32_t)!=RV_EXT_CAP || RF(b1,0x84,uint32_t)!=RV_EXT_CAP ||
       !p0 || p0==b0+RV_INLINE_ARRAY ||
       (uintptr_t)p1!=(uintptr_t)p0+RV_EXT_BYTES) return;
    RvRangeStorage *s=(RvRangeStorage *)(p0 - offsetof(RvRangeStorage,data));
    if(s->magic!=RV_STORAGE_MAGIC || s->owner!=GPTR_OF(mgr) || s->capacity!=RV_EXT_CAP) {
        fprintf(stderr,"DVR_ROOMVIS_CAPACITY: manager=%08x extension_owner_mismatch\n",GPTR_OF(mgr));
        return;
    }
    for(unsigned b=2;b-->0;)
        for(unsigned i=RV_EXT_CAP;i-->0;)
            func_001B8100((int)GPTR_OF(s->data[b]+i*RV_SLOT_SIZE));
    for(unsigned b=0;b<2;++b) {
        char *buf=rv_buffer(mgr,b);
        RF(buf,0x80,uint32_t)=0;
        RF(buf,0x84,uint32_t)=RV_INLINE_CAP;
        RSETP(buf,0x88,buf+RV_INLINE_ARRAY);
    }
    s->magic=0;
    pmem_free(s);
}
#endif
