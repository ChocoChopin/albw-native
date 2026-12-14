#ifndef DVR_INDOOR_WORLD_RANGES_H
#define DVR_INDOOR_WORLD_RANGES_H
#include "roomvis_slot.h"
#include "dvr_indoor_world_view.h"
#include <stdio.h>

typedef struct { unsigned meshes,before,after; } DvrWorldRangeStats;

static inline int dvr_world_packet_valid(const DvrVisibility *v){
    if(!v||v->box_enabled>1||v->plane_count>6)return 0;
    if(v->box_enabled)for(unsigned i=0;i<3;i++)
        if(!isfinite(v->box[i])||!isfinite(v->box[i+3])||v->box[i]>v->box[i+3])return 0;
    for(unsigned i=0;i<v->plane_count;i++)for(unsigned j=0;j<4;j++)
        if(!isfinite(v->planes[i][j]))return 0;
    return 1;
}

/* The current producer owns the selected read buffer. The worker may still
 * be updating the other buffer, so never write that buffer or touch its
 * readiness/owner/frame stamps. Reuse the exact native BVH range traversal;
 * the later H3D consumer sees the same owned list and authored node mask.
 * Return 2 for a proven identical synchronous static-model result. */
static inline int dvr_world_refresh_ranges(char *buf,uint32_t model,uint32_t idx,
        const DvrVisibility *view,int synchronous,DvrWorldRangeStats *stats){
    if(!buf||!model||!dvr_world_packet_valid(view)||!RF(buf,0x7c,uint8_t)||RF(buf,0x7d,uint8_t)||
       idx>=rv_count(buf)||idx>=RF(buf,0x84,uint32_t)||!RF(buf,0x88,uint32_t))return 0;
    char *e=rv_slot(buf,idx),*m=GPTR_TO(char,model);
    int result=0;
    func_0010C0B8(e+RV_SLOT_CS);
    if(!RF(buf,0x7c,uint8_t)||RF(buf,0x7d,uint8_t)||!rv_owner_matches(e,model)||
       RF(m,0x13c,uint32_t)!=idx||!(RF(m,0x164,uint32_t)&DVR_WORLD_RANGE))goto done;
    char *h=RP(m,0x50),*r=h?RP(h,8):NULL;
    if(!r)goto done;
    uint32_t n=RF(r,0x44,uint32_t);
    if(!n||n!=RF(r,0x6c,uint32_t)||n!=RF(e,4,uint32_t)||n!=RF(e,0xc,uint32_t)||
       n!=RF(e,0x10,uint32_t)||!RP(r,0x40)||!RP(r,0x68)||!RP(e,0)||!RP(e,8))goto done;
    int skinned=RF(m,0x16b,uint8_t)!=0;
    const char *matrix=m+0x104;
    if(skinned){char *s=RP(m,0x24);matrix=s?RP(s,0x14):NULL;if(!matrix)goto done;}
    if(synchronous&&!skinned&&RF(e,0x4c,uint32_t)==model&&
       !memcmp(buf,view,0x7a)&&!memcmp(e+0x1c,matrix,0x30)){
        if(stats){
            stats->meshes=n;
            for(uint32_t i=0;i<n;i++)stats->before+=RF(RP(e,0x18),i,uint8_t)!=0;
            stats->after=stats->before;
        }
        result=2;goto done;
    }
    /* The owner trailer authenticates the holder; additionally require
     * exact descriptor capacities of its current resource before writing.
     * A changed resource must never overrun an old model-owned allocation. */
    for(uint32_t i=0;i<n;i++){
        char *c=RP(r,0x68)+i*0x1c,*b=RP(e,8)+i*8,*l=RP(e,0)+i*12;
        uint32_t nodes=RF(c,4,uint32_t),f=RF(c,0x14,uint32_t);
        unsigned cap=((f>>1)&255u)+(f&1u);
        if(cap>255||RF(l,4,uint32_t)!=cap||RF(b,4,uint32_t)!=nodes||
           (cap&&!RP(l,0))||(nodes&&(!RP(b,0)||!RP(c,0)||!RP(c,8)))||!RP(c,0x10))goto done;
    }
    float world[12];DvrVisibility current=*view;
    memcpy(world,matrix,sizeof world);
    for(unsigned i=0;i<12;i++)if(!isfinite(world[i]))goto done;
    if(stats){
        stats->meshes=n;
        for(uint32_t i=0;i<n;i++)stats->before+=RF(RP(e,0x18),i,uint8_t)!=0;
    }
    rv_update_view_locked(e,model,world,(float *)&current);
    if(stats)for(uint32_t i=0;i<n;i++)stats->after+=RF(RP(e,0x18),i,uint8_t)!=0;
    result=1;
done:
    func_0010EEE0(e+RV_SLOT_CS);
    return result;
}

/* Explicit capture-window evidence: exact model/shape and native positive
 * index counts. No borrowed descriptor data escapes the owner lock. */
static inline void dvr_world_trace_ranges(char *buf,uint32_t model,uint32_t idx,long frame){
    if(!buf||idx>=rv_count(buf)||idx>=RF(buf,0x84,uint32_t)||!RP(buf,0x88))return;
    char *e=rv_slot(buf,idx);
    func_0010C0B8(e+RV_SLOT_CS);
    if(rv_owner_matches(e,model)&&RF(e,4,uint32_t)==RF(e,0x10,uint32_t)&&RP(e,0)){
        for(uint32_t i=0;i<RF(e,4,uint32_t);i++){
            char *l=RP(e,0)+12*i;
            unsigned count=RF(l,8,uint8_t),cap=RF(l,4,uint32_t);
            if(count>cap||(count&&!RP(l,0)))continue;
            uint64_t indices=0;
            for(unsigned j=0;j<count;j++)indices+=RF(RP(l,0),8*j+4,uint32_t);
            fprintf(stderr,"DVR_INDOOR_WORLD_MESH: f=%ld model=%08x shape=%u ranges=%u indices=%llu hidden=%u\n",
                frame,model,i,count,(unsigned long long)indices,(unsigned)RF(RP(e,0x18),i,uint8_t));
        }
    }
    func_0010EEE0(e+RV_SLOT_CS);
}
#endif
