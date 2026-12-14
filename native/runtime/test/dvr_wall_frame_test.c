#include "../dvr_wall_frame.h"
#include <assert.h>
#include <stdio.h>

static const DvrWallTri front[]={
    {{{-3,0,0},{-1,0,0},{-1,4,0}}},{{{-3,0,0},{-1,4,0},{-3,4,0}}},
    {{{1,0,0},{3,0,0},{3,4,0}}},{{{1,0,0},{3,4,0},{1,4,0}}}
};
static const DvrWallTri rear[]={
    {{{-3,0,-8},{3,4,-8},{3,0,-8}}},{{{-3,0,-8},{-3,4,-8},{3,4,-8}}}
};
static const DvrWallLocalPlane local[]={
    {0,{0,0,-1},0,front,4},{1,{0,0,1},-8,rear,2}
};
static const float identity[12]={1,0,0,0,0,1,0,0,0,0,1,0};
static void near(float a,float b){assert(fabsf(a-b)<.0001f);}

static void views(const float world[12],const DvrWallVec eye[2],float result[2][12]){
    for(unsigned e=0;e<2;e++){
        /* Inverse world rigid transform, followed by optical translation.
         * Scale the complete native view by 1.7 to prove affine inversion. */
        for(unsigned row=0;row<3;row++){
            for(unsigned col=0;col<3;col++)result[e][4*row+col]=1.7f*world[4*col+row];
            float t=-world[row]*world[3]-world[4+row]*world[7]-world[8+row]*world[11];
            float coord=row==0?eye[e].x:row==1?eye[e].y:eye[e].z;
            result[e][4*row+3]=1.7f*(t-coord);
        }
    }
}
static void test_frame(const float world[12]){
    DvrWallFrameState state={0};DvrWallFrame snapshot,copy;
    DvrWallKey key={7,0xabc,1,5,18,18,0};
    DvrWallTuning t=dvr_wall_default_tuning();
    DvrWallVec eye[]={{-.5f,2,4},{-2,2,4}};
    DvrWallSample samples[]={{dvr_wall_transform(world,(DvrWallVec){0,1,-4},0),1}};
    float view[2][12];views(world,eye,view);
    DvrWallVec actual[2],centre,forward;
    assert(dvr_wall_optical_pose(view,actual,&centre,&forward));
    for(unsigned e=0;e<2;e++){
        DvrWallVec expected=dvr_wall_transform(world,eye[e],0);
        near(actual[e].x,expected.x);near(actual[e].y,expected.y);near(actual[e].z,expected.z);
    }
    for(unsigned f=1;f<=12;f++){
        assert(dvr_wall_frame_prepare(&state,&snapshot,9,f,key,1,world,view,local,2,samples,1,1.f/60,t));
        assert(snapshot.valid&&snapshot.count==3&&snapshot.epoch==9&&snapshot.frame==f);
        near(snapshot.alpha[1],1);near(snapshot.alpha[2],1);
        assert(snapshot.depth[1]>snapshot.depth[0]);
    }
    near(snapshot.alpha[0],t.shell_min);near(snapshot.detail[0],t.detail_min);
    copy=snapshot;
    /* Geometry remains original. The selected native cull span contains
     * two triangles from the near wall and one from the rear wall. */
    const uint8_t raw[]={0,1,2,2,3,0,4,5,6};
    const uint8_t map[]={0,1,0};
    DvrWallSourceRange range={100,9,1,0,raw,sizeof raw};
    DvrWallIndexPlan plan;
    assert(dvr_wall_frame_draw(&plan,&copy,9,12,key,DVR_WALL_SHELL,1,&range,1,100,
                                raw,sizeof raw,9,1,1,1,3,map)==DVR_WALL_PLAN_SPLIT);
    assert(plan.count==3&&plan.opaque_count==1&&plan.spans[0].first==3);
    near(plan.spans[1].opacity,t.shell_min);
    assert(dvr_wall_frame_draw(&plan,&copy,9,12,key,DVR_WALL_ATTACHED_DETAIL,1,&range,1,100,
                                raw,sizeof raw,9,1,1,1,3,map)==DVR_WALL_PLAN_SPLIT);
    near(plan.spans[1].opacity,t.detail_min);
    assert(dvr_wall_frame_draw(&plan,&copy,9,12,key,DVR_WALL_ATTACHED_DETAIL,0,&range,1,100,
                                raw,sizeof raw,9,1,1,1,3,map)==DVR_WALL_PLAN_REJECTED);
    assert(dvr_wall_frame_draw(&plan,&copy,10,12,key,DVR_WALL_SHELL,1,&range,1,100,
                                raw,sizeof raw,9,1,1,1,3,map)==DVR_WALL_PLAN_REJECTED);
    assert(dvr_wall_frame_draw(&plan,&copy,9,13,key,DVR_WALL_SHELL,1,&range,1,100,
                                raw,sizeof raw,9,1,1,1,3,map)==DVR_WALL_PLAN_REJECTED);
    DvrWallKey wrong=key;wrong.generation++;
    assert(dvr_wall_frame_draw(&plan,&copy,9,12,wrong,DVR_WALL_SHELL,1,&range,1,100,
                                raw,sizeof raw,9,1,1,1,3,map)==DVR_WALL_PLAN_REJECTED);
    /* A repeated stereo call reads the original decision. No second-eye
     * temporal advance or re-evaluation using a changed pose. */
    eye[0].y=20;eye[1].y=20;views(world,eye,view);
    assert(dvr_wall_frame_prepare(&state,&snapshot,9,12,key,1,world,view,local,2,samples,1,1.f/60,t));
    near(snapshot.alpha[0],copy.alpha[0]);
    assert(dvr_wall_frame_prepare(&state,&snapshot,9,13,key,1,world,view,local,2,samples,1,1.f/60,t));
    assert(snapshot.alpha[0]>copy.alpha[0]);near(copy.alpha[0],t.shell_min);
    /* New resource/room epoch cannot inherit old transparency. */
    assert(dvr_wall_frame_prepare(&state,&snapshot,10,14,wrong,1,world,view,local,2,samples,1,1.f/60,t));
    near(snapshot.alpha[0],1);
    assert(!dvr_wall_frame_prepare(&state,&snapshot,9,13,key,1,world,view,local,2,samples,1,1.f/60,t));
    assert(!snapshot.valid&&state.current.valid&&state.current.epoch==10&&state.current.frame==14);
    assert(!dvr_wall_frame_prepare(&state,&snapshot,10,13,wrong,1,world,view,local,2,samples,1,1.f/60,t));
    assert(state.current.valid&&state.current.frame==14);
    DvrWallLocalPlane invalid[2]={local[0],local[1]};invalid[1].plane=0;
    assert(!dvr_wall_frame_prepare(&state,&snapshot,10,15,wrong,1,world,view,invalid,2,samples,1,1.f/60,t));
    assert(!snapshot.valid&&!state.current.valid);
    assert(!dvr_wall_frame_prepare(&state,&snapshot,10,16,wrong,0,world,view,local,2,samples,1,1.f/60,t));
    assert(!snapshot.valid);
}
int main(void){
    test_frame(identity);
    float yaw=.65f,c=cosf(yaw),s=sinf(yaw);
    const float world[]={c,0,s,14,0,1,0,2,-s,0,c,-19};
    test_frame(world);
    float bad[12];memcpy(bad,identity,sizeof bad);bad[0]=-1;
    assert(!dvr_wall_world_valid(bad));bad[0]=2;assert(!dvr_wall_world_valid(bad));
    memcpy(bad,identity,sizeof bad);bad[1]=.2f;assert(!dvr_wall_world_valid(bad));
    DvrWallVec eyes[2],centre,forward;
    float view[2][12]={{0},{0}};
    assert(!dvr_wall_optical_pose(view,eyes,&centre,&forward));
    puts("wall frame: exact affine eyes, rigid instance, binocular immutable snapshot, draw provenance, epoch and fallback passed");
    return 0;
}
