#ifndef DVR_TERRAIN_DRAW_TRACE_H
#define DVR_TERRAIN_DRAW_TRACE_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>

/* Exact queue membership only. The two original draw lists need not have
 * disjoint entries. Never infer coverage from a count or a list name. */
enum { DVR_TERRAIN_TRACE_MAX = 512 };
typedef struct {
    int primary_only, secondary_only, shared, unknown, duplicate;
    int primary_missing, secondary_missing;
} DvrTerrainDrawTrace;
typedef struct {
    uint32_t native_flags, optical_flags;
    unsigned native_passes, optical_passes;
    int native_ok, optical_rejected, resident;
} DvrTerrainSubmitDecision;

/* 00584150's live owner pair: nonzero first word, second word is the
 * actor manager handle. Actor+0x2cc is the native handle (004ECF14). */
static inline int dvr_terrain_player_owner(uint32_t player,uint32_t handle,
        uint32_t pair0,uint32_t pair1){
    return player&&pair0&&pair1==handle;
}

/* Original EU 001DCB9C loads actor+600 and 001DCBA8 calls 0028C090;
 * that controller reads its two model instances at +10/+14. The common
 * actor +7a0/+7a4 fields are not the player's model slots. */
typedef const uint8_t *(*DvrTerrainRead)(uint32_t,size_t);
typedef struct {
    uint32_t controller,models[2];
    int valid;
} DvrTerrainPlayerModels;
static inline DvrTerrainPlayerModels dvr_terrain_player_models(const uint8_t *actor,DvrTerrainRead read){
    DvrTerrainPlayerModels m={0};
    if(!actor)return m; /* caller verified actor through +604 */
    memcpy(&m.controller,actor+0x600,4);
    const uint8_t *p=m.controller?read(m.controller,0x18):NULL;
    if(p){m.valid=1;memcpy(m.models,p+0x10,sizeof m.models);}
    return m;
}

static inline int dvr_terrain_trace_valid(const uint32_t *p,int n){
    return n>=0&&n<=DVR_TERRAIN_TRACE_MAX&&(!n||p);
}
static inline int dvr_terrain_trace_count(const uint32_t *p,int n,uint32_t v){
    int count=0;
    for(int i=0;i<n;i++)count+=p[i]==v;
    return count;
}
static inline int dvr_terrain_trace_classify(DvrTerrainDrawTrace *out,
        const uint32_t *p,int n,const uint32_t *s,int m,const uint32_t *q,int k){
    if(!out||!dvr_terrain_trace_valid(p,n)||!dvr_terrain_trace_valid(s,m)||
       !dvr_terrain_trace_valid(q,k))return 0;
    *out=(DvrTerrainDrawTrace){0};
    for(int i=0;i<k;i++){
        int in_p=q[i]&&dvr_terrain_trace_count(p,n,q[i]);
        int in_s=q[i]&&dvr_terrain_trace_count(s,m,q[i]);
        if(in_p&&in_s)out->shared++;
        else if(in_p)out->primary_only++;
        else if(in_s)out->secondary_only++;
        else out->unknown++;
        if(dvr_terrain_trace_count(q,i,q[i]))out->duplicate++;
    }
    for(int i=0;i<n;i++)out->primary_missing+=!p[i]||!dvr_terrain_trace_count(q,k,p[i]);
    for(int i=0;i<m;i++)out->secondary_missing+=!s[i]||!dvr_terrain_trace_count(q,k,s[i]);
    return 1;
}
#endif
