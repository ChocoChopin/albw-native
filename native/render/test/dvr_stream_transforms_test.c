#include "../dvr_stream_transforms.h"
#include <assert.h>
#include <float.h>
#include <stdio.h>

static void matrix(float *v, unsigned slot, float angle, float x) {
    float a = cosf(angle), b = sinf(angle);
    float m[12] = {a,-b,0,x,b,a,0,0,0,0,1,0};
    memcpy(v+(25+3*slot)*4,m,sizeof m);
}

static DvrStreamTransformEndpoint endpoint(const float *v, unsigned owner) {
    DvrStreamTransformEndpoint e = {.id={.lifetime=owner+100,.pass=2,.submesh=3,
        .owner=owner,.mesh=4,.material=5,.kind=1,.eye=0},.geometry=7,
        .program=RPROG_H3D_DEFAULT,.variant=H3D_VARIANT(H3D_SKIN_RS,H3D_LIGHT_NL,0),
        .eligible=1,.known_rows={UINT32_MAX,UINT32_MAX,UINT32_MAX},.vsf=v};
    return e;
}

static float near(float a,float b) { return fabsf(a-b)<1e-5f; }

static void camera_test(void) {
    float a[384]={0},b[384]={0},view[12];
    const float projection[16]={2,0,0,0,0,3,0,0,0,0,-1,-1,0,0,-1,0};
    const float av[12]={1,0,0,0,0,1,0,0,0,0,1,0};
    const float bv[12]={0,1,0,-4,-1,0,0,2,0,0,1,0};
    memcpy(a+86*4,projection,sizeof projection); memcpy(b+86*4,projection,sizeof projection);
    memcpy(a+90*4,av,sizeof av); memcpy(b+90*4,bv,sizeof bv);
    DvrStreamCameraEndpoint p={.world=1,.camera=2,.pass=3,.projection_space=4,
        .complete_pass=1,.known_rows={0,0,UINT32_MAX},.vsf=a},c=p; c.vsf=b;
    DvrStreamCameraPair pair;
    assert(dvr_stream_prepare_camera(&p,&c,1,3.14159265f,FLT_MAX,&pair));
    assert(!dvr_stream_prepare_camera(&p,&c,1,3.14159265f,INFINITY,&pair));
    assert(!dvr_stream_prepare_camera(&p,&c,1,3.14159265f,-1.f,&pair));
    assert(dvr_stream_prepare_camera(&p,&c,1,2.f,5.f,&pair));
    assert(!memcmp(pair.projection,projection,sizeof projection));
    assert(dvr_stream_eval_camera(&pair,.5f,view));
    float q=sqrtf(.5f);
    /* Eye center moves (0,0,0)->(2,4,0). At half motion the actual
     * view must map (1,2,0) to zero, not lerp the view translation. */
    assert(near(view[0],q)&&near(view[1],q)&&near(view[4],-q)&&near(view[5],q));
    assert(near(view[0]+2*view[1]+view[3],0.f));
    assert(near(view[4]+2*view[5]+view[7],0.f));
    assert(near(view[3],-3*q)&&near(view[7],-q));
    assert(dvr_stream_eval_camera(&pair,0.f,view)&&!memcmp(view,av,sizeof av));
    assert(dvr_stream_eval_camera(&pair,1.f,view)&&!memcmp(view,bv,sizeof bv));
    assert(!dvr_stream_eval_camera(&pair,NAN,view)&&!memcmp(view,bv,sizeof bv));
    assert(!dvr_stream_prepare_camera(&p,&c,0,2.f,5.f,&pair));
    assert(!dvr_stream_eval_camera(&pair,.5f,view)&&!memcmp(view,bv,sizeof bv));
    assert(!dvr_stream_prepare_camera(&p,&c,1,.5f,5.f,&pair));
    assert(!dvr_stream_prepare_camera(&p,&c,1,2.f,4.f,&pair));
    c.camera=0; assert(!dvr_stream_prepare_camera(&p,&c,1,2.f,5.f,&pair)); c.camera=p.camera;
    c.pass++; assert(!dvr_stream_prepare_camera(&p,&c,1,2.f,5.f,&pair)); c.pass=p.pass;
    c.projection_space++; assert(!dvr_stream_prepare_camera(&p,&c,1,2.f,5.f,&pair)); c.projection_space=p.projection_space;
    c.complete_pass=0; assert(!dvr_stream_prepare_camera(&p,&c,1,2.f,5.f,&pair)); c.complete_pass=1;
    c.known_rows[2]&=~(1u<<(92-64)); assert(!dvr_stream_prepare_camera(&p,&c,1,2.f,5.f,&pair)); c.known_rows[2]=UINT32_MAX;
    b[86*4]=2.1f; assert(!dvr_stream_prepare_camera(&p,&c,1,2.f,5.f,&pair)); b[86*4]=2.f;
    b[90*4+1]=2.f; assert(!dvr_stream_prepare_camera(&p,&c,1,2.f,5.f,&pair)); b[90*4+1]=1.f;
    b[92*4+2]=-1.f; assert(!dvr_stream_prepare_camera(&p,&c,1,2.f,5.f,&pair)); b[92*4+2]=1.f;
    b[90*4]=.5f; assert(!dvr_stream_prepare_camera(&p,&c,1,2.f,5.f,&pair)); b[90*4]=0.f;
    assert(dvr_stream_prepare_camera(&p,&c,1,2.f,5.f,&pair));
    assert(!memcmp(a+90*4,av,sizeof av)&&!memcmp(b+90*4,bv,sizeof bv));
}

int main(void) {
    static DvrRigidMatchScratch scratch;
    float previous[384]={0},current[384]={0},sample[384];
    matrix(previous,0,0.f,0.f); matrix(current,0,1.5707963268f,2.f);
    previous[11*4+3]=.1f; current[11*4+3]=.3f;
    previous[86*4]=13.f; current[86*4]=19.f; /* authored projection stays current */
    current[90*4]=7.f; current[79*4]=3.f;
    DvrStreamTransformEndpoint p=endpoint(previous,11),c=endpoint(current,11);
    p.bools=c.bools=1u<<9; p.uv_binding[0]=c.uv_binding[0]=123;
    DvrStreamTransformPair pair;
    assert(dvr_stream_prepare_transforms(&p,&c,1,3.14159265f,FLT_MAX,&pair)&&pair.palette_mask==1&&pair.uv_mask==1);
    assert(!dvr_stream_prepare_transforms(&p,&c,1,3.14159265f,INFINITY,&pair));
    assert(!dvr_stream_prepare_transforms(&p,&c,1,3.14159265f,-1.f,&pair));
    assert(dvr_stream_prepare_transforms(&p,&c,1,2.f,4.f,&pair));
    assert(pair.palette_mask==1 && pair.uv_mask==1);
    memcpy(sample,current,sizeof sample);
    assert(dvr_stream_apply_transforms(&pair,.5f,sample));
    /* Actual H3D rigid dot-product geometry at vertex (1,0,0). */
    assert(near(sample[25*4]+sample[25*4+3],1.f+sqrtf(.5f)));
    assert(near(sample[26*4]+sample[26*4+3],sqrtf(.5f)));
    assert(near(sample[11*4+3],.2f));
    assert(sample[86*4]==19.f && sample[90*4]==7.f && sample[79*4]==3.f);
    memcpy(sample,current,sizeof sample);
    assert(dvr_stream_apply_transforms(&pair,1.f,sample) && !memcmp(sample,current,sizeof sample));
    assert(!dvr_stream_apply_transforms(&pair,1.01f,sample) && !memcmp(sample,current,sizeof sample));
    assert(dvr_stream_apply_transforms(&pair,0.f,sample));
    assert(!memcmp(sample+25*4,previous+25*4,12*sizeof(float)));
    assert(sample[11*4+3]==previous[11*4+3] && sample[86*4]==current[86*4]);
    assert(!dvr_stream_prepare_transforms(&p,&c,0,2.f,4.f,&pair));
    c.id.lifetime++; assert(!dvr_stream_prepare_transforms(&p,&c,1,2.f,4.f,&pair)); c.id=p.id;
    c.geometry++; assert(!dvr_stream_prepare_transforms(&p,&c,1,2.f,4.f,&pair)); c.geometry=p.geometry;
    c.uv_binding[0]++; assert(dvr_stream_prepare_transforms(&p,&c,1,2.f,4.f,&pair) && !pair.uv_mask);
    c.uv_binding[0]=p.uv_binding[0]; current[11*4+3]=.99f;
    assert(dvr_stream_prepare_transforms(&p,&c,1,2.f,4.f,&pair) && !pair.uv_mask);
    current[11*4+3]=.3f; p.bools=c.bools=0;
    assert(dvr_stream_prepare_transforms(&p,&c,1,2.f,4.f,&pair) && !pair.uv_mask);
    c.known_rows[0] &= ~(1u<<26);
    assert(!dvr_stream_prepare_transforms(&p,&c,1,2.f,4.f,&pair)); c.known_rows[0]=UINT32_MAX;
    assert(!dvr_stream_prepare_transforms(&p,&c,1,.1f,4.f,&pair));
    assert(!dvr_stream_prepare_transforms(&p,&c,1,2.f,1.f,&pair));
    /* SS always executes smooth skinning, even without b1. Palette slot
     * identity and exact referenced bone mask are mandatory. */
    p.variant=c.variant=H3D_VARIANT(H3D_SKIN_SS,H3D_LIGHT_NL,0);
    assert(!dvr_stream_prepare_transforms(&p,&c,1,2.f,4.f,&pair));
    p.palette_layout=c.palette_layout=12; p.palette_mask=c.palette_mask=3;
    matrix(previous,1,0.f,2.f); matrix(current,1,0.f,4.f);
    assert(dvr_stream_prepare_transforms(&p,&c,1,2.f,4.f,&pair) && pair.palette_mask==3);
    memcpy(sample,current,sizeof sample);
    assert(dvr_stream_apply_transforms(&pair,.5f,sample));
    /* Smooth two-bone weighted vertex: no mixed endpoint palette. */
    float sx=.25f*(sample[25*4]+sample[25*4+3])+.75f*(sample[28*4]+sample[28*4+3]);
    assert(near(sx,.25f*(1.f+sqrtf(.5f))+.75f*4.f));
    c.palette_layout++; assert(!dvr_stream_prepare_transforms(&p,&c,1,2.f,4.f,&pair)); c.palette_layout--;
    current[28*4]=0.f; assert(!dvr_stream_prepare_transforms(&p,&c,1,2.f,4.f,&pair));
    matrix(current,1,0.f,4.f);
    /* Vertex lights can overlap far more than the last two bone slots. */
    p.variant=c.variant=H3D_VARIANT(H3D_SKIN_SS,H3D_LIGHT_ANY,0);
    p.bools=c.bools=1u<<12; p.light_ct=c.light_ct=7;
    p.palette_mask=c.palette_mask=1u|(1u<<4);
    matrix(previous,4,0.f,0.f); matrix(current,4,0.f,1.f);
    assert(!dvr_stream_prepare_transforms(&p,&c,1,2.f,4.f,&pair));
    p.light_ct=c.light_ct=0; assert(dvr_stream_prepare_transforms(&p,&c,1,2.f,4.f,&pair));
    /* Exact stable matching survives reordering, rejects repeats even if
     * the duplicate is ineligible, rejects missing and recycled instances. */
    DvrStreamTransformEndpoint ps[4]={endpoint(previous,1),endpoint(previous,2),
        endpoint(previous,2),endpoint(previous,3)};
    ps[2].eligible=0;
    DvrStreamTransformEndpoint cs[5]={endpoint(current,3),endpoint(current,1),
        endpoint(current,2),endpoint(current,4),endpoint(current,5)};
    cs[4].id.lifetime=0;
    uint32_t map[5]; DvrRigidMatchReport report;
    assert(dvr_stream_match(ps,4,cs,5,&scratch,map,&report));
    assert(map[0]==3 && map[1]==0 && map[2]==UINT32_MAX && map[3]==UINT32_MAX && map[4]==UINT32_MAX);
    assert(report.matched==2 && report.ambiguous==1 && report.missing==1 && report.invalid==1);
    camera_test();
    puts("consumer semantic matching and H3D rigid, bone, texture substitutions PASS");
    puts("authored camera rigid inverse, center-space interpolation and strict admission PASS");
    return 0;
}
