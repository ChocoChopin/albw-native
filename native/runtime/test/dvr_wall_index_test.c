#include "../dvr_wall_index_plan.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void run_case(void){
    unsigned count,width,planes;
    assert(scanf("%u%u%u",&count,&width,&planes)==3);
    assert(count&&count%3==0&&count/3<=DVR_WALL_MAX_TRIANGLES);
    assert((width==1||width==2)&&planes&&planes<=DVR_WALL_MAX_PLANES);
    uint8_t raw[DVR_WALL_MAX_TRIANGLES*6],map[DVR_WALL_MAX_TRIANGLES];
    float opacity[DVR_WALL_MAX_PLANES],depth[DVR_WALL_MAX_PLANES];
    size_t bytes=(size_t)count*width;
    for(size_t i=0;i<bytes;i++){
        unsigned v;assert(scanf("%u",&v)==1&&v<=255);raw[i]=(uint8_t)v;
    }
    for(unsigned i=0;i<count/3;i++){
        unsigned v;assert(scanf("%u",&v)==1&&v<planes);map[i]=(uint8_t)v;
    }
    for(unsigned p=0;p<planes;p++)assert(scanf("%f%f",&opacity[p],&depth[p])==2);
    uint64_t hash;unsigned long long text_hash;
    assert(scanf("%llx",&text_hash)==1);hash=(uint64_t)text_hash;
    DvrWallIndexAudit a={hash,count,width,planes,map};
    DvrWallIndexPlan plan;
    assert(dvr_wall_index_plan(&plan,&a,raw,bytes,count,width,1,1,opacity,depth)==DVR_WALL_PLAN_SPLIT);
    printf("%u %u",plan.count,plan.opaque_count);
    for(unsigned i=0;i<plan.count;i++){
        const DvrWallIndexSpan *s=plan.spans+i;
        printf(" %u:%u:%u:%.5f",s->first,s->count,s->plane,s->opacity);
    }
    puts("");
    /* A changed, partial, nontriangle or unadmitted actual draw must not
     * leak a stale split. Test source corruption, stale resource identity,
     * malformed plane map and complete opacity restoration. */
    raw[0]^=1;
    assert(dvr_wall_index_plan(&plan,&a,raw,bytes,count,width,1,1,opacity,depth)==DVR_WALL_PLAN_REJECTED&&!plan.count);
    raw[0]^=1;
    assert(dvr_wall_index_plan(&plan,&a,raw,bytes-width,count-1,width,1,1,opacity,depth)==DVR_WALL_PLAN_REJECTED&&!plan.count);
    assert(dvr_wall_index_plan(&plan,&a,raw,bytes,count,width,0,1,opacity,depth)==DVR_WALL_PLAN_REJECTED&&!plan.count);
    assert(dvr_wall_index_plan(&plan,&a,raw,bytes,count,width,1,0,opacity,depth)==DVR_WALL_PLAN_REJECTED&&!plan.count);
    uint8_t saved=map[0];map[0]=(uint8_t)planes;
    assert(dvr_wall_index_plan(&plan,&a,raw,bytes,count,width,1,1,opacity,depth)==DVR_WALL_PLAN_REJECTED&&!plan.count);
    map[0]=saved;
    opacity[0]=NAN;
    assert(dvr_wall_index_plan(&plan,&a,raw,bytes,count,width,1,1,opacity,depth)==DVR_WALL_PLAN_REJECTED&&!plan.count);
    for(unsigned p=0;p<planes;p++)opacity[p]=1.f;
    assert(dvr_wall_index_plan(&plan,&a,raw,bytes,count,width,1,1,opacity,depth)==DVR_WALL_PLAN_NATIVE&&!plan.count);
}
int main(void){
    unsigned n;assert(scanf("%u",&n)==1&&n>0&&n<128);
    while(n--)run_case();
    return 0;
}
