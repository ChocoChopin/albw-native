#include <assert.h>
#include <stdio.h>
#include "../native/render/dvr_rigid_math_memo.h"

static DvrRigidMathMemo memo;
static DvrRigidEndpoint endpoint(float vs[384],unsigned frame,unsigned eye,float x) {
    memset(vs,0,384*sizeof(float));
    DvrRigidEndpoint e={0};
    e.tag=(DvrTemporalTag){.owner=12,.mesh=17,.kind=1,.frame=frame,.xyz={x,2,-3}};
    e.lifetime=55;e.pass=71;e.submesh=19;e.submission=frame;
    e.cfg_gen=7;e.inval_gen=13;e.area=25;e.eye=eye;e.proof=DVR_RIGID_REQUIRED;
    e.sealed=e.eligible=1;e.prog_id=RPROG_H3D_DEFAULT;
    e.variant=H3D_VARIANT(H3D_SKIN_RS,H3D_LIGHT_NL,0);e.vsf=vs;e.vsf_count=384;
    vs[24]=.25f;vs[28]=2.f;
    float *m=vs+100;
    if(frame==100){m[0]=2;m[5]=3;}else{m[1]=-3;m[4]=2;}
    m[10]=4;m[3]=x;m[7]=2;m[11]=-3;
    return e;
}
static void same(DvrRigidBracket b,DvrRigidEndpoint *p,DvrRigidEndpoint *c,float alpha) {
    float expected[12],actual[12];DvrRt64RigidPair pair;
    assert(dvr_rigid_prepare_rt64(p,c,b.cfg_gen,b.inval_gen,1,1.7f,&pair)==DVR_RIGID_OK);
    assert(dvr_rigid_eval_rt64(&pair,alpha,expected));
    assert(dvr_rigid_memo_eval(&memo,b,p,c,b.cfg_gen,b.inval_gen,1,1.7f,alpha,actual)==DVR_RIGID_OK);
    assert(!memcmp(expected,actual,sizeof expected));
}
static void reject(DvrRigidBracket b,DvrRigidEndpoint *p,DvrRigidEndpoint *c,
                   unsigned cfg,unsigned inval,int geom,float turn,float alpha,DvrRigidAdmission why) {
    float actual[12]={123},before[12];memcpy(before,actual,sizeof actual);
    uint64_t hit=memo.prepare_hits,miss=memo.prepare_misses,eh=memo.eval_hits,em=memo.eval_misses;
    assert(dvr_rigid_memo_eval(&memo,b,p,c,cfg,inval,geom,turn,alpha,actual)==why);
    assert(!memcmp(actual,before,sizeof actual));
    /* Fresh endpoint rejection must precede any memo lookup. */
    if(why==DVR_RIGID_FRAME||why==DVR_RIGID_IDENTITY||why==DVR_RIGID_PRODUCER||why==DVR_RIGID_GEOMETRY)
        assert(hit==memo.prepare_hits&&miss==memo.prepare_misses&&eh==memo.eval_hits&&em==memo.eval_misses);
}
int main(void) {
    float pv[384],cv[384];DvrRigidBracket b={90,91,7,13};
    DvrRigidEndpoint p=endpoint(pv,100,0,10),c=endpoint(cv,101,0,11);
    same(b,&p,&c,.5f);assert(memo.prepare_misses==1&&memo.eval_misses==1);
    same(b,&p,&c,.5f);assert(memo.prepare_hits==1&&memo.eval_hits==1);
    /* Eye and submesh are independent admission gates; math only may be
     * reused after the second pair's own valid matching proof. */
    p.eye=c.eye=1;p.submesh=c.submesh=20;p.pass=c.pass=72;
    same(b,&p,&c,.5f);assert(memo.prepare_hits==2&&memo.eval_hits==2);
    same(b,&p,&c,.25f);assert(memo.prepare_hits==3&&memo.eval_misses==2);
    same(b,&p,&c,0);same(b,&p,&c,1);
    DvrRigidEndpoint bad=c;bad.lifetime++;
    reject(b,&p,&bad,7,13,1,1.7f,.5f,DVR_RIGID_IDENTITY);
    bad=c;bad.eye=0;reject(b,&p,&bad,7,13,1,1.7f,.5f,DVR_RIGID_IDENTITY);
    bad=c;bad.proof=0;reject(b,&p,&bad,7,13,1,1.7f,.5f,DVR_RIGID_PRODUCER);
    reject(b,&p,&c,7,13,0,1.7f,.5f,DVR_RIGID_GEOMETRY);
    reject(b,&p,&c,7,14,1,1.7f,.5f,DVR_RIGID_FRAME);
    reject(b,&p,&c,7,13,1,1.0f,.5f,DVR_RIGID_MOTION); /* angle key must not hit */
    reject(b,&p,&c,7,13,1,1.7f,NAN,DVR_RIGID_MOTION);
    cv[28]=3;reject(b,&p,&c,7,13,1,1.7f,.5f,DVR_RIGID_TRANSFORM);cv[28]=2;

    /* Identical bytes at a recycled address / different capture epoch must
     * not inherit memo contents or counters from the old bracket. */
    b.previous_epoch=92;b.current_epoch=93;
    same(b,&p,&c,.5f);assert(memo.prepare_hits==0&&memo.prepare_misses==1&&memo.used==1);
    p.cfg_gen=c.cfg_gen=b.cfg_gen=8;
    same(b,&p,&c,.5f);assert(memo.prepare_hits==0&&memo.prepare_misses==1);
    DvrRigidBracket invalid=b;invalid.current_epoch=0;
    reject(invalid,&p,&c,8,13,1,1.7f,.5f,DVR_RIGID_FRAME);

    /* Saturated table and colliding keys never alter numerical answers.
     * Same owned input arrays reused for different exact matrix bits. */
    dvr_rigid_memo_reset(&memo);b=(DvrRigidBracket){100,101,7,13};
    for(unsigned i=0;i<512;i++){
        p=endpoint(pv,100,0,(float)i);c=endpoint(cv,101,0,(float)i+1);
        same(b,&p,&c,.5f);
    }
    assert(memo.used<=DVR_RIGID_MEMO_CAP/2&&memo.bypasses>0&&memo.prepare_misses==512);
    assert(memo.prepare_hits==0&&memo.eval_hits==0);
    p=endpoint(pv,100,0,0);c=endpoint(cv,101,0,1);
    same(b,&p,&c,.5f);assert(memo.prepare_hits==1&&memo.eval_hits==1);
    printf("RT64 math memo PASS exact direct answers, eye/submesh fresh gates, bracket/epoch reset, angle/alpha/collision/cap fallback; memo=%zu bytes\n",sizeof memo);
    return 0;
}
