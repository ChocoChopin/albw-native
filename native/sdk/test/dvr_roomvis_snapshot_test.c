#include "../dvr_roomvis_snapshot.h"
#include <assert.h>
#include <stdio.h>

static _Alignas(8) char manager[0xb940], model[0x170], wrapper[0xb0], resource[0x90];
static _Alignas(8) char slots[2][48*RV_SLOT_SIZE], meshes[2][0x38], descriptors[2][24], owners[2][16];
static DvrRoomvisRange ranges[2][UINT8_MAX];
static unsigned depth, locks;
static char *retire_on_lock;

void func_0010C0B8(void *p) {
    assert(p && depth == 0); ++depth; ++locks;
    if(retire_on_lock) RF(retire_on_lock,0x6d,uint8_t)=1;
}
int func_0010EEE0(void *p) { assert(p && depth==1); --depth; return 0; }

static void init(unsigned b) {
    char *buf=rv_buffer(manager,b), *e=slots[b];
    RF(buf,0x7c,uint8_t)=1; RF(buf,0x80,uint32_t)=1; RF(buf,0x84,uint32_t)=48;
    RSETP(buf,0x88,e); RSETP(e,0,descriptors[b]); RF(e,4,uint32_t)=2;
    RF(e,0x10,uint32_t)=2; RF(e,0x14,uint32_t)=RV_OWNER_CAP_TAG|2;
    RSETP(e,0x18,owners[b]); RF(e,0x6c,uint8_t)=1;
    RvOwner owner={GPTR_OF(model),GPTR_OF(wrapper)};
    memcpy(owners[b]+2,&owner,sizeof owner);
    RSETP(descriptors[b],0,ranges[b]); RF(descriptors[b],4,uint32_t)=UINT8_MAX;
    RF(descriptors[b],8,uint8_t)=UINT8_MAX;
    for(unsigned i=0;i<UINT8_MAX;++i) ranges[b][i]=(DvrRoomvisRange){b*1000+i,i+1};
}
static int snapshot(DvrRoomvisSnapshot *s,unsigned shape) {
    int ok=dvr_roomvis_snapshot(GPTR_OF(manager),GPTR_OF(model),GPTR_OF(meshes[0]),shape,s);
    assert(depth==0); return ok;
}
int main(void) {
    RSETP(model,0x50,wrapper); RSETP(wrapper,8,resource);
    RSETP(resource,0x40,meshes); RF(resource,0x44,uint32_t)=2;
    RSETP(meshes[0],0x2c,resource); RSETP(meshes[1],0x2c,resource);
    init(0); init(1);
    DvrRoomvisSnapshot s;
    assert(snapshot(&s,0) && s.count==UINT8_MAX && s.ranges[254].index==254);
    ranges[0][254].index=999; assert(s.ranges[254].index==254);
    RF(rv_buffer(manager,0),0x7c,uint8_t)=0;
    assert(snapshot(&s,0) && s.ranges[0].index==1000);
    RF(rv_buffer(manager,0),0x7c,uint8_t)=1;
    RF(descriptors[0],8,uint8_t)=0; assert(snapshot(&s,0) && s.count==0);
    RF(descriptors[0],8,uint8_t)=2; RF(descriptors[0],4,uint32_t)=1;
    assert(!snapshot(&s,0) && s.count==0);
    RF(descriptors[0],4,uint32_t)=2; RF(descriptors[0],0,uint32_t)=0;
    assert(!snapshot(&s,0) && s.count==0); RSETP(descriptors[0],0,ranges[0]);
    assert(!snapshot(&s,1) && s.count==0);
    RF(model,0x13c,uint32_t)=48; unsigned before=locks;
    assert(!snapshot(&s,0) && locks==before);
    RF(model,0x13c,uint32_t)=0; RF(slots[0],0x14,uint32_t)=2;
    assert(!snapshot(&s,0)); RF(slots[0],0x14,uint32_t)=RV_OWNER_CAP_TAG|2;
    RSETP(wrapper,8,meshes[1]); assert(!snapshot(&s,0)); RSETP(wrapper,8,resource);
    retire_on_lock=slots[0]; assert(!snapshot(&s,0) && s.count==0);
    retire_on_lock=NULL; RF(slots[0],0x6d,uint8_t)=0;
    assert(snapshot(&s,0) && s.count==2);
    puts("roomvis snapshot: owned range copy, empty, capacity, identity, retired and buffer selection passed");
    return 0;
}
