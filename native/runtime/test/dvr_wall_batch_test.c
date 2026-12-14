#include "../dvr_wall_batch.h"
#include <assert.h>
#include <stdio.h>

static DvrWallBatch batch;
static const uint8_t indices[]={0,1,2,3,4,5,6,7,8,9,10,11};
static const uint8_t map[]={0,1,2,0};
static const DvrWallSourceRange range={100,12,1,0,indices,sizeof indices};
static const DvrWallKey shell={7,19,3,6,22,18,0};

static DvrWallFrame snapshot(void){
    DvrWallFrame f={0};f.epoch=2;f.frame=10;f.shell=shell;f.count=3;f.valid=1;
    f.alpha[0]=.28f;f.alpha[1]=.6f;f.alpha[2]=1.f;
    f.depth[0]=3;f.depth[1]=9;return f;
}
static int add(unsigned eye,unsigned token,unsigned order,unsigned first,unsigned n){
    return dvr_wall_batch_add(&batch,eye,token,order,2,10,shell,1,&range,1,
        100+first,indices+first,n,n,1,1,1,map);
}
static int commit(void){return dvr_wall_batch_commit(&batch,2,10,shell,1);}
static void complete(const DvrWallFrame *f){
    assert(dvr_wall_batch_begin(&batch,f,4,2,2,1));
    assert(add(0,1,20,0,3));assert(add(0,2,21,3,9));
    assert(add(1,3,20,0,9));assert(add(1,4,21,9,3));
}
int main(void){
    DvrWallFrame f=snapshot();complete(&f);assert(!batch.committed);assert(commit());
    for(unsigned eye=0;eye<2;eye++){
        DvrWallBatchEye *e=batch.eyes+eye;
        assert(e->seen==2&&e->opaque_count==1&&e->deferred_count==3);
        assert(e->opaque[0].plane==2&&e->opaque[0].count==3);
        assert(e->deferred[0].plane==1&&e->deferred[0].opacity==.6f);
        assert(e->deferred[1].plane==0&&e->deferred[2].plane==0);
        assert(e->deferred[1].opacity==.28f&&e->deferred[2].opacity==.28f);
        assert(e->deferred[1].order<=e->deferred[2].order);
    }
    assert(!commit()&&batch.committed); /* commit cannot happen twice */
    /* Missing eye, duplicate source ordinal, stale epoch, unresolved origin,
     * missing attachment proof, unsupported list and no fade all fail native. */
    assert(dvr_wall_batch_begin(&batch,&f,4,1,1,1));assert(add(0,1,1,0,3));
    assert(!commit()&&!batch.committed&&!batch.eyes[0].deferred_count);
    assert(dvr_wall_batch_begin(&batch,&f,4,2,1,1));assert(add(0,1,1,0,3));
    assert(!add(0,2,2,0,3)&&!batch.preparing&&!batch.eyes[0].deferred_count);
    complete(&f);assert(!dvr_wall_batch_commit(&batch,3,10,shell,1));
    complete(&f);assert(!dvr_wall_batch_commit(&batch,2,10,shell,0));
    assert(!dvr_wall_batch_begin(&batch,&f,4,1,1,0));
    assert(dvr_wall_batch_begin(&batch,&f,4,1,1,1));
    assert(!dvr_wall_batch_add(&batch,0,1,1,2,10,shell,1,&range,1,
        100,indices,3,3,1,1,0,map));
    assert(!batch.preparing&&!batch.committed);
    f.alpha[0]=f.alpha[1]=1.f;complete(&f);assert(!commit()&&!batch.committed);
    /* Real asymmetric native culling: one eye sees no shell, not guessed. */
    f=snapshot();assert(dvr_wall_batch_begin(&batch,&f,4,1,0,1));
    assert(add(0,1,1,0,3)&&commit());
    assert(batch.eyes[0].deferred_count==1&&!batch.eyes[1].deferred_count);
    puts("wall batch stereo transaction: PASS");return 0;
}
