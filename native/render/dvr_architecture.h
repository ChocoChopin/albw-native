/* Calibrated compensation of authored architectural inclination.
 * Independent of camera eyes, actor simulation, and guest resource mutation.
 * The measured gateway is part of FieldLight16's static terrain model. */
#ifndef DVR_ARCHITECTURE_H
#define DVR_ARCHITECTURE_H
#include <math.h>
#include <string.h>

/* Kakariko south/east gateway: m_sp_arch, fld_o_18 mesh 0.
 * Paired pillar edges: delta Y=4.590199, Z=-1.647650.
 * Footing is grass at local Y=0; pivot through the two posts at Z=28.42.
 * X is the axis of rotation, so both posts share the same correction. */
#define DVR_GATEWAY_LEAN_RAD 0.3446253644f
#define DVR_GATEWAY_FOOT_Z 28.42f

/* ratio=1 is EXACT authored identity; ratio=0 straightens the measured
 * upright axis. Ratio follows the same [0,2] factor as model inclination.
 * Apply to model-local positions before the existing world transform. */
static inline int dvr_gateway_delta(float ratio,float d[12]){
    if(!isfinite(ratio)||ratio<0.f||ratio>2.f||fabsf(ratio-1.f)<1e-5f)
        return 0;
    float a=DVR_GATEWAY_LEAN_RAD*(1.f-ratio);
    float c=cosf(a),s=sinf(a);
    const float r[12]={1,0,0,0,
                       0,c,-s,s*DVR_GATEWAY_FOOT_Z,
                       0,s,c,(1.f-c)*DVR_GATEWAY_FOOT_Z};
    memcpy(d,r,sizeof r);
    return 1;
}
#endif
