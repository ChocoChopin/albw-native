/* Producer-owned capture storage; consumers hold immutable slot leases.
 * This is a private ownership primitive, not the scene packet ABI. All
 * reserve/publish/abort/withdraw calls have exactly one producer. No GPU,
 * renderer lock, allocation, callback or spin occurs under the gate. */
#ifndef DVR_CAPTURE_SLOTS_H
#define DVR_CAPTURE_SLOTS_H
#include <stdint.h>

enum { DVR_CAPTURE_SLOT_COUNT = 5, DVR_CAPTURE_MAX_LEASES = 2 };
typedef struct {
    uint32_t readers;
    uint64_t generation; /* assigned by producer before publication */
} DvrCaptureSlot;
typedef struct {
    uint32_t gate, leases;
    int previous, current, building;
    uint64_t next_generation;
    DvrCaptureSlot slots[DVR_CAPTURE_SLOT_COUNT];
} DvrCaptureSlots;
typedef struct {
    int previous, current;
    uint64_t previous_generation, current_generation;
} DvrCaptureLease;
#define DVR_CAPTURE_SLOTS_INIT { .previous=-1, .current=-1, .building=-1 }
#define DVR_CAPTURE_LEASE_INIT { .previous=-1, .current=-1 }

static inline int dvr_capture_try_gate(DvrCaptureSlots *s) {
    uint32_t zero=0;
    return __atomic_compare_exchange_n(&s->gate,&zero,1,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED);
}
static inline void dvr_capture_leave_gate(DvrCaptureSlots *s) {
    __atomic_store_n(&s->gate,0,__ATOMIC_RELEASE);
}
/* Producer only. Published indices are producer-written and consumer-read
 * under the gate. A nonpublished slot can gain no new reader: any acquire
 * of it completed before the preceding publication released the gate. A
 * release reaching zero synchronizes prior CPU reads and GPU retirement. */
static inline int dvr_capture_slot_live(const DvrCaptureSlots *s,int i) {
    return i>=0 && i<DVR_CAPTURE_SLOT_COUNT &&
        (i==s->current || i==s->previous || i==s->building ||
         __atomic_load_n(&s->slots[i].readers,__ATOMIC_ACQUIRE)!=0);
}
static inline int dvr_capture_reserve(DvrCaptureSlots *s) {
    if(s->building>=0 || s->next_generation==UINT64_MAX)return -1;
    for(int i=0;i<DVR_CAPTURE_SLOT_COUNT;i++) {
        if(dvr_capture_slot_live(s,i))continue;
        s->slots[i].generation=++s->next_generation;
        return s->building=i;
    }
    return -1;
}
/* Producer calls only after writing the complete immutable packet. If the
 * gate is occupied, publication is skipped and the caller aborts the build;
 * the previously published scene is left intact. `adjacent` must already
 * have been proven by the producer using the endpoint metadata. */
static inline int dvr_capture_publish(DvrCaptureSlots *s,int slot,int adjacent) {
    if(slot<0 || slot!=s->building || !dvr_capture_try_gate(s))return 0;
    s->previous=adjacent?s->current:-1;
    s->current=slot;
    s->building=-1;
    dvr_capture_leave_gate(s);
    return 1;
}
static inline int dvr_capture_abort(DvrCaptureSlots *s,int slot) {
    if(slot<0 || slot!=s->building)return 0;
    s->building=-1;
    return 1;
}
/* Explicit discontinuity/terminal loss. A successful withdrawal prevents
 * new acquires; outstanding leases remain valid and keep their slots alive.
 * On contention the producer must retry (never clear payloads first). */
static inline int dvr_capture_withdraw(DvrCaptureSlots *s) {
    if(!dvr_capture_try_gate(s))return 0;
    s->previous=s->current=-1;
    dvr_capture_leave_gate(s);
    return 1;
}
/* Caller supplies an empty, uniquely owned lease. The gate orders reads
 * after publish; the producer may reuse neither slot until release. The
 * consumer releases only after its final CPU read AND GPU fence retirement. */
static inline int dvr_capture_acquire(DvrCaptureSlots *s,DvrCaptureLease *l) {
    if(!l || l->current>=0 || !dvr_capture_try_gate(s))return 0;
    if(s->current<0 || __atomic_load_n(&s->leases,__ATOMIC_ACQUIRE)>=DVR_CAPTURE_MAX_LEASES) {
        dvr_capture_leave_gate(s);return 0;
    }
    l->previous=s->previous;
    l->current=s->current;
    l->previous_generation=l->previous<0?0:s->slots[l->previous].generation;
    l->current_generation=s->slots[l->current].generation;
    if(l->previous>=0)__atomic_add_fetch(&s->slots[l->previous].readers,1,__ATOMIC_RELAXED);
    __atomic_add_fetch(&s->slots[l->current].readers,1,__ATOMIC_RELAXED);
    __atomic_add_fetch(&s->leases,1,__ATOMIC_RELAXED);
    dvr_capture_leave_gate(s);
    return 1;
}
static inline void dvr_capture_release(DvrCaptureSlots *s,DvrCaptureLease *l) {
    if(!l || l->current<0)return;
    int p=l->previous,c=l->current;
    *l=(DvrCaptureLease)DVR_CAPTURE_LEASE_INIT;
    if(p>=0)__atomic_sub_fetch(&s->slots[p].readers,1,__ATOMIC_ACQ_REL);
    __atomic_sub_fetch(&s->slots[c].readers,1,__ATOMIC_ACQ_REL);
    __atomic_sub_fetch(&s->leases,1,__ATOMIC_ACQ_REL);
}
#endif
