#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <math.h>
#include <string.h>
#include "../native/render/dvr_rigid_admission.h"
#include "../native/render/dvr_replay_range.h"
#include "../native/render/dvr_replay_compare.h"
#include "../native/render/dvr_temporal_index.h"

/* Mimic the actual shader's unskinned branch: decoded local position,
 * followed by c25..27 row dots. The temporal offset is added afterwards. */
static void shader_world(const float *vs,const float v[3],float w[3]) {
    float p[3];
    for(unsigned k=0;k<3;k++)p[k]=v[k]*vs[28]+vs[24+k];
    for(unsigned k=0;k<3;k++){
        const float *r=vs+4*(25+k);
        w[k]=r[0]*p[0]+r[1]*p[1]+r[2]*p[2]+r[3];
    }
}

static void endpoint(DvrRigidEndpoint *e,float vs[384],unsigned frame,unsigned eye) {
    memset(e,0,sizeof *e);memset(vs,0,384*sizeof *vs);
    e->tag=(DvrTemporalTag){.owner=12,.mesh=17,.material=31,.kind=1,
                            .frame=frame,.xyz={(float)(frame-100),2.f,-3.f}};
    e->lifetime=55;e->pass=71;e->submesh=19;e->submission=frame;
    e->cfg_gen=7;e->inval_gen=13;e->area=25;e->eye=eye;e->proof=DVR_RIGID_REQUIRED;
    e->sealed=e->eligible=1;e->prog_id=RPROG_H3D_DEFAULT;
    e->variant=H3D_VARIANT(H3D_SKIN_RS,H3D_LIGHT_NL,0);
    e->vsf=vs;e->vsf_count=384;
    vs[24]=.25f;vs[25]=-.5f;vs[26]=1.f;vs[28]=2.f;
    /* Exact nontrivial fixed rotation/scale (not changing over time). */
    vs[101]=-2.f;vs[104]=.5f;vs[110]=4.f;
    for(unsigned k=0;k<3;k++)vs[(25+k)*4+3]=e->tag.xyz[k];
}

static void expect(const DvrRigidEndpoint *p,const DvrRigidEndpoint *c,
        uint32_t cfg,uint32_t inval,int geom,float alpha,DvrRigidAdmission reason) {
    float out[3]={123.f,456.f,789.f};
    assert(dvr_rigid_admit(p,c,cfg,inval,geom,alpha,out)==reason);
    if(reason!=DVR_RIGID_OK)assert(out[0]==0&&out[1]==0&&out[2]==0);
}

typedef struct { uint8_t bytes[4096]; size_t used; unsigned calls; } Stage;
static int64_t append(void *ctx,uint32_t kind,const void *src,size_t n) {
    Stage *s=ctx;assert(kind==DVR_RANGE_VERTEX);
    size_t at=(s->used+15u)&~(size_t)15u;
    if(at>sizeof s->bytes||n>sizeof s->bytes-at)return -1;
    memcpy(s->bytes+at,src,n);s->used=at+n;s->calls++;return (int64_t)at;
}

int main(void) {
    float pv[384],cv[384],out[3];DvrRigidEndpoint p,c;
    endpoint(&p,pv,100,0);endpoint(&c,cv,101,0);
    const float v[3]={3.f,4.f,5.f};float wp[3],wc[3];
    shader_world(pv,v,wp);shader_world(cv,v,wc);
    for(unsigned i=0;i<=4;i++){
        float alpha=i*.25f;
        assert(dvr_rigid_admit(&p,&c,7,13,1,alpha,out)==DVR_RIGID_OK);
        for(unsigned k=0;k<3;k++)assert(wc[k]+out[k]==wp[k]+alpha*(wc[k]-wp[k]));
    }
    /* Only current camera/lighting are replayed; do not confuse changed
     * projection with changed world-space rigid geometry. */
    cv[90*4]=.75f;cv[79*4]=2.f;
    expect(&p,&c,7,13,1,.5f,DVR_RIGID_OK);
    DvrRigidEndpoint x=c;
    x.lifetime++;expect(&p,&x,7,13,1,.5f,DVR_RIGID_IDENTITY); /* address reuse */
    x=c;x.lifetime=0;expect(&p,&x,7,13,1,.5f,DVR_RIGID_IDENTITY);
    x=c;x.submesh++;expect(&p,&x,7,13,1,.5f,DVR_RIGID_IDENTITY);
    x=c;x.pass++;expect(&p,&x,7,13,1,.5f,DVR_RIGID_IDENTITY);
    x=c;x.eye=1;expect(&p,&x,7,13,1,.5f,DVR_RIGID_IDENTITY);
    x=c;x.tag.material++;expect(&p,&x,7,13,1,.5f,DVR_RIGID_IDENTITY);
    x=c;x.tag.kind++;expect(&p,&x,7,13,1,.5f,DVR_RIGID_IDENTITY);
    x=c;x.tag.owner++;expect(&p,&x,7,13,1,.5f,DVR_RIGID_IDENTITY);
    x=c;x.tag.mesh++;expect(&p,&x,7,13,1,.5f,DVR_RIGID_IDENTITY);
    x=c;x.eligible=0;expect(&p,&x,7,13,1,.5f,DVR_RIGID_FRAME);
    x=p;x.eligible=0;expect(&x,&c,7,13,1,.5f,DVR_RIGID_FRAME);
    x=c;x.area++;expect(&p,&x,7,13,1,.5f,DVR_RIGID_FRAME);
    x=c;x.submission++;expect(&p,&x,7,13,1,.5f,DVR_RIGID_FRAME);
    x=c;x.tag.frame++;expect(&p,&x,7,13,1,.5f,DVR_RIGID_FRAME);
    expect(&p,&c,8,13,1,.5f,DVR_RIGID_FRAME);
    expect(&p,&c,7,14,1,.5f,DVR_RIGID_FRAME);
    for(unsigned bit=1;bit<=DVR_RIGID_SINGLE_DRAW;bit<<=1){
        x=c;x.proof&=~bit;expect(&p,&x,7,13,1,.5f,DVR_RIGID_PRODUCER);
    }
    x=c;x.vsb|=2;expect(&p,&x,7,13,1,.5f,DVR_RIGID_SHADER);
    x=c;x.vsb|=4;expect(&p,&x,7,13,1,.5f,DVR_RIGID_SHADER);
    for(int skin=0;skin<=7;skin++){
        int expected=skin==H3D_SKIN_ANY||skin==H3D_SKIN_RS||skin==H3D_SKIN_U2;
        assert(dvr_rigid_shader(skin,0)==expected);
        assert(!dvr_rigid_shader(skin,2)&&!dvr_rigid_shader(skin,4));
    }
    x=c;x.variant=H3D_VARIANT(H3D_SKIN_SS,H3D_LIGHT_NL,0);
    expect(&p,&x,7,13,1,.5f,DVR_RIGID_SHADER);
    expect(&p,&c,7,13,0,.5f,DVR_RIGID_GEOMETRY);
    x=c;x.vsf_count=111;expect(&p,&x,7,13,1,.5f,DVR_RIGID_UNIFORM);
    cv[100]=1.f;expect(&p,&c,7,13,1,.5f,DVR_RIGID_TRANSFORM);cv[100]=0;
    cv[101]=-3.f;expect(&p,&c,7,13,1,.5f,DVR_RIGID_TRANSFORM);cv[101]=-2.f;
    cv[103]=2.f;expect(&p,&c,7,13,1,.5f,DVR_RIGID_TRANSFORM);cv[103]=1.f;
    cv[28]=3.f;expect(&p,&c,7,13,1,.5f,DVR_RIGID_TRANSFORM);cv[28]=2.f;
    cv[110]=NAN;expect(&p,&c,7,13,1,.5f,DVR_RIGID_UNIFORM);cv[110]=4.f;
    x=c;x.tag.xyz[0]=NAN;expect(&p,&x,7,13,1,.5f,DVR_RIGID_TRANSFORM);
    expect(&p,&c,7,13,1,NAN,DVR_RIGID_MOTION);
    expect(&p,&c,7,13,1,1.01f,DVR_RIGID_MOTION);
    x=c;x.tag.xyz[0]=10.f;cv[103]=10.f;
    expect(&p,&x,7,13,1,.5f,DVR_RIGID_MOTION);cv[103]=1.f;

    /* Integration regression: same uploaded geometry, distinct owners,
     * exact source bytes, separate frame arenas. Generation changes at a
     * reused address do not reuse staged ranges. */
    DvrReplayRangeCache *cache=calloc(1,sizeof *cache);
    DvrTemporalIndex *index=calloc(1,sizeof *index);
    assert(cache&&index);Stage prev={0},curr={0};uint8_t src[64];
    memset(src,42,sizeof src);uint64_t counter=0,g=dvr_replay_range_next_generation(&counter);
    int64_t po=dvr_replay_range_stage(cache,DVR_RANGE_VERTEX,g,src,sizeof src,0,64,prev.used,append,&prev);
    assert(po==0);
    assert(dvr_replay_range_stage(cache,DVR_RANGE_VERTEX,g,src,sizeof src,0,64,prev.used,append,&prev)==po);
    assert(prev.calls==1);
    dvr_replay_range_reset(cache); /* rotating capture owner */
    int64_t co=dvr_replay_range_stage(cache,DVR_RANGE_VERTEX,g,src,sizeof src,0,64,curr.used,append,&curr);
    assert(co==0&&curr.calls==1);
    DvrReplayCompareSpan spans[]={{(uint32_t)po,(uint32_t)co,48},{(uint32_t)po+16,(uint32_t)co+16,48}};
    int same=dvr_replay_compare_ranges(prev.bytes,prev.used,curr.bytes,curr.used,spans,2,NULL);
    expect(&p,&c,7,13,same,.5f,DVR_RIGID_OK);
    assert(dvr_temporal_index_add(index,&p.tag,0)==1);
    DvrTemporalTag other=p.tag;other.owner++;
    assert(dvr_temporal_index_add(index,&other,1)==1);
    uint32_t handle,node;
    assert(dvr_temporal_index_find(index,&c.tag,&handle)==1);
    assert(dvr_temporal_index_next(index,&handle,&node)==1&&node==0);
    assert(dvr_temporal_index_next(index,&handle,&node)==0);
    /* Same tag and bytes at the same address do not prove same lifetime. */
    x=c;x.lifetime++;
    assert(dvr_temporal_index_find(index,&x.tag,&handle)==1);
    expect(&p,&x,7,13,same,.5f,DVR_RIGID_IDENTITY);
    /* Same geometry range address, changed upload; old immutable bytes stay
     * valid and new generation must stage distinct bytes. */
    src[31]^=1;g=dvr_replay_range_next_generation(&counter);
    co=dvr_replay_range_stage(cache,DVR_RANGE_VERTEX,g,src,sizeof src,0,64,curr.used,append,&curr);
    assert(co==64&&curr.calls==2&&curr.bytes[31]==42);
    spans[0].b=(uint32_t)co;spans[1].b=(uint32_t)co+16;
    same=dvr_replay_compare_ranges(prev.bytes,prev.used,curr.bytes,curr.used,spans,2,NULL);
    assert(!same);expect(&p,&c,7,13,same,.5f,DVR_RIGID_GEOMETRY);
    /* Generation invalidation wins even when the retained old pair's
     * bytes still agree. */
    expect(&p,&c,7,14,1,.5f,DVR_RIGID_FRAME);
    free(cache);free(index);
    puts("rigid_admission PASS: shader world endpoints/midpoints; transform/decode, skin, scope, eye/pass, lifetime, generations, geometry and motion rejection; combined range/index/compare ownership regression");
    return 0;
}
