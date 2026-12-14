/* Pure render-only fourth-wall policy. No guest pointers, GL state, camera
 * mutation, resource ownership, collision, or scene visibility changes.
 * The producer must admit exact authored structural plane identities and
 * pass their CURRENT world-space triangles and actual optical eye origins.
 * Never infer eligibility from a material name or a vertical AABB. */
#ifndef DVR_WALL_POLICY_H
#define DVR_WALL_POLICY_H
#include <math.h>
#include <stddef.h>
#include <stdint.h>

enum { DVR_WALL_MAX_SAMPLES=32, DVR_WALL_MAX_TRIANGLES=512 };
typedef struct { float x,y,z; } DvrWallVec;
typedef struct { DvrWallVec v[3]; } DvrWallTri;
typedef struct { DvrWallVec point; float weight; } DvrWallSample;
typedef struct {
    /* Stable IDs, not pointers. Generation changes on instance replacement,
     * resource/room change, native state discontinuity or save restore. */
    uint64_t generation;
    uint32_t resource, placement;
    uint16_t mesh,node,material,plane;
} DvrWallKey;
typedef struct {
    DvrWallKey key;
    DvrWallVec inward; /* unit normal, oriented into the active playable room */
    float offset;      /* dot(inward, a world-space point on this plane) */
    const DvrWallTri *tri;
    size_t count;
    int admitted;      /* exact static structure, current native visibility */
} DvrWallPlane;
typedef struct {
    uint32_t eye_hits[2],union_hits;
    float score;
    int valid;
} DvrWallOcclusion;
typedef struct {
    DvrWallKey key;
    uint64_t frame;
    float amount;
    int initialized,latched;
} DvrWallFade;
typedef struct {
    float enter,exit,full;
    float fade_seconds,restore_seconds;
    float shell_min,detail_min;
} DvrWallTuning;
enum DvrWallRole {
    DVR_WALL_UNCHANGED=0,
    DVR_WALL_SHELL=1,
    DVR_WALL_ATTACHED_DETAIL=2
};

/* Provisional tuning, subject to real stereo visual acceptance. */
static inline DvrWallTuning dvr_wall_default_tuning(void) {
    return (DvrWallTuning){.20f,.08f,.65f,.20f,.30f,.28f,.58f};
}
static inline int dvr_wall_vec_valid(DvrWallVec v) {
    return isfinite(v.x)&&isfinite(v.y)&&isfinite(v.z);
}
static inline double dvr_wall_dot(DvrWallVec a,DvrWallVec b) {
    return (double)a.x*b.x+(double)a.y*b.y+(double)a.z*b.z;
}
static inline DvrWallVec dvr_wall_sub(DvrWallVec a,DvrWallVec b) {
    return (DvrWallVec){a.x-b.x,a.y-b.y,a.z-b.z};
}
static inline DvrWallVec dvr_wall_cross(DvrWallVec a,DvrWallVec b) {
    return (DvrWallVec){a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};
}
static inline int dvr_wall_same_key(DvrWallKey a,DvrWallKey b) {
    return a.generation==b.generation&&a.resource==b.resource&&
           a.placement==b.placement&&a.mesh==b.mesh&&a.node==b.node&&
           a.material==b.material&&a.plane==b.plane;
}
static inline int dvr_wall_tuning_valid(DvrWallTuning t) {
    return isfinite(t.enter)&&isfinite(t.exit)&&isfinite(t.full)&&
           isfinite(t.fade_seconds)&&isfinite(t.restore_seconds)&&
           isfinite(t.shell_min)&&isfinite(t.detail_min)&&
           t.exit>=0&&t.exit<t.enter&&t.enter<t.full&&t.full<=1&&
           t.fade_seconds>0&&t.restore_seconds>0&&
           t.shell_min>0&&t.shell_min<=t.detail_min&&t.detail_min<=1;
}
static inline int dvr_wall_plane_valid(const DvrWallPlane *p) {
    if(!p||!p->admitted||!p->key.generation||!p->key.resource||
       !p->tri||!p->count||p->count>DVR_WALL_MAX_TRIANGLES||
       !dvr_wall_vec_valid(p->inward)||!isfinite(p->offset)||
       fabs(dvr_wall_dot(p->inward,p->inward)-1.)>.001||
       fabsf(p->inward.y)>.2f)return 0;
    for(size_t i=0;i<p->count;i++) {
        const DvrWallTri *t=p->tri+i;
        for(unsigned j=0;j<3;j++)
            if(!dvr_wall_vec_valid(t->v[j])||
               fabs(dvr_wall_dot(p->inward,t->v[j])-p->offset)>.015)return 0;
        DvrWallVec n=dvr_wall_cross(dvr_wall_sub(t->v[1],t->v[0]),
                                   dvr_wall_sub(t->v[2],t->v[0]));
        if(!dvr_wall_vec_valid(n)||dvr_wall_dot(n,n)<1e-12)return 0;
    }
    return 1;
}

/* Exact two-sided triangle intersection, excluding the ray endpoints.
 * Plane-facing admission is handled separately: a far-side wall must
 * never fade just because its infinite plane intersects a projected ray.
 * Actual triangles preserve doorways, windows, holes and disjoint islands. */
static inline int dvr_wall_hit(DvrWallVec eye,DvrWallVec target,const DvrWallTri *tri) {
    DvrWallVec d=dvr_wall_sub(target,eye);
    DvrWallVec e1=dvr_wall_sub(tri->v[1],tri->v[0]),e2=dvr_wall_sub(tri->v[2],tri->v[0]);
    DvrWallVec p=dvr_wall_cross(d,e2);
    double det=dvr_wall_dot(e1,p);
    double scale=sqrt(dvr_wall_dot(e1,e1)*dvr_wall_dot(e2,e2)*dvr_wall_dot(d,d));
    if(!isfinite(scale)||scale<=0||fabs(det)<=1e-8*scale)return 0;
    DvrWallVec s=dvr_wall_sub(eye,tri->v[0]);
    double u=dvr_wall_dot(s,p)/det;
    if(u < -1e-7 || u > 1.+1e-7)return 0;
    DvrWallVec q=dvr_wall_cross(s,e1);
    double v=dvr_wall_dot(d,q)/det;
    if(v < -1e-7 || u+v > 1.+1e-7)return 0;
    double t=dvr_wall_dot(e2,q)/det;
    return t>1e-5&&t<1.-1e-5;
}

/* One decision from both eyes, per authored plane. Count a sample once if
 * EITHER eye is obstructed: averaging eyes can leave one eye opaque.
 * Caller supplies the actual interior samples (player and nearby playable
 * space) from the same room/epoch as the plane. No pitch heuristic. */
static inline DvrWallOcclusion dvr_wall_occlusion(const DvrWallPlane *p,
        const DvrWallVec eye[2],const DvrWallSample *sample,size_t count) {
    DvrWallOcclusion o={0};
    if(!dvr_wall_plane_valid(p)||!eye||!sample||!count||
       count>DVR_WALL_MAX_SAMPLES||!dvr_wall_vec_valid(eye[0])||
       !dvr_wall_vec_valid(eye[1]))return o;
    double total=0,blocked=0;
    for(size_t i=0;i<count;i++){
        if(!dvr_wall_vec_valid(sample[i].point)||!isfinite(sample[i].weight)||
           sample[i].weight<=0)return (DvrWallOcclusion){0};
        total+=sample[i].weight;
        /* The target must lie on the room side; an eye inside that side
         * cannot be obstructed by this particular boundary. */
        if(dvr_wall_dot(p->inward,sample[i].point)-p->offset<=.015)continue;
        for(unsigned e=0;e<2;e++){
            if(dvr_wall_dot(p->inward,eye[e])-p->offset>=-.015)continue;
            for(size_t j=0;j<p->count;j++)
                if(dvr_wall_hit(eye[e],sample[i].point,p->tri+j)){
                    o.eye_hits[e]|=UINT32_C(1)<<i;break;
                }
        }
        if((o.eye_hits[0]|o.eye_hits[1])&(UINT32_C(1)<<i))
            blocked+=sample[i].weight;
    }
    if(!isfinite(total)||total<=0)return (DvrWallOcclusion){0};
    o.union_hits=o.eye_hits[0]|o.eye_hits[1];
    o.score=(float)(blocked/total);o.valid=1;
    return o;
}
static inline float dvr_wall_clamp01(float v) {
    return fminf(1.f,fmaxf(0.f,v));
}
static inline float dvr_wall_smooth(float v) {
    v=dvr_wall_clamp01(v);return v*v*(3.f-2.f*v);
}

/* Update only at a complete native stereo simulation submission. Draws,
 * the second eye, and replay frames read the same immutable result.
 * Invalid/new/stale identity restores native opacity immediately; it
 * cannot inherit a departed room's transparent wall. A valid clear
 * view, in contrast, restores smoothly. */
static inline int dvr_wall_update(DvrWallFade *s,DvrWallKey key,uint64_t frame,
        float dt,DvrWallOcclusion o,DvrWallTuning t) {
    if(!s)return 0;
    if(!key.generation||!key.resource||!o.valid||!isfinite(o.score)||
       o.score<0||o.score>1||!dvr_wall_tuning_valid(t)||!isfinite(dt)||dt<=0){
        *s=(DvrWallFade){0};return 0;
    }
    if(!s->initialized||!dvr_wall_same_key(s->key,key)||frame<s->frame||
       frame-s->frame>1){
        *s=(DvrWallFade){.key=key,.frame=frame,.initialized=1};
    }else if(frame==s->frame)return 1;
    s->frame=frame;
    if(!s->latched&&o.score>=t.enter)s->latched=1;
    else if(s->latched&&o.score<=t.exit)s->latched=0;
    float target=s->latched?dvr_wall_smooth((o.score-t.exit)/(t.full-t.exit)):0;
    /* Bound each step after a host stall. No instant disappearance. */
    dt=fminf(dt,.05f);
    float step=dt/(target>s->amount?t.fade_seconds:t.restore_seconds);
    if(target>s->amount)s->amount=fminf(target,s->amount+step);
    else s->amount=fmaxf(target,s->amount-step);
    return 1;
}

/* Attached cues require a separately audited association to this exact
 * plane and current instance. Unknown details, mechanisms and native-hidden
 * nodes remain on the original rendering path. This is an opacity
 * MULTIPLIER, never a replacement for authored material or native fade. */
static inline float dvr_wall_multiplier(const DvrWallFade *s,DvrWallKey owner,
        enum DvrWallRole role,DvrWallTuning t) {
    if(!s||!s->initialized||!dvr_wall_same_key(s->key,owner)||
       !dvr_wall_tuning_valid(t)||!isfinite(s->amount))return 1.f;
    float minimum;
    if(role==DVR_WALL_SHELL)minimum=t.shell_min;
    else if(role==DVR_WALL_ATTACHED_DETAIL)minimum=t.detail_min;
    else return 1.f;
    return 1.f-(1.f-minimum)*dvr_wall_clamp01(s->amount);
}
#endif
