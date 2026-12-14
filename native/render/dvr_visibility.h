#ifndef ALBW_DVR_VISIBILITY_H
#define ALBW_DVR_VISIBILITY_H
/* Render-only conservative enclosure of the actual tracked stereo frusta.
 * Native convention: row-major rigid world->eye, eye looks down -Z.
 * Native culling packet: minXYZ/maxXYZ, six outward plane equations,
 * AABB enable byte 0x78, number of active planes byte 0x79. Inside <= 0.
 * Do not replace native index-list traversal with raw mesh draws. */
#include <float.h>
#include <math.h>
#include <stdint.h>
#include <string.h>
typedef struct DvrVisibility {
    float box[6];
    float planes[6][4];
    uint8_t box_enabled, plane_count;
    uint8_t spare[2];
} DvrVisibility;
_Static_assert(sizeof(DvrVisibility)==0x7c,"native visibility layout");

static inline float dvr_vis_dot(const float a[3],const float b[3]){
    return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
}
static inline int dvr_vis_rigid(const float v[12]){
    for(int i=0;i<12;++i)if(!isfinite(v[i]))return 0;
    for(int i=0;i<3;++i)for(int j=i;j<3;++j)
        if(fabsf(dvr_vis_dot(v+4*i,v+4*j)-(i==j?1.f:0.f))>.015f)return 0;
    return 1;
}
/* The independent producer cannot cull against one headset request. Keep
 * native room registration and lifecycle gates, but admit the entire
 * already eligible draw scope. Match the actual authored camera objects
 * (including swapped eye order), not an unrelated ancillary camera. */
static inline int dvr_visibility_capture_scope(DvrVisibility *out,
        const float authored[2][12],const float *left,const float *right){
    if(!out||!authored||!left||!right||!dvr_vis_rigid(left)||!dvr_vis_rigid(right)||
       !dvr_vis_rigid(authored[0])||!dvr_vis_rigid(authored[1]))return 0;
    float direct=0,swap=0;
    for(int j=0;j<12;j++){
        float w=j%4==3?.1f:1.f;
        direct=fmaxf(direct,w*fmaxf(fabsf(left[j]-authored[0][j]),fabsf(right[j]-authored[1][j])));
        swap=fmaxf(swap,w*fmaxf(fabsf(right[j]-authored[0][j]),fabsf(left[j]-authored[1][j])));
    }
    if(fminf(direct,swap)>=.02f)return 0;
    *out=(DvrVisibility){0}; /* no spatial rejection within native scope */
    return 1;
}
/* Conservative support test against the native world-space box/planes.
 * A box touching an optical boundary is visible. Invalid bounds fail open. */
static inline int dvr_visibility_intersects(const DvrVisibility *v,const float box[6]){
    for(int j=0;j<3;j++)if(!isfinite(box[j])||!isfinite(box[j+3])||box[j]>box[j+3])return 1;
    if(!v||v->plane_count>6)return 1;
    if(v->box_enabled)for(int j=0;j<3;j++)
        if(box[j+3]<v->box[j]||box[j]>v->box[j+3])return 0;
    for(unsigned i=0;i<v->plane_count;i++){
        const float *p=v->planes[i];
        float d=p[3];
        for(int j=0;j<3;j++)d+=p[j]*(p[j]<0?box[j+3]:box[j]);
        if(isfinite(d)&&d>0)return 0;
    }
    return 1;
}
/* Broaden the native LOCAL render-registration packet, not the optical
 * packet used for distant terrain. Every point in this local box remains
 * eligible even as the headset turns. Never adjust projection or simulation. */
static inline void dvr_visibility_include_box(DvrVisibility *v,const float box[6]){
    for(int j=0;j<3;j++)if(!isfinite(box[j])||!isfinite(box[j+3])||box[j]>box[j+3])return;
    for(int j=0;j<3;j++){
        v->box[j]=fminf(v->box[j],box[j]);
        v->box[j+3]=fmaxf(v->box[j+3],box[j+3]);
    }
    for(unsigned i=0;i<v->plane_count&&i<6;i++){
        float *p=v->planes[i];float d=0;
        for(int j=0;j<3;j++)d+=p[j]*(p[j]<0?box[j]:box[j+3]);
        if(isfinite(d))p[3]=fminf(p[3],-d-.001f);
    }
}
static inline int dvr_visibility_build(DvrVisibility *out,
                                       const float view[2][12],
                                       const float tangents[2][4],
                                       float n,float f,float pad){
    if(!out||!isfinite(n)||!isfinite(f)||!isfinite(pad)||n<=0||f<=n||pad<0)return 0;
    float points[16][3];int count=0;
    for(int eye=0;eye<2;++eye){
        const float *v=view[eye],*t=tangents[eye];
        if(!dvr_vis_rigid(v))return 0;
        for(int i=0;i<4;++i)if(!isfinite(t[i])||fabsf(t[i])>20.f)return 0;
        if(t[0]>=t[1]||t[2]>=t[3])return 0;
        for(int z=0;z<2;++z)for(int y=0;y<2;++y)for(int x=0;x<2;++x){
            float d=z?f:n;
            float q[3]={d*t[x],d*t[2+y],-d};
            for(int j=0;j<3;++j){
                points[count][j]=0;
                for(int k=0;k<3;++k)points[count][j]+=v[k*4+j]*(q[k]-v[k*4+3]);
                if(!isfinite(points[count][j]))return 0;
            }
            ++count;
        }
    }
    DvrVisibility b={0};b.box_enabled=1;b.plane_count=6;
    for(int j=0;j<3;++j){
        float lo=FLT_MAX,hi=-FLT_MAX;
        for(int i=0;i<count;++i){lo=fminf(lo,points[i][j]);hi=fmaxf(hi,points[i][j]);}
        b.box[j]=lo-pad;b.box[j+3]=hi+pad;
    }
    /* Use the cyclopean orientation and the extrema of BOTH eyes' ray
       directions. Left-eye plane orientations alone are biased for
       asymmetric FOV: widening their offsets to fit the right eye
       leaves a large, one-sided overdraw wedge near the viewer. */
    float basis[3][3];
    for(int i=0;i<3;i++)for(int j=0;j<3;j++)
        basis[i][j]=.5f*(view[0][4*i+j]+view[1][4*i+j]);
    float len=sqrtf(dvr_vis_dot(basis[2],basis[2]));
    if(!isfinite(len)||len<.01f)return 0;
    for(int j=0;j<3;j++)basis[2][j]/=len;
    float dot=dvr_vis_dot(basis[1],basis[2]);
    for(int j=0;j<3;j++)basis[1][j]-=dot*basis[2][j];
    len=sqrtf(dvr_vis_dot(basis[1],basis[1]));
    if(!isfinite(len)||len<.01f)return 0;
    for(int j=0;j<3;j++)basis[1][j]/=len;
    for(int j=0;j<3;j++)basis[0][j]=basis[1][(j+1)%3]*basis[2][(j+2)%3]-
                                      basis[1][(j+2)%3]*basis[2][(j+1)%3];
    float ext[4]={FLT_MAX,-FLT_MAX,FLT_MAX,-FLT_MAX};
    for(int eye=0;eye<2;eye++)for(int y=0;y<2;y++)for(int x=0;x<2;x++){
        float q[3]={tangents[eye][x],tangents[eye][2+y],-1},w[3]={0};
        for(int j=0;j<3;j++)for(int k=0;k<3;k++)w[j]+=view[eye][4*k+j]*q[k];
        float z=-dvr_vis_dot(basis[2],w);
        if(z<.001f){b.plane_count=0;*out=b;return 1;}
        float u=dvr_vis_dot(basis[0],w)/z,v=dvr_vis_dot(basis[1],w)/z;
        ext[0]=fminf(ext[0],u);ext[1]=fmaxf(ext[1],u);
        ext[2]=fminf(ext[2],v);ext[3]=fmaxf(ext[3],v);
    }
    const float normals[6][3]={{-1,0,-ext[0]},{1,0,ext[1]},
                               {0,-1,-ext[2]},{0,1,ext[3]},
                               {0,0,1},{0,0,-1}};
    /* Support each plane with all sixteen actual frustum vertices. */
    for(int i=0;i<6;++i){
        float *p=b.planes[i];
        for(int j=0;j<3;++j){
            for(int k=0;k<3;++k)p[j]+=normals[i][k]*basis[k][j];
        }
        float len=sqrtf(dvr_vis_dot(p,p));
        if(!isfinite(len)||len<.001f)return 0;
        for(int j=0;j<3;++j)p[j]/=len;
        float maximum=-FLT_MAX;
        for(int j=0;j<count;++j)maximum=fmaxf(maximum,dvr_vis_dot(p,points[j]));
        /* Relative rounding allowance avoids rejecting exact far corners. */
        p[3]=-maximum-pad-.00001f*fmaxf(1.f,fabsf(maximum));
    }
    *out=b;return 1;
}
#endif
