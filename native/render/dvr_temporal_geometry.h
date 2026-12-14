/* Exact captured geometry predicate for temporal matching, using normalized
 * InterpDraw packets and frame-owned bytes. Only actual immutable upload
 * generation/range evidence can bypass bytes; no pointer/GL/hash identity
 * shortcut and no actor/lifetime admission. */
#ifndef ALBW_DVR_TEMPORAL_GEOMETRY_H
#define ALBW_DVR_TEMPORAL_GEOMETRY_H

#include <limits.h>
#include <stdint.h>
#include <string.h>
#include "interp.h"
#include "dvr_replay_compare.h"
#include "dvr_replay_range.h"

typedef struct {
    const uint8_t *vertex,*index;
    size_t vlen,ilen;
} DvrCapturedGeometry;

/* Proof copied from the actual immutable upload/range at capture. Stage
 * offset is relative to the owning frame, source offset to the original
 * generation's full allocation. No GL names or source pointers. The caller
 * must never manufacture a nonzero generation for mutable/unproven data. */
typedef struct {
    uint64_t generation;
    uint32_t source_offset,stage_offset,length,kind;
} DvrImmutableSlice;
typedef struct {
    uint64_t generation;
    uint32_t source_offset,count,min,max;
    uint8_t type,valid;
} DvrExactIndexExtrema;
/* Synchronous view into frame-owned proof metadata; multiple attributes
 * can refer to the same captured slice, avoiding per-attribute duplication.
 * No proof pointer is retained by matching. */
typedef struct {
    const DvrImmutableSlice *index,*attr[RENDER_MAX_ATTRIBS];
    DvrExactIndexExtrema extrema;
} DvrGeometryProvenance;
typedef struct {
    DvrReplayCompareStats vertex;
    uint64_t index_compared,index_scanned,index_proven,vertex_proven;
} DvrGeometryWork;

static inline int dvr_immutable_slice_matches(const DvrImmutableSlice *a,
        const DvrImmutableSlice *b,uint32_t kind,uint32_t ao,uint32_t bo,size_t n,
        size_t alen,size_t blen) {
    if(!a||!b||!a->generation||a->generation!=b->generation||
       a->kind!=kind||b->kind!=kind||
       a->stage_offset>alen||a->length>alen-a->stage_offset||
       b->stage_offset>blen||b->length>blen-b->stage_offset||
       ao<a->stage_offset||bo<b->stage_offset)return 0;
    uint32_t ad=ao-a->stage_offset,bd=bo-b->stage_offset;
    if(ad>a->length||n>a->length-ad||bd>b->length||n>b->length-bd)return 0;
    return (uint64_t)a->source_offset+ad==(uint64_t)b->source_offset+bd;
}

/* Preserve ip_temporal_geometry's conservative byte equality on valid
 * captures, but reject malformed metadata before arithmetic/access. The
 * same index stream and basevertex establish the same extrema. The union
 * removes only repeated comparisons of overlapping identically mapped
 * bytes; disabled constants and all other layout checks remain exact. */
static inline int dvr_temporal_geometry_equal_proven(const DvrCapturedGeometry *a,const InterpDraw *x,
        const DvrGeometryProvenance *ap,const DvrCapturedGeometry *b,const InterpDraw *y,
        const DvrGeometryProvenance *bp,DvrGeometryWork *work) {
    if(work)*work=(DvrGeometryWork){0};
    if(!a||!b||!x||!y||x->kind!=INTERP_DRAW_EXT||y->kind!=x->kind||x->prim!=y->prim||
       x->count!=y->count||!x->count||x->count>INT_MAX||x->index_type!=y->index_type||
       (x->index_type!=1&&x->index_type!=2)||x->basevertex!=y->basevertex||
       x->prog_name!=y->prog_name||x->instance_count||y->instance_count||
       x->shadow_receiver||y->shadow_receiver||!a->index||!b->index)return 0;
    uint64_t total=(uint64_t)x->count*x->index_type;
    if(total>SIZE_MAX||x->ioff>a->ilen||total>a->ilen-x->ioff||
       y->ioff>b->ilen||total>b->ilen-y->ioff)return 0;
    const uint8_t *ix=a->index+x->ioff;
    int same_index=ap&&bp&&dvr_immutable_slice_matches(ap->index,bp->index,DVR_RANGE_INDEX,
                      x->ioff,y->ioff,(size_t)total,a->ilen,b->ilen);
    if(same_index){if(work)work->index_proven=total;}
    else{
        if(work)work->index_compared=total;
        if(memcmp(ix,b->index+y->ioff,(size_t)total))return 0;
    }
    uint32_t max=0,min=UINT32_MAX;
    /* Extrema are valid only for the EXACT immutable index upload span,
     * not a subrange. An absent, mismatched or malformed proof takes the
     * actual scan path; generation reuse alone cannot authorize extrema. */
    if(same_index&&ap->index->stage_offset==x->ioff&&bp->index->stage_offset==y->ioff&&
       ap->index->length==total&&bp->index->length==total&&
       ap->extrema.valid&&bp->extrema.valid&&ap->extrema.count==x->count&&
       ap->extrema.generation==ap->index->generation&&bp->extrema.generation==bp->index->generation&&
       ap->extrema.source_offset==ap->index->source_offset&&bp->extrema.source_offset==bp->index->source_offset&&
       bp->extrema.count==y->count&&ap->extrema.type==x->index_type&&bp->extrema.type==y->index_type&&
       ap->extrema.min==bp->extrema.min&&ap->extrema.max==bp->extrema.max&&
       ap->extrema.min<=ap->extrema.max&&ap->extrema.max<=(x->index_type==1?255u:65535u)){
        min=ap->extrema.min;max=ap->extrema.max;
    }else{
        if(work)work->index_scanned=total;
        /* size_t index arithmetic is safe after checking the full extent. */
        for(size_t i=0;i<x->count;i++){
            const uint8_t *p=ix+i*x->index_type;
            uint32_t v=p[0];if(x->index_type==2)v|=(uint32_t)p[1]<<8;
            if(v>max)max=v;
            if(v<min)min=v;
        }
    }
    int64_t first=(int64_t)min+x->basevertex,last=(int64_t)max+x->basevertex;
    if(first<0||last>INT_MAX)return 0;
    static const unsigned widths[]={1,1,2,4};
    DvrReplayCompareSpan spans[RENDER_MAX_ATTRIBS];unsigned n=0;
    for(unsigned i=0;i<RENDER_MAX_ATTRIBS;i++){
        const InterpAttr *u=&x->attr[i],*v=&y->attr[i];
        if(u->enabled!=v->enabled)return 0;
        if(!u->enabled){if(memcmp(u->k,v->k,sizeof u->k))return 0;continue;}
        if(!a->vertex||!b->vertex||u->count!=v->count||u->type!=v->type||
           u->stride!=v->stride||u->type>3||!u->count||u->count>4||
           !u->stride||u->stride>INT_MAX)return 0;
        uint64_t len=(uint64_t)last*u->stride+u->count*widths[u->type];
        if(len>SIZE_MAX||u->offset>a->vlen||len>a->vlen-u->offset||
           v->offset>b->vlen||len>b->vlen-v->offset)return 0;
        if(ap&&bp&&dvr_immutable_slice_matches(ap->attr[i],bp->attr[i],DVR_RANGE_VERTEX,
                                      u->offset,v->offset,(size_t)len,a->vlen,b->vlen)){
            if(work)work->vertex_proven+=len;
        }else spans[n++]=(DvrReplayCompareSpan){u->offset,v->offset,(size_t)len};
    }
    return dvr_replay_compare_ranges(a->vertex,a->vlen,b->vertex,b->vlen,spans,n,work?&work->vertex:NULL);
}

static inline int dvr_temporal_geometry_equal(const DvrCapturedGeometry *a,const InterpDraw *x,
        const DvrCapturedGeometry *b,const InterpDraw *y,DvrReplayCompareStats *stats) {
    DvrGeometryWork work;
    int ok=dvr_temporal_geometry_equal_proven(a,x,NULL,b,y,NULL,stats?&work:NULL);
    if(stats)*stats=work.vertex;
    return ok;
}
#endif
