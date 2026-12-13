/* Draw planning for an EXACT admitted native triangle-list submission.
 * Preserve original indices, winding, native mesh visibility and material.
 * A plan never reconstructs a raw mesh from a culled list. No GPU state is
 * changed here; translucent spans must execute after the opaque world pass,
 * with the original captured per-draw state, depth test and no depth write. */
#ifndef DVR_WALL_INDEX_PLAN_H
#define DVR_WALL_INDEX_PLAN_H
#include "dvr_wall_policy.h"
#include <string.h>

enum { DVR_WALL_MAX_PLANES=32,DVR_WALL_MAX_SOURCE_RANGES=64 };
typedef struct {
    uint64_t offset; /* verified resource-relative index byte offset */
    unsigned count,width,first_triangle;
    const uint8_t *bytes; /* owned immutable original-resource snapshot */
    size_t byte_count;
} DvrWallSourceRange;
typedef struct {
    uint64_t fingerprint; /* hash of original contiguous index bytes */
    unsigned index_count,index_width,plane_count;
    const uint8_t *triangle_plane; /* one audited plane ID per triangle */
} DvrWallIndexAudit;
typedef struct {
    unsigned first,count,plane; /* index offsets, not bytes */
    float opacity;
} DvrWallIndexSpan;
typedef struct {
    unsigned count,opaque_count;
    DvrWallIndexSpan spans[DVR_WALL_MAX_TRIANGLES];
} DvrWallIndexPlan;
enum DvrWallPlanResult {
    DVR_WALL_PLAN_REJECTED=-1,
    DVR_WALL_PLAN_NATIVE=0,
    DVR_WALL_PLAN_SPLIT=1
};

static inline uint64_t dvr_wall_index_fingerprint(const uint8_t *p,size_t n){
    uint64_t h=UINT64_C(14695981039346656037);
    for(size_t i=0;i<n;i++){h^=p[i];h*=UINT64_C(1099511628211);}
    return h;
}

/* Resolve only actual submitted indices. Source identity, allocation and
 * relocation provenance must already have been established independently;
 * equal bytes at an unknown guest offset are insufficient. In particular,
 * never derive offset by masking a live PICA word. Rows can be disjoint;
 * a submission may merge adjacent rows, but may not cross a gap, overlap,
 * width change, partial triangle, or changed byte. */
static inline int dvr_wall_source_map(const DvrWallSourceRange *r,unsigned nr,
        uint64_t offset,unsigned count,unsigned width,const uint8_t *bytes,
        size_t byte_count,int origin_verified,unsigned total_triangles,
        uint16_t *ordinals){
    if(!r||!nr||nr>DVR_WALL_MAX_SOURCE_RANGES||!bytes||!ordinals||
       !origin_verified||!total_triangles||total_triangles>DVR_WALL_MAX_TRIANGLES||
       (width!=1&&width!=2)||!count||count%3||count/3>total_triangles||
       byte_count!=(size_t)count*width||offset>UINT64_MAX-byte_count)return 0;
    for(unsigned i=0;i<nr;i++){
        const DvrWallSourceRange *a=r+i;
        if((a->width!=1&&a->width!=2)||!a->count||a->count%3||
           a->count/3>total_triangles||a->first_triangle>total_triangles-a->count/3||
           !a->bytes||a->byte_count!=(size_t)a->count*a->width||
           a->offset>UINT64_MAX-a->byte_count)return 0;
        for(unsigned j=0;j<i;j++){
            const DvrWallSourceRange *b=r+j;
            if(a->offset<b->offset+b->byte_count&&b->offset<a->offset+a->byte_count)
                return 0;
            if(a->first_triangle<b->first_triangle+b->count/3&&
               b->first_triangle<a->first_triangle+a->count/3)return 0;
        }
    }
    uint16_t mapped[DVR_WALL_MAX_TRIANGLES];
    unsigned n=0;
    uint64_t cursor=offset,end=offset+byte_count;
    while(cursor<end){
        const DvrWallSourceRange *a=NULL;
        for(unsigned i=0;i<nr;i++)
            if(cursor>=r[i].offset&&cursor<r[i].offset+r[i].byte_count){a=r+i;break;}
        if(!a||a->width!=width)return 0;
        size_t delta=(size_t)(cursor-a->offset),span=a->byte_count-delta;
        if(span>end-cursor)span=(size_t)(end-cursor);
        unsigned stride=3*width;
        if(delta%stride||span%stride||!span||
           memcmp(bytes+(size_t)(cursor-offset),a->bytes+delta,span))return 0;
        unsigned first=a->first_triangle+(unsigned)(delta/stride);
        for(unsigned j=0;j<span/stride;j++)mapped[n++]=(uint16_t)(first+j);
        cursor+=span;
    }
    if(n!=count/3)return 0;
    memcpy(ordinals,mapped,n*sizeof(*ordinals));
    return 1;
}

/* `admitted` is not inferred from the hash: the caller must establish the
 * exact live authored instance, resource generation, current room, mesh,
 * node, material, submesh and vertex geometry before attempting this plan.
 * `depth` is plane depth from the shared cyclopean view (larger = farther).
 * Both eyes use one plan and order, while actual per-eye depth tests remain
 * native. Unsupported/partial/reordered draws fall back in their entirety. */
static inline enum DvrWallPlanResult dvr_wall_index_plan(DvrWallIndexPlan *out,
        const DvrWallIndexAudit *a,const uint8_t *indices,size_t bytes,
        unsigned count,unsigned width,int triangle_list,int admitted,
        const float *opacity,const float *depth){
    if(!out)return DVR_WALL_PLAN_REJECTED;
    out->count=out->opaque_count=0;
    if(!admitted||!triangle_list||!a||!a->triangle_plane||!indices||!opacity||!depth||
       (width!=1&&width!=2)||!count||count%3||count/3>DVR_WALL_MAX_TRIANGLES||
       count!=a->index_count||width!=a->index_width||bytes!=(size_t)count*width||
       !a->plane_count||a->plane_count>DVR_WALL_MAX_PLANES||
       dvr_wall_index_fingerprint(indices,bytes)!=a->fingerprint)return DVR_WALL_PLAN_REJECTED;
    for(unsigned p=0;p<a->plane_count;p++)
        if(!isfinite(opacity[p])||opacity[p]<=0.f||opacity[p]>1.f||!isfinite(depth[p]))
            return DVR_WALL_PLAN_REJECTED;
    int fade=0;
    for(unsigned i=0;i<count/3;i++){
        unsigned p=a->triangle_plane[i];
        if(p>=a->plane_count)return DVR_WALL_PLAN_REJECTED;
        fade|=opacity[p]<1.f;
    }
    if(!fade)return DVR_WALL_PLAN_NATIVE;
    /* Keep opaque source order; place transparent spans in stable shared
     * back-to-front plane order. Merge only adjacent original index runs. */
    for(unsigned phase=0;phase<2;phase++){
        for(unsigned i=0;i<count/3;){
            unsigned p=a->triangle_plane[i],first=i++;
            while(i<count/3&&a->triangle_plane[i]==p)i++;
            if((opacity[p]<1.f)!=(phase==1))continue;
            DvrWallIndexSpan span={first*3,(i-first)*3,p,opacity[p]};
            unsigned j=out->count++;
            while(phase&&j>out->opaque_count&&depth[out->spans[j-1].plane]<depth[p]){
                out->spans[j]=out->spans[j-1];--j;
            }
            out->spans[j]=span;
        }
        if(!phase)out->opaque_count=out->count;
    }
    return DVR_WALL_PLAN_SPLIT;
}

/* Source-aligned native list path: build the partition from the submitted
 * span, rather than drawing absent triangles from the full source mesh.
 * Unclassified triangles may be given an explicitly native-opacity plane;
 * no new structural identities are admitted by this function. */
static inline enum DvrWallPlanResult dvr_wall_source_plan(DvrWallIndexPlan *out,
        const DvrWallSourceRange *r,unsigned nr,uint64_t offset,
        const uint8_t *indices,size_t bytes,unsigned count,unsigned width,
        int triangle_list,int origin_verified,int admitted,
        unsigned total_triangles,const uint8_t *source_plane,unsigned plane_count,
        const float *opacity,const float *depth){
    if(!out)return DVR_WALL_PLAN_REJECTED;
    out->count=out->opaque_count=0;
    uint16_t ordinal[DVR_WALL_MAX_TRIANGLES];
    uint8_t map[DVR_WALL_MAX_TRIANGLES];
    if(!admitted||!triangle_list||!source_plane||
       !dvr_wall_source_map(r,nr,offset,count,width,indices,bytes,origin_verified,
                            total_triangles,ordinal))return DVR_WALL_PLAN_REJECTED;
    for(unsigned i=0;i<count/3;i++)map[i]=source_plane[ordinal[i]];
    DvrWallIndexAudit a={dvr_wall_index_fingerprint(indices,bytes),count,width,plane_count,map};
    return dvr_wall_index_plan(out,&a,indices,bytes,count,width,1,1,opacity,depth);
}
#endif
