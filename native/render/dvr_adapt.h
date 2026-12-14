/* Pure render-only diorama adaptation math. Matrices are row-major 3x4. */
#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>

/* One atomic integer snapshot crosses the camera/model boundary. i386
 * float returns use x87; translated calls can leave that stack full.
 * A nonnegative ratio has a free sign bit for the exact-Zelda scope.
 * Keep the unadapted state byte-for-byte neutral, including invalid input. */
#define DVR_INCLINE_NEUTRAL UINT32_C(0x3f800000)
#define DVR_INCLINE_ZELDA_ONLY UINT32_C(0x80000000)
static inline uint32_t dvr_incline_state(float ratio,int zelda_only){
    if(!isfinite(ratio)||ratio<0.f||ratio>2.f||fabsf(ratio-1.f)<1e-5f)
        return DVR_INCLINE_NEUTRAL;
    uint32_t bits;memcpy(&bits,&ratio,sizeof bits);
    return (bits&~DVR_INCLINE_ZELDA_ONLY)|(zelda_only?DVR_INCLINE_ZELDA_ONLY:0);
}
static inline uint32_t dvr_incline_selected_bits(uint32_t state,int exact_zelda){
    return (state&DVR_INCLINE_ZELDA_ONLY)&&!exact_zelda?DVR_INCLINE_NEUTRAL:
           state&~DVR_INCLINE_ZELDA_ONLY;
}

/* Scale the authored model inclination with the cyclopean stage elevation.
 * This is relative to the game's own camera; headset gaze alone must not
 * deform the diorama. Preserve upright models and intentional extreme poses. */
static inline float dvr_incline_ratio(const float *left,const float *right,float pitch,float strength){
    if(pitch==0.f||strength==0.f)return 1.f;
    float y[3],z[3],n[3];
    for(int j=0;j<3;j++){
        y[j]=.5f*(left[4+j]+right[4+j]);
        z[j]=.5f*(left[8+j]+right[8+j]);
        n[j]=sinf(pitch)*y[j]+cosf(pitch)*z[j];
    }
    float a=atan2f(z[1],hypotf(z[0],z[2]));
    float b=atan2f(n[1],hypotf(n[0],n[2]));
    if(!isfinite(a)||!isfinite(b)||fabsf(a)<.10f||!isfinite(strength))return 1.f;
    float k=1.f+strength*(b/a-1.f);
    return k<0.f?0.f:k>2.f?2.f:k;
}
static inline void dvr_mtx34_mul(const float *a,const float *b,float *o){
    float r[12];
    for(int i=0;i<3;i++)for(int j=0;j<4;j++)
        r[4*i+j]=a[4*i]*b[j]+a[4*i+1]*b[4+j]+a[4*i+2]*b[8+j]+(j==3?a[4*i+3]:0.f);
    memcpy(o,r,sizeof r);
}
/* Rigid correction around the model origin, not around a bone or the world
 * origin. Left-multiply all uploaded world and skin matrices by this delta.
 * Nonuniform model scale, animation, heading and translations are preserved.
 * Every instance is measured, rather than classifying by actor name. */
static inline int dvr_incline_delta(const float m[12],float ratio,float delta[12],float *before,float *after){
    float x=m[1],y=m[5],z=m[9],h=hypotf(x,z),l=hypotf(h,y);
    if(!isfinite(l)||l<1e-7f||!isfinite(ratio)||!isfinite(m[3])||!isfinite(m[7])||!isfinite(m[11]))return 0;
    float a=atan2f(h,y);
    if(before)*before=a;
    if(after)*after=a;
    if(h<1e-6f*l||fabsf(ratio-1.f)<1e-5f||y/l<.5f)return 0;
    float b=fminf(a*ratio,1.0471975512f);
    float t=b-a, c=cosf(t),s=sinf(t),v=1.f-c;
    float ax=z/h,az=-x/h;
    float r[12]={c+ax*ax*v,-az*s,ax*az*v,0,
                 az*s,c,-ax*s,0,
                 ax*az*v,ax*s,c+az*az*v,0};
    for(int i=0;i<3;i++)r[4*i+3]=m[4*i+3]-(r[4*i]*m[3]+r[4*i+1]*m[7]+r[4*i+2]*m[11]);
    memcpy(delta,r,sizeof r);
    if(after)*after=b;
    return 1;
}
static inline int dvr_inv34(const float m[12],double inv[12]){
    double a=m[0],b=m[1],c=m[2],d=m[4],e=m[5],f=m[6],g=m[8],h=m[9],i=m[10];
    double v[9]={e*i-f*h,c*h-b*i,b*f-c*e,f*g-d*i,a*i-c*g,c*d-a*f,d*h-e*g,b*g-a*h,a*e-b*d};
    double det=a*v[0]+b*v[3]+c*v[6];
    double scale=hypot(hypot(a,b),c)*hypot(hypot(d,e),f)*hypot(hypot(g,h),i);
    if(!isfinite(det)||!isfinite(scale)||scale==0||fabs(det)<1e-8*scale)return 0;
    for(int r=0;r<3;r++){
        for(int j=0;j<3;j++)inv[4*r+j]=v[3*r+j]/det;
        inv[4*r+3]=-(inv[4*r]*m[3]+inv[4*r+1]*m[7]+inv[4*r+2]*m[11]);
    }
    return 1;
}
static inline int dvr_project_xy(const float p[16],const float m[12],float x,float y,float z,float out[2]){
    double w[4]={0,0,0,1};
    for(int i=0;i<3;i++)w[i]=m[4*i]*x+m[4*i+1]*y+m[4*i+2]*z+m[4*i+3];
    double q[4]={0};
    for(int r=0;r<4;r++)for(int j=0;j<4;j++)q[r]+=p[4*r+j]*w[j];
    if(!isfinite(q[3])||fabs(q[3])<1e-10)return 0;
    for(int r=0;r<2;r++){out[r]=(float)(q[r]/q[3]);if(!isfinite(out[r]))return 0;}
    return 1;
}
