/* Candidate-index equivalence against the current complete scan predicate.
 * The synthetic geometry bytes stand in for the unchanged exact renderer
 * geometry check. No game, GL, timing or real actor-lifetime claim. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../native/render/dvr_temporal_index.h"

typedef struct { DvrTemporalTag tag; uint8_t geometry[16]; int kept_draw; } Draw;
typedef struct { int status; DvrTemporalTag match; float delta[3]; } Match;
typedef struct { uint64_t scanned, geometry; } Work;

static void consider(Match *m,const Draw *curr,const Draw *prev,Work *w) {
    w->scanned++;
    if(!dvr_temporal_same(&curr->tag,&prev->tag))return;
    w->geometry++;
    if(memcmp(curr->geometry,prev->geometry,sizeof curr->geometry))return;
    if(m->match.owner&&memcmp(m->match.xyz,prev->tag.xyz,sizeof m->match.xyz)){
        m->status=-1;return;
    }
    m->match=prev->tag;
}
static void finish(Match *m,const Draw *curr) {
    if(m->status<0||!m->match.owner)return;
    m->status=dvr_temporal_delta(&m->match,&curr->tag,0.5f,m->delta)?1:-2;
}
static Match linear(const Draw *p,unsigned n,const Draw *c,Work *w) {
    Match m={0};
    for(unsigned i=0;i<n;i++)if(p[i].kept_draw){
        consider(&m,c,&p[i],w);if(m.status<0)break;
    }
    finish(&m,c);return m;
}
static Match indexed(const DvrTemporalIndex *x,const Draw *p,unsigned n,const Draw *c,Work *w) {
    Match m={0};uint32_t at,node;
    int found=dvr_temporal_index_find(x,&c->tag,&at);assert(found>=0);
    int next;
    while((next=dvr_temporal_index_next(x,&at,&node))>0){
        assert(node<n&&p[node].kept_draw);
        consider(&m,c,&p[node],w);if(m.status<0)break;
    }
    assert(next>=0);finish(&m,c);return m;
}

static DvrTemporalTag tag(uint32_t owner,uint32_t mesh,uint32_t material,uint32_t kind) {
    return (DvrTemporalTag){.owner=owner,.mesh=mesh,.material=material,.kind=kind,.frame=100};
}

int main(void) {
    DvrTemporalIndex *x=calloc(1,sizeof *x);assert(x);
    DvrTemporalTag a=tag(1,2,0,1),b=a;
    const uint32_t bucket=dvr_temporal_key_bucket(dvr_temporal_key(&a));
    do {b.owner++;}while(dvr_temporal_key_bucket(dvr_temporal_key(&b))!=bucket);
    assert(!dvr_temporal_same(&a,&b));
    assert(dvr_temporal_index_add(x,&a,0)==1);
    assert(dvr_temporal_index_add(x,&b,1)==1);
    assert(dvr_temporal_index_add(x,&a,2)==1);
    uint32_t at,node;
    assert(dvr_temporal_index_find(x,&a,&at)==1);
    assert(dvr_temporal_index_next(x,&at,&node)==1&&node==0);
    assert(dvr_temporal_index_next(x,&at,&node)==1&&node==2);
    assert(dvr_temporal_index_next(x,&at,&node)==0);
    assert(dvr_temporal_index_find(x,&b,&at)==1);
    assert(dvr_temporal_index_next(x,&at,&node)==1&&node==1);
    assert(dvr_temporal_index_next(x,&at,&node)==0);
    DvrTemporalTag invalid=a;invalid.mesh=0;
    assert(dvr_temporal_index_add(x,&invalid,3)==0);
    assert(dvr_temporal_index_find(x,&invalid,&at)==0);
    assert(dvr_temporal_index_add(x,&a,2)==-1); /* no duplicate/out of order ordinal */
    assert(dvr_temporal_index_find(x,&a,&at)==-1);

    /* 963 is the prior actual identity pair's kept draw count; the grouping,
     * geometry and motion below are synthetic. Include pruned nodes, zero
     * and absent tags, multiple draws per key and contradictory positions. */
    enum { N=963 };
    Draw *p=calloc(N,sizeof *p),*c=calloc(N,sizeof *c);assert(p&&c);
    dvr_temporal_index_reset(x);
    for(unsigned i=0;i<N;i++){
        unsigned group=i/3;
        p[i].tag=tag(group+1,group%13+1,group%5,1);
        p[i].kept_draw=i%19!=0;
        if(i%17==0)p[i].tag.owner=0;
        memset(p[i].geometry,(int)(group%251),sizeof p[i].geometry);
        p[i].tag.xyz[0]=(group%7==0&&i%3==2)?0.25f:0.f;
        if(group%11==0&&i%3==1)p[i].geometry[0]^=1;
        if(p[i].kept_draw)assert(dvr_temporal_index_add(x,&p[i].tag,i)>=0);
    }
    Work w0={0},w1={0};unsigned matched=0,ambiguous=0,unmatched=0,rejected=0;
    for(unsigned i=0;i<N;i++){
        c[i]=p[i];c[i].tag.frame=101;c[i].tag.xyz[0]+=0.125f;
        if(i%13==0)c[i].tag.owner+=N; /* missing identity */
        if(i%29==0)c[i].tag.xyz[0]+=10.f; /* discontinuity */
        Match l=linear(p,N,&c[i],&w0),r=indexed(x,p,N,&c[i],&w1);
        assert(l.status==r.status&&!memcmp(&l.match,&r.match,sizeof l.match)&&
               !memcmp(l.delta,r.delta,sizeof l.delta));
        if(r.status==1)matched++;
        else if(r.status==-1)ambiguous++;
        else if(r.status==-2)rejected++;
        else unmatched++;
    }
    assert(matched&&ambiguous&&unmatched&&rejected&&w1.scanned<w0.scanned&&w0.geometry==w1.geometry);
    printf("temporal_index PASS draws=%d prior_candidates=%u unique_keys=%u matched=%u ambiguous=%u unmatched=%u rejected=%u linear_visits=%llu indexed_visits=%llu exact_geometry_checks=%llu table_bytes=%zu\n",
           N,x->n,x->buckets,matched,ambiguous,unmatched,rejected,
           (unsigned long long)w0.scanned,(unsigned long long)w1.scanned,
           (unsigned long long)w1.geometry,sizeof *x);

    /* Concentrated identities cannot cause unbounded probing, nor can an
     * incomplete table silently omit an ambiguous previous candidate. */
    dvr_temporal_index_reset(x);
    uint32_t owner=1;
    for(unsigned i=0;i<=DVR_TEMPORAL_PROBES;i++){
        DvrTemporalTag k=tag(owner,2,0,1);
        while(dvr_temporal_key_bucket(dvr_temporal_key(&k))!=bucket)k.owner++;
        owner=k.owner+1;
        assert(dvr_temporal_index_add(x,&k,i)==(i<DVR_TEMPORAL_PROBES?1:-1));
    }
    assert(x->failed&&dvr_temporal_index_find(x,&a,&at)==-1);
    dvr_temporal_index_reset(x);
    for(unsigned i=0;i<DVR_TEMPORAL_CANDIDATES;i++)assert(dvr_temporal_index_add(x,&a,i)==1);
    assert(dvr_temporal_index_add(x,&a,DVR_TEMPORAL_CANDIDATES)==-1);
    assert(dvr_temporal_index_find(x,&a,&at)==-1);
    dvr_temporal_index_reset(x);
    assert(dvr_temporal_index_find(x,&a,&at)==0);
    puts("temporal_index negative PASS: exact collision, ordered candidates, invalid tag, duplicate ordinal, bounded probe/capacity failure, reset");
    free(p);free(c);free(x);return 0;
}
