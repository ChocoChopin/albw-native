#ifndef DVR_INDOOR_WORLD_VIEW_H
#define DVR_INDOOR_WORLD_VIEW_H

#include "../route/route.h"
#include "../render/dvr_visibility.h"

enum { DVR_WORLD_RANGE=0x2000000u, DVR_WORLD_SPHERE=0x4000000u };

/* Only a model already admitted by 004CEF4C may receive current optical
 * selection. In particular, this does not register a model, change room
 * eligibility, or recover a model rejected by the indoor actor gate. */
static inline unsigned dvr_world_cull_kind(int scope,int native_ok,int actor_decision,
        int32_t index,uint32_t flags){
    if(!scope||!native_ok||actor_decision||index<0||(flags&0x1000u))return 0;
    return flags&(DVR_WORLD_RANGE|DVR_WORLD_SPHERE);
}

/* Conservative world AABB of the transformed native sphere. Preserve the
 * existing padding and dirty-transform policy. */
static inline int dvr_sphere_matrix_in_view(char *m,const float *w,const DvrVisibility *v,float min_scale){
    if(!w||!v||(RF(m,0x164,uint32_t)&0x40800000u))return 1;
    const float *c=(const float *)(m+0x140);
    float radius=RF(m,0x14c,float),box[6];
    if(!isfinite(radius)||radius<=0||radius>512)return 1;
    for(int i=0;i<3;i++){
        float x=w[4*i]*c[0]+w[4*i+1]*c[1]+w[4*i+2]*c[2]+w[4*i+3];
        float scale=sqrtf(w[4*i]*w[4*i]+w[4*i+1]*w[4*i+1]+w[4*i+2]*w[4*i+2]);
        if(!isfinite(x)||!isfinite(scale)||scale<=0||scale>64)return 1;
        float r=radius*fmaxf(scale,min_scale)+4.f;
        box[i]=x-r;box[i+3]=x+r;
    }
    return dvr_visibility_intersects(v,box);
}

static inline int dvr_model_sphere_in_view(char *m,const DvrVisibility *v){
    uint32_t flags=RF(m,0x164,uint32_t);
    /* 004CE0BC publishes these bounds only after successful native sphere
     * registration. A range-only/unregistered model has no such sphere. */
    if(!v||(flags&0x40800000u)||!(flags&DVR_WORLD_SPHERE)||RF(m,0x13c,int32_t)<0)return 1;
    const float *matrix=(const float *)(m+0x104);
    /* Same matrix selection as rv_sphere_bind_locked, including the
     * skeleton's live first matrix. Keep at least the native scale bound. */
    if(RF(m,0x16b,uint8_t)){
        char *s=RP(m,0x24);matrix=s?(const float *)RP(s,0x14):NULL;
    }
    float scale=0.f;
    for(unsigned i=0;i<3;i++){
        float value=fabsf(RF(m,0x74+4*i,float));
        if(!isfinite(value)){matrix=NULL;break;}
        scale=fmaxf(scale,value);
    }
    return dvr_sphere_matrix_in_view(m,matrix,v,scale);
}

static inline int dvr_world_apply_sphere(char *m,const DvrVisibility *v){
    uint32_t flags=RF(m,0x164,uint32_t);
    int visible=dvr_model_sphere_in_view(m,v);
    RF(m,0x168,uint8_t)=visible?(uint8_t)(~flags&0x7fu):0;
    RF(m,0x164,uint32_t)=visible?flags&~0x20000u:flags|0x20000u;
    return visible;
}

/* The ticket is consumed once by 001710CC within the enclosing native
 * 004D033C submission. No model identity or optical pointer is retained
 * across submissions. The first mesh runs after native matrix update. */
typedef struct {
    uint32_t model;
    const DvrVisibility *view;
    int synchronous,trace;
} DvrWorldRangeTicket;

static inline DvrWorldRangeTicket dvr_world_take_ticket(DvrWorldRangeTicket *t,uint32_t model){
    if(!model||model!=t->model)return (DvrWorldRangeTicket){0};
    DvrWorldRangeTicket r=*t;
    *t=(DvrWorldRangeTicket){0};
    return r;
}

DvrWorldRangeTicket albw_dvr_indoor_world_mesh_ticket(uint32_t model);
#endif
