/* Host-owned binocular policy snapshot, upstream of native draw expansion.
 * This adapter intentionally does not retain guest pointers or authorize
 * an asset. The caller must verify resource/placement/geometry/epoch from
 * the live registration and supply the current active-room pose.
 *
 * Only the audited rigid, static upright shell route is supported here.
 * A failed check disables the whole wall plan before any opaque draw is
 * suppressed. Native view/projection and simulation stay untouched.
 */
#ifndef DVR_WALL_FRAME_H
#define DVR_WALL_FRAME_H
#include "dvr_wall_index_plan.h"
#include "../render/dvr_projection.h"

typedef struct {
    unsigned plane;
    DvrWallVec inward;
    float offset;
    const DvrWallTri *tri;
    size_t count;
} DvrWallLocalPlane;
typedef struct {
    uint64_t epoch,frame; /* monotonic host resource/save-restore epoch */
    DvrWallKey shell;     /* generation and exact authored instance */
    unsigned count;
    float alpha[DVR_WALL_MAX_PLANES],detail[DVR_WALL_MAX_PLANES];
    float depth[DVR_WALL_MAX_PLANES];
    int valid;
} DvrWallFrame;
typedef struct {
    uint64_t epoch;
    DvrWallFade planes[DVR_WALL_MAX_PLANES];
    DvrWallFrame current;
} DvrWallFrameState;

static inline int dvr_wall_shell_same(DvrWallKey a,DvrWallKey b){
    a.plane=b.plane=0;return dvr_wall_same_key(a,b);
}
static inline void dvr_wall_frame_reset(DvrWallFrameState *s){
    if(s)memset(s,0,sizeof(*s));
}
static inline DvrWallVec dvr_wall_transform(const float m[12],DvrWallVec p,int vector){
    return (DvrWallVec){
        (float)((double)m[0]*p.x+(double)m[1]*p.y+(double)m[2]*p.z+(vector?0:m[3])),
        (float)((double)m[4]*p.x+(double)m[5]*p.y+(double)m[6]*p.z+(vector?0:m[7])),
        (float)((double)m[8]*p.x+(double)m[9]*p.y+(double)m[10]*p.z+(vector?0:m[11]))
    };
}
/* Exact shell instance may yaw or translate, but must retain an upright
 * positive rigid transform. Unsupported scaling/shear/mirror is native. */
static inline int dvr_wall_world_valid(const float m[12]){
    if(!dvr_finite_floats(m,12))return 0;
    DvrWallVec c[3]={{m[0],m[4],m[8]},{m[1],m[5],m[9]},{m[2],m[6],m[10]}};
    for(unsigned i=0;i<3;i++)for(unsigned j=i;j<3;j++)
        if(fabs(dvr_wall_dot(c[i],c[j])-(i==j?1.:0.))>1e-4)return 0;
    return fabsf(c[1].x)<1e-4f&&fabsf(c[1].z)<1e-4f&&c[1].y>0&&
           dvr_wall_dot(dvr_wall_cross(c[0],c[1]),c[2])>.9999;
}
static inline int dvr_wall_optical_pose(const float view[2][12],DvrWallVec eyes[2],
        DvrWallVec *centre,DvrWallVec *forward){
    if(!view||!eyes||!centre||!forward)return 0;
    DvrWallVec dir[2];
    for(unsigned e=0;e<2;e++){
        double inverse[16];
        if(!dvr_inverse_affine_rows(view[e],inverse))return 0;
        eyes[e]=(DvrWallVec){(float)inverse[3],(float)inverse[7],(float)inverse[11]};
        /* Native camera looks along negative view Z. Inverting the
         * affine map preserves the exact eye origin even under scale. */
        dir[e]=(DvrWallVec){(float)-inverse[2],(float)-inverse[6],(float)-inverse[10]};
        double norm=sqrt(dvr_wall_dot(dir[e],dir[e]));
        if(!dvr_wall_vec_valid(eyes[e])||!isfinite(norm)||norm<1e-8)return 0;
        dir[e]=(DvrWallVec){(float)(dir[e].x/norm),(float)(dir[e].y/norm),(float)(dir[e].z/norm)};
    }
    *centre=(DvrWallVec){.5f*eyes[0].x+.5f*eyes[1].x,.5f*eyes[0].y+.5f*eyes[1].y,.5f*eyes[0].z+.5f*eyes[1].z};
    *forward=(DvrWallVec){dir[0].x+dir[1].x,dir[0].y+dir[1].y,dir[0].z+dir[1].z};
    double norm=sqrt(dvr_wall_dot(*forward,*forward));
    if(!dvr_wall_vec_valid(*centre)||!isfinite(norm)||norm<1e-6)return 0;
    *forward=(DvrWallVec){(float)(forward->x/norm),(float)(forward->y/norm),(float)(forward->z/norm)};
    return 1;
}

/* Commit exactly once for the native stereo submission; output contains
 * values only. Later replay holds a copy, not a pointer to mutable state.
 * Producer provides actual world-space interior samples and exact live
 * shell identity. A skipped, stale or mismatched epoch never resurrects
 * the last room's opacity. */
static inline int dvr_wall_frame_prepare(DvrWallFrameState *s,DvrWallFrame *out,
        uint64_t epoch,uint64_t frame,DvrWallKey shell,int live_verified,
        const float world[12],const float view[2][12],
        const DvrWallLocalPlane *planes,unsigned n,
        const DvrWallSample *samples,size_t ns,float dt,DvrWallTuning tune){
    if(!s||!out)return 0;
    *out=(DvrWallFrame){0};
    /* An old queued producer or replay must not roll the current host
     * epoch back. Save restore supplies a new host epoch even if the
     * native frame counter moves backward. */
    if(s->current.valid&&(epoch<s->epoch||
       (epoch==s->epoch&&frame<s->current.frame)))return 0;
    if(!epoch||!shell.generation||!shell.resource||!live_verified||!planes||
       !n||n>=DVR_WALL_MAX_PLANES||!samples||!ns||ns>DVR_WALL_MAX_SAMPLES||
       !isfinite(dt)||dt<=0||!dvr_wall_tuning_valid(tune)||!dvr_wall_world_valid(world))
        goto reject;
    if(s->current.valid&&s->epoch==epoch&&s->current.frame==frame){
        /* A second eye or replay must NOT prepare the frame again. A
         * conflicting room/identity is not a usable continuation. */
        if(!dvr_wall_shell_same(s->current.shell,shell)||s->current.count!=n+1)
            goto reject;
        *out=s->current;return 1;
    }
    DvrWallVec eyes[2],centre,forward;
    if(!dvr_wall_optical_pose(view,eyes,&centre,&forward))goto reject;
    if(s->epoch!=epoch||!s->current.valid||
       !dvr_wall_shell_same(s->current.shell,shell)||s->current.count!=n+1||
       frame<s->current.frame||frame-s->current.frame!=1)
        dvr_wall_frame_reset(s);
    DvrWallFrame result={.epoch=epoch,.frame=frame,.shell=shell,.count=n+1};
    unsigned seen=0,total=0;
    for(unsigned i=0;i<n;i++){
        const DvrWallLocalPlane *l=planes+i;
        if(l->plane>=n||(seen&(UINT32_C(1)<<l->plane))||!l->tri||!l->count||
           l->count>DVR_WALL_MAX_TRIANGLES-total||!isfinite(l->offset)||
           !dvr_wall_vec_valid(l->inward)||fabs(dvr_wall_dot(l->inward,l->inward)-1.)>.001)
            goto reject;
        seen|=UINT32_C(1)<<l->plane;total+=(unsigned)l->count;
        DvrWallTri tri[DVR_WALL_MAX_TRIANGLES];
        DvrWallVec inward=dvr_wall_transform(world,l->inward,1);
        DvrWallVec on={l->inward.x*l->offset,l->inward.y*l->offset,l->inward.z*l->offset};
        on=dvr_wall_transform(world,on,0);
        double depth=0;
        for(size_t j=0;j<l->count;j++)for(unsigned k=0;k<3;k++){
            tri[j].v[k]=dvr_wall_transform(world,l->tri[j].v[k],0);
            depth+=dvr_wall_dot(dvr_wall_sub(tri[j].v[k],centre),forward);
        }
        DvrWallKey key=shell;key.plane=(uint16_t)l->plane;
        DvrWallPlane p={key,inward,(float)dvr_wall_dot(inward,on),tri,l->count,1};
        DvrWallOcclusion o=dvr_wall_occlusion(&p,eyes,samples,ns);
        if(!dvr_wall_update(&s->planes[l->plane],key,frame,dt,o,tune))goto reject;
        result.alpha[l->plane]=dvr_wall_multiplier(&s->planes[l->plane],key,DVR_WALL_SHELL,tune);
        result.detail[l->plane]=dvr_wall_multiplier(&s->planes[l->plane],key,DVR_WALL_ATTACHED_DETAIL,tune);
        result.depth[l->plane]=(float)(depth/(3.*l->count));
        if(!isfinite(result.depth[l->plane]))goto reject;
    }
    /* Unmapped authored details and unclassified source triangles retain
     * native opacity. This slot never enters the translucent list. */
    result.alpha[n]=result.detail[n]=1.f;result.depth[n]=0;
    result.valid=1;s->epoch=epoch;s->current=result;*out=result;return 1;
reject:
    dvr_wall_frame_reset(s);return 0;
}

/* Actual selected native index span. An attached detail may use the
 * owning shell key only when its separate mesh identity and component
 * map were validated by the caller; never a material-name guess. */
static inline enum DvrWallPlanResult dvr_wall_frame_draw(DvrWallIndexPlan *out,
        const DvrWallFrame *snap,uint64_t epoch,uint64_t frame,DvrWallKey owner,
        enum DvrWallRole role,int mesh_verified,
        const DvrWallSourceRange *ranges,unsigned nr,uint64_t offset,
        const uint8_t *indices,size_t bytes,unsigned count,unsigned width,
        int triangle_list,int origin_verified,unsigned total_triangles,const uint8_t *map){
    if(!out)return DVR_WALL_PLAN_REJECTED;
    out->count=out->opaque_count=0;
    if(!snap||!snap->valid||snap->epoch!=epoch||snap->frame!=frame||
       !dvr_wall_shell_same(snap->shell,owner)||!mesh_verified||
       snap->count<2||snap->count>DVR_WALL_MAX_PLANES||
       (role!=DVR_WALL_SHELL&&role!=DVR_WALL_ATTACHED_DETAIL))return DVR_WALL_PLAN_REJECTED;
    return dvr_wall_source_plan(out,ranges,nr,offset,indices,bytes,count,width,
        triangle_list,origin_verified,1,total_triangles,map,snap->count,
        role==DVR_WALL_SHELL?snap->alpha:snap->detail,snap->depth);
}
#endif
