/* USA/EU 0023328C: reserve one common sphere entry in both buffers.
 * The original selected independently and returned one index, permitting
 * a partial allocation or a different owner in the other buffer. */
#include "roomvis_sphere.h"
#include <stdio.h>

extern int albw_dvr_scenery_detached_build(void);

uint32_t func_0023328C(int manager,uint32_t model)
{
    /* 004CE0BC is the sole caller. The detached scenery factory already
     * omits TaskRender registration (001300D4), and its draw producer
     * selects instances using sc_candidate, never native sphere submit.
     * Keep the exact original bound copy normally made on admission
     * success: sc_intersects consumes model+140..14f. Return the native
     * no-slot result so the caller leaves +13c=-1 and sphere bit clear.
     * No manager access, reservation, or retirement for this instance. */
    if(albw_dvr_scenery_detached_build()) {
        char *m=GPTR_TO(char,model),*r=RP(m,0x50);
        memcpy(m+0x140,r+0xd0,16);
        fprintf(stderr,"DVR_ROOMVIS_SPHERE_DETACHED: model=%08x resource=%08x\n",model,GPTR_OF(r));
        return UINT32_MAX;
    }
    char *mgr=GPTR_TO(char,manager),*buf[2]={rv_buffer(mgr,0),rv_buffer(mgr,1)};
    void *cs=mgr+RV_MANAGER_CS;
    uint32_t result=UINT32_MAX;
    func_0010C0B8(cs);
    uint32_t cap0=RF(buf[0],RV_SPHERE_CAP,uint32_t),cap1=RF(buf[1],RV_SPHERE_CAP,uint32_t);
    uint32_t limit=cap0<cap1?cap0:cap1;
    for(uint32_t i=0;i<limit;++i) {
        char *e[2]={rv_sphere_entry(buf[0],i),rv_sphere_entry(buf[1],i)};
        if(RF(e[0],0x34,uint8_t)||RF(e[1],0x34,uint8_t)) continue;
        for(unsigned b=0;b<2;++b) {
            if(i>=rv_sphere_count(buf[b])) RF(buf[b],RV_SPHERE_COUNT,uint32_t)=i+1;
            RF(e[b],0x30,uint32_t)=model;
            RF(e[b],0x35,uint8_t)=0;
            RF(e[b],0x36,uint8_t)=0;
            RF(e[b],0x34,uint8_t)=RV_SPHERE_RESERVED;
        }
        result=i; break;
    }
    uint32_t n0=rv_sphere_count(buf[0]),n1=rv_sphere_count(buf[1]);
    func_0010EEE0(cs);
    if(result==UINT32_MAX)
        fprintf(stderr,"DVR_ROOMVIS_SPHERE_ADMISSION: model=%08x count=%u/%u cap=%u/%u unavailable\n",model,n0,n1,cap0,cap1);
    return result;
}
