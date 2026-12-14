/* Bounded candidate index for the sparse temporal diagnostic. It only
 * narrows dvr_temporal_same's current identity predicate. A key match is
 * not a geometry match, proof of actor lifetime, eye/pass identity or
 * permission for interpolation. The caller must retain all other gates. */
#ifndef ALBW_DVR_TEMPORAL_INDEX_H
#define ALBW_DVR_TEMPORAL_INDEX_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "dvr_temporal.h"

enum { DVR_TEMPORAL_BUCKETS=4096, DVR_TEMPORAL_CANDIDATES=4096,
       DVR_TEMPORAL_PROBES=32 };
typedef struct { uint32_t owner,mesh,material,kind; } DvrTemporalKey;
typedef struct { DvrTemporalKey key; uint32_t head,tail; } DvrTemporalBucket;
typedef struct { uint32_t node,next; } DvrTemporalCandidate;
typedef struct {
    uint32_t buckets,n,last_node;
    int failed;
    DvrTemporalBucket bucket[DVR_TEMPORAL_BUCKETS];
    DvrTemporalCandidate candidate[DVR_TEMPORAL_CANDIDATES];
} DvrTemporalIndex;

static inline void dvr_temporal_index_reset(DvrTemporalIndex *x) { memset(x,0,sizeof *x); }
static inline DvrTemporalKey dvr_temporal_key(const DvrTemporalTag *t) {
    return (DvrTemporalKey){t->owner,t->mesh,t->material,t->kind};
}
static inline int dvr_temporal_key_valid(DvrTemporalKey k) { return k.owner&&k.mesh&&k.kind; }
static inline int dvr_temporal_key_equal(DvrTemporalKey a,DvrTemporalKey b) {
    return a.owner==b.owner&&a.mesh==b.mesh&&a.material==b.material&&a.kind==b.kind;
}
static inline uint32_t dvr_temporal_key_bucket(DvrTemporalKey k) {
    uint32_t h=k.owner*0x9e3779b9u ^ k.mesh*0x85ebca6bu ^
               k.material*0xc2b2ae35u ^ k.kind*0x27d4eb2fu;
    h^=h>>16;h*=0x7feb352du;h^=h>>15;h*=0x846ca68bu;h^=h>>16;
    return h&(DVR_TEMPORAL_BUCKETS-1u);
}

/* Append previous-frame kept DRAW ordinals in original capture order.
 * Invalid/untagged candidates are skipped exactly as dvr_temporal_same.
 * 1 inserted, 0 skipped, -1 bounded admission or order failure. Once
 * failed, do not look up a partial index: the whole temporal pair must
 * fall back, or use the original complete scan for an offline diagnostic. */
static inline int dvr_temporal_index_add(DvrTemporalIndex *x,const DvrTemporalTag *t,uint32_t node) {
    if(x->failed)return -1;
    DvrTemporalKey k=dvr_temporal_key(t);
    if(!dvr_temporal_key_valid(k))return 0;
    if(x->n>=DVR_TEMPORAL_CANDIDATES||(x->n&&node<=x->last_node)){
        x->failed=1;return -1;
    }
    uint32_t hash=dvr_temporal_key_bucket(k);
    for(unsigned p=0;p<DVR_TEMPORAL_PROBES;p++){
        DvrTemporalBucket *b=&x->bucket[(hash+p)&(DVR_TEMPORAL_BUCKETS-1u)];
        if(!b->head){
            if(x->buckets>=DVR_TEMPORAL_BUCKETS/2)break;
            b->key=k;x->buckets++;
        }else if(!dvr_temporal_key_equal(b->key,k))continue;
        uint32_t handle=++x->n;
        x->candidate[handle-1]=(DvrTemporalCandidate){node,0};
        if(b->tail)x->candidate[b->tail-1].next=handle;
        else b->head=handle;
        b->tail=handle;x->last_node=node;
        return 1;
    }
    x->failed=1;return -1;
}

/* 1 candidate list, 0 absent, -1 incomplete index. The 1-based handles
 * remain valid until reset and are not addresses into either frame. */
static inline int dvr_temporal_index_find(const DvrTemporalIndex *x,const DvrTemporalTag *t,uint32_t *head) {
    *head=0;
    if(x->failed)return -1;
    DvrTemporalKey k=dvr_temporal_key(t);
    if(!dvr_temporal_key_valid(k))return 0;
    uint32_t hash=dvr_temporal_key_bucket(k);
    for(unsigned p=0;p<DVR_TEMPORAL_PROBES;p++){
        const DvrTemporalBucket *b=&x->bucket[(hash+p)&(DVR_TEMPORAL_BUCKETS-1u)];
        if(!b->head)return 0;
        if(dvr_temporal_key_equal(b->key,k)){*head=b->head;return 1;}
    }
    return 0; /* no entry can have been inserted beyond this probe limit */
}
static inline int dvr_temporal_index_next(const DvrTemporalIndex *x,uint32_t *handle,uint32_t *node) {
    if(x->failed||*handle>x->n)return -1;
    if(!*handle)return 0;
    const DvrTemporalCandidate *c=&x->candidate[*handle-1];
    *node=c->node;*handle=c->next;
    return 1;
}
#endif
