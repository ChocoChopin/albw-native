/* Scalar C adaptation of RT64's affine decomposition, recomposition and
 * normalized quaternion lerp. Copyright (c) 2024 RT64 Contributors.
 * MIT license: see LICENSE in this directory.
 *
 * Upstream: https://github.com/rt64/rt64/tree/d9817c68ffd7328cd0af383af124971489366e18
 * src/common/rt64_math.cpp (blob c20fb512183d37e0f11867186c573e779002187d):
 * decomposeMatrix, recomposeMatrix, lerpTransforms, vecCombine, vecScale.
 * Upstream decomposeMatrix credits GLM's glm/gtx/matrix_decompose.inl:
 * Copyright (c) 2005 - G-Truc Creation, MIT; see LICENSE-GLM.
 * src/hle/rt64_rigid_body.cpp (blob fd8b3eb8abbb077159da7bfbf30eaa6d1364aa68)
 * RigidBody::lerp uses the above routines on the two decomposed endpoints.
 * HLSL++ (submodule 6f5274c66132e8f951c400103d897582b8f21491) is used
 * only by the original-code numerical parity probe; see LICENSE-HLSLPP.
 *
 * Adaptation: native H3D's 3x4 uniform rows use column-vector affine
 * transforms. RT64 stores basis vectors as rows and translation in row 3;
 * transpose the 3x3 at the boundary. Restrict to affine matrices; omit
 * perspective, mirroring correction, heuristic velocity admission and
 * componentwise fallback. Use RT64's actual useSlerp=false path. Reject
 * nonfinite/singular results instead of quietly producing new geometry.
 */
#ifndef DVR_RT64_AFFINE_H
#define DVR_RT64_AFFINE_H
#include <float.h>
#include <math.h>
#include <stddef.h>
#include <string.h>

typedef struct {
    float rotation[4]; /* x,y,z,w, RT64 quaternion convention */
    float scale[3],skew[3],translation[3];
    int coordinate_flip;
} DvrRt64Affine;

static inline float dvr_rt64_dot(const float *a,const float *b,unsigned n){
    float d=0;for(unsigned i=0;i<n;i++)d+=a[i]*b[i];return d;
}
static inline int dvr_rt64_finite(const float *a,unsigned n){
    for(unsigned i=0;i<n;i++)if(!isfinite(a[i]))return 0;
    return 1;
}
static inline int dvr_rt64_normalize(float *v,unsigned n){
    float len=sqrtf(dvr_rt64_dot(v,v,n));
    if(!isfinite(len)||len<FLT_EPSILON)return 0;
    for(unsigned i=0;i<n;i++)v[i]/=len;
    return dvr_rt64_finite(v,n);
}
/* Direct scalar form of RT64 vecCombine(v,row,1,-skew). */
static inline void dvr_rt64_remove_shear(float v[3],const float row[3],float skew){
    for(unsigned i=0;i<3;i++)v[i]=v[i]-row[i]*skew;
}

static inline int dvr_rt64_decompose(const float native[12],DvrRt64Affine *out){
    if(!native||!out||!dvr_rt64_finite(native,12))return 0;
    DvrRt64Affine d={0};
    float row[3][3];
    for(unsigned i=0;i<3;i++){
        d.translation[i]=native[4*i+3];
        for(unsigned j=0;j<3;j++)row[i][j]=native[4*j+i];
    }
    /* Affine-specialized original PerspectiveMatrix singularity test. */
    float det=row[0][0]*(row[1][1]*row[2][2]-row[1][2]*row[2][1])
        -row[0][1]*(row[1][0]*row[2][2]-row[1][2]*row[2][0])
        +row[0][2]*(row[1][0]*row[2][1]-row[1][1]*row[2][0]);
    if(!isfinite(det)||fabsf(det)<FLT_EPSILON)return 0;

    /* RT64 decomposeMatrix: compute scale and shear in this exact order. */
    d.scale[0]=sqrtf(dvr_rt64_dot(row[0],row[0],3));
    if(!dvr_rt64_normalize(row[0],3))return 0;
    d.skew[2]=dvr_rt64_dot(row[0],row[1],3);
    dvr_rt64_remove_shear(row[1],row[0],d.skew[2]);
    d.scale[1]=sqrtf(dvr_rt64_dot(row[1],row[1],3));
    if(!dvr_rt64_normalize(row[1],3))return 0;
    d.skew[2]/=d.scale[1];

    d.skew[1]=dvr_rt64_dot(row[0],row[2],3);
    dvr_rt64_remove_shear(row[2],row[0],d.skew[1]);
    d.skew[0]=dvr_rt64_dot(row[1],row[2],3);
    dvr_rt64_remove_shear(row[2],row[1],d.skew[0]);
    d.scale[2]=sqrtf(dvr_rt64_dot(row[2],row[2],3));
    if(!dvr_rt64_normalize(row[2],3))return 0;
    d.skew[1]/=d.scale[2];d.skew[0]/=d.scale[2];

    float cross[3]={row[1][1]*row[2][2]-row[1][2]*row[2][1],
        row[1][2]*row[2][0]-row[1][0]*row[2][2],
        row[1][0]*row[2][1]-row[1][1]*row[2][0]};
    d.coordinate_flip=dvr_rt64_dot(row[0],cross,3)<0.f;
    if(d.coordinate_flip){
        for(unsigned i=0;i<3;i++){
            d.scale[i]*=-1.f;for(unsigned j=0;j<3;j++)row[i][j]*=-1.f;
        }
    }
    /* Original trace/largest-diagonal quaternion extraction (RT64/GLM). */
    float root,trace=row[0][0]+row[1][1]+row[2][2];
    if(trace>0.f){
        root=sqrtf(trace+1.f);d.rotation[3]=.5f*root;root=.5f/root;
        d.rotation[0]=root*(row[1][2]-row[2][1]);
        d.rotation[1]=root*(row[2][0]-row[0][2]);
        d.rotation[2]=root*(row[0][1]-row[1][0]);
    }else{
        static const unsigned next[3]={1,2,0};
        unsigned i=0;if(row[1][1]>row[0][0])i=1;
        if(row[2][2]>row[i][i])i=2;
        unsigned j=next[i],k=next[j];
        root=sqrtf(row[i][i]-row[j][j]-row[k][k]+1.f);
        d.rotation[i]=.5f*root;root=.5f/root;
        d.rotation[j]=root*(row[i][j]+row[j][i]);
        d.rotation[k]=root*(row[i][k]+row[k][i]);
        d.rotation[3]=root*(row[j][k]-row[k][j]);
    }
    if(!dvr_rt64_finite(d.rotation,4)||!dvr_rt64_finite(d.scale,3)||!dvr_rt64_finite(d.skew,3))return 0;
    *out=d;return 1;
}

/* Affine specialization of RT64 recomposeMatrix: rotation then skew.x,
 * skew.y, skew.z, then per-basis-row scale. Translation remains row 3.
 * Write native 3x4 row dots without an actual 4x4 matrix multiply. */
static inline int dvr_rt64_recompose(const DvrRt64Affine *d,float native[12]){
    if(!d||!native||!dvr_rt64_finite(d->rotation,4)||!dvr_rt64_finite(d->scale,3)||
       !dvr_rt64_finite(d->skew,3)||!dvr_rt64_finite(d->translation,3))return 0;
    float x=d->rotation[0],y=d->rotation[1],z=d->rotation[2],w=d->rotation[3];
    float row[3][3]={
        {1.f-2.f*(y*y+z*z),2.f*(x*y+w*z),2.f*(x*z-w*y)},
        {2.f*(x*y-w*z),1.f-2.f*(x*x+z*z),2.f*(y*z+w*x)},
        {2.f*(x*z+w*y),2.f*(y*z-w*x),1.f-2.f*(x*x+y*y)}};
    for(unsigned j=0;j<3;j++)row[2][j]+=d->skew[0]*row[1][j];
    for(unsigned j=0;j<3;j++)row[2][j]+=d->skew[1]*row[0][j];
    for(unsigned j=0;j<3;j++)row[1][j]+=d->skew[2]*row[0][j];
    float m[12];
    for(unsigned i=0;i<3;i++){
        m[4*i+3]=d->translation[i];
        for(unsigned j=0;j<3;j++)m[4*i+j]=row[j][i]*d->scale[j];
    }
    if(!dvr_rt64_finite(m,12))return 0;
    memcpy(native,m,sizeof m);return 1;
}

/* Direct RT64 lerpTransforms component flags; deliberately choose the
 * upstream normalized-linear quaternion interpolation branch, not slerp. */
enum { DVR_RT64_TRANSLATION=1,DVR_RT64_ROTATION=2,DVR_RT64_SCALE=4,DVR_RT64_SKEW=8,
       DVR_RT64_ALL=15 };
static inline int dvr_rt64_lerp(const DvrRt64Affine *a,const DvrRt64Affine *b,
                              float weight,unsigned flags,DvrRt64Affine *out){
    if(!a||!b||!out||!isfinite(weight)||weight<0.f||weight>1.f||
       (flags&~DVR_RT64_ALL)||a->coordinate_flip!=b->coordinate_flip)return 0;
    DvrRt64Affine r=*b;
    for(unsigned i=0;i<3;i++){
        if(flags&DVR_RT64_TRANSLATION)r.translation[i]=a->translation[i]+weight*(b->translation[i]-a->translation[i]);
        if(flags&DVR_RT64_SCALE)r.scale[i]=a->scale[i]+weight*(b->scale[i]-a->scale[i]);
        if(flags&DVR_RT64_SKEW)r.skew[i]=a->skew[i]+weight*(b->skew[i]-a->skew[i]);
    }
    if(flags&DVR_RT64_ROTATION){
        float sign=dvr_rt64_dot(a->rotation,b->rotation,4)>0.f?1.f:-1.f;
        for(unsigned i=0;i<4;i++)r.rotation[i]=a->rotation[i]+weight*(sign*b->rotation[i]-a->rotation[i]);
        if(!dvr_rt64_normalize(r.rotation,4))return 0;
    }
    if(!dvr_rt64_finite(r.translation,3)||!dvr_rt64_finite(r.scale,3)||
       !dvr_rt64_finite(r.skew,3)||!dvr_rt64_finite(r.rotation,4))return 0;
    *out=r;return 1;
}
#endif
