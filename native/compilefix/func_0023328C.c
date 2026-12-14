/* USA/EU 0023328C: reserve one common sphere entry in both buffers.
 * The original selected independently and returned one index, permitting
 * a partial allocation or a different owner in the other buffer. */
#include "roomvis_sphere.h"
#include <stdio.h>

uint32_t func_0023328C(int manager,uint32_t model)
{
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
