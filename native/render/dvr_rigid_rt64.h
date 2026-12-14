/* Native admission adapter for the directly adapted RT64 affine math.
 * Owns only copied endpoint matrices and decomposition. No guest pointers,
 * GL work, scheduling, pose or publication authority. */
#ifndef DVR_RIGID_RT64_H
#define DVR_RIGID_RT64_H
#include "dvr_rigid_admission.h"
#include "third_party/rt64/affine.h"

typedef struct {
    float previous[12],current[12];
    DvrRt64Affine prev_decomp,cur_decomp;
    int valid;
} DvrRt64RigidPair;

static inline int dvr_rt64_roundtrip(const float native[12],const DvrRt64Affine *d){
    float m[12];
    if(!dvr_rt64_recompose(d,m))return 0;
    for(unsigned i=0;i<12;i++)
        if(fabsf(m[i]-native[i])>3e-5f*fmaxf(1.f,fabsf(native[i])))return 0;
    return 1;
}

/* Prepare once per proven model/pass pair, not for each emitted vertex.
 * Initial strict policy: positive fixed nonuniform scale allowed; reject
 * shear/mirror/singular/changed scale. Explicit angular bound is chosen
 * by integration; translation keeps the existing four-world-unit bound.
 * Math library can interpolate scale/skew, but this rigid admission does
 * not opt into those changing components or RT64 heuristic matching.
 */
static inline DvrRigidAdmission dvr_rigid_validate_rt64(const DvrRigidEndpoint *p,
        const DvrRigidEndpoint *c,uint32_t cfg_now,uint32_t inval_now,int geometry_equal,
        float max_turn_rad){
    DvrRigidAdmission reason=dvr_rigid_validate_endpoints(p,c,cfg_now,inval_now,geometry_equal);
    if(reason!=DVR_RIGID_OK)return reason;
    float delta[3];
    if(!dvr_temporal_delta(&p->tag,&c->tag,.5f,delta)||
       !isfinite(max_turn_rad)||max_turn_rad<0.f||max_turn_rad>3.14159265358979323846f)
        return DVR_RIGID_MOTION;
    return DVR_RIGID_OK;
}

/* Pure numerical preparation. This is NOT endpoint admission: call the
 * validator above for every draw, including math cache hits. */
static inline DvrRigidAdmission dvr_rt64_prepare_matrix_pair(const float previous[12],
        const float current[12],float max_turn_rad,DvrRt64RigidPair *out){
    if(!out)return DVR_RIGID_FRAME;
    memset(out,0,sizeof *out);
    if(!previous||!current||!isfinite(max_turn_rad)||max_turn_rad<0.f||
       max_turn_rad>3.14159265358979323846f)return DVR_RIGID_MOTION;
    DvrRt64RigidPair pair={0};
    memcpy(pair.previous,previous,sizeof pair.previous);
    memcpy(pair.current,current,sizeof pair.current);
    DvrRt64Affine *a=&pair.prev_decomp,*b=&pair.cur_decomp;
    if(!dvr_rt64_decompose(pair.previous,a)||!dvr_rt64_decompose(pair.current,b)||
       a->coordinate_flip||b->coordinate_flip||
       !dvr_rt64_roundtrip(pair.previous,a)||!dvr_rt64_roundtrip(pair.current,b))
        return DVR_RIGID_TRANSFORM;
    for(unsigned i=0;i<3;i++){
        if(a->scale[i]<=0.f||b->scale[i]<=0.f||
           fabsf(a->scale[i]-b->scale[i])>1e-4f*fmaxf(a->scale[i],b->scale[i])||
           fabsf(a->skew[i])>1e-4f||fabsf(b->skew[i])>1e-4f)
            return DVR_RIGID_TRANSFORM;
    }
    float dot=fabsf(dvr_rt64_dot(a->rotation,b->rotation,4));
    if(!isfinite(dot))return DVR_RIGID_TRANSFORM;
    /* Normalized orientation angle; tolerate harmless roundoff at 1. */
    float angle=2.f*acosf(fminf(dot,1.f));
    if(!isfinite(angle)||angle>max_turn_rad)return DVR_RIGID_MOTION;
    pair.valid=1;*out=pair;return DVR_RIGID_OK;
}

static inline DvrRigidAdmission dvr_rigid_prepare_rt64(const DvrRigidEndpoint *p,
        const DvrRigidEndpoint *c,uint32_t cfg_now,uint32_t inval_now,int geometry_equal,
        float max_turn_rad,DvrRt64RigidPair *out){
    if(!out)return DVR_RIGID_FRAME;
    memset(out,0,sizeof *out);
    DvrRigidAdmission reason=dvr_rigid_validate_rt64(p,c,cfg_now,inval_now,geometry_equal,max_turn_rad);
    if(reason!=DVR_RIGID_OK)return reason;
    return dvr_rt64_prepare_matrix_pair(p->vsf+25*4,c->vsf+25*4,max_turn_rad,out);
}

/* Exact endpoints preserve captured bits. Intermediate matrix replaces
 * all 12 resolved c25..27 floats in the replay's private draw state;
 * do not also apply the old translation offset. The H3D rigid branch
 * uses these rows for position and normal. Caller must still revalidate
 * live epochs and commit neither uniform nor GPU state to native game.
 * Evaluate into a caller-owned matrix; output unchanged on failure. */
static inline int dvr_rigid_eval_rt64(const DvrRt64RigidPair *pair,float alpha,float out[12]){
    if(!pair||!pair->valid||!out||!isfinite(alpha)||alpha<0.f||alpha>1.f)return 0;
    if(alpha==0.f){memcpy(out,pair->previous,sizeof pair->previous);return 1;}
    if(alpha==1.f){memcpy(out,pair->current,sizeof pair->current);return 1;}
    DvrRt64Affine d;
    return dvr_rt64_lerp(&pair->prev_decomp,&pair->cur_decomp,alpha,DVR_RT64_ALL,&d)&&
        dvr_rt64_recompose(&d,out);
}
#endif
