#include "../dvr_wall_index_plan.h"
#include <assert.h>
#include <stdio.h>
#include <inttypes.h>

static unsigned checks;
static uint8_t storage[DVR_WALL_MAX_SOURCE_RANGES][DVR_WALL_MAX_TRIANGLES*6];

static void probe(const DvrWallSourceRange *r,unsigned nr,unsigned triangles,
        unsigned first,unsigned last,const uint8_t *plane,unsigned planes,int admitted){
    uint8_t bytes[DVR_WALL_MAX_TRIANGLES*6]={0};
    uint16_t expected[DVR_WALL_MAX_TRIANGLES],actual[DVR_WALL_MAX_TRIANGLES];
    assert(first<=last&&last<nr);
    unsigned width=r[first].width,n=0,nt=0;
    uint64_t offset=r[first].offset;
    for(unsigned j=first;j<=last;j++){
        assert(r[j].width==width&&r[j].offset==offset+(size_t)n*width);
        assert(n*width+r[j].byte_count<=sizeof(bytes)&&nt+r[j].count/3<=DVR_WALL_MAX_TRIANGLES);
        memcpy(bytes+(size_t)n*width,r[j].bytes,r[j].byte_count);
        for(unsigned i=0;i<r[j].count/3;i++)expected[nt++]=(uint16_t)(r[j].first_triangle+i);
        n+=r[j].count;
    }
    assert(dvr_wall_source_map(r,nr,offset,n,width,bytes,n*width,1,triangles,actual));
    assert(!memcmp(expected,actual,nt*sizeof(*actual)));checks++;
    for(unsigned k=0;k<nt;k++){
        assert(dvr_wall_source_map(r,nr,offset+3*k*width,3,width,bytes+3*k*width,
                                   3*width,1,triangles,actual)&&actual[0]==expected[k]);checks++;
    }
    bytes[0]^=1;
    assert(!dvr_wall_source_map(r,nr,offset,n,width,bytes,n*width,1,triangles,actual));checks++;
    bytes[0]^=1;
    assert(!dvr_wall_source_map(r,nr,offset,n,width,bytes,n*width,0,triangles,actual));checks++;
    assert(!dvr_wall_source_map(r,nr,offset+width,n,width,bytes,n*width,1,triangles,actual));checks++;
    assert(!dvr_wall_source_map(r,nr,offset,n,width==1?2:1,bytes,n*width,1,triangles,actual));checks++;
    float opacity[DVR_WALL_MAX_PLANES],depth[DVR_WALL_MAX_PLANES];
    for(unsigned i=0;i<planes;i++){opacity[i]=i==plane[expected[0]]?.28f:1.f;depth[i]=(float)i;}
    DvrWallIndexPlan plan;
    int result=dvr_wall_source_plan(&plan,r,nr,offset,bytes,n*width,n,width,1,1,admitted,
                                    triangles,plane,planes,opacity,depth);
    if(!admitted){assert(result==DVR_WALL_PLAN_REJECTED&&!plan.count);checks++;return;}
    assert(result==DVR_WALL_PLAN_SPLIT);
    unsigned seen[DVR_WALL_MAX_TRIANGLES]={0};
    for(unsigned i=0;i<plan.count;i++){
        DvrWallIndexSpan s=plan.spans[i];
        assert(s.first%3==0&&s.count%3==0&&s.first+s.count<=n);
        for(unsigned j=s.first/3;j<(s.first+s.count)/3;j++){
            assert(s.plane==plane[expected[j]]&&s.opacity==opacity[s.plane]);seen[j]++;
        }
    }
    for(unsigned j=0;j<nt;j++)assert(seen[j]==1);
    checks++;
}

static void run_case(void){
    unsigned nr,total,planes,admitted;
    assert(scanf("%u%u%u%u",&nr,&total,&planes,&admitted)==4);
    assert(nr>0&&nr<=DVR_WALL_MAX_SOURCE_RANGES&&total>0&&total<=DVR_WALL_MAX_TRIANGLES&&
           planes>0&&planes<=DVR_WALL_MAX_PLANES);
    DvrWallSourceRange r[DVR_WALL_MAX_SOURCE_RANGES+1];
    uint8_t plane[DVR_WALL_MAX_TRIANGLES];
    for(unsigned i=0;i<total;i++){unsigned p;assert(scanf("%u",&p)==1&&p<planes);plane[i]=(uint8_t)p;}
    for(unsigned i=0;i<nr;i++){
        DvrWallSourceRange *a=r+i;
        assert(scanf("%" SCNu64 "%u%u%u",&a->offset,&a->count,&a->width,&a->first_triangle)==4);
        assert(a->count&&a->count%3==0&&a->count/3<=total&&(a->width==1||a->width==2));
        a->bytes=storage[i];a->byte_count=(size_t)a->count*a->width;
        for(size_t j=0;j<a->byte_count;j++){unsigned v;assert(scanf("%u",&v)==1&&v<256);storage[i][j]=(uint8_t)v;}
    }
    for(unsigned i=0;i<nr;i++){
        probe(r,nr,total,i,i,plane,planes,admitted);
        unsigned j=i;
        while(j+1<nr&&r[j+1].offset==r[j].offset+r[j].byte_count&&r[j+1].width==r[i].width){
            j++;probe(r,nr,total,i,j,plane,planes,admitted);
        }
    }
    uint16_t ordinal[DVR_WALL_MAX_TRIANGLES];
    r[nr]=r[0];
    assert(!dvr_wall_source_map(r,nr+1,r[0].offset,3,r[0].width,r[0].bytes,
                               3*r[0].width,1,total,ordinal));checks++;
    if(nr>1){
        uint8_t joined[DVR_WALL_MAX_TRIANGLES*6];
        size_t combined=r[0].byte_count+r[1].byte_count;
        assert(combined<=sizeof(joined));
        memcpy(joined,r[0].bytes,r[0].byte_count);
        memcpy(joined+r[0].byte_count,r[1].bytes,r[1].byte_count);
        uint64_t save=r[1].offset;r[1].offset=r[0].offset+r[0].byte_count+1;
        assert(!dvr_wall_source_map(r,nr,r[0].offset,r[0].count+r[1].count,r[0].width,
                                    joined,combined,1,total,ordinal));checks++;
        r[1].offset=save;
    }
}
int main(void){
    unsigned n;assert(scanf("%u",&n)==1&&n>0&&n<128);
    for(unsigned i=0;i<n;i++)run_case();
    printf("%u source-range, subset, merged and rejection checks passed\n",checks);
    return 0;
}
