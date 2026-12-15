#ifndef DVR_DESKTOP_120_H
#define DVR_DESKTOP_120_H
#include "dvr_desktop_endpoint.h"

/* Single latest offer, never a FIFO. Both threads try once; a busy slot
 * simply loses the optional offer. All payload access is under ownership. */
enum { DVR120_EMPTY, DVR120_WRITING, DVR120_READY, DVR120_READING, DVR120_RETIRED };
typedef struct {
    DvrCmdJournal *journal;
    DvrDesktopEndpointTicket ticket;
    uint64_t deadline_ns;
    long platform_frame; /* source owner frame BEFORE shot_maybe increments it */
    unsigned scale, wide_rows;
    float polyofs_scale; /* native owner's calibrated value, not a guess */
} Dvr120Offer;
typedef struct { unsigned state; Dvr120Offer value; } Dvr120Mailbox;
static inline int dvr120_claim(unsigned *s,unsigned from,unsigned to) {
    return __atomic_compare_exchange_n(s,&from,to,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
}
static inline int dvr120_offer(Dvr120Mailbox *m,const Dvr120Offer *v) {
    if(!dvr120_claim(&m->state,DVR120_EMPTY,DVR120_WRITING)&&
       !dvr120_claim(&m->state,DVR120_READY,DVR120_WRITING))return 0;
    m->value=*v;
    __atomic_store_n(&m->state,DVR120_READY,__ATOMIC_RELEASE);
    return 1;
}
static inline int dvr120_take(Dvr120Mailbox *m,Dvr120Offer *v) {
    if(!dvr120_claim(&m->state,DVR120_READY,DVR120_READING))return 0;
    *v=m->value;
    __atomic_store_n(&m->state,DVR120_EMPTY,__ATOMIC_RELEASE);
    return 1;
}
static inline int dvr120_same(const DvrDesktopEndpointTicket *a,const DvrDesktopEndpointTicket *b) {
    return a->tick.tick&&a->tick.tick==b->tick.tick&&a->tick.scene==b->tick.scene&&a->tick.cut==b->tick.cut&&
        a->tick.time_ns==b->tick.time_ns&&a->tick.base_tick==b->tick.base_tick&&a->seal_ns==b->seal_ns;
}
/* This is a conservative CPU offer deadline, not a physical scanout receipt.
 * Only a measured locked 2:1 native cadence supplies the previous swap
 * return. Never extend a deadline to manufacture an intermediate. */
static inline uint64_t dvr120_deadline(const DvrDesktopEndpointTicket *previous,
        const DvrDesktopEndpointTicket *current,uint64_t previous_swap,uint64_t period,
        uint64_t now,uint64_t guard) {
    if(!previous||!current||!previous->tick.tick||previous->tick.tick==UINT64_MAX||
       current->tick.tick!=previous->tick.tick+1||current->tick.scene!=previous->tick.scene||
       current->tick.cut!=previous->tick.cut||current->tick.time_ns<=previous->tick.time_ns||
       current->seal_ns<current->tick.time_ns||current->seal_ns>now||
       (current->tick.base_tick&&current->tick.base_tick!=previous->tick.tick)||
       !previous_swap||!period||guard>=period||previous_swap>UINT64_MAX-period)return 0;
    uint64_t deadline=previous_swap+period-guard;
    return now<deadline?deadline:0;
}
#endif
