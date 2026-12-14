/* USA/EU 002333F4: asynchronous sphere submission. Keep original
 * flip/ready selection (EU literals b904,1707), but authenticate the
 * reserved entry before copying the native model matrix. */
#include "roomvis_sphere.h"

uint32_t func_002333F4(int manager,int model,uint32_t idx)
{
    char *mgr=GPTR_TO(char,manager);
    void *cs=mgr+RV_MANAGER_CS;
    func_0010C0B8(cs);
    unsigned sel=RF(mgr,0xb848,uint8_t);
    if(RF(mgr,0xb904,uint8_t)) sel=1-sel;
    char *buf=rv_buffer(mgr,sel);
    if(RF(buf,0x7c,uint8_t)&&RF(buf,0x1608,uint8_t))
        rv_sphere_bind_locked(buf,(uint32_t)model,idx);
    func_0010EEE0(cs);
    return 0;
}
