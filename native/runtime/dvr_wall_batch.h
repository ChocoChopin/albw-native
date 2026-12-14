/* Pure bounded transaction planner for one audited shell and two complete
 * native eye lists. No GL, no guest pointers, no actual draw suppression.
 * The caller MUST hold original native draws until commit and keep each
 * token's actual state/geometry/texture version immutable through execution.
 * Invalid/unsupported transactions leave the whole stereo pair native. */
#ifndef DVR_WALL_BATCH_H
#define DVR_WALL_BATCH_H
#include "dvr_wall_frame.h"

enum { DVR_WALL_BATCH_CAP=256 };
typedef struct {
    uint64_t token; /* host-owned captured native draw, not a guest address */
    unsigned order,first,count,width,plane;
    float opacity,depth;
    int unchanged; /* execute original draw exactly, not a modified span */
} DvrWallBatchDraw;
typedef struct {
    unsigned expected,seen,last_order,opaque_count,deferred_count;
    uint64_t tokens[DVR_WALL_BATCH_CAP];
    uint8_t ordinal_seen[DVR_WALL_MAX_TRIANGLES];
    DvrWallBatchDraw opaque[DVR_WALL_BATCH_CAP];
    DvrWallBatchDraw deferred[DVR_WALL_BATCH_CAP];
} DvrWallBatchEye;
typedef struct {
    DvrWallFrame snapshot;
    DvrWallBatchEye eyes[2];
    unsigned total_triangles;
    int preparing,committed;
} DvrWallBatch;

static inline int dvr_wall_batch_reject(DvrWallBatch *b){
    if(b){b->preparing=b->committed=0;
        for(unsigned e=0;e<2;e++)b->eyes[e].opaque_count=b->eyes[e].deferred_count=0;}
    return 0;
}

/* Both expected counts must come from complete original native lists, not
 * the number of draws that happened to match. Zero for one eye is allowed
 * only if the caller proved that eye's native list has no shell draws. */
static inline int dvr_wall_batch_begin(DvrWallBatch *b,const DvrWallFrame *frame,
        unsigned total_triangles,unsigned left,unsigned right,int full_lists_verified){
    if(!b)return 0;
    memset(b,0,sizeof(*b));
    if(!frame||!frame->valid||!frame->epoch||!frame->shell.generation||
       !frame->shell.resource||frame->count<2||frame->count>DVR_WALL_MAX_PLANES||
       !full_lists_verified||!total_triangles||total_triangles>DVR_WALL_MAX_TRIANGLES||
       left>DVR_WALL_BATCH_CAP||right>DVR_WALL_BATCH_CAP||(!left&&!right))return 0;
    for(unsigned p=0;p<frame->count;p++)
        if(!isfinite(frame->alpha[p])||frame->alpha[p]<=0||frame->alpha[p]>1||
           !isfinite(frame->depth[p]))return 0;
    if(frame->alpha[frame->count-1]!=1.f)return 0;
    b->snapshot=*frame;b->total_triangles=total_triangles;
    b->eyes[0].expected=left;b->eyes[1].expected=right;b->preparing=1;
    return 1;
}

/* Stage actual source-verified native shell draw. Start with one supported
 * opaque world pass: repeated source ordinals or incompatible state reject
 * the pair. Never silently discard a rejected span or synthesize culled
 * triangles. Attached-detail admission needs a separate verified map. */
static inline int dvr_wall_batch_add(DvrWallBatch *b,unsigned eye,uint64_t token,
        unsigned order,uint64_t epoch,uint64_t frame,DvrWallKey owner,
        int complete_immutable_state,const DvrWallSourceRange *ranges,unsigned nr,
        uint64_t offset,const uint8_t *indices,size_t bytes,unsigned count,unsigned width,
        int triangle_list,int origin_verified,const uint8_t *map){
    if(!b||!b->preparing||b->committed)return 0;
    if(eye>1||!token||!complete_immutable_state||!triangle_list||!map||
       !dvr_wall_shell_same(b->snapshot.shell,owner)||epoch!=b->snapshot.epoch||
       frame!=b->snapshot.frame)return dvr_wall_batch_reject(b);
    DvrWallBatchEye *e=b->eyes+eye;
    if(e->seen>=e->expected||(e->seen&&order<=e->last_order))return dvr_wall_batch_reject(b);
    for(unsigned i=0;i<e->seen;i++)if(e->tokens[i]==token)return dvr_wall_batch_reject(b);
    uint16_t ordinals[DVR_WALL_MAX_TRIANGLES];
    if(!dvr_wall_source_map(ranges,nr,offset,count,width,indices,bytes,origin_verified,
                           b->total_triangles,ordinals))return dvr_wall_batch_reject(b);
    for(unsigned i=0;i<count/3;i++){
        unsigned k=ordinals[i];
        if(e->ordinal_seen[k]||map[k]>=b->snapshot.count)return dvr_wall_batch_reject(b);
        e->ordinal_seen[k]=1;
    }
    DvrWallIndexPlan plan;
    enum DvrWallPlanResult kind=dvr_wall_frame_draw(&plan,&b->snapshot,epoch,frame,owner,
        DVR_WALL_SHELL,1,ranges,nr,offset,indices,bytes,count,width,triangle_list,
        origin_verified,b->total_triangles,map);
    if(kind==DVR_WALL_PLAN_REJECTED)return dvr_wall_batch_reject(b);
    unsigned need=kind==DVR_WALL_PLAN_NATIVE?1:plan.count;
    if(need>DVR_WALL_BATCH_CAP-e->opaque_count-e->deferred_count)return dvr_wall_batch_reject(b);
    if(kind==DVR_WALL_PLAN_NATIVE){
        e->opaque[e->opaque_count++]=(DvrWallBatchDraw){token,order,0,count,width,
                                                     b->snapshot.count-1,1.f,0.f,1};
    }else for(unsigned i=0;i<plan.count;i++){
        DvrWallIndexSpan s=plan.spans[i];
        DvrWallBatchDraw d={token,order,s.first,s.count,width,s.plane,
                            s.opacity,b->snapshot.depth[s.plane],0};
        if(i<plan.opaque_count)e->opaque[e->opaque_count++]=d;
        else{
            /* Global order within the complete shell, not per original
             * draw. Both eyes share depths; stable native order on ties. */
            unsigned j=e->deferred_count++;
            while(j&&e->deferred[j-1].depth<d.depth){e->deferred[j]=e->deferred[j-1];j--;}
            e->deferred[j]=d;
        }
    }
    e->last_order=order;e->tokens[e->seen++]=token;return 1;
}

/* Caller verifies the actual pass attachments, flush ordering and complete
 * original lists still held. Recheck generation immediately before either
 * eye begins. No command is executable until this returns success. */
static inline int dvr_wall_batch_commit(DvrWallBatch *b,uint64_t epoch,uint64_t frame,
        DvrWallKey owner,int attachment_order_and_lifetime_verified){
    if(!b||!b->preparing||b->committed)return 0;
    if(!attachment_order_and_lifetime_verified||epoch!=b->snapshot.epoch||
       frame!=b->snapshot.frame||!dvr_wall_shell_same(owner,b->snapshot.shell)||
       b->eyes[0].seen!=b->eyes[0].expected||b->eyes[1].seen!=b->eyes[1].expected)
        return dvr_wall_batch_reject(b);
    if(!b->eyes[0].deferred_count&&!b->eyes[1].deferred_count)
        return dvr_wall_batch_reject(b); /* native fast path */
    b->preparing=0;b->committed=1;return 1;
}
#endif
