#include <assert.h>
#include <stdio.h>
#include <pthread.h>
#include <sched.h>
#include "../native/render/dvr_capture_slots.h"

typedef struct { uint64_t generation,tick,guard[32]; } Fixture;
static DvrCaptureSlots slots=DVR_CAPTURE_SLOTS_INIT;
static Fixture fixture[DVR_CAPTURE_SLOT_COUNT];
enum { ROUNDS=1000 };
static uint32_t round_id,ready,retire_id,retired;

static int emit(uint64_t tick,int adjacent) {
    int i=dvr_capture_reserve(&slots);
    if(i<0)return -1;
    Fixture *f=&fixture[i];
    f->generation=slots.slots[i].generation;f->tick=tick;
    for(unsigned j=0;j<32;j++)f->guard[j]=tick*37+j;
    if(dvr_capture_publish(&slots,i,adjacent))return i;
    assert(dvr_capture_abort(&slots,i));return -1;
}
static void verify(const DvrCaptureLease *l) {
    for(int side=0;side<2;side++) {
        int i=side?l->current:l->previous;
        if(i<0)continue;
        const Fixture *f=&fixture[i];
        assert(f->generation==(side?l->current_generation:l->previous_generation));
        for(unsigned j=0;j<32;j++)assert(f->guard[j]==f->tick*37+j);
    }
}
static void *consume(void *unused) {
    (void)unused;
    for(uint32_t n=1;n<=ROUNDS;n++) {
        while(__atomic_load_n(&round_id,__ATOMIC_ACQUIRE)<n)sched_yield();
        DvrCaptureLease l=DVR_CAPTURE_LEASE_INIT;
        while(!dvr_capture_acquire(&slots,&l))sched_yield();
        verify(&l);
        if(l.previous>=0)assert(fixture[l.previous].tick+1==fixture[l.current].tick);
        __atomic_add_fetch(&ready,1,__ATOMIC_RELEASE);
        /* Deliberately retain both endpoints during producer rotation. */
        while(__atomic_load_n(&retire_id,__ATOMIC_ACQUIRE)<n){verify(&l);sched_yield();}
        verify(&l);
        dvr_capture_release(&slots,&l);
        __atomic_add_fetch(&retired,1,__ATOMIC_RELEASE);
    }
    return NULL;
}
int main(void) {
    DvrCaptureLease a=DVR_CAPTURE_LEASE_INIT,b=DVR_CAPTURE_LEASE_INIT,c=DVR_CAPTURE_LEASE_INIT;
    assert(!dvr_capture_acquire(&slots,&a));
    assert(emit(1,0)>=0 && emit(2,1)>=0);
    assert(dvr_capture_acquire(&slots,&a));verify(&a);
    assert(emit(3,1)>=0 && emit(4,1)>=0);
    assert(dvr_capture_acquire(&slots,&b));verify(&b);
    assert(!dvr_capture_acquire(&slots,&c));
    assert(emit(5,1)>=0); /* old pair A, old/current B, latest pair */
    assert(emit(6,1)<0); /* five pinned/published slots, no overwrite */
    verify(&a);verify(&b);
    dvr_capture_release(&slots,&a);dvr_capture_release(&slots,&a);
    assert(emit(7,0)>=0); /* gap: previous endpoint deliberately absent */
    assert(dvr_capture_acquire(&slots,&c));assert(c.previous<0);verify(&c);
    assert(dvr_capture_withdraw(&slots));
    verify(&b);verify(&c); /* withdrawal cannot erase leases */
    dvr_capture_release(&slots,&b);dvr_capture_release(&slots,&c);
    assert(!dvr_capture_acquire(&slots,&c));
    assert(emit(8,0)>=0);
    int build=dvr_capture_reserve(&slots);assert(build>=0);
    assert(dvr_capture_try_gate(&slots));
    assert(!dvr_capture_publish(&slots,build,1));
    assert(!dvr_capture_acquire(&slots,&a));
    assert(!dvr_capture_withdraw(&slots));
    dvr_capture_leave_gate(&slots);
    assert(dvr_capture_abort(&slots,build));
    assert(dvr_capture_acquire(&slots,&a));assert(fixture[a.current].tick==8);verify(&a);
    dvr_capture_release(&slots,&a);
    pthread_t t[2];assert(!pthread_create(&t[0],NULL,consume,NULL));
    assert(!pthread_create(&t[1],NULL,consume,NULL));
    uint64_t last=8;unsigned published=0;
    for(uint32_t n=1;n<=ROUNDS;n++) {
        __atomic_store_n(&round_id,n,__ATOMIC_RELEASE);
        while(__atomic_load_n(&ready,__ATOMIC_ACQUIRE)<2*n)sched_yield();
        for(unsigned j=0;j<8;j++) {
            assert(emit(++last,1)>=0);published++;
        }
        __atomic_store_n(&retire_id,n,__ATOMIC_RELEASE);
        while(__atomic_load_n(&retired,__ATOMIC_ACQUIRE)<2*n)sched_yield();
    }
    assert(!pthread_join(t[0],NULL)&&!pthread_join(t[1],NULL));
    assert(ready==2*ROUNDS&&retired==2*ROUNDS&&published==8*ROUNDS);
    assert(slots.leases==0);
    printf("capture slots: %u concurrent publishes, %u verified leases; max slots=%d leases=%d\n",published,retired,DVR_CAPTURE_SLOT_COUNT,DVR_CAPTURE_MAX_LEASES);
    return 0;
}
