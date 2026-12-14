/* USA/EU 00233370: retire both sphere entries under the same lifetime
 * lock used by mapRoomVis_Update, before the model heap can be reclaimed. */
#include "roomvis_sphere.h"

void *func_00233370(int manager,uint32_t idx)
{
    char *mgr=GPTR_TO(char,manager);
    void *cs=mgr+RV_MANAGER_CS;
    func_0010C0B8(cs);
    for(unsigned b=0;b<2;++b) {
        char *buf=rv_buffer(mgr,b);
        if(idx>=rv_sphere_count(buf)) continue;
        char *e=rv_sphere_entry(buf,idx);
        if(!RF(e,0x34,uint8_t)) continue;
        RF(e,0x36,uint8_t)=1;
        RF(e,0x34,uint8_t)=0;
        RF(e,0x30,uint32_t)=0;
        RF(e,0x35,uint8_t)=0;
    }
    func_0010EEE0(cs);
    return mgr;
}
