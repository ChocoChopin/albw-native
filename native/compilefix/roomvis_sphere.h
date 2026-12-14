/* Native sphere visibility uses the second array in each manager buffer.
 * Unlike range entries, these 0x38-byte entries own their matrix directly
 * and have a durable model word at +0x30. All mutation/readback is under
 * the existing manager CriticalSection. No new heap or saved layout. */
#ifndef ALBW_ROOMVIS_SPHERE_H
#define ALBW_ROOMVIS_SPHERE_H
#include "roomvis_slot.h"

enum { RV_SPHERE_VIEW=0x158c, RV_SPHERE_COUNT=0x160c,
       RV_SPHERE_CAP=0x1610, RV_SPHERE_ARRAY=0x1614,
       RV_SPHERE_RESERVED=2, RV_SPHERE_BOUND=1 };
int func_004CF600(int model,float *matrix,int frustum);

static inline uint32_t rv_sphere_count(char *buf)
{ return RF(buf,RV_SPHERE_COUNT,uint32_t); }

static inline char *rv_sphere_entry(char *buf,uint32_t idx)
{ return RP(buf,RV_SPHERE_ARRAY)+idx*0x38; }

static inline int rv_sphere_owned(char *e,uint32_t model)
{ return model && RF(e,0x34,uint8_t) && !RF(e,0x36,uint8_t) && RF(e,0x30,uint32_t)==model; }

/* The constructor publishes its index and local bounds only after
 * 0023328C returns. Reserve first, and make the matrix eligible for the
 * worker only after the ordinary native submission supplies it. */
static inline int rv_sphere_bind_locked(char *buf,uint32_t model,uint32_t idx)
{
    if(idx>=rv_sphere_count(buf)) return 0;
    char *e=rv_sphere_entry(buf,idx);
    if(!rv_sphere_owned(e,model)) return 0;
    char *m=GPTR_TO(char,model);
    if(RF(m,0x13c,uint32_t)!=idx || !(RF(m,0x164,uint32_t)&0x4000000u)) return 0;
    const char *matrix=RF(m,0x16b,uint8_t)?RP(RP(m,0x24),0x14):m+0x104;
    memcpy(e,matrix,0x30);
    RF(e,0x34,uint8_t)=RV_SPHERE_BOUND;
    return 1;
}

static inline void rv_sphere_update_locked(char *buf,uint32_t idx)
{
    char *e=rv_sphere_entry(buf,idx);
    uint32_t model=RF(e,0x30,uint32_t);
    if(!rv_sphere_owned(e,model)||RF(e,0x34,uint8_t)!=RV_SPHERE_BOUND) return;
    char *m=GPTR_TO(char,model);
    if(RF(m,0x13c,uint32_t)!=idx || !(RF(m,0x164,uint32_t)&0x4000000u)) return;
    RF(e,0x35,uint8_t)=!func_004CF600((int)model,(float *)e,(int)GPTR_OF(buf+RV_SPHERE_VIEW));
}

static inline int rv_sphere_hidden(char *mgr,uint32_t model,uint32_t idx)
{
    void *cs=mgr+RV_MANAGER_CS;
    func_0010C0B8(cs);
    unsigned sel=RF(mgr,0xb848,uint8_t);
    char *buf=rv_buffer(mgr,sel);
    int hidden=0;
    if(RF(buf,0x1608,uint8_t)&&idx<rv_sphere_count(buf)) {
        char *e=rv_sphere_entry(buf,idx);
        hidden=rv_sphere_owned(e,model)&&RF(e,0x34,uint8_t)==RV_SPHERE_BOUND&&RF(e,0x35,uint8_t)!=0;
    }
    func_0010EEE0(cs);
    return hidden;
}
#endif
