#include "dvr_stream_semantics.h"
#include <limits.h>
#include <math.h>

typedef struct {
    DvrStreamTransformEndpoint ep;
    DvrCmdLocation location;
    float vsf[RENDER_VS_FLOATS*4];
    DvrStreamGeometryView geometry;
    DvrStreamUVProof uv[DVR_STREAM_UV];
    unsigned draw_flags,draw_unit,draw_count,primitive,geometry_valid;
} Record;
struct DvrStreamSemanticSet {
    Record *record;
    unsigned capacity,count,sealed,overflow;
    DvrCmdTick tick;
    const DvrCmdJournal *journal;
    DvrStreamScopeLookup lookup;
    void *context;
};
static int source_equal(const DvrStreamSourceView *a,const DvrStreamSourceView *b){
    const DvrCmdResourceBinding *x=&a->binding,*y=&b->binding;
    if(!a->generation||a->generation!=b->generation||x->kind!=y->kind||x->source!=y->source||
       x->bytes!=y->bytes||x->flags!=y->flags)return 0;
    if(x->kind==DVR_CMD_RES_VERTEX||x->kind==DVR_CMD_RES_INDEX)
        return x->u.buffer.layout==y->u.buffer.layout&&x->u.buffer.buffer==y->u.buffer.buffer&&
            x->u.buffer.element_count==y->u.buffer.element_count&&x->u.buffer.stride==y->u.buffer.stride&&
            x->u.buffer.dst_offset==y->u.buffer.dst_offset&&x->u.buffer.index_u16==y->u.buffer.index_u16;
    return x->kind==DVR_CMD_RES_H3D_LAYOUT;
}
static int geometry_equal(const Record *a,const Record *b){
    const DvrStreamGeometryView *x=&a->geometry,*y=&b->geometry;
    if(!a->geometry_valid||!b->geometry_valid||a->draw_flags!=b->draw_flags||a->draw_unit!=b->draw_unit||
       a->draw_count!=b->draw_count||a->primitive!=b->primitive||x->used_vertices!=y->used_vertices||
       !source_equal(&x->layout,&y->layout)||!source_equal(&x->index,&y->index))return 0;
    for(unsigned i=0;i<H3D_MAX_VBUF;i++)if((x->used_vertices&(1u<<i))&&!source_equal(&x->vertex[i],&y->vertex[i]))return 0;
    return 1;
}
static int uv_equal(const DvrStreamUVProof *a,const DvrStreamUVProof *b){
    const RTexUnit *x=&a->unit,*y=&b->unit;
    if(!a->levels||a->levels>16||a->levels!=b->levels||x->type||y->type||
       x->addr!=y->addr||x->w!=y->w||x->h!=y->h||x->fmt!=y->fmt||
       x->wrap_s!=y->wrap_s||x->wrap_t!=y->wrap_t||x->mag!=y->mag||x->min!=y->min||
       x->min_level!=y->min_level||x->max_level!=y->max_level||memcmp(x->border,y->border,4)||
       x->lod_bias!=y->lod_bias||a->extra_lod_bias!=b->extra_lod_bias||
       a->force_linear!=b->force_linear||a->tex2_tc1!=b->tex2_tc1||a->flipv!=b->flipv)return 0;
    for(unsigned i=0;i<a->levels;i++){
        const DvrStreamTexLevelProof *p=&a->level[i],*c=&b->level[i];
        if(!p->generation||p->generation!=c->generation||p->source!=c->source||p->bytes!=c->bytes||
           p->flags!=c->flags||p->w!=c->w||p->h!=c->h||p->encoding!=c->encoding)return 0;
    }
    return 1;
}
int dvr_stream_geometry_attribute(const DvrStreamGeometryView *g,unsigned reg,unsigned vertex,float out[4]){
    if(!g||!g->layout.data||!g->layout.generation||reg>=RENDER_MAX_ATTRIBS)return 0;
    const DvrCmdH3dLayout *l=g->layout.data;
    if(l->nattr>RENDER_MAX_ATTRIBS||l->nbuffers>H3D_MAX_VBUF)return 0;
    const H3dAttr *a=NULL;for(unsigned i=0;i<l->nattr;i++)if(l->attr[i].reg==reg){if(a)return 0;a=&l->attr[i];}
    out[0]=out[1]=out[2]=0;out[3]=1;
    if(!a)return 1;
    if(a->fixed){memcpy(out,a->value,4*sizeof(float));return 1;}
    const unsigned sz[]={1,1,2,4};
    unsigned b=l->nbuffers>1&&a->buf<l->nbuffers?a->buf:0;
    unsigned stride=l->nbuffers>1?l->bstride[b]:l->stride;
    if(a->type>3||!a->comps||a->comps>4||!stride||b>=H3D_MAX_VBUF||!(g->used_vertices&(1u<<b)))return 0;
    const DvrStreamSourceView *v=&g->vertex[b];uint64_t off=(uint64_t)vertex*stride+a->offset;
    if(!v->data||!v->generation||v->binding.u.buffer.dst_offset||off>v->binding.bytes||
       (uint64_t)a->comps*sz[a->type]>v->binding.bytes-off)return 0;
    const unsigned char *p=(const unsigned char*)v->data+(size_t)off;
    for(unsigned i=0;i<a->comps;i++,p+=sz[a->type]){
        if(a->type==RATTR_BYTE){int8_t x;memcpy(&x,p,1);out[i]=x;}
        else if(a->type==RATTR_UBYTE)out[i]=*p;
        else if(a->type==RATTR_SHORT){int16_t x;memcpy(&x,p,2);out[i]=x;}
        else memcpy(out+i,p,4);
    }
    return 1;
}
static int add_bone(float x,unsigned *mask){
    /* GLSL int(3*v7) followed by clamp. A non-row-aligned index would
     * reference rows from two matrices and has no admitted bone semantic. */
    float scaled=x*3.f;
    if(!isfinite(scaled)||scaled<0||scaled>57||truncf(scaled)!=scaled)return 0;
    unsigned row=(unsigned)scaled;if(row%3)return 0;*mask|=1u<<(row/3);return 1;
}
int dvr_stream_palette_mask(const DvrStreamState *s,const DvrStreamGeometryView *g,unsigned *out){
    unsigned skin=(unsigned)s->variant&7u;
    int smooth=skin==H3D_SKIN_SS||skin==H3D_SKIN_S2||((skin==H3D_SKIN_ANY||skin==H3D_SKIN_U2)&&(s->bools&2));
    if(!smooth&&!(s->bools&4)){*out=1;return 1;}
    if(!g->layout.data||!g->index.data||!g->index.generation)return 0;
    unsigned n=g->index.binding.u.buffer.element_count,u16=g->index.binding.u.buffer.index_u16!=0,mask=0;
    if(!n||n>(1u<<20)||(uint64_t)n*(u16?2:1)!=g->index.binding.bytes)return 0;
    const unsigned char *ix=g->index.data;
    int four=skin==H3D_SKIN_SS||skin==H3D_SKIN_ANY;
    for(unsigned i=0;i<n;i++){
        unsigned vi=u16?(unsigned)ix[2*i]|(unsigned)ix[2*i+1]<<8:ix[i];float idx[4],w[4];
        if(!dvr_stream_geometry_attribute(g,7,vi,idx)||!add_bone(idx[0],&mask))return 0;
        if(!smooth)continue;
        if(!dvr_stream_geometry_attribute(g,8,vi,w)||!dvr_rt64_finite(w,4)||!add_bone(idx[1],&mask))return 0;
        if(four&&w[2]!=0&&!add_bone(idx[2],&mask))return 0;
        if(four&&(s->bools&(1u<<8))&&w[3]!=0&&!add_bone(idx[3],&mask))return 0;
    }
    *out=mask;return mask!=0;
}
DvrStreamSemanticSet *dvr_stream_semantic_create(unsigned cap,DvrStreamScopeLookup lookup,void *context){
    if(!cap||cap>DVR_RIGID_MATCH_MAX||!lookup)return NULL;
    DvrStreamSemanticSet *s=calloc(1,sizeof *s);if(!s)return NULL;
    s->record=calloc(cap,sizeof *s->record);if(!s->record){free(s);return NULL;}
    s->capacity=cap;s->lookup=lookup;s->context=context;return s;
}
void dvr_stream_semantic_destroy(DvrStreamSemanticSet *s){if(s){free(s->record);free(s);}}
void dvr_stream_semantic_begin(DvrStreamSemanticSet *s,const DvrCmdJournal *j,const DvrCmdTick *t){
    if(s){s->count=s->sealed=s->overflow=0;s->tick=*t;s->journal=j;}
}
void dvr_stream_semantic_end(DvrStreamSemanticSet *s,int success){if(s)s->sealed=success&&!s->overflow;}
void dvr_stream_semantic_draw(DvrStreamSemanticSet *set,const DvrCmdLocation *loc,const DvrStreamState *s,
        const ROp *op,const DvrStreamGeometryView *g,const DvrStreamUVProof uv[DVR_STREAM_UV]){
    if(!set||set->overflow)return;
    DvrStreamSemanticScope scope={0};
    /* Unknown identity cannot match; no expensive record for it. Known but
     * ineligible occurrences ARE kept, so they can expose duplicates. */
    if(!set->lookup(set->context,loc,&scope)||!dvr_rigid_id_valid(scope.id))return;
    if(set->count==set->capacity){set->overflow=1;return;}
    Record *r=&set->record[set->count++];memset(r,0,sizeof *r);
    r->location=*loc;r->ep.id=scope.id;r->ep.palette_layout=scope.palette_layout;
    r->ep.program=s->program;r->ep.variant=s->variant;r->ep.bools=s->bools;
    if(!g||!scope.world_eligible||s->program!=RPROG_H3D_DEFAULT||s->batch_count>=2||
       op->type!=ROP_EXT||op->u.ext.kind!=H3D_DRAW||(op->flags&H3D_DRAW_DVR_SHADOW_RECEIVER)||
       !g->layout.generation||!g->index.generation)return;
    r->geometry=*g;r->geometry.layout.data=r->geometry.index.data=NULL;
    for(unsigned i=0;i<H3D_MAX_VBUF;i++)r->geometry.vertex[i].data=NULL;
    r->draw_flags=op->flags;r->draw_unit=op->unit;r->draw_count=op->u.ext.b;r->primitive=op->u.ext.c;
    r->geometry_valid=1;
    /* Unknown palette mapping blocks skeletal interpolation, not a proven
     * direct UV animation. Rigid nonindexed slot zero needs no mapping ID. */
    if(!dvr_stream_palette_mask(s,g,&r->ep.palette_mask))r->ep.palette_layout=0;
    r->ep.eligible=1;memcpy(r->vsf,s->vsf,sizeof r->vsf);r->ep.vsf=r->vsf;
    memcpy(r->ep.known_rows,s->known_rows,sizeof r->ep.known_rows);
    if(uv)memcpy(r->uv,uv,sizeof r->uv);
}
static int tick_equal(const DvrCmdTick *a,const DvrCmdTick *b){
    return a->tick==b->tick&&a->scene==b->scene&&a->cut==b->cut&&a->time_ns==b->time_ns&&a->base_tick==b->base_tick;
}
void dvr_stream_semantic_matches_release(DvrStreamSemanticMatches *m){
    if(m){free(m->previous);free(m->current);free(m->current_locations);memset(m,0,sizeof *m);}
}
int dvr_stream_semantic_matches(const DvrStreamSemanticSet *p,const DvrStreamSemanticSet *c,const DvrCmdJournal *j,const DvrCmdLease *lease,
        float turn,float translation,DvrStreamSemanticMatches *out){
    if(!out||out->previous||out->current||out->current_locations||!p||!c||!p->sealed||!c->sealed||
       !j||p->journal!=j||c->journal!=j||!p->count||!c->count||!lease||!lease->previous||!lease->current||lease->held_after_loss||
       !tick_equal(&p->tick,&lease->previous->tick)||!tick_equal(&c->tick,&lease->current->tick)||
       c->tick.base_tick||p->tick.tick==UINT64_MAX||c->tick.tick!=p->tick.tick+1||
       p->tick.scene!=c->tick.scene||p->tick.cut!=c->tick.cut||p->tick.time_ns>=c->tick.time_ns||
       !isfinite(turn)||turn<0||!isfinite(translation)||translation<0)return 0;
    out->previous=calloc(p->count,sizeof *out->previous);out->current=calloc(c->count,sizeof *out->current);
    out->current_locations=calloc(c->count,sizeof *out->current_locations);
    DvrRigidMatchScratch *scratch=malloc(sizeof *scratch);uint32_t *map=malloc(c->count*sizeof *map);
    if(!out->previous||!out->current||!out->current_locations||!scratch||!map)goto fail;
    for(unsigned i=0;i<p->count;i++)out->previous[i]=p->record[i].ep;
    for(unsigned i=0;i<c->count;i++){out->current[i]=c->record[i].ep;out->current_locations[i]=c->record[i].location;}
    if(!dvr_stream_match(out->previous,p->count,out->current,c->count,scratch,map,NULL))goto fail;
    unsigned eligible=0;
    for(unsigned i=0;i<c->count;i++){
        if(map[i]==DVR_RIGID_NO_MATCH)continue;
        const Record *a=&p->record[map[i]],*b=&c->record[i];
        if(!geometry_equal(a,b))continue;
        DvrStreamTransformEndpoint *pe=&out->previous[map[i]],*ce=&out->current[i];
        pe->geometry=ce->geometry=(uint64_t)i+1;
        for(unsigned u=0;u<DVR_STREAM_UV;u++)if(uv_equal(&a->uv[u],&b->uv[u]))
            pe->uv_binding[u]=ce->uv_binding[u]=(uint64_t)i*DVR_STREAM_UV+u+1;
        DvrStreamTransformPair pair;
        eligible+=dvr_stream_prepare_transforms(pe,ce,1,turn,translation,&pair)!=0;
    }
    free(scratch);free(map);
    if(!eligible){dvr_stream_semantic_matches_release(out);return 0;}
    out->view=(DvrStreamGlMatches){out->previous,out->current,out->current_locations,p->count,c->count,turn,translation};
    return 1;
fail:
    free(scratch);free(map);dvr_stream_semantic_matches_release(out);return 0;
}
