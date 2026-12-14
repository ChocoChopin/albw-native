/* Physical size independent of camera distance and HUD dimensions. */
#ifndef ALBW_DVR_WORLD_SCALE_H
#define ALBW_DVR_WORLD_SCALE_H
#include <math.h>
#define DVR_WORLD_SCALE_MIN .25f
#define DVR_WORLD_SCALE_MAX 4.f
static inline int dvr_world_scale_valid(float x){
    return isfinite(x)&&x>=DVR_WORLD_SCALE_MIN&&x<=DVR_WORLD_SCALE_MAX;
}
static inline float dvr_world_scale_wheel(float x,float ticks){
    if(!dvr_world_scale_valid(x))x=1.f;
    if(!isfinite(ticks)||ticks==0.f)return x;
    ticks=fmaxf(-32.f,fminf(32.f,ticks));
    /* expf is exported by the Windows guest loader. Clang folds
     * powf(2, x) back to the unavailable exp2f. */
    return fmaxf(DVR_WORLD_SCALE_MIN,fminf(DVR_WORLD_SCALE_MAX,x*expf(ticks*.08664339756999316f)));
}
static inline float dvr_world_metres_per_unit(float convergence,float x){
    if(!isfinite(convergence)||convergence<=.01f||!dvr_world_scale_valid(x))return 0.f;
    float scale=1.35f/convergence;
    if(x!=1.f)scale*=x; /* exact default mapping */
    return isfinite(scale)&&scale>=.0001f&&scale<=100.f?scale:0.f;
}
#endif
