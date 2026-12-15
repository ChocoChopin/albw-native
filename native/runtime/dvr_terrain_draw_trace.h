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

/* EU 002C3B4C (USA 002C3B70) creates two DrawElements per resource
 * descriptor, in original descriptor order. Their +ac fields link each
 * other; +8c names the model and +90 the exact same mesh. They are two
 * representations of one mesh, not two independent pieces of terrain.
 * 004D033C appends a subsequence of the primary list followed by a
 * subsequence of the secondary list. Require one actual eligible element
 * per original descriptor, never a count-only or mask-only substitute.
 * Unknown class/layout, incomplete, forced, masked, saturated or duplicate
 * submission leaves the resident backing/fallback authoritative. */
enum { DVR_TERRAIN_PAIR_MAX=128 };
static inline int dvr_terrain_pair_opaque(int complete,float alpha){
    return complete&&alpha>=1.f;
}
static inline uint32_t dvr_terrain_word(const uint8_t *p,size_t off){
    uint32_t v;memcpy(&v,p+off,4);return v;
}
static inline uint16_t dvr_terrain_half(const uint8_t *p,size_t off){
    uint16_t v;memcpy(&v,p+off,2);return v;
}
/* Null means proven. Return the first exact failed condition for an opt-in
 * trace; the ordinary admission wrapper uses the very same predicates. */
typedef const uint8_t *(*DvrTerrainPairRead)(const void *,uint32_t,size_t);
static inline const char *dvr_terrain_paired_failure(uint32_t model,
        uint32_t primary_vtable,uint32_t secondary_vtable,
        const uint32_t *q,int count,DvrTerrainPairRead read,const void *context,int *descriptor){
    if(descriptor)*descriptor=-1;
    if(!model||!q||count<1||count>DVR_TERRAIN_PAIR_MAX||
       !primary_vtable||!secondary_vtable||primary_vtable==secondary_vtable)return "pair_arguments";
    const uint8_t *m=read(context,model,0x16c);
    if(!m)return "model_read";
    if(!(dvr_terrain_word(m,0x164)&0x20000000u)||
       dvr_terrain_word(m,0x5c)!=(unsigned)count||
       dvr_terrain_word(m,0x68)!=(unsigned)count)return "model_pair_count";
    const uint8_t *r=read(context,dvr_terrain_word(m,0x50),0xc);
    const uint8_t *h=r?read(context,dvr_terrain_word(r,8),0x8c):NULL;
    if(!h)return "resource_header_read";
    if(dvr_terrain_word(h,0x44)!=(unsigned)count)return "resource_mesh_count";
    uint32_t base=dvr_terrain_word(h,0x40),nodes=dvr_terrain_word(h,0x88);
    if(!base||base>UINT32_MAX-(unsigned)count*0x38||!nodes||nodes>65536)return "resource_layout";
    const uint8_t *meshes=read(context,base,(size_t)count*0x38);
    const uint8_t *mask=read(context,dvr_terrain_word(m,0x28),(nodes+7u)/8u);
    const uint8_t *p=read(context,dvr_terrain_word(m,0x64),(size_t)count*4);
    const uint8_t *s=read(context,dvr_terrain_word(m,0x70),(size_t)count*4);
    if(!meshes)return "mesh_array_read";
    if(!mask)return "node_mask_read";
    if(!p||!s)return "pair_lists_read";
    unsigned char secondary[DVR_TERRAIN_PAIR_MAX];
    int at=0;
    for(int i=0;i<count;i++){
        uint32_t a=dvr_terrain_word(p,4*i),b=dvr_terrain_word(s,4*i);
        const uint8_t *x=read(context,a,0xb0),*y=read(context,b,0xb0);
        uint32_t mesh=base+(unsigned)i*0x38;
        unsigned node=dvr_terrain_half(meshes,0x38*i+4);
        if(descriptor)*descriptor=i;
        if(!x||!y||a==b)return "element_identity";
        if(dvr_terrain_word(x,0)!=primary_vtable||dvr_terrain_word(y,0)!=secondary_vtable)return "element_vtable";
        if(dvr_terrain_word(x,0x8c)!=model||dvr_terrain_word(y,0x8c)!=model)return "element_owner";
        if(dvr_terrain_word(x,0x90)!=mesh||dvr_terrain_word(y,0x90)!=mesh)return "element_descriptor";
        if(dvr_terrain_word(x,0xac)!=b||dvr_terrain_word(y,0xac)!=a)return "element_reciprocal";
        if(node>=nodes)return "node_index";
        if(!(mask[node/8]&(1u<<(node%8))))return "node_masked";
        int first=at<count&&q[at]==a;
        const uint8_t *selected=first?x:y;
        if(selected[0x9c]!=1)return "selected_ineligible";
        if(selected[0x9d])return "selected_forced";
        secondary[i]=!first;
        if(first)at++;
    }
    for(int i=0;i<count;i++)if(secondary[i]){
        if(descriptor)*descriptor=i;
        if(at>=count||q[at++]!=dvr_terrain_word(s,4*i))return "secondary_queue_order";
    }
    if(descriptor)*descriptor=-1;
    return at==count?NULL:"queue_count";
}
static inline int dvr_terrain_paired_coverage(uint32_t model,
        uint32_t primary_vtable,uint32_t secondary_vtable,
        const uint32_t *q,int count,DvrTerrainPairRead read,const void *context){
    return !dvr_terrain_paired_failure(model,primary_vtable,secondary_vtable,q,count,read,context,NULL);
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
