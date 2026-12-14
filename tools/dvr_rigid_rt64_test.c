#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "../native/render/dvr_rigid_rt64.h"

static void endpoint(DvrRigidEndpoint *e,float vs[384],unsigned frame){
    memset(e,0,sizeof *e);memset(vs,0,384*sizeof *vs);
    e->tag=(DvrTemporalTag){.owner=12,.mesh=17,.material=31,.kind=1,
        .frame=frame,.xyz={(float)(frame-100),2.f,-3.f}};
    e->lifetime=55;e->pass=71;e->submesh=19;e->submission=frame;
    e->cfg_gen=7;e->inval_gen=13;e->area=25;e->eye=0;e->proof=DVR_RIGID_REQUIRED;
    e->sealed=e->eligible=1;e->prog_id=RPROG_H3D_DEFAULT;
    e->variant=H3D_VARIANT(H3D_SKIN_RS,H3D_LIGHT_NL,0);
    e->vsf=vs;e->vsf_count=384;
    vs[24]=.25f;vs[25]=-.5f;vs[26]=1.f;vs[28]=2.f;
    float *m=vs+100;
    /* Rigid local basis with nonuniform, unchanged scale. Native 3x4 row
       dots: old 0 degrees, new +90 around Z, with translation. */
    if(frame==100){m[0]=2.f;m[5]=3.f;}
    else{m[1]=-3.f;m[4]=2.f;}
    m[10]=4.f;for(unsigned k=0;k<3;k++)m[k*4+3]=e->tag.xyz[k];
}
static DvrRigidAdmission prepare(const DvrRigidEndpoint *p,const DvrRigidEndpoint *c,
                                 int geom,float turn,DvrRt64RigidPair *pair){
    return dvr_rigid_prepare_rt64(p,c,7,13,geom,turn,pair);
}
static void rejected(const DvrRigidEndpoint *p,const DvrRigidEndpoint *c,int geom,float turn,DvrRigidAdmission why){
    DvrRt64RigidPair pair;memset(&pair,0xff,sizeof pair);
    assert(prepare(p,c,geom,turn,&pair)==why&&!pair.valid);
    float out[12]={123};assert(!dvr_rigid_eval_rt64(&pair,.5f,out)&&out[0]==123);
}
static void near(float a,float b){assert(fabsf(a-b)<2e-5f);}
int main(void){
    float pv[384],cv[384],out[12],saved[12];
    DvrRigidEndpoint p,c,x;
    DvrRt64RigidPair pair;
    endpoint(&p,pv,100);endpoint(&c,cv,101);
    assert(prepare(&p,&c,1,1.7f,&pair)==DVR_RIGID_OK&&pair.valid);
    assert(dvr_rigid_eval_rt64(&pair,0.f,out)&&!memcmp(out,pv+100,sizeof out));
    assert(dvr_rigid_eval_rt64(&pair,1.f,out)&&!memcmp(out,cv+100,sizeof out));
    assert(dvr_rigid_eval_rt64(&pair,.5f,out));
    float q=sqrtf(.5f);
    near(out[0],2*q);near(out[1],-3*q);near(out[4],2*q);near(out[5],3*q);
    near(out[10],4);near(out[3],.5f);near(out[7],2);near(out[11],-3);
    /* Actual position/normal row convention. Normal is a vector, w=0:
       rotated normal changes direction but never gains translation. */
    float local[3]={1,0,0},world[3],normal[3];
    for(unsigned i=0;i<3;i++){
        normal[i]=dvr_rt64_dot(out+4*i,local,3);
        world[i]=normal[i]+out[4*i+3];
    }
    near(normal[0],2*q);near(normal[1],2*q);near(normal[2],0);
    near(world[0],.5f+2*q);near(world[1],2+2*q);near(world[2],-3);
    memcpy(saved,out,sizeof saved);
    memset(cv+100,0,12*sizeof(float)); /* pair owns copied endpoints */
    assert(dvr_rigid_eval_rt64(&pair,.5f,out)&&!memcmp(saved,out,sizeof out));
    endpoint(&c,cv,101);
    assert(!dvr_rigid_eval_rt64(&pair,NAN,out)&&!memcmp(saved,out,sizeof out));
    rejected(&p,&c,1,1.0f,DVR_RIGID_MOTION);
    rejected(&p,&c,0,1.7f,DVR_RIGID_GEOMETRY);
    x=c;x.eye=1;rejected(&p,&x,1,1.7f,DVR_RIGID_IDENTITY);
    x=c;x.lifetime++;rejected(&p,&x,1,1.7f,DVR_RIGID_IDENTITY);
    x=c;x.proof=0;rejected(&p,&x,1,1.7f,DVR_RIGID_PRODUCER);
    x=c;x.cfg_gen++;rejected(&p,&x,1,1.7f,DVR_RIGID_FRAME);
    x=c;x.vsb|=2;rejected(&p,&x,1,1.7f,DVR_RIGID_SHADER);
    cv[100+1]=-4.f;rejected(&p,&c,1,1.7f,DVR_RIGID_TRANSFORM);cv[101]=-3.f;
    cv[100]=.5f;rejected(&p,&c,1,1.7f,DVR_RIGID_TRANSFORM);cv[100]=0;
    cv[104]=-2.f;rejected(&p,&c,1,1.7f,DVR_RIGID_TRANSFORM);cv[104]=2.f;
    cv[110]=0;rejected(&p,&c,1,1.7f,DVR_RIGID_TRANSFORM);cv[110]=4;
    cv[110]=NAN;rejected(&p,&c,1,1.7f,DVR_RIGID_UNIFORM);cv[110]=4;
    cv[103]=2;rejected(&p,&c,1,1.7f,DVR_RIGID_TRANSFORM);cv[103]=1;
    cv[28]=3;rejected(&p,&c,1,1.7f,DVR_RIGID_TRANSFORM);cv[28]=2;
    x=c;x.tag.xyz[0]=5;cv[103]=5;rejected(&p,&x,1,1.7f,DVR_RIGID_MOTION);cv[103]=1;
    /* Opposite quaternion signs represent same rotation; interpolation
       must follow the same short arc rather than collapsing to zero. */
    DvrRt64Affine a=pair.prev_decomp,b=a,d;
    for(unsigned i=0;i<4;i++)b.rotation[i]=-b.rotation[i];
    assert(dvr_rt64_lerp(&a,&b,.5f,DVR_RT64_ALL,&d)&&dvr_rt64_recompose(&d,out));
    for(unsigned i=0;i<12;i++)near(out[i],pair.previous[i]);
    b.coordinate_flip=!a.coordinate_flip;
    assert(!dvr_rt64_lerp(&a,&b,.5f,DVR_RT64_ALL,&d));
    puts("rigid RT64 native adapter PASS position/normal rotated basis, exact endpoints, owned pair, short arc, identity/geometry/epoch/shader and affine rejection");
    return 0;
}
