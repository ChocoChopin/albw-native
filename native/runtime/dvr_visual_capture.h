#ifndef DVR_VISUAL_CAPTURE_H
#define DVR_VISUAL_CAPTURE_H

#include <stdint.h>
#include <stdio.h>
#include "dvr_visual_trace.h"

/* Invoke once after native left/right display images resolve, while both
 * textures still belong to the same completed guest submission. Diagnostic
 * only: no re-render, replay, synthetic frame, or capture on ordinary runs.
 * A missing or failed eye is recorded explicitly, never replaced by a
 * previous image. Both guest frame and submission serial are retained. */
static inline void dvr_visual_capture_pair(long frame,uint64_t pair,int ok,
    uint32_t left_id,uint32_t right_id,const uint64_t serial[2],
    const unsigned tex[2],const int w[2],const int h[2],
    int (*dump_rgba)(unsigned,int,int,const char *))
{
    if(!dvr_visual_trace_frame(frame))return;
    int dumped[2]={0,0};
    /* Native scale-1 diagnostic limit: at most 120 pairs, <= 96 MiB of
     * RGBA. Refuse unexpected higher-resolution captures explicitly. */
    if(ok&&dump_rgba&&w[0]>0&&h[0]>0&&w[0]==w[1]&&h[0]==h[1]&&
       (uint64_t)w[0]*(uint64_t)h[0]<=104000){
        for(int eye=0;eye<2;eye++){
            char path[80];
            snprintf(path,sizeof path,"dvr-visual-%08ld-%s.pam",frame,eye?"right":"left");
            dumped[eye]=dump_rgba(tex[eye],w[eye],h[eye],path);
        }
    }
    fprintf(stderr,"DVR_VISUAL_PAIR: f=%ld pair=%llu valid=%d ids=%u/%u serial=%llu/%llu tex=%u/%u size=%dx%d dump=%d/%d\n",
        frame,(unsigned long long)pair,ok,left_id,right_id,
        (unsigned long long)serial[0],(unsigned long long)serial[1],
        tex[0],tex[1],w[0],h[0],dumped[0],dumped[1]);
}
#endif
