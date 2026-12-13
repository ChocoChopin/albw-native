#ifndef DVR_VISUAL_TRACE_H
#define DVR_VISUAL_TRACE_H

#include <stdlib.h>

/* Explicit, bounded capture window, inclusive guest frames. No saved
 * host pointer or process-specific diagnostic state. */
static inline int dvr_visual_trace_frame(long frame)
{
    const char *p=getenv("ALBW_DVR_VISUAL_FRAMES");
    if(!p||!*p)return 0;
    char *end;
    long first=strtol(p,&end,10);
    if(end==p||first<0||*end!=':')return 0;
    p=end+1;
    long last=strtol(p,&end,10);
    return end!=p&&!*end&&last>=first&&last-first<120&&frame>=first&&frame<=last;
}

#endif
