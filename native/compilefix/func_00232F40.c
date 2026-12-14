/* USA/EU 00232F40 mapRoomVis_Update. Preserve original double-buffer
 * selection, ready flags, range worker and completion stamp. Resolve
 * each sphere owner while holding the same lock as registration/retire. */
#include "roomvis_sphere.h"

void func_001B7E40(float *view,int manager_cs);

uint32_t func_00232F40(int manager)
{
    char *mgr=GPTR_TO(char,manager);
    void *swap_cs=mgr+0xb8e8,*model_cs=mgr+RV_MANAGER_CS;
    func_0010C0B8(swap_cs);
    unsigned front=RF(mgr,0xb848,uint8_t);
    func_0010EEE0(swap_cs);
    char *back=rv_buffer(mgr,1-front);
    if(!RF(back,0x7d,uint8_t)||!RF(back,0x1609,uint8_t)) return 0;
    for(uint32_t i=0;;) {
        func_0010C0B8(model_cs);
        uint32_t n=rv_sphere_count(back);
        /* Skip holes and unbound reservations under one acquisition;
         * release after each actual sphere test, as on the ARM. */
        while(i<n&&RF(rv_sphere_entry(back,i),0x34,uint8_t)!=RV_SPHERE_BOUND) ++i;
        if(i>=n) { func_0010EEE0(model_cs); break; }
        rv_sphere_update_locked(back,i++);
        func_0010EEE0(model_cs);
    }
    RF(back,0x1609,uint8_t)=0;
    RF(back,0x1608,uint8_t)=1;
    func_001B7E40((float *)back,(int)GPTR_OF(model_cs));
    if(RF(mgr,0xb904,uint8_t)) {
        func_0010C0B8(swap_cs);
        RF(back,0x5c18,uint32_t)=RF(mgr,0xb8c8,uint32_t);
        return (uint32_t)func_0010EEE0(swap_cs);
    }
    return 0;
}
