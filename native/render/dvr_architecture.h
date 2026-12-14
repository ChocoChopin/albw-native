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

/* Second calibrated arch occurs in two original LOD resources. Their
 * measured pillar axes agree and the same local ground pivot keeps all
 * originally embedded vertices below grade throughout ratio [0,2]. */
#define DVR_GATEWAY_PAIR_FOOT_Z 11.84f
typedef struct {
    const char *name;
    unsigned mesh,material,meshes,materials;
    float centre[3],pivot,world[3];
    float lean;
} DvrGatewaySpec;
enum { DVR_GATEWAY_PRIMARY, DVR_GATEWAY_PAIR_HIGH, DVR_GATEWAY_PAIR_LOW,
       DVR_GATEWAY_DARK_PRIMARY, DVR_GATEWAY_DARK_PAIR_HIGH, DVR_GATEWAY_DARK_PAIR_LOW,
       DVR_GATEWAY_COUNT };
static const DvrGatewaySpec dvr_gateway_specs[DVR_GATEWAY_COUNT]={
    {"fld_o_18",0,20,34,32,{23.4809971f,2.1903579f,27.6535168f},DVR_GATEWAY_FOOT_Z,{-96,0,0},DVR_GATEWAY_LEAN_RAD},
    {"fld_o_11",1,12,15,15,{3.00000238f,2.16909075f,11.11947632f},DVR_GATEWAY_PAIR_FOOT_Z,{-80,0,-48},DVR_GATEWAY_LEAN_RAD},
    {"fld_o_11_low",1,10,11,11,{3.01061916f,2.06302071f,11.15673828f},DVR_GATEWAY_PAIR_FOOT_Z,{-80,0,-48},DVR_GATEWAY_LEAN_RAD},
    /* Lorule geometry is not the Hyrule mesh: the two long post edges
     * differ by .235 degrees in the paired asset. Apply the mean lean as
     * one rigid transform; preserve the authored taper. Both levels have
     * identical post geometry and a verified shared below-grade pivot. */
    {"fld_u_18",0,19,35,35,{23.5741215f,2.66084695f,27.8454456f},28.95f,{-96,0,0},.34495695f},
    {"fld_u_11",0,11,13,13,{3.15214634f,2.58756042f,11.0185547f},11.9f,{-80,0,-48},.34701116f},
    {"fld_u_11_low",0,11,13,13,{3.15214634f,2.58756042f,11.0185547f},11.9f,{-80,0,-48},.34701116f}
};
/* Names distinguish original high/low assets with identical layouts. */
static inline int dvr_gateway_layout(unsigned mesh,unsigned material,unsigned meshes,unsigned materials){
    for(unsigned i=0;i<DVR_GATEWAY_COUNT;i++){
        const DvrGatewaySpec *s=&dvr_gateway_specs[i];
        if(s->mesh==mesh&&s->material==material&&s->meshes==meshes&&s->materials==materials)return 1;
    }
    return 0;
}
static inline const DvrGatewaySpec *dvr_gateway_shape(const char *name,unsigned mesh,unsigned material,
        unsigned meshes,unsigned materials,const float centre[3]){
    for(unsigned i=0;i<DVR_GATEWAY_COUNT;i++){
        const DvrGatewaySpec *s=&dvr_gateway_specs[i];
        if(s->mesh==mesh&&s->material==material&&s->meshes==meshes&&s->materials==materials&&name&&!strcmp(name,s->name)&&
           fabsf(centre[0]-s->centre[0])<.001f&&fabsf(centre[1]-s->centre[1])<.001f&&
           fabsf(centre[2]-s->centre[2])<.001f)return s;
    }
    return NULL;
}
/* Both stage records have identity S/R and the same effective translation
 * after their respective area origins. Reject an unexpected live placement
 * rather than applying a local correction to an unrelated reused model. */
static inline int dvr_gateway_world_match(const DvrGatewaySpec *spec,const float m[12]){
    if(!spec)return 0;
    for(unsigned i=0;i<3;i++){
        for(unsigned j=0;j<3;j++)if(!(fabsf(m[4*i+j]-(i==j?1.f:0.f))<.0001f))return 0;
        if(!(fabsf(m[4*i+3]-spec->world[i])<.001f))return 0;
    }
    return 1;
}

/* ratio=1 is EXACT authored identity; ratio=0 straightens the measured
 * upright axis. Ratio follows the same [0,2] factor as model inclination.
 * Apply to model-local positions before the existing world transform. */
static inline int dvr_gateway_delta_for(const DvrGatewaySpec *spec,float ratio,float d[12]){
    if(!spec||!isfinite(ratio)||ratio<0.f||ratio>2.f||fabsf(ratio-1.f)<1e-5f)
        return 0;
    float a=spec->lean*(1.f-ratio);
    float c=cosf(a),s=sinf(a);
    const float r[12]={1,0,0,0,
                       0,c,-s,s*spec->pivot,
                       0,s,c,(1.f-c)*spec->pivot};
    memcpy(d,r,sizeof r);
    return 1;
}
static inline int dvr_gateway_delta(float ratio,float d[12]){
    return dvr_gateway_delta_for(&dvr_gateway_specs[DVR_GATEWAY_PRIMARY],ratio,d);
}
#endif
