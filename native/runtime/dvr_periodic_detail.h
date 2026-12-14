/* Diagnostic frame selection only; never used to select game models. */
#ifndef DVR_PERIODIC_DETAIL_H
#define DVR_PERIODIC_DETAIL_H
#include <stdlib.h>

static inline int dvr_detail_probe_frame(long frame,int periodic,const char *frames){
    if(periodic)return 1;
    for(unsigned i=0;frames&&*frames&&i<16;i++){
        char *end=NULL;
        long f=strtol(frames,&end,10);
        if(end==frames||f<0)break;
        if(f==frame)return 1;
        frames=*end==','?end+1:NULL;
    }
    return 0;
}
#endif
