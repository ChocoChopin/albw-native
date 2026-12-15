#include "../dvr_desktop_120.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>

static DvrDesktopEndpointTicket ticket(uint64_t tick) {
    DvrDesktopEndpointTicket t={0};
    t.tick.tick=tick;t.tick.scene=7;t.tick.cut=3;t.tick.time_ns=tick*100;
    t.tick.base_tick=tick-1;t.seal_ns=t.tick.time_ns+5;
    return t;
}
static Dvr120Offer offer(uint64_t i) {
    Dvr120Offer o={0};o.ticket=ticket(i);o.deadline_ns=i*1000;o.platform_frame=(long)i;
    o.scale=(unsigned)(i%4)+1;o.wide_rows=(unsigned)(i%2)?400:427;return o;
}
static Dvr120Mailbox mailbox;
static unsigned done;
static void *writer(void *unused) {
    (void)unused;
    for(uint64_t i=1;i<=100000;++i){Dvr120Offer o=offer(i);dvr120_offer(&mailbox,&o);}
    __atomic_store_n(&done,1,__ATOMIC_RELEASE);return NULL;
}
static void validate(Dvr120Offer *o,uint64_t *last) {
    uint64_t n=o->ticket.tick.tick;Dvr120Offer expected=offer(n);
    assert(n>*last);assert(dvr120_same(&o->ticket,&expected.ticket));
    assert(o->deadline_ns==expected.deadline_ns&&o->platform_frame==expected.platform_frame);
    assert(o->scale==expected.scale&&o->wide_rows==expected.wide_rows);*last=n;
}
int main(void) {
    DvrDesktopEndpointTicket a=ticket(1),b=ticket(2),c=b;
    assert(dvr120_deadline(&a,&b,1000,100,1050,10)==1090);
    assert(!dvr120_deadline(&a,&b,1000,100,1090,10));
    assert(!dvr120_deadline(&a,&b,1000,100,1050,100));
    assert(!dvr120_deadline(&a,&b,UINT64_MAX-5,100,1050,10));
    c.tick.cut++;assert(!dvr120_deadline(&a,&c,1000,100,1050,10));
    c=b;c.tick.scene++;assert(!dvr120_deadline(&a,&c,1000,100,1050,10));
    c=b;c.tick.tick++;assert(!dvr120_deadline(&a,&c,1000,100,1050,10));
    c=b;c.tick.base_tick++;assert(!dvr120_deadline(&a,&c,1000,100,1050,10));
    c=b;c.seal_ns=1051;assert(!dvr120_deadline(&a,&c,1000,100,1050,10));
    c=b;c.seal_ns=1;assert(!dvr120_deadline(&a,&c,1000,100,1050,10));
    c=b;c.tick.base_tick=0;assert(dvr120_deadline(&a,&c,1000,100,1050,10)==1090);
    Dvr120Offer o=offer(1),p=offer(2),got;
    assert(!dvr120_take(&mailbox,&got));assert(dvr120_offer(&mailbox,&o));
    assert(dvr120_offer(&mailbox,&p));assert(dvr120_take(&mailbox,&got));
    assert(dvr120_same(&got.ticket,&p.ticket));assert(!dvr120_take(&mailbox,&got));
    assert(dvr120_claim(&mailbox.state,DVR120_EMPTY,DVR120_READING));
    assert(!dvr120_offer(&mailbox,&o));__atomic_store_n(&mailbox.state,DVR120_EMPTY,__ATOMIC_RELEASE);
    pthread_t thread;assert(!pthread_create(&thread,NULL,writer,NULL));
    uint64_t last=0;while(!__atomic_load_n(&done,__ATOMIC_ACQUIRE))if(dvr120_take(&mailbox,&got))validate(&got,&last);
    assert(!pthread_join(thread,NULL));if(dvr120_take(&mailbox,&got))validate(&got,&last);
    assert(last);puts("desktop120 mailbox ownership and causal deadline: PASS");return 0;
}
