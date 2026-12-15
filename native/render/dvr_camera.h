/* Render-only native stereo camera placement, in row-major view coordinates.
 * The authored convergence point remains the origin at the default setting. */
#ifndef ALBW_DVR_CAMERA_H
#define ALBW_DVR_CAMERA_H
#include "dvr_adapt.h"
#include "dvr_projection.h"
#include "dvr_world_scale.h"
#include <stdint.h>
#include <string.h>

/* Unset keeps the offline sweep's diagnostic default. An explicit zero
 * disables even forced receipts, without changing optical placement. */
static inline int dvr_camera_trace_mode(const char *env){
    return !env ? -1 : strcmp(env,"0") != 0;
}
static inline int dvr_camera_trace_requested(int mode,int force){
    return mode==1 || (mode==-1 && force);
}

typedef struct {
    uint32_t controller, follow_id, active_id;
    float follow_elevation;
    int action, on_follow, blending;
} DvrDialogueCamera;

typedef struct {
    uint32_t controller, follow_id, active_id;
    long frame;
    int tracking;
} DvrDialogueState;

/* 005C88D4: player action table entry 0x91 is State_Talk.
 * The follow camera may already be restored while its native return blend
 * is still running. Carry the same mapping through that blend. */
static inline int dvr_dialogue_active(DvrDialogueState *state,
                                      const DvrDialogueCamera *cam,long frame){
    if(!cam || !cam->controller){
        state->tracking=0;
        return 0;
    }
    int same=state->tracking && state->controller==cam->controller &&
        state->follow_id==cam->follow_id && frame>=state->frame &&
        frame-state->frame<=1;
    int active=(cam->action==0x91 && (!cam->on_follow || cam->blending)) ||
        (same && (cam->on_follow ? cam->blending : state->active_id==cam->active_id));
    state->tracking=active;
    state->controller=cam->controller;
    state->follow_id=cam->follow_id;
    state->active_id=cam->active_id;
    state->frame=frame;
    return active;
}

/* A shallower dialogue shot retains its fraction of the chosen field
 * elevation; a steeper one retains its fraction of the remaining angle to
 * vertical. Thus 0 -> horizontal, native field -> chosen field, vertical
 * -> vertical. Do not clamp the user's ordinary camera setting. */
static inline float dvr_dialogue_pitch(const float base[12],float user,
                                       float field_elevation,int dialogue){
    const float vertical=1.5707963267948966f;
    if(user==0.f || !dialogue || !isfinite(field_elevation) ||
       field_elevation<=.01f || field_elevation>=vertical-.01f ||
       !dvr_finite_floats(base,12) || fabsf(base[1])>.01f)
        return user;
    float authored=atan2f(base[9],base[5]);
    if(!isfinite(authored) || authored<0.f || authored>vertical) return user;
    float fraction=authored<=field_elevation ? authored/field_elevation :
        (vertical-authored)/(vertical-field_elevation);
    return user*fraction;
}

static inline int dvr_camera_player_valid(const float *pos){
    return dvr_finite_floats(pos,3) &&
        !(pos[0]==1000.f && pos[1]==1000.f && pos[2]==1000.f);
}

/* base maps the original convergence point to the origin. Keep its X/Z
 * position (authored framing), lower/raise the pitch axis to Link's native
 * Y, and rotate about that axis. For a point q on the new axis in view
 * coordinates, translation q-R*q makes it invariant under R. No change
 * at pitch=0, even when the player's height differs from convergence. */
static inline int dvr_camera_stage(const float base[12],float pitch,float scale,
                                   const float *player,float stage[12]){
    if(!dvr_finite_floats(base,12) || !isfinite(pitch) ||
       !isfinite(scale) || scale<=0.f) return 0;
    float c=cosf(pitch),s=sinf(pitch);
    for(int j=0;j<4;++j){
        stage[j]=scale*base[j];
        stage[4+j]=scale*(c*base[4+j]-s*base[8+j]);
        stage[8+j]=scale*(s*base[4+j]+c*base[8+j]);
    }
    if(pitch!=0.f && dvr_camera_player_valid(player)){
        double inv[12];
        if(dvr_inv34(base,inv)){
            double dy=(double)player[1]-inv[7];
            double y=base[5]*dy,z=base[9]*dy;
            /* 2*sin(p/2)^2 avoids losing the small-angle term. */
            double sh=sin((double)pitch*.5),one_minus_c=2*sh*sh;
            double ty=scale*(one_minus_c*y+s*z),tz=scale*(one_minus_c*z-s*y);
            float a=(float)(stage[7]+ty),b=(float)(stage[11]+tz);
            if(isfinite(a)&&isfinite(b)){stage[7]=a;stage[11]=b;}
        }
    }
    return dvr_finite_floats(stage,12);
}
/* The physical stage rotation and player pivot precede headset tracking.
 * Preserve the original row/column order and native-unit conversion. */
static inline void dvr_camera_eye(const float stage[12],const float eye[16],
                                  float scale,float view[12]){
    for(int row=0;row<3;++row)for(int j=0;j<4;++j){
        float x=0;
        for(int k=0;k<3;++k)x+=eye[4*k+row]*stage[4*k+j];
        if(j==3)x+=eye[12+row];
        view[4*row+j]=x/scale;
    }
}
/* Desktop uses the game's authored projection and its own original eye
 * views, not a synthetic headset or replacement FOV. Neutral controls
 * preserve every input bit (including distinct original eye matrices).
 * The same player-height pitch pivot and physical scale mapping determine
 * relative camera placement. Both eyes commit together or neither does. */
static inline int dvr_desktop_camera_views(float left[12],float right[12],
        float convergence,float pitch,float distance,float multiplier,
        float pan_x,float pan_y,const float *player){
    float metres=dvr_world_metres_per_unit(convergence,multiplier);
    if(!metres||!dvr_camera_player_valid(player)||!isfinite(pitch)||
       !isfinite(distance)||distance<=0.f||!isfinite(pan_x)||!isfinite(pan_y)||
       !dvr_finite_floats(left,12)||!dvr_finite_floats(right,12))return 0;
    if(pitch==0.f&&distance==1.35f&&multiplier==1.f&&pan_x==0.f&&pan_y==0.f)return 1;
    float next[2][12];
    const float *eyes[2]={left,right};
    for(int e=0;e<2;++e){
        float base[12];memcpy(base,eyes[e],sizeof base);base[11]+=convergence;
        if(!dvr_camera_stage(base,pitch,1.f,player,next[e]))return 0;
        next[e][3]+=pan_x/metres;next[e][7]+=pan_y/metres;
        next[e][11]-=distance/metres;
        if(!dvr_finite_floats(next[e],12))return 0;
    }
    memcpy(left,next[0],sizeof next[0]);memcpy(right,next[1],sizeof next[1]);return 1;
}
#endif
