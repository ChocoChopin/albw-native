#include "spatial.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
constexpr float pi=3.14159265358979323846f;
bool finite(const float *a,unsigned n){
    for(unsigned i=0;i<n;++i)if(!std::isfinite(a[i]))return false;
    return true;
}
dvr_mat4 mul(const dvr_mat4 &a,const dvr_mat4 &b){
    dvr_mat4 r{};
    for(unsigned c=0;c<4;++c)for(unsigned row=0;row<4;++row){
        double x=0;
        for(unsigned k=0;k<4;++k)x+=double(a.m[k*4+row])*b.m[c*4+k];
        r.m[c*4+row]=float(x);
    }
    return r;
}
float axis(float v){
    v=std::clamp(v,-1.f,1.f);
    constexpr float dz=.18f;
    if(std::abs(v)<=dz)return 0;
    return std::copysign((std::abs(v)-dz)/(1-dz),v);
}
}
extern "C" void dvr_gl_spatial_defaults(DvrGlSpatial *s){
    if(!s)return;
    *s={DVR_GL_ABI,sizeof *s,1.35f,0,
        {0,.16f,-1.20f},{0,0,0,1},.72f,5.f/3.f};
}
namespace albw_dvr {
bool valid(const DvrGlSpatial &s){
    if(s.abi!=DVR_GL_ABI||s.size!=sizeof s||
       !std::isfinite(s.world_distance_m)||s.world_distance_m<.35f||s.world_distance_m>3.5f||
       !std::isfinite(s.world_pitch_rad)||std::abs(s.world_pitch_rad)>pi/3||
       !finite(s.hud_position,3)||!finite(s.hud_orientation,4)||
       !std::isfinite(s.hud_width_m)||s.hud_width_m<=0||
       !std::isfinite(s.hud_aspect)||s.hud_aspect<=0)return false;
    dvr::SeatedQuat q{s.hud_orientation[0],s.hud_orientation[1],s.hud_orientation[2],s.hud_orientation[3]};
    return dvr::normalize(q);
}
bool apply_world(const DvrGlSpatial &s,dvr_placement &p){
    if(!valid(s))return false;
    auto &a=p.stage_anchor;
    dvr::SeatedQuat base{a.orientation.x,a.orientation.y,a.orientation.z,a.orientation.w};
    if(!dvr::normalize(base))return false;
    /* Rotation about the existing world anchor, not the eye, so tilting
       cannot alter IPD or orbit the player's head. Depth is translation,
       not magnification. Apply to a fresh immutable design placement. */
    dvr::SeatedQuat pitch{std::sin(s.world_pitch_rad*.5),0,0,std::cos(s.world_pitch_rad*.5)};
    auto q=dvr::multiply(base,pitch);
    a.orientation={float(q.x),float(q.y),float(q.z),float(q.w)};
    a.position.z=-s.world_distance_m;
    return true;
}
bool hud_matrices(const DvrGlSpatial &s,const dvr::SeatedOrigin &origin,const dvr_eye (&eye)[2],
                  float near_m,float far_m,uint64_t time,float (&out)[2][16]){
    if(!valid(s)||!origin.initialized())return false;
    dvr::SeatedQuat q{s.hud_orientation[0],s.hud_orientation[1],s.hud_orientation[2],s.hud_orientation[3]};
    if(!dvr::normalize(q))return false;
    auto anchor=origin.place({{s.hud_position[0],s.hud_position[1],s.hud_position[2]},q});
    dvr_placement p{{0,0,0},{{float(anchor.position.x),float(anchor.position.y),float(anchor.position.z)},
        {float(anchor.orientation.x),float(anchor.orientation.y),float(anchor.orientation.z),float(anchor.orientation.w)}},1};
    dvr_stereo_frame f{};
    if(dvr_build_frame(&p,eye,near_m,far_m,DVR_GL_NEG_ONE_TO_ONE,time,&f)!=DVR_OK)return false;
    /* Raw ALBW NDC -> plane-local metres. X_upright=-Y_raw,
       Y_upright=X_raw. Map homogeneous W to W; no source depth. */
    dvr_mat4 plane{};
    plane.m[4]=-s.hud_width_m*.5f;
    plane.m[1]=s.hud_width_m/(2*s.hud_aspect);
    plane.m[15]=1;
    float result[2][16]{};
    for(unsigned i=0;i<2;++i){
        auto m=mul(mul(f.eyes[i].projection,f.eyes[i].world_to_eye),plane);
        if(!finite(m.m,16))return false;
        std::memcpy(result[i],m.m,sizeof result[i]);
    }
    std::memcpy(out,result,sizeof result);
    return true;
}
}
extern "C" int dvr_gl_spatial_update(DvrGlSpatial *s,float x,float y,float dt){
    if(!s||!albw_dvr::valid(*s)||!std::isfinite(x)||!std::isfinite(y)||
       !std::isfinite(dt)||dt<0)return 0;
    /* Clamp elapsed input gap after focus loss; never integrate a huge jump. */
    dt=std::min(dt,.1f);
    s->world_distance_m=std::clamp(s->world_distance_m+axis(x)*.60f*dt,.35f,3.5f);
    s->world_pitch_rad=std::clamp(s->world_pitch_rad+axis(y)*.80f*dt,-pi/3,pi/3);
    return 1;
}
extern "C" int dvr_gl_native_camera_clip(const float v[12],const float p[16],float out[16]){
    if(!v||!p||!out||!finite(v,12)||!finite(p,16))return 0;
    dvr_mat4 view{},proj{};
    for(unsigned c=0;c<4;++c)for(unsigned r=0;r<3;++r)view.m[c*4+r]=v[r*4+c];
    view.m[15]=1;
    for(unsigned c=0;c<4;++c)for(unsigned r=0;r<4;++r)proj.m[c*4+r]=p[r*4+c];
    auto m=mul(proj,view);
    for(unsigned c=0;c<4;++c)m.m[c*4+2]=-2*m.m[c*4+2]-m.m[c*4+3];
    if(!finite(m.m,16))return 0;
    std::memcpy(out,m.m,sizeof m.m);
    return 1;
}
extern "C" void dvr_gl_upright_to_raw(const float in[16],float out[16]){
    if(!in||!out)return;
    float m[16];
    for(unsigned c=0;c<4;++c){
        m[c*4]=in[c*4+1];m[c*4+1]=-in[c*4];
        m[c*4+2]=in[c*4+2];m[c*4+3]=in[c*4+3];
    }
    std::memcpy(out,m,sizeof m);
}
