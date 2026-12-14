/* Native registry lifetime proof, host-only. Caller serializes operations
 * with the existing registry owner and a host-side mutex. No guest-memory
 * dereference, guest layout change, or observation-based identity inference. */
#ifndef DVR_MODEL_LIFETIME_H
#define DVR_MODEL_LIFETIME_H
#include <stdint.h>
#include <string.h>
enum { DVR_MODEL_LIFETIMES=8192, DVR_MODEL_LIFETIME_PROBES=32 };
typedef struct { uint32_t node, owner; uint64_t generation; } DvrModelLifetimeEntry;
typedef struct {
    uint64_t serial;
    DvrModelLifetimeEntry entry[DVR_MODEL_LIFETIMES];
} DvrModelLifetime;
static inline unsigned dvr_model_bucket(uint32_t node) {
    uint32_t h=node>>2;h^=h>>16;h*=0x7feb352du;h^=h>>15;h*=0x846ca68bu;h^=h>>16;
    return h&(DVR_MODEL_LIFETIMES-1u);
}
/* Reset only the observations. Retained packet generations can never
 * alias registrations after load/reset. */
static inline void dvr_model_lifetime_reset(DvrModelLifetime *s) {
    memset(s->entry,0,sizeof s->entry);
}
static inline uint64_t dvr_model_lifetime_register(DvrModelLifetime *s,uint32_t node,uint32_t owner) {
    if(!node || !owner || s->serial==UINT64_MAX) return 0;
    unsigned h=dvr_model_bucket(node);DvrModelLifetimeEntry *available=0;
    for(unsigned i=0;i<DVR_MODEL_LIFETIME_PROBES;i++) {
        DvrModelLifetimeEntry *e=&s->entry[(h+i)&(DVR_MODEL_LIFETIMES-1u)];
        if(e->node==node) {available=e;break;}
        if(!e->owner && !available) available=e;
        if(!e->node) break;
    }
    if(!available) return 0; /* fail closed for this registration */
    *available=(DvrModelLifetimeEntry){node,owner,++s->serial};return available->generation;
}
static inline void dvr_model_lifetime_retire(DvrModelLifetime *s,uint32_t node) {
    if(!node)return;
    unsigned h=dvr_model_bucket(node);
    for(unsigned i=0;i<DVR_MODEL_LIFETIME_PROBES;i++) {
        DvrModelLifetimeEntry *e=&s->entry[(h+i)&(DVR_MODEL_LIFETIMES-1u)];
        if(!e->node)return;
        if(e->node==node){e->owner=0;e->generation=0;return;}
    }
}
static inline uint64_t dvr_model_lifetime_lookup(const DvrModelLifetime *s,uint32_t node,uint32_t owner) {
    if(!node||!owner)return 0;
    unsigned h=dvr_model_bucket(node);
    for(unsigned i=0;i<DVR_MODEL_LIFETIME_PROBES;i++) {
        const DvrModelLifetimeEntry *e=&s->entry[(h+i)&(DVR_MODEL_LIFETIMES-1u)];
        if(!e->node)return 0;
        if(e->node==node)return e->owner==owner?e->generation:0;
    }
    return 0;
}
#endif
