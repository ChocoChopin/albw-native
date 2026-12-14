/* Original RT64 math compiled from the pinned source by the Python driver.
 * Compare the scalar native C port with the original matrix convention.
 */
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <algorithm>
#include "rt64_math.h"
#include "third_party/rt64/affine.h"

static uint32_t rng=0x89ab1234;
static float randomf(float low,float high){
    rng=rng*1664525u+1013904223u;
    return low+(high-low)*(float(rng>>8)/16777216.f);
}
static void native_from_rt64(const hlslpp::float4x4 &m,float out[12]){
    for(unsigned i=0;i<3;i++)for(unsigned j=0;j<4;j++)out[i*4+j]=m[j][i];
}
static float worst=0;
static void near_matrix(const float a[12],const float b[12]){
    for(unsigned i=0;i<12;i++){
        float e=std::fabs(a[i]-b[i])/std::max(1.f,std::fabs(a[i]));
        worst=std::max(worst,e);
        if(!(e<5e-5f)){
            std::fprintf(stderr,"matrix mismatch element %u: native %.9g reference %.9g rel %.9g\n",i,a[i],b[i],e);
            std::abort();
        }
    }
}
static hlslpp::float4x4 example(bool mirrored,bool shear){
    using namespace hlslpp;
    float3 axis(randomf(-1,1),randomf(-1,1),randomf(-1,1));
    if(float(length(axis))<.01f)axis=float3(1,0,0);
    quaternion q=quaternion::rotation_axis(normalize(axis),randomf(-3.14159265f,3.14159265f));
    float3 s(randomf(.2f,3.f),randomf(.2f,3.f),randomf(.2f,3.f));
    if(mirrored)s.x=-s.x;
    float3 k=shear?float3(randomf(-.3f,.3f),randomf(-.3f,.3f),randomf(-.3f,.3f)):float3(0);
    float3 t(randomf(-30,30),randomf(-30,30),randomf(-30,30));
    return RT64::recomposeMatrix(q,s,k,t,float4(0,0,0,1));
}
int main(){
    unsigned pairs=0,interpolations=0;
    /* Include the upstream largest-diagonal quaternion branch, negative
       quaternion dot, nonuniform scales, skew and same-handed mirrors.
       The latter are math parity only, not admitted in the native policy. */
    for(unsigned i=0;i<256;i++){
        bool mirror=(i%4)==0,shear=(i%3)==0;
        auto ma=example(mirror,shear),mb=example(mirror,shear);
        RT64::DecomposedTransform ra(ma),rb(mb);
        assert(ra.valid&&rb.valid&&ra.coordinateFlip==rb.coordinateFlip);
        float a[12],b[12],p[12],ref[12];
        native_from_rt64(ma,a);native_from_rt64(mb,b);
        DvrRt64Affine da,db,dc;
        assert(dvr_rt64_decompose(a,&da)&&dvr_rt64_decompose(b,&db));
        assert(bool(da.coordinate_flip)==ra.coordinateFlip&&bool(db.coordinate_flip)==rb.coordinateFlip);
        assert(dvr_rt64_recompose(&da,p));near_matrix(a,p);
        assert(dvr_rt64_recompose(&db,p));near_matrix(b,p);
        pairs++;
        for(unsigned flags=0;flags<=DVR_RT64_ALL;flags++)
            for(unsigned step=0;step<=4;step++){
                float alpha=step*.25f;
                auto r=RT64::lerpTransforms(ra,rb,alpha,flags&DVR_RT64_TRANSLATION,
                    flags&DVR_RT64_ROTATION,flags&DVR_RT64_SCALE,flags&DVR_RT64_SKEW,false,false);
                auto m=RT64::recomposeMatrix(r.rotation,r.scale,r.skew,r.translation,r.perspective);
                native_from_rt64(m,ref);
                assert(dvr_rt64_lerp(&da,&db,alpha,flags,&dc)&&dvr_rt64_recompose(&dc,p));
                near_matrix(ref,p);interpolations++;
            }
    }
    std::printf("RT64 reference parity PASS pairs=%u interpolations=%u max_relative_matrix_error=%.9g\n",
                pairs,interpolations,worst);
    return 0;
}
