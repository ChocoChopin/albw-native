/* Independent numeric oracle: native rotated clip and physical HUD plane.
   No ROM, XR session or graphics API is needed for these checks. */
#include "spatial.h"
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
namespace {
void require(bool ok,const char *why){
    if(!ok){std::fprintf(stderr,"FAIL: %s\n",why);std::exit(1);}
}
using V=std::array<double,4>;
V transform(const float *m,V p){
    V q{};
    for(int r=0;r<4;++r)for(int c=0;c<4;++c)q[r]+=m[c*4+r]*p[c];
    return q;
}
bool near(double a,double b){return std::abs(a-b)<2e-5;}
double tangent_x(double ndc,const dvr_fov &f){
    return (std::tan(f.right)+std::tan(f.left))*.5+
           ndc*(std::tan(f.right)-std::tan(f.left))*.5;
}
double tangent_y(double ndc,const dvr_fov &f){
    return (std::tan(f.up)+std::tan(f.down))*.5+
           ndc*(std::tan(f.up)-std::tan(f.down))*.5;
}
}
int main(){
    DvrGlSpatial settings{};dvr_gl_spatial_defaults(&settings);
    require(albw_dvr::valid(settings),"defaults");
    dvr::SeatedOrigin origin;
    require(origin.update({{0,0,0},{0,0,0,1}},true),"seated origin");
    const dvr_eye eyes[2]={
        {{{-.032f,0,0},{0,0,0,1}},{-.85f,.69f,-.68f,.74f},1},
        {{{ .032f,0,0},{0,0,0,1}},{-.69f,.85f,-.71f,.72f},2}
    };
    float hud[2][16]{};
    require(albw_dvr::hud_matrices(settings,origin,eyes,.025f,20,1,hud),"HUD matrices");
    /* Recover stage-space intersection from each eye's asymmetric frustum
       independently. Every raw corner, center and interior sample must
       intersect exactly the SAME point at the same physical plane. */
    for(double x:{-1.,-.41,0.,.3,1.})for(double y:{-1.,-.3,0.,.66,1.}){
        double recovered_x[2]{};
        for(int i=0;i<2;++i){
            const auto p=transform(hud[i],{x,y,.73,1});
            const auto p2=transform(hud[i],{x,y,-.91,1});
            for(int k=0;k<4;++k)require(near(p[k],p2[k]),"source depth must not move HUD");
            require(p[3]>0,"HUD in front");
            double depth=-settings.hud_position[2];
            recovered_x[i]=eyes[i].eye_in_stage.position.x+
                depth*tangent_x(p[0]/p[3],eyes[i].fov);
            double ey=depth*tangent_y(p[1]/p[3],eyes[i].fov);
            require(near(recovered_x[i],settings.hud_position[0]-y*settings.hud_width_m*.5),"raw Y maps to upright -X");
            require(near(ey,settings.hud_position[1]+x*settings.hud_width_m/(2*settings.hud_aspect)),"raw X maps to upright +Y");
        }
        require(near(recovered_x[0],recovered_x[1]),"binocular plane fusion");
    }
    auto initial=settings;
    require(dvr_gl_spatial_update(&settings,.10f,-.15f,.1f),"deadzone update");
    require(!std::memcmp(&initial,&settings,sizeof settings),"deadzone stable");
    auto a=settings,b=settings;
    for(int i=0;i<60;++i)require(dvr_gl_spatial_update(&a,.8f,.8f,1.f/60),"60Hz");
    for(int i=0;i<90;++i)require(dvr_gl_spatial_update(&b,.8f,.8f,1.f/90),"90Hz");
    require(near(a.world_distance_m,b.world_distance_m)&&near(a.world_pitch_rad,b.world_pitch_rad),"frame-rate independence");
    dvr_placement world{{12,4,-6},{{.2f,-.4f,-1.2f},{0,0,0,1}},.02f};
    auto before=world;
    require(albw_dvr::apply_world(a,world),"world controls");
    require(near(world.stage_anchor.position.z,-a.world_distance_m)&&
            near(world.stage_anchor.orientation.x,std::sin(a.world_pitch_rad*.5))&&
            near(world.metres_per_world_unit,before.metres_per_world_unit)&&
            !std::memcmp(&world.world_anchor,&before.world_anchor,sizeof world.world_anchor),
            "pitch around anchor and translation without zoom");
    float hud_after[2][16]{};
    require(albw_dvr::hud_matrices(a,origin,eyes,.025f,20,1,hud_after),"HUD after camera motion");
    require(!std::memcmp(hud,hud_after,sizeof hud),"world camera cannot move HUD");
    for(int i=0;i<120;++i)require(dvr_gl_spatial_update(&a,1,1,.1f),"bounded control");
    require(near(a.world_distance_m,3.5)&&near(a.world_pitch_rad,std::acos(-1.)/3),"bounds");
    require(!dvr_gl_spatial_update(&a,0,0,-1),"negative elapsed rejected");
    const float v[12]={1,0,0,2, 0,1,0,3, 0,0,1,-5};
    const float pr[16]={0,2,0,0, -3,0,0,0, 0,0,1,.2f, 0,0,-1,0};
    float m[16]{};
    require(dvr_gl_native_camera_clip(v,pr,m),"native camera row layout");
    const auto raw=transform(m,{1,2,3,1});
    /* view=(3,5,-2,1), PICA clip=(10,-9,-1.8,2), GL=(10,-9,1.6,2) */
    require(near(raw[0],10)&&near(raw[1],-9)&&near(raw[2],1.6)&&near(raw[3],2),"native camera output");
    float upright[16]{},rotated[16]{};
    for(int i=0;i<4;++i)upright[i*5]=1;
    dvr_gl_upright_to_raw(upright,rotated);
    const auto r=transform(rotated,{.2,-.3,.4,1});
    require(near(r[0],-.3)&&near(r[1],-.2)&&near(r[2],.4),"upright->raw scanout inverse");
    std::puts("PASS: 50 asymmetric-eye HUD point checks, native rotation/depth, independent camera, 60/90 Hz controls");
}
