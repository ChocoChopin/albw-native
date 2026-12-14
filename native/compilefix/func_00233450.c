/* USA/EU 00233450: synchronous front-buffer sphere submission and cull. */
#include "roomvis_sphere.h"

void func_00233450(int manager,int model,uint32_t idx)
{
    char *mgr=GPTR_TO(char,manager);
    void *cs=mgr+RV_MANAGER_CS;
    func_0010C0B8(cs);
    char *buf=rv_buffer(mgr,RF(mgr,0xb848,uint8_t));
    if(rv_sphere_bind_locked(buf,(uint32_t)model,idx)) rv_sphere_update_locked(buf,idx);
    func_0010EEE0(cs);
}
