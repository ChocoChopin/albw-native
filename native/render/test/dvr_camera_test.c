#include "../dvr_camera.h"
#include "../dvr_world_scale.h"
#include "../../runtime/dvr_camera_context.h"
#include <stdio.h>
#include <stdlib.h>

static unsigned checks,seed=0x8a417b32u;
static void check(int ok,const char *why){
    ++checks;
    if(!ok){fprintf(stderr,"FAIL %s (check %u)\n",why,checks);exit(1);}
}
static float random01(void){seed=1664525u*seed+1013904223u;return (seed>>8)/16777216.f;}
static float rad(float deg){return deg*.0174532925199433f;}
static void base_make(float b[12],float yaw,float pitch,const float anchor[3]){
    float a=cosf(yaw),s=sinf(yaw),c=cosf(pitch),t=sinf(pitch);
    const float m[9]={a,0,s,s*t,c,-a*t,-s*c,t,a*c};
    for(int i=0;i<3;++i){
        for(int j=0;j<3;++j)b[4*i+j]=m[3*i+j];
        b[4*i+3]=-(m[3*i]*anchor[0]+m[3*i+1]*anchor[1]+m[3*i+2]*anchor[2]);
    }
}
static void legacy(const float base[12],float p,float scale,float out[12]){
    float c=cosf(p),s=sinf(p);
    for(int j=0;j<4;++j){
        out[j]=scale*base[j];
        out[4+j]=scale*(c*base[4+j]-s*base[8+j]);
        out[8+j]=scale*(s*base[4+j]+c*base[8+j]);
    }
}
static void legacy_eye(const float old[12],const float eye[16],float scale,float view[12]){
    float stage[3][4];memcpy(stage,old,sizeof stage);
    for(int row=0;row<3;++row)for(int j=0;j<4;++j){
        float x=0;
        for(int k=0;k<3;++k)x+=eye[4*k+row]*stage[k][j];
        if(j==3)x+=eye[12+row];
        view[4*row+j]=x/scale;
    }
}
static void point(const float m[12],const float x[3],double y[3]){
    for(int i=0;i<3;++i)y[i]=(double)m[4*i]*x[0]+(double)m[4*i+1]*x[1]+
        (double)m[4*i+2]*x[2]+m[4*i+3];
}
static int near34(const float a[12],const float b[12]){
    for(int j=0;j<12;++j)if(fabsf(a[j]-b[j])>2e-6f*fmaxf(1.f,fabsf(b[j])))return 0;
    return 1;
}
static void test_pivot(void){
    for(int trial=0;trial<2000;++trial){
        float anchor[3]={random01()*300-150,random01()*80-40,random01()*300-150};
        float player[3]={anchor[0]+4,anchor[1]+random01()*10-5,anchor[2]-7};
        float yaw=rad(random01()*360-180),pitch=rad(random01()*80+5);
        float p=trial%2?-pitch+rad(.1f):rad(random01()*120-60);
        float scale=.025f+random01()*.15f,base[12],old[12],stage[12];
        base_make(base,yaw,pitch,anchor);
        legacy(base,0,scale,old);
        check(dvr_camera_stage(base,0,scale,player,stage),"default valid");
        check(!memcmp(old,stage,sizeof old),"default bit identity");
        float old_placed[12],new_placed[12];
        memcpy(old_placed,old,sizeof old);memcpy(new_placed,stage,sizeof stage);
        old_placed[3]+=.07f;old_placed[7]-=.15f;old_placed[11]-=1.9f;
        new_placed[3]+=.07f;new_placed[7]-=.15f;new_placed[11]-=1.9f;
        for(int eye=0;eye<2;++eye){
            float a=cosf(.23f),s=sinf(.23f);
            const float h[16]={a,0,-s,0, 0,1,0,0, s,0,a,0,
                eye?-.031f:.033f,.02f,-.11f,1};
            float old_eye[12],new_eye[12];
            legacy_eye(old_placed,h,scale,old_eye);
            dvr_camera_eye(new_placed,h,scale,new_eye);
            check(!memcmp(old_eye,new_eye,sizeof old_eye),"default tracked stereo matrix bit identity");
        }
        check(dvr_camera_stage(base,p,scale,player,stage),"adapted valid");
        double inv[12];
        check(dvr_inv34(base,inv),"base inverse");
        float pivot[3]={(float)inv[3],player[1],(float)inv[11]};
        double before[3],after[3];
        point(old,pivot,before);point(stage,pivot,after);
        for(int i=0;i<3;++i)check(fabs(before[i]-after[i])<.00002,"pivot invariant");
        /* Independently evaluate rigid rotation about the pivot, then
         * physical stage pan/distance and an arbitrary tracked eye. */
        float sample[3]={player[0]+3,player[1]+2,player[2]-4};
        double raw[3],rot[3];point(old,sample,raw);point(stage,sample,rot);
        double c=cos(p),s=sin(p);
        check(fabs(rot[0]-raw[0])<.00002,"rotation x");
        check(fabs(rot[1]-(before[1]+c*(raw[1]-before[1])-s*(raw[2]-before[2])))<.00003,"rotation y");
        check(fabs(rot[2]-(before[2]+s*(raw[1]-before[1])+c*(raw[2]-before[2])))<.00003,"rotation z");
        /* Fixed eye origins and projection scale stay outside the rotation. */
        memcpy(new_placed,stage,sizeof stage);
        new_placed[3]+=.07f;new_placed[7]-=.15f;new_placed[11]-=1.9f;
        for(int eye=0;eye<2;++eye){
            float a=cosf(.23f),s=sinf(.23f);
            const float h[16]={a,0,-s,0, 0,1,0,0, s,0,a,0,
                eye?-.031f:.033f,.02f,-.11f,1};
            float old_eye[12],new_eye[12];
            double p0[3],p1[3];
            dvr_camera_eye(old_placed,h,scale,old_eye);
            dvr_camera_eye(new_placed,h,scale,new_eye);
            point(old_eye,pivot,p0);point(new_eye,pivot,p1);
            check(fabs(p0[0]-p1[0])<.0008&&fabs(p0[1]-p1[1])<.0008&&
                  fabs(p0[2]-p1[2])<.0008,"both actual eye pivots invariant");
        }
        legacy(base,p,scale,old);
        float parked[3]={1000,1000,1000},bad[3]={0,NAN,0};
        /* At nonzero pitch x86 math optimizations may round trig/affine
         * intermediates differently across inlined and out-of-line calls.
         * The exact default identity above remains a bit comparison. */
        check(dvr_camera_stage(base,p,scale,NULL,stage)&&near34(old,stage),"absent player fallback");
        check(!dvr_camera_player_valid(parked)&&dvr_camera_stage(base,p,scale,parked,stage)&&near34(old,stage),"parked player fallback");
        check(!dvr_camera_player_valid(bad)&&dvr_camera_stage(base,p,scale,bad,stage)&&near34(old,stage),"invalid player fallback");
    }
    float b[12]={0},s[12];
    check(!dvr_camera_stage(b,NAN,1,NULL,s),"nonfinite pitch refused");
    check(!dvr_camera_stage(b,0,0,NULL,s),"zero scale refused");
    b[0]=NAN;
    check(!dvr_camera_stage(b,0,1,NULL,s),"nonfinite matrix refused");
}
static void test_dialogue(void){
    float anchor[3]={4,2,-12},b[12],stage[12];
    for(int field_deg=20;field_deg<=70;field_deg+=5){
        float field=rad(field_deg);
        for(int user_deg=-60;user_deg<=60;++user_deg){
            float user=rad(user_deg);
            for(int authored_deg=0;authored_deg<=90;++authored_deg){
                float authored=rad(authored_deg);
                base_make(b,.7f,authored,anchor);
                float applied=dvr_dialogue_pitch(b,user,field,1);
                float expected=authored_deg<=field_deg?
                    user*authored_deg/field_deg:user*(90-authored_deg)/(90-field_deg);
                check(fabsf(applied-expected)<.000003f,"relative authored elevation");
                check(dvr_dialogue_pitch(b,0,field,1)==0,"dialogue default identity");
                check(dvr_dialogue_pitch(b,user,field,0)==user,"ordinary authored camera unmodified");
                check(dvr_camera_stage(b,applied,1,NULL,stage),"dialogue stage finite");
                float got=atan2f(stage[9],stage[5]);
                check(fabsf(got-(authored+expected))<.000004f,"actual stage elevation");
                if(authored_deg<=field_deg&&field+user>=0)
                    check(got>=-.000004f&&got<=field+user+.000004f,"shallower stays between horizontal and selected");
                if(authored_deg>=field_deg&&field+user<=rad(90))
                    check(got>=field+user-.000004f&&got<=rad(90)+.000004f,"steeper stays between selected and vertical");
            }
        }
    }
    base_make(b,0,rad(30),anchor);
    check(dvr_dialogue_pitch(b,.5f,0,1)==.5f,"invalid normal reference fallback");
    b[1]=.1f;
    check(dvr_dialogue_pitch(b,.5f,rad(50),1)==.5f,"authored roll preserved");
}
static uint8_t guest[0x2000];
enum { ORIGIN=0x10000, PD=0x10, ACTION=0x80, MGR=0x100, CTRL=0x180,
       STACK=0x500, HEAD=4, CAP=5, SLOT=0x2d0, FOLLOW=STACK+0x14+HEAD*SLOT,
       ACTIVE=STACK+0x14, VTABLE=0x12345 };
static const uint8_t *read_guest(uint32_t p,size_t n){
    if(p<ORIGIN || (uint64_t)p-ORIGIN+n>sizeof guest)return NULL;
    return guest+p-ORIGIN;
}
static void word(size_t offset,uint32_t val){memcpy(guest+offset,&val,4);}
static void half(size_t offset,uint16_t val){memcpy(guest+offset,&val,2);}
static int context(DvrDialogueCamera *c){
    return dvr_camera_context(read_guest,ORIGIN+PD,ORIGIN+MGR,VTABLE,c);
}
static void test_context(void){
    word(PD+0x14,ORIGIN+ACTION);half(ACTION+0x42,0x91);
    word(MGR+0x18,ORIGIN+CTRL);word(CTRL+0x1c8,ORIGIN+STACK);
    word(CTRL+0x10c,12);
    word(STACK+0xe24,ORIGIN+STACK+0x14);word(STACK+0xe28,CAP);
    word(STACK+0xe2c,HEAD);word(STACK+0xe30,2);word(STACK+0xe34,ORIGIN+ACTIVE);
    word(FOLLOW,VTABLE);word(FOLLOW+4,4);word(FOLLOW+8,0x20000000);
    word(ACTIVE,0x23456);word(ACTIVE+4,5);
    DvrDialogueCamera c;DvrDialogueState state={0};
    check(context(&c),"wrapped live stack");
    check(c.action==0x91&&c.follow_id==4&&c.active_id==5&&c.blending&&!c.on_follow,"native camera/action fields");
    check(fabsf(c.follow_elevation-rad(45))<.000001f,"native fixed angle");
    check(dvr_dialogue_active(&state,&c,10),"talk begins");
    half(ACTION+0x42,0);
    check(context(&c)&&dvr_dialogue_active(&state,&c,11),"same authored shot finishing");
    word(STACK+0xe30,1);word(STACK+0xe34,ORIGIN+FOLLOW);
    check(context(&c)&&dvr_dialogue_active(&state,&c,12),"native return blend");
    word(CTRL+0x10c,0xffffffffu);
    check(context(&c)&&!dvr_dialogue_active(&state,&c,13),"ordinary follow restored");
    word(CTRL+0x10c,12);
    check(context(&c)&&!dvr_dialogue_active(&state,&c,14),"unrelated follow blend not adapted");
    word(STACK+0xe30,2);word(STACK+0xe34,ORIGIN+ACTIVE);
    half(ACTION+0x42,0x91);
    check(context(&c)&&dvr_dialogue_active(&state,&c,15),"second dialogue");
    half(ACTION+0x42,0);word(ACTIVE+4,6);
    check(context(&c)&&!dvr_dialogue_active(&state,&c,16),"new authored shot not mistaken for old dialogue");
    half(ACTION+0x42,0x91);
    check(context(&c)&&dvr_dialogue_active(&state,&c,17),"third dialogue");
    half(ACTION+0x42,0);
    check(context(&c)&&!dvr_dialogue_active(&state,&c,20),"frame gap resets latch");
    half(ACTION+0x42,0x91);
    check(context(&c)&&dvr_dialogue_active(&state,&c,21),"fourth dialogue");
    check(!dvr_dialogue_active(&state,NULL,22),"invalid context resets latch");
    word(STACK+0xe34,ORIGIN+ACTIVE+4);
    check(!context(&c),"stale active pointer refused");
    word(STACK+0xe34,ORIGIN+ACTIVE);guest[FOLLOW+0x20]=1;
    check(!context(&c),"wall camera refused");
    guest[FOLLOW+0x20]=0;word(FOLLOW,0);
    check(!context(&c),"wrong base vtable refused");
    word(FOLLOW,VTABLE);word(FOLLOW+8,0x40000000);
    check(!context(&c),"vertical reference refused");
    word(FOLLOW+8,0x20000000);half(ACTION+0x42,0xffff);
    check(!context(&c),"invalid action refused");
    half(ACTION+0x42,0x91);word(CTRL+0x1c8,0xffffffffu);
    check(!context(&c),"invalid native stack pointer refused");
}
static void test_world_scale(void){
    check(dvr_world_scale_wheel(1.f,8.f)==2.f,"eight wheel ticks double size");
    check(dvr_world_scale_wheel(1.f,-8.f)==.5f,"eight reverse ticks halve size");
    check(dvr_world_scale_wheel(1.f,1000.f)==4.f,"upper scale bound");
    check(dvr_world_scale_wheel(1.f,-1000.f)==.25f,"lower scale bound");
    check(dvr_world_scale_wheel(1.f,NAN)==1.f,"invalid wheel ignored");
    check(dvr_world_scale_wheel(NAN,0.f)==1.f,"invalid state recovered");
    check(fabsf(dvr_world_scale_wheel(dvr_world_scale_wheel(1.f,.5f),-.5f)-1.f)<1e-6f,"fractional detents reversible");
    check(dvr_world_metres_per_unit(0.f,1.f)==0.f,"invalid convergence rejected");
    check(dvr_world_metres_per_unit(12.f,NAN)==0.f,"invalid factor rejected");
    const float base[12]={1,0,0,0,0,1,0,0,0,0,1,0};
    const float p0[3]={0,0,0},p1[3]={2,0,0};
    const float factors[]={.25f,.5f,1.f,2.f,4.f};
    for(unsigned i=0;i<sizeof factors/sizeof factors[0];++i){
        float factor=factors[i],conv=15.f,scale=dvr_world_metres_per_unit(conv,factor);
        float stage[12],eye_view[2][12];
        if(factor==1.f)check(scale==1.35f/conv,"accepted default physical scale");
        check(dvr_camera_stage(base,0.f,scale,p0,stage),"physical stage valid");
        stage[3]+=.07f;stage[7]-=.15f;stage[11]-=1.35f;
        for(int eye=0;eye<2;++eye){
            const float pose[16]={1,0,0,0,0,1,0,0,0,0,1,0,eye?-.032f:.032f,0,0,1};
            dvr_camera_eye(stage,pose,scale,eye_view[eye]);
            double a[3],b[3];point(eye_view[eye],p0,a);point(eye_view[eye],p1,b);
            check(fabs((b[0]-a[0])*scale-2.*(1.35/conv)*factor)<1e-6,"physical geometry scales");
            check(fabs(a[2]*scale+1.35)<1e-6,"physical distance unchanged");
            check(fabs(a[1]*scale+.15)<1e-6,"physical pan unchanged");
        }
        check(fabs((eye_view[0][3]-eye_view[1][3])*scale-.064)<1e-6,"physical eye separation unchanged");
    }
}
static void test_desktop_camera(void){
    const float player[3]={4,2,1};
    float base[12],left[12],right[12],l0[12],r0[12];
    base_make(base,.13f,.62f,player);base[11]-=15.f;
    memcpy(left,base,sizeof base);memcpy(right,base,sizeof base);
    left[3]+=.17f;right[3]-=.17f;
    memcpy(l0,left,sizeof l0);memcpy(r0,right,sizeof r0);
    check(dvr_desktop_camera_views(left,right,15.f,0,1.35f,1.f,0,0,player),"desktop default admitted");
    check(!memcmp(left,l0,sizeof left)&&!memcmp(right,r0,sizeof right),"desktop authored default byte exact");
    check(dvr_desktop_camera_views(left,right,15.f,.2f,1.35f,1.f,0,0,player),"desktop tilt admitted");
    double before[3],after[3];point(l0,player,before);point(left,player,after);
    for(int j=0;j<3;++j)check(fabs(before[j]-after[j])<1e-5,"desktop exact player-height pivot");
    check(memcmp(left,l0,sizeof left)!=0,"desktop tilt changes view");
    memcpy(left,l0,sizeof left);memcpy(right,r0,sizeof right);
    check(dvr_desktop_camera_views(left,right,15.f,0,1.35f,2.f,.09f,-.18f,player),"desktop scale and pan admitted");
    float metres=dvr_world_metres_per_unit(15.f,2.f);
    check(fabsf(left[3]-l0[3]-.09f/metres)<1e-5f,"desktop physical pan x");
    check(fabsf(left[7]-l0[7]+.18f/metres)<1e-5f,"desktop physical pan y");
    check(fabsf(left[11]-l0[11]-7.5f)<1e-5f,"desktop scale changes convergence-relative distance");
    memcpy(left,l0,sizeof left);memcpy(right,r0,sizeof right);
    check(!dvr_desktop_camera_views(left,right,15.f,NAN,1.35f,1.f,0,0,player),"invalid desktop pose refused");
    check(!memcmp(left,l0,sizeof left)&&!memcmp(right,r0,sizeof right),"invalid desktop pose atomic");
}
int main(void){
    check(!dvr_camera_trace_requested(dvr_camera_trace_mode(NULL),0),"unset physical trace off");
    check(dvr_camera_trace_requested(dvr_camera_trace_mode(NULL),1),"unset forced visual receipts preserved");
    check(!dvr_camera_trace_requested(dvr_camera_trace_mode("0"),0),"explicit zero physical trace off");
    check(!dvr_camera_trace_requested(dvr_camera_trace_mode("0"),1),"explicit zero forced trace off");
    check(dvr_camera_trace_requested(dvr_camera_trace_mode("1"),0),"explicit one physical trace on");
    check(dvr_camera_trace_requested(dvr_camera_trace_mode("1"),1),"explicit one forced trace on");
    check(dvr_camera_trace_requested(dvr_camera_trace_mode(""),0),"legacy nonzero string setting preserved");
    check(dvr_camera_trace_requested(dvr_camera_trace_mode("00"),1),"only exact zero opts out");
    test_pivot();test_dialogue();test_context();test_world_scale();test_desktop_camera();
    printf("DVR camera: %u checks passed (default identity, player-height pivot, stereo, dialogue and native stack)\n",checks);
    return 0;
}
