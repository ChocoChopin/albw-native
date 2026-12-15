#include "dvr_stream_semantics.h"
#include "dvr_stream_inventory.h"
#include "dvr_stream_writer_ledger.h"
#include <limits.h>
#include <math.h>

typedef struct {
    DvrStreamTransformEndpoint ep;
    DvrCmdLocation location;
    float vsf[RENDER_VS_FLOATS*4];
    DvrStreamGeometryView geometry;
    DvrStreamUVProof uv[DVR_STREAM_UV];
    unsigned draw_flags,draw_unit,draw_count,primitive,geometry_valid;
    unsigned pass_index,branch;
} Record;
typedef struct {
    DvrStreamSemanticPassReceipt receipt;
    unsigned seen,camera_ok;
    float vsf[RENDER_VS_FLOATS*4];
} Pass;
/* One actual issued consumer. Only original author and stable camera
 * receipts can identify a draw; exact row routing comes from the ledger.
 * No draw order, matrix similarity or shader guess supplies ownership. */
typedef struct {
    DvrRigidId id;
    DvrCmdAuthoredCall author;
    DvrCmdCameraWriter camera;
    DvrStreamGeometryView geometry;
    unsigned nonpalette[3],palette,value[DVR_STREAM_BONES];
    unsigned proof,program,variant,bools,flags,unit,count,primitive;
    RFragState frag;
    float nonpalette_value[RENDER_VS_FLOATS*4];
} WriterDraw;
struct DvrStreamSemanticSet {
    Record *record;
    unsigned capacity,count,sealed,overflow;
    DvrCmdTick tick;
    const DvrCmdJournal *journal;
    DvrStreamScopeLookup lookup;
    void *context;
    unsigned strict,np,nd,seen,invalid,unproved;
    uint64_t seal_ns;
    Pass *pass;
    DvrStreamSemanticDrawReceipt *receipt;
    DvrCmdDrawIssued *issued;
    DvrWriterLedger writers;
    WriterDraw *writer_draw;
    unsigned writer_seen,writer_unknown,writer_invalid,writer_sealed,writer_proved;
};
struct DvrStreamWriterPlan {
    const DvrStreamSemanticSet *current;
    const DvrStreamSemanticSet *previous; /* early transaction: checked predecessor */
    unsigned char *seen;
    DvrWriterLedger replay;
    float (*matrix)[12];
    unsigned *remaining;
    unsigned char *enabled;
    unsigned draw,changed;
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
int dvr_stream_selected_palette(const DvrStreamState *s,const DvrStreamGeometryView *g,
        const DvrCmdDrawIssued *issued,unsigned *out){
    if(!issued||!issued->palette_mask)return dvr_stream_palette_mask(s,g,out);
    unsigned mask=issued->palette_mask,skin=(unsigned)s->variant&7u;
    int smooth=skin==H3D_SKIN_SS||skin==H3D_SKIN_S2||((skin==H3D_SKIN_ANY||skin==H3D_SKIN_U2)&&(s->bools&2));
    if(issued->domain||!issued->ext||s->program!=RPROG_H3D_DEFAULT||mask>>DVR_STREAM_BONES||
       !g||!g->layout.generation||!g->index.generation||(!smooth&&!(s->bools&4)&&mask!=1))return 0;
    *out=mask;return 1;
}
static DvrStreamSemanticSet *create(unsigned cap,DvrStreamScopeLookup lookup,void *context){
    if(!cap||cap>DVR_RIGID_MATCH_MAX)return NULL;
    DvrStreamSemanticSet *s=calloc(1,sizeof *s);if(!s)return NULL;
    s->record=calloc(cap,sizeof *s->record);if(!s->record){free(s);return NULL;}
    s->capacity=cap;s->lookup=lookup;s->context=context;return s;
}
DvrStreamSemanticSet *dvr_stream_semantic_create(unsigned cap,DvrStreamScopeLookup lookup,void *context){
    return lookup?create(cap,lookup,context):NULL;
}
DvrStreamSemanticSet *dvr_stream_semantic_create_observed(unsigned cap){
    DvrStreamSemanticSet *s=create(cap,NULL,NULL);if(!s)return NULL;
    s->strict=1;s->pass=calloc(cap,sizeof *s->pass);s->receipt=calloc(cap,sizeof *s->receipt);
    s->issued=calloc(cap,sizeof *s->issued);
    s->writer_draw=calloc(cap,sizeof *s->writer_draw);
    if(!s->pass||!s->receipt||!s->issued||!s->writer_draw||!dvr_writer_ledger_init(&s->writers,cap*4)){
        dvr_stream_semantic_destroy(s);return NULL;}
    return s;
}
void dvr_stream_semantic_destroy(DvrStreamSemanticSet *s){if(s){dvr_writer_ledger_release(&s->writers);free(s->writer_draw);free(s->issued);free(s->receipt);free(s->pass);free(s->record);free(s);}}
void dvr_stream_semantic_begin(DvrStreamSemanticSet *s,const DvrCmdJournal *j,const DvrCmdTick *t){
    if(s){s->count=s->sealed=s->overflow=s->np=s->nd=s->seen=s->unproved=0;s->invalid=s->strict||!j||!t;
        s->writer_seen=s->writer_unknown=s->writer_invalid=s->writer_sealed=s->writer_proved=0;
        dvr_writer_ledger_begin(&s->writers);
        s->tick=t?*t:(DvrCmdTick){0};s->journal=j;s->seal_ns=0;}
}
static int cursor_equal(DvrCmdCursor a,DvrCmdCursor b){return a.kind==b.kind&&a.segment==b.segment&&a.offset==b.offset;}
static int location_equal(const DvrCmdLocation *a,const DvrCmdLocation *b){
    return a->occurrence==b->occurrence&&a->parent==b->parent&&a->source==b->source&&
        a->world==b->world&&a->camera==b->camera&&a->pass==b->pass&&a->kind==b->kind&&
        a->flags==b->flags&&cursor_equal(a->at,b->at)&&cursor_equal(a->caller,b->caller);
}
static int cursor_order(const void *a,const void *b){
    const DvrCmdLocation *x=a,*y=b;
#define CMP(field) do {if(x->field!=y->field)return x->field<y->field?-1:1;} while(0)
    CMP(occurrence);CMP(at.kind);CMP(at.segment);CMP(at.offset);
#undef CMP
    return 0;
}
struct DvrStreamInventory {
    unsigned capacity;
    DvrStreamSemanticDrawReceipt *draw;
    DvrStreamSemanticPassReceipt *pass;
    DvrCmdLocation *key;
    DvrStreamInventoryAudit audit;
    int audited;
};
DvrStreamInventory *dvr_stream_inventory_create(unsigned capacity){
    if(!capacity||capacity>DVR_RIGID_MATCH_MAX)return NULL;
    DvrStreamInventory *a=calloc(1,sizeof *a);if(!a)return NULL;
    a->capacity=capacity;a->draw=calloc(capacity,sizeof *a->draw);a->key=calloc(capacity,sizeof *a->key);
    a->pass=calloc(capacity,sizeof *a->pass);
    if(!a->draw||!a->key||!a->pass){dvr_stream_inventory_destroy(a);return NULL;}
    return a;
}
void dvr_stream_inventory_destroy(DvrStreamInventory *a){
    if(a){free(a->pass);free(a->key);free(a->draw);free(a);}
}
static int inline_event(const DvrCmdFrame *f,const DvrCmdEvent *e,void *out,size_t size){
    if(e->version.generation||e->size!=size||e->offset>f->byte_count||size>f->byte_count-e->offset)return 0;
    memcpy(out,f->bytes+e->offset,size);return 1;
}
/* A producer-written direct event reference is the only join to an original
 * author. Do not search neighboring commands or infer a matching submesh. */
static int inventory_author(const DvrCmdFrame *f,unsigned before,uint64_t request,
        const DvrCmdDrawIssued *d,const DvrCmdLocation *l,DvrRigidId *out){
    if(!d->author_event||d->author_event>before)return 0;
    const DvrCmdEvent *e=f->events+d->author_event-1;
    DvrCmdObservation o;
    if(e->location.kind!=DVR_CMD_OBSERVATION||e->location.occurrence!=d->author_occurrence||
       !cursor_equal(e->location.at,d->author_at)||!inline_event(f,e,&o,sizeof o)||
       o.flags||o.request!=request)return 0;
    if(o.kind==DVR_CMD_OBS_AUTHORED_RANGE){
        const DvrCmdAuthoredRange *r=&o.u.range_author;
        if(!dvr_cmd_authored_range_valid(r)||r->branch!=d->branch||!d->indexed||!d->ext||d->instances||
           d->count!=r->index_count||d->index_u16!=(r->index_word>>31)||d->primitive!=RPRIM_TRIANGLES||
           l->occurrence!=d->author_occurrence||!cursor_equal(l->at,d->author_at)||
           l->at.kind!=DVR_CMD_CURSOR_RAW||l->source>UINT64_MAX-l->at.offset||
           e->location.source!=l->source+l->at.offset)return 0;
        *out=(DvrRigidId){.lifetime=r->lifetime,.owner=r->owner,.mesh=r->mesh,.material=r->material,
            .kind=2,.submesh=((uint64_t)r->index_word<<32)|r->index_count};return 1;
    }
    if(o.kind!=DVR_CMD_OBS_AUTHORED_CALL||
       o.u.authored.branch!=d->branch||l->parent!=d->author_occurrence||
       !cursor_equal(l->caller,d->author_at)||l->at.kind!=DVR_CMD_CURSOR_DECODED||
       l->source!=o.u.authored.blob||!dvr_cmd_authored_call_owner_valid(&o.u.authored)||
       !o.u.authored.mesh||!o.u.authored.node||!o.u.authored.submesh||!o.u.authored.kind||
       !o.u.authored.bytes||o.u.authored.palette_count>20)return 0;
    *out=(DvrRigidId){.lifetime=o.u.authored.lifetime,.owner=o.u.authored.owner,.mesh=o.u.authored.mesh,
        .material=o.u.authored.material,.kind=o.u.authored.kind,.submesh=o.u.authored.submesh};return 1;
}
static void inventory_abandon(DvrStreamInventory *a,unsigned first,unsigned n){
    for(unsigned i=first;i<n;i++){
        DvrCmdLocation at=a->draw[i].at;
        a->draw[i]=(DvrStreamSemanticDrawReceipt){.at=at,.pass_index=UINT_MAX,.branch=DVR_SEM_UNPROVED};
    }
}
/* Join already-authored identities and original closed pass membership.
 * Identity is not eligibility: independent-use and camera-dependency
 * authority still require their respective original writer contracts. */
int dvr_stream_inventory_read(void *context,const DvrCmdJournal *j,const DvrCmdFrame *f,DvrDesktopInventory *out){
    DvrStreamInventory *a=context;
    if(a){a->audited=0;a->audit=(DvrStreamInventoryAudit){0};}
    if(!out)return 0;
    *out=(DvrDesktopInventory){0};
    if(!a||!j||!f||f->flags||!f->tick.tick||f->seal_ns<f->tick.time_ns||!f->events||!f->bytes)return 0;
    uint64_t request=0,last_camera=0,active_camera=0;unsigned request_kind=0,n=0,np=0,first=0,camera_event=0,writers=0;
    DvrCmdCameraWriter group={0};DvrCmdLocation projection={0};unsigned pending=0,draws=0,authors=0;
    DvrStreamInventoryAudit audit={0};
    for(unsigned i=0;i<f->event_count;i++){
        const DvrCmdEvent *e=f->events+i;const DvrCmdLocation *l=&e->location;
        if(l->kind==DVR_CMD_REQUEST){
            DvrCmdGraphicsRequest q;
            if(request||!l->occurrence||!inline_event(f,e,&q,sizeof q)||
               q.kind<DVR_CMD_REQ_COMMAND||q.kind>DVR_CMD_REQ_DISPLAY_UNREGISTER)return 0;
            request=l->occurrence;request_kind=q.kind;
            if(q.kind!=DVR_CMD_REQ_COMMAND){if(active_camera)inventory_abandon(a,first,n);active_camera=0;pending=0;draws=authors=camera_event=0;}
            continue;
        }
        if(l->kind!=DVR_CMD_OBSERVATION)continue;
        DvrCmdObservation o;
        if(!inline_event(f,e,&o,sizeof o)||o.request!=request)return 0;
        if(o.kind==DVR_CMD_OBS_TRANSFORM_WRITER){
            if(!request||request_kind!=DVR_CMD_REQ_COMMAND||o.flags!=DVR_CMD_OBS_EXECUTED||
               l->at.kind!=DVR_CMD_CURSOR_RAW||!l->occurrence||!l->source||!dvr_cmd_transform_writer_valid(&o.u.transform_writer))return 0;
            ++writers;continue;
        }
        if(o.kind==DVR_CMD_OBS_REQUEST_END){
            if(!request||o.u.surface.value!=request_kind)return 0;
            request=0;request_kind=0;pending=0;continue;
        }
        if(o.kind==DVR_CMD_OBS_CAMERA_WRITER){
            const DvrCmdCameraWriter *w=&o.u.camera_writer;
            if(!request||request_kind!=DVR_CMD_REQ_COMMAND||o.flags!=DVR_CMD_OBS_EXECUTED||
               l->at.kind!=DVR_CMD_CURSOR_RAW||!l->occurrence||!l->source||!dvr_cmd_camera_writer_valid(w))return 0;
            if(w->part==DVR_CMD_CAMERA_PROJECTION){
                if(w->generation<=last_camera)return 0;
                if(active_camera)inventory_abandon(a,first,n);
                group=*w;projection=*l;last_camera=w->generation;pending=1;active_camera=0;draws=authors=camera_event=0;
            }else{
                if(!pending||!dvr_cmd_camera_same_group(&group,w)||l->occurrence!=projection.occurrence||
                   l->at.segment!=projection.at.segment||l->at.offset!=(uint64_t)projection.at.offset+8||
                   projection.source>UINT64_MAX-8||l->source!=projection.source+8)return 0;
                active_camera=w->generation;pending=0;first=n;camera_event=i+1;++audit.paired_cameras;
            }
            continue;
        }
        if(o.kind==DVR_CMD_OBS_PASS_END){
            const DvrCmdPassEnd *p=&o.u.pass_end;
            if(request||pending||o.flags!=DVR_CMD_OBS_EXECUTED||l->source||!l->occurrence||l->parent||l->flags||
               l->at.kind||l->at.segment||l->at.offset||l->caller.kind||l->caller.segment||l->caller.offset||
               !active_camera||p->generation!=active_camera||p->renderer!=group.renderer||
               p->role!=group.role||p->eye!=group.eye||p->draws!=draws||
               p->renderer_lifetime!=group.renderer_lifetime||p->pass_lifetime!=group.pass_lifetime||
               p->camera_lifetime!=group.camera_lifetime||p->projection_lifetime!=group.projection_lifetime)return 0;
            ++audit.closed_passes;audit.closed_draws+=draws;audit.authored_closed_draws+=authors;
            audit.pass_missing_author+=draws!=authors;
            audit.pass_missing_lifetime+=!group.renderer_lifetime||!group.pass_lifetime||
                !group.camera_lifetime||!group.projection_lifetime;
            audit.pass_other_eye+=group.eye!=0;
            audit.pass_empty+=!draws;
            /* All actual draws of this stable pass must have authored
             * membership. Partial pass authority cannot hide unknown draws. */
            int stable=draws&&draws==authors&&group.renderer_lifetime&&group.pass_lifetime&&
                group.camera_lifetime&&group.projection_lifetime&&!group.eye&&f->tick.scene&&np<a->capacity;
            for(unsigned k=first;k<n&&stable;k++)if(a->draw[k].branch==DVR_SEM_UNPROVED||
                a->draw[k].at.world!=f->tick.scene){++audit.pass_membership;stable=0;}
            for(unsigned k=0;k<np&&stable;k++)if(a->pass[k].pass==group.pass_lifetime){++audit.pass_duplicate;stable=0;}
            if(stable){
                a->pass[np++]=(DvrStreamSemanticPassReceipt){.world=f->tick.scene,.pass=group.pass_lifetime,
                    .camera=group.camera_lifetime,.projection_space=group.projection_lifetime,.draw_count=draws};
                ++audit.stable_passes;audit.stable_draws+=draws;
            }else inventory_abandon(a,first,n);
            active_camera=0;draws=authors=camera_event=0;continue;
        }
        if(o.kind==DVR_CMD_OBS_TARGET||o.kind==DVR_CMD_OBS_TRANSFER||o.kind==DVR_CMD_OBS_SCANOUT){
            if(active_camera)inventory_abandon(a,first,n);
            active_camera=0;pending=0;draws=authors=camera_event=0;
        }
        if(o.kind!=DVR_CMD_OBS_DRAW_ISSUED)continue;
        const DvrCmdDrawIssued *d=&o.u.draw;
        if(!request||request_kind!=DVR_CMD_REQ_COMMAND||n==a->capacity||!l->occurrence||!l->source||
           o.flags!=DVR_CMD_OBS_EXECUTED||!d->count||d->count>INT_MAX||d->primitive>2||
           d->ext>1||d->indexed>1||d->index_u16>1||(d->ext&&!d->indexed)||
           (!d->indexed&&d->index_u16)||d->domain>DVR_CMD_DRAW_RECT_LAYOUT||
           (d->domain&&(d->ext||d->indexed||d->primitive!=RPRIM_TRIANGLES||d->count%6||d->branch))||
           (d->instances?(!d->ext||d->instances<2||d->instances>INT_MAX||!d->instance_key||!d->instance_generation):
               (d->instance_key||d->instance_generation)))return 0;
        DvrCmdLocation at=*l;
        if(at.at.kind==DVR_CMD_CURSOR_RAW)at.kind=DVR_CMD_RANGE;
        else if(at.at.kind==DVR_CMD_CURSOR_DECODED&&!at.at.segment)at.kind=DVR_CMD_BLOB;
        else return 0;
        if(d->branch>DVR_CMD_BRANCH_OTHER_WORLD||
           (d->branch?(!d->author_occurrence||!d->author_event||d->author_at.kind!=DVR_CMD_CURSOR_RAW):
             (d->author_occurrence||d->author_event||d->author_at.kind||d->author_at.segment||d->author_at.offset)))return 0;
        DvrRigidId author={0};
        if(d->branch&&!inventory_author(f,i,request,d,l,&author))return 0;
        DvrStreamSemanticDrawReceipt receipt={.at=at,.pass_index=UINT_MAX,.branch=DVR_SEM_UNPROVED};
        if(d->camera_writer){
            if(d->camera_writer!=active_camera||!camera_event||d->camera_event!=camera_event)return 0;
            ++draws;if(d->branch)++authors;
            if(d->branch&&group.pass_lifetime&&!group.eye){
                /* Original submesh index is resource-authored, not draw order;
                 * the later executor also requires exact geometry versions. */
                receipt.scope.id=author;receipt.scope.id.pass=group.pass_lifetime;
                receipt.pass_index=np;receipt.branch=d->branch;
            }
        }else{
            if(d->camera_event)return 0;
            if(active_camera)inventory_abandon(a,first,n);
            active_camera=0;draws=authors=camera_event=0;
        }
        ++audit.branch[d->branch];if(d->branch)++audit.authored_draws;
        if(d->domain==DVR_CMD_DRAW_RECT_LAYOUT){++audit.rect_layout;audit.rect_in_camera+=!!d->camera_writer;}
        else if(!d->branch)++audit.unknown[!!d->camera_writer][d->ext];
        a->key[n]=at;
        a->draw[n++]=receipt;
    }
    if(request||!n)return 0;
    if(active_camera)inventory_abandon(a,first,n);
    qsort(a->key,n,sizeof *a->key,cursor_order);
    for(unsigned i=1;i<n;i++)if(!cursor_order(a->key+i-1,a->key+i))return 0;
    audit.issued=n;audit.unproved_draws=n-audit.stable_draws;a->audit=audit;a->audited=1;
    out->draws=a->draw;out->draw_count=n;out->passes=np?a->pass:NULL;out->pass_count=np;out->transform_writers=writers;return 1;
}
int dvr_stream_inventory_audit(const DvrStreamInventory *a,DvrStreamInventoryAudit *out){
    if(!out)return 0;
    *out=(DvrStreamInventoryAudit){0};if(!a||!a->audited)return 0;
    *out=a->audit;return 1;
}
int dvr_stream_inventory_latest_ticket(DvrCmdJournal *j,DvrDesktopEndpointTicket *out){
    if(!out)return 0;
    *out=(DvrDesktopEndpointTicket){0};
    DvrCmdLease l=DVR_CMD_LEASE_INIT;
    if(!j||!dvr_cmd_acquire(j,&l))return 0;
    int ok=l.current&&!l.held_after_loss&&!l.current->flags&&l.current->tick.tick&&
        l.current->seal_ns>=l.current->tick.time_ns;
    if(ok)*out=(DvrDesktopEndpointTicket){.tick=l.current->tick,.seal_ns=l.current->seal_ns};
    dvr_cmd_release(j,&l);return ok;
}
/* Inventory membership is tied to the complete in-band issued draw stream,
 * in actual execution order. An external author receipt may add authority
 * but cannot replace, omit or invent a command occurrence. The normal GL
 * executor independently validates each operation and its selected version. */
static int issued_inventory(DvrStreamSemanticSet *s,const DvrCmdFrame *f,
        const DvrStreamSemanticDrawReceipt *d,unsigned nd){
    unsigned n=0;
    if(!f->bytes)return 0;
    for(unsigned i=0;i<f->event_count;i++){
        const DvrCmdEvent *e=f->events+i;
        if(e->location.kind!=DVR_CMD_OBSERVATION)continue;
        DvrCmdObservation o;
        if(e->version.generation||e->size!=sizeof o||e->offset>f->byte_count||e->size>f->byte_count-e->offset)return 0;
        memcpy(&o,f->bytes+e->offset,sizeof o);
        if(o.kind!=DVR_CMD_OBS_DRAW_ISSUED)continue;
        DvrCmdLocation at=e->location;
        if(at.at.kind==DVR_CMD_CURSOR_RAW)at.kind=DVR_CMD_RANGE;
        else if(at.at.kind==DVR_CMD_CURSOR_DECODED)at.kind=DVR_CMD_BLOB;
        else return 0;
        if(n>=nd||o.flags!=DVR_CMD_OBS_EXECUTED||!o.request||!o.u.draw.count||!location_equal(&at,&d[n].at))return 0;
        s->issued[n++]=o.u.draw;
    }
    return n==nd;
}
static int same_issued(const DvrCmdDrawIssued *a,const DvrCmdDrawIssued *b){
    return a&&b&&a->instance_key==b->instance_key&&a->instance_generation==b->instance_generation&&
        a->count==b->count&&a->instances==b->instances&&a->primitive==b->primitive&&
        a->indexed==b->indexed&&a->index_u16==b->index_u16&&a->ext==b->ext&&
        a->camera_writer==b->camera_writer&&a->author_occurrence==b->author_occurrence&&
        a->author_event==b->author_event&&a->camera_event==b->camera_event&&
        a->palette_mask==b->palette_mask&&a->domain==b->domain&&
        cursor_equal(a->author_at,b->author_at)&&a->branch==b->branch;
}
int dvr_stream_semantic_begin_observed(DvrStreamSemanticSet *s,const DvrCmdJournal *j,const DvrCmdFrame *f,
        const DvrStreamSemanticPassReceipt *p,unsigned np,const DvrStreamSemanticDrawReceipt *d,unsigned nd){
    if(!s)return 0;
    dvr_stream_semantic_begin(s,j,f?&f->tick:NULL);
    if(!s->strict){s->invalid=1;return 0;}
    if(!j||!f||f->flags||!f->tick.tick||!f->event_count||!f->events||f->seal_ns<f->tick.time_ns||
       !nd||(np&&!p)||!d||np>s->capacity||nd>s->capacity)return 0;
    s->np=np;s->nd=nd;s->seal_ns=f->seal_ns;
    for(unsigned i=0;i<np;i++){
        if(!p[i].world||!p[i].pass||!p[i].camera||!p[i].projection_space||!p[i].draw_count||
           p[i].draw_count>nd||p[i].camera_coverage&~DVR_SEM_DIRECT_CAMERA_CLOSED)return 0;
        for(unsigned k=0;k<i;k++)if(p[k].pass==p[i].pass)return 0;
        s->pass[i]=(Pass){.receipt=p[i],.camera_ok=p[i].camera_coverage==DVR_SEM_DIRECT_CAMERA_CLOSED};
    }
    DvrCmdLocation *keys=malloc(nd*sizeof *keys);if(!keys)return 0;
    int ok=1;
    for(unsigned i=0;i<nd&&ok;i++){
        const DvrStreamSemanticDrawReceipt *r=d+i;const DvrCmdLocation *a=&r->at;
        keys[i]=*a;
        if(!a->occurrence||!a->source||
           (a->at.kind!=DVR_CMD_CURSOR_RAW&&a->at.kind!=DVR_CMD_CURSOR_DECODED)||
           (a->at.kind==DVR_CMD_CURSOR_DECODED&&a->at.segment)||
           r->branch>DVR_SEM_INDEPENDENT_NONWORLD||r->flags&~DVR_SEM_SINGLE_WORLD){ok=0;break;}
        if(r->branch==DVR_SEM_UNPROVED||r->branch==DVR_SEM_INDEPENDENT_NONWORLD){
            const DvrRigidId zero={0};
            if(r->pass_index!=UINT_MAX||r->flags||r->scope.world_eligible||r->scope.palette_layout||
               dvr_rigid_id_compare(&r->scope.id,&zero))ok=0;
            if(r->branch==DVR_SEM_UNPROVED)s->unproved=1;
            continue;
        }
        if(r->pass_index>=np||!dvr_rigid_id_valid(r->scope.id)||r->scope.id.eye){ok=0;break;}
        Pass *q=s->pass+r->pass_index;
        if(r->scope.id.pass!=q->receipt.pass||(a->world&&a->world!=q->receipt.world)||
           (a->camera&&a->camera!=q->receipt.camera)||(a->pass&&a->pass!=q->receipt.pass)||
           (r->scope.world_eligible&&(r->branch!=DVR_SEM_OPAQUE||r->flags!=DVR_SEM_SINGLE_WORLD))||
           ++q->seen>q->receipt.draw_count)ok=0;
    }
    if(ok){qsort(keys,nd,sizeof *keys,cursor_order);for(unsigned i=1;i<nd;i++)if(!cursor_order(keys+i-1,keys+i))ok=0;}
    free(keys);
    for(unsigned i=0;i<np;i++){
        if(s->pass[i].seen!=s->pass[i].receipt.draw_count)ok=0;
        s->pass[i].seen=0;
    }
    if(!ok||!issued_inventory(s,f,d,nd))return 0;
    memcpy(s->receipt,d,nd*sizeof *d);s->invalid=0;return 1;
}
void dvr_stream_semantic_end(DvrStreamSemanticSet *s,int success){
    if(!s)return;
    if(s->strict){
        if(s->seen!=s->nd)s->invalid=1;
        for(unsigned i=0;i<s->np;i++)if(s->pass[i].seen!=s->pass[i].receipt.draw_count)s->invalid=1;
    }
    s->sealed=success&&!s->overflow&&!s->invalid&&!s->unproved;
    s->writer_sealed=success&&s->strict&&!s->invalid&&!s->overflow&&!s->writer_invalid&&
        !s->writers.overflow&&s->writer_seen==s->nd&&s->writer_proved&&!s->writer_unknown;
}
/* The camera receipt is separate from occurrence authority. A direct view
 * change is conservative even with whole-pass coverage: require actual
 * H3D default draws and identical authored camera rows throughout the pass.
 * The producer/adapter must separately prove the non-draw dependencies. */
static void pass_draw(Pass *p,const DvrStreamState *s,const ROp *op){
    ++p->seen;
    if(!p->camera_ok)return;
    if(s->program!=RPROG_H3D_DEFAULT||s->batch_count>=2||op->type!=ROP_EXT||op->u.ext.kind!=H3D_DRAW||
       (op->flags&H3D_DRAW_DVR_SHADOW_RECEIVER)||((s->variant>>3)&3)!=H3D_LIGHT_NL||
       (s->known_rows[2]&0x1fc00000u)!=0x1fc00000u||!dvr_rt64_finite(s->vsf+86*4,28)){
        p->camera_ok=0;return;
    }
    /* Normals/generated coordinates may need camera-dependent replacement.
     * For now only admit direct UV for actually selected texture units. */
    for(unsigned i=0;i<3;i++)if((s->tex_enable&(1u<<i))&&!(s->bools&(1u<<(9+i)))){p->camera_ok=0;return;}
    if(p->seen==1)memcpy(p->vsf+86*4,s->vsf+86*4,28*sizeof(float));
    else if(memcmp(p->vsf+86*4,s->vsf+86*4,28*sizeof(float)))p->camera_ok=0;
}
void dvr_stream_semantic_draw(DvrStreamSemanticSet *set,const DvrCmdLocation *loc,const DvrStreamState *s,
        const ROp *op,const DvrStreamGeometryView *g,const DvrStreamUVProof uv[DVR_STREAM_UV],const DvrCmdDrawIssued *issued){
    if(!set||set->overflow||set->invalid)return;
    DvrStreamSemanticScope scope={0};
    /* Unknown identity cannot match; no expensive record for it. Known but
     * ineligible occurrences ARE kept, so they can expose duplicates. */
    unsigned pass_index=UINT_MAX,branch=0;
    if(set->strict){
        if(!loc||!s||!op||set->seen>=set->nd||!location_equal(loc,&set->receipt[set->seen].at)||
           !same_issued(issued,&set->issued[set->seen])){
            set->invalid=1;return;
        }
        const DvrStreamSemanticDrawReceipt *r=set->receipt+set->seen++;
        if(r->branch==DVR_SEM_UNPROVED||r->branch==DVR_SEM_INDEPENDENT_NONWORLD)return;
        scope=r->scope;pass_index=r->pass_index;branch=r->branch;
        pass_draw(set->pass+pass_index,s,op);
        if(r->branch!=DVR_SEM_OPAQUE)set->pass[pass_index].camera_ok=0;
    }else if(!set->lookup(set->context,loc,&scope)||!dvr_rigid_id_valid(scope.id))return;
    if(set->count==set->capacity){set->overflow=1;return;}
    Record *r=&set->record[set->count++];memset(r,0,sizeof *r);
    r->location=*loc;r->ep.id=scope.id;r->ep.palette_layout=scope.palette_layout;
    r->pass_index=pass_index;r->branch=branch;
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
    if(!dvr_stream_selected_palette(s,g,issued,&r->ep.palette_mask))r->ep.palette_layout=0;
    r->ep.eligible=1;memcpy(r->vsf,s->vsf,sizeof r->vsf);r->ep.vsf=r->vsf;
    memcpy(r->ep.known_rows,s->known_rows,sizeof r->ep.known_rows);
    if(uv)memcpy(r->uv,uv,sizeof r->uv);
}
void dvr_stream_semantic_camera_inhibit_last(DvrStreamSemanticSet *s){
    if(!s||!s->strict||s->invalid||!s->seen)return;
    unsigned p=s->receipt[s->seen-1].pass_index;
    if(p<s->np)s->pass[p].camera_ok=0;
}
static int tick_equal(const DvrCmdTick *a,const DvrCmdTick *b){
    return a->tick==b->tick&&a->scene==b->scene&&a->cut==b->cut&&a->time_ns==b->time_ns&&a->base_tick==b->base_tick;
}
int dvr_stream_semantic_ready(const DvrStreamSemanticSet *s,const DvrCmdJournal *j,
        const DvrCmdTick *t,uint64_t seal_ns){
    return s&&s->strict&&((s->sealed&&s->count)||s->writer_sealed)&&j&&s->journal==j&&t&&
        tick_equal(&s->tick,t)&&s->seal_ns==seal_ns;
}
/* Exact observed continuity, independent of the matcher's semantic IDs.
 * The normal executor must also have accepted BOTH endpoint states before
 * sealing their inventories. This check cannot establish a GL predecessor. */
static int observed_link(const DvrCmdFrame *p,const DvrCmdFrame *c){
    if(p->flags||c->flags||c->tick.base_tick!=p->tick.tick||!c->event_count||!c->events||!c->bytes||
       p->seal_ns<p->tick.time_ns||p->seal_ns>c->tick.time_ns||c->seal_ns<c->tick.time_ns)return 0;
    const DvrCmdEvent *e=c->events;const DvrCmdLocation *l=&e->location;
    if(l->kind!=DVR_CMD_OBSERVATION||l->occurrence!=1||l->parent||l->source||l->flags||
       l->at.kind||l->at.segment||l->at.offset||l->caller.kind||l->caller.segment||l->caller.offset||
       e->version.generation||e->size!=sizeof(DvrCmdObservation)||e->offset>c->byte_count||e->size>c->byte_count-e->offset)return 0;
    DvrCmdObservation o;memcpy(&o,c->bytes+e->offset,sizeof o);
    return o.kind==DVR_CMD_OBS_CONTINUITY&&!o.request&&o.flags==DVR_CMD_OBS_CONTINUITY_COVERED&&
        o.u.continuity.mutation_epoch&&o.u.continuity.previous_seal_ns==p->seal_ns&&
        tick_equal(&o.u.continuity.previous,&p->tick)&&tick_equal(&o.u.continuity.current,&c->tick);
}
static int endpoint_pair(const DvrStreamSemanticSet *p,const DvrStreamSemanticSet *c,const DvrCmdJournal *j,const DvrCmdLease *lease){
    if(!p||!c||!p->sealed||!c->sealed||p->strict!=c->strict||!j||p->journal!=j||c->journal!=j||
       !p->count||!c->count||!lease||!lease->previous||!lease->current||lease->held_after_loss||
       lease->previous->flags||lease->current->flags||
       !tick_equal(&p->tick,&lease->previous->tick)||!tick_equal(&c->tick,&lease->current->tick)||
       p->tick.tick==UINT64_MAX||c->tick.tick!=p->tick.tick+1||p->tick.scene!=c->tick.scene||
       p->tick.cut!=c->tick.cut||p->tick.time_ns>=c->tick.time_ns)return 0;
    if(!p->strict)return !c->tick.base_tick;
    return p->seal_ns==lease->previous->seal_ns&&c->seal_ns==lease->current->seal_ns&&observed_link(lease->previous,lease->current);
}
static int same_pass(const DvrStreamSemanticPassReceipt *p,const DvrStreamSemanticPassReceipt *c){
    return p->world==c->world&&p->pass==c->pass&&p->camera==c->camera&&p->projection_space==c->projection_space;
}
/* A known related depth/color/shadow use contradicts the independently
 * substitutable occurrence proof. Until atomic multi-pass substitution is
 * implemented, conservative exclusion is intentional. */
static int independent_use(const DvrStreamSemanticSet *s,const Record *r){
    for(unsigned i=0;i<s->count;i++){
        const Record *q=s->record+i;
        if(q!=r&&q->ep.id.lifetime==r->ep.id.lifetime&&q->ep.id.owner==r->ep.id.owner&&
           (q->ep.id.pass!=r->ep.id.pass||q->branch!=DVR_SEM_OPAQUE||!q->ep.eligible))return 0;
    }
    return 1;
}
void dvr_stream_semantic_matches_release(DvrStreamSemanticMatches *m){
    if(m){free(m->previous);free(m->current);free(m->current_locations);memset(m,0,sizeof *m);}
}
int dvr_stream_semantic_replay_draw(const DvrStreamSemanticSet *s,DvrStreamSemanticReplay *at,
        const DvrCmdLocation *loc,const DvrStreamState *state,const ROp *op,
        const DvrStreamGeometryView *g,const DvrStreamUVProof uv[DVR_STREAM_UV],const DvrCmdDrawIssued *issued){
    if(!s||!s->strict||!s->sealed||!at||!loc||!state||!op||at->draw>=s->nd)return 0;
    const DvrStreamSemanticDrawReceipt *receipt=s->receipt+at->draw;
    if(!location_equal(loc,&receipt->at)||!same_issued(issued,&s->issued[at->draw]))return 0;
    if(receipt->branch==DVR_SEM_INDEPENDENT_NONWORLD){++at->draw;return 1;}
    if(at->record>=s->count)return 0;
    const Record *r=s->record+at->record;
    if(!location_equal(loc,&r->location)||r->ep.program!=state->program||r->ep.variant!=state->variant||r->ep.bools!=state->bools)return 0;
    if(r->ep.eligible){
        if(!g||op->type!=ROP_EXT||op->u.ext.kind!=H3D_DRAW||state->batch_count>=2||
           r->draw_flags!=op->flags||r->draw_unit!=op->unit||r->draw_count!=op->u.ext.b||r->primitive!=op->u.ext.c||
           r->geometry.used_vertices!=g->used_vertices||!source_equal(&r->geometry.layout,&g->layout)||!source_equal(&r->geometry.index,&g->index)||
           memcmp(r->ep.known_rows,state->known_rows,sizeof state->known_rows))return 0;
        for(unsigned i=0;i<RENDER_VS_FLOATS;i++)if((state->known_rows[i/32]&(1u<<(i%32)))&&memcmp(r->vsf+4*i,state->vsf+4*i,4*sizeof(float)))return 0;
        for(unsigned i=0;i<H3D_MAX_VBUF;i++)if((g->used_vertices&(1u<<i))&&!source_equal(&r->geometry.vertex[i],&g->vertex[i]))return 0;
        for(unsigned i=0;i<DVR_STREAM_UV;i++)if(r->uv[i].levels&&(!uv||!uv_equal(&r->uv[i],uv+i)))return 0;
        unsigned mask=0;if(!dvr_stream_selected_palette(state,g,issued,&mask)||mask!=r->ep.palette_mask)return 0;
    }
    ++at->draw;++at->record;return 1;
}
int dvr_stream_semantic_replay_end(const DvrStreamSemanticSet *s,const DvrStreamSemanticReplay *at){
    return s&&s->strict&&s->sealed&&at&&at->draw==s->nd&&at->record==s->count;
}
int dvr_stream_semantic_matches(const DvrStreamSemanticSet *p,const DvrStreamSemanticSet *c,const DvrCmdJournal *j,const DvrCmdLease *lease,
        float turn,float translation,DvrStreamSemanticMatches *out){
    if(!out||out->previous||out->current||out->current_locations||!endpoint_pair(p,c,j,lease)||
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
        if(p->strict&&(!same_pass(&p->pass[a->pass_index].receipt,&c->pass[b->pass_index].receipt)||
           a->branch!=b->branch||!independent_use(p,a)||!independent_use(c,b)))continue;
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

/* The writer route has its own admission contract. The old semantic set can
 * be incomplete as a whole-pass correspondence set while still containing
 * a fully checked endpoint and exact writer dependency inventory. */
static int writer_author(const DvrCmdFrame *f,const DvrCmdLocation *loc,
        const DvrCmdObservation *issued,WriterDraw *r){
    if(!f||!loc||!issued||issued->kind!=DVR_CMD_OBS_DRAW_ISSUED)return 0;
    const DvrCmdDrawIssued *d=&issued->u.draw;
    if(!d->author_event||!d->branch||!inventory_author(f,f->event_count,issued->request,d,loc,&r->id))return 0;
    DvrCmdObservation a;
    if(!inline_event(f,f->events+d->author_event-1,&a,sizeof a))return 0;
    if(a.kind==DVR_CMD_OBS_AUTHORED_CALL)r->author=a.u.authored;
    else if(a.kind==DVR_CMD_OBS_AUTHORED_RANGE){
        const DvrCmdAuthoredRange *x=&a.u.range_author;
        r->author=(DvrCmdAuthoredCall){.lifetime=x->lifetime,.owner=x->owner,.node=x->node,.mesh=x->mesh,
            .material=x->material,.kind=2,.flags=x->flags,.skeleton=x->skeleton,.first_register=x->first_register,
            .palette_count=(x->flags&DVR_CMD_AUTHOR_SKINNED)?1:0,.bone={(uint16_t)x->bone},.branch=x->branch,.resource=x->resource};
    }else return 0;
    return 1;
}
static int writer_camera(const DvrCmdFrame *f,const DvrCmdDrawIssued *d,WriterDraw *r){
    if(!d->camera_writer||!d->camera_event||d->camera_event>f->event_count)return 0;
    DvrCmdObservation o;
    if(!inline_event(f,f->events+d->camera_event-1,&o,sizeof o)||o.kind!=DVR_CMD_OBS_CAMERA_WRITER||
       o.flags!=DVR_CMD_OBS_EXECUTED||!dvr_cmd_camera_writer_valid(&o.u.camera_writer))return 0;
    const DvrCmdCameraWriter *w=&o.u.camera_writer;
    if(w->generation!=d->camera_writer||w->part!=DVR_CMD_CAMERA_VIEW||!w->renderer_lifetime||!w->pass_lifetime||
       !w->camera_lifetime||!w->projection_lifetime)return 0;
    r->camera=*w;r->id.pass=w->pass_lifetime;r->id.eye=w->eye;return 1;
}
static int writer_draw_geometry(const WriterDraw *a,const WriterDraw *b){
    const DvrStreamGeometryView *x=&a->geometry,*y=&b->geometry;
    if(a->flags!=b->flags||a->unit!=b->unit||a->count!=b->count||a->primitive!=b->primitive||
       x->used_vertices!=y->used_vertices||!source_equal(&x->layout,&y->layout)||!source_equal(&x->index,&y->index))return 0;
    for(unsigned i=0;i<H3D_MAX_VBUF;i++)if((x->used_vertices&(1u<<i))&&!source_equal(x->vertex+i,y->vertex+i))return 0;
    return 1;
}
static int writer_key_author(const DvrWriterKey *k,const DvrCmdAuthoredCall *a,unsigned slot){
    if(k->lifetime!=a->lifetime||k->owner!=a->owner||k->node!=a->node||!a->resource||k->resource!=a->resource)return 0;
    if(a->flags&DVR_CMD_AUTHOR_SKINNED){
        return a->skeleton&&k->skeleton==a->skeleton&&slot<a->palette_count&&k->bone==a->bone[slot]&&
            k->kind==((a->skin_mode&1)?DVR_CMD_WRITER_BONE_BIND:DVR_CMD_WRITER_BONE_WORLD);
    }
    return !slot&&!k->skeleton&&k->kind==(a->kind==DVR_CMD_AUTHOR_SHADOW_VOLUME?DVR_CMD_WRITER_SHADOW:DVR_CMD_WRITER_MODEL);
}
static void writer_block_row(DvrWriterLedger *l,unsigned row){
    unsigned id=l->row[row].value;if(id&&id<=l->count)l->value[id-1].blocked=1;
}
static int writer_collect(DvrWriterLedger *l,WriterDraw *r,const DvrCmdFrame *f,const DvrCmdLocation *loc,
        const DvrStreamState *s,const ROp *op,const DvrStreamGeometryView *g,const DvrCmdObservation *issued,
        const unsigned nonpalette[3],unsigned palette){
    memset(r,0,sizeof *r);memcpy(r->nonpalette,nonpalette,sizeof r->nonpalette);r->palette=palette;
    const DvrCmdDrawIssued *d=issued?&issued->u.draw:NULL;
    int authored=writer_author(f,loc,issued,r);
    int safe=authored&&writer_camera(f,d,r)&&g&&op->type==ROP_EXT&&op->u.ext.kind==H3D_DRAW&&
        s->program==RPROG_H3D_DEFAULT&&!d->instances&&s->batch_count<2&&!(op->flags&H3D_DRAW_DVR_SHADOW_RECEIVER)&&
        !(r->author.flags&(DVR_CMD_AUTHOR_CORRECTED|DVR_CMD_AUTHOR_PALETTE_CLAMPED))&&r->author.first_register==25&&
        palette&&!(palette>>DVR_STREAM_BONES)&&g->layout.generation&&g->index.generation;
    /* Non-palette shader reads (including lighting rows overlapping a
     * palette) never authorize a transform substitution. Their exact
     * current writer may still participate in another, blocked group. */
    for(unsigned row=0;row<96;row++)if(nonpalette[row/32]&(1u<<(row%32)))writer_block_row(l,row);
    for(unsigned i=0;i<DVR_STREAM_BONES;i++)if(palette&(1u<<i)){
        unsigned row=25+3*i,id=dvr_writer_ledger_matrix(l,row,s->vsf+4*row);
        r->value[i]=id;
        if(!id||!authored||!writer_key_author(&l->value[id-1].key,&r->author,i))safe=0;
    }
    if(!safe){
        for(unsigned i=0;i<DVR_STREAM_BONES;i++)if(palette&(1u<<i))for(unsigned k=0;k<3;k++)writer_block_row(l,25+3*i+k);
        /* A draw with an original owner is not unknown merely because its
         * geometry/pose is ineligible. The group test will reject only its
         * related owners. The explicit RectDrawer domain has no world owner.
         * An unowned world operation cannot establish independent use. */
        return authored||(d&&d->domain==DVR_CMD_DRAW_RECT_LAYOUT&&!d->camera_writer);
    }
    r->proof=1;r->program=s->program;r->variant=s->variant;r->bools=s->bools;r->frag=s->frag;
    r->flags=op->flags;r->unit=op->unit;r->count=op->u.ext.b;r->primitive=op->u.ext.c;
    r->geometry=*g;r->geometry.layout.data=r->geometry.index.data=NULL;
    for(unsigned i=0;i<H3D_MAX_VBUF;i++)r->geometry.vertex[i].data=NULL;
    for(unsigned row=0;row<96;row++)if(nonpalette[row/32]&(1u<<(row%32)))
        memcpy(r->nonpalette_value+4*row,s->vsf+4*row,4*sizeof(float));
    for(unsigned i=0;i<DVR_STREAM_BONES;i++)if(r->value[i])++l->value[r->value[i]-1].uses;
    return 1;
}
void dvr_stream_semantic_writer_write(DvrStreamSemanticSet *s,const ROp *op,const DvrCmdTransformWriter *w){
    if(!s||!s->strict||s->invalid||!op||op->type!=ROP_VS_FLOAT)return;
    dvr_writer_ledger_write(&s->writers,op->u.vsf.reg,op->unit,op->u.vsf.v,w);
}
void dvr_stream_semantic_writer_draw(DvrStreamSemanticSet *set,const DvrCmdFrame *f,const DvrCmdLocation *loc,
        const DvrStreamState *s,const ROp *op,const DvrStreamGeometryView *g,const DvrCmdObservation *issued,
        const unsigned nonpalette[3],unsigned palette){
    if(!set||!set->strict||set->invalid||set->writer_invalid)return;
    unsigned i=set->writer_seen;
    if(i>=set->nd||!loc||!s||!op||!issued||!location_equal(loc,&set->receipt[i].at)||
       !same_issued(&issued->u.draw,&set->issued[i])){set->writer_invalid=1;return;}
    WriterDraw *r=set->writer_draw+i;++set->writer_seen;
    if(!writer_collect(&set->writers,r,f,loc,s,op,g,issued,nonpalette,palette))++set->writer_unknown;
    if(r->proof)for(unsigned k=0;k<DVR_STREAM_BONES;k++)if(r->value[k]&&
       dvr_cmd_writer_group_valid(&set->writers.value[r->value[k]-1].group)){++set->writer_proved;break;}
}
int dvr_stream_semantic_has_writer(const DvrStreamSemanticSet *s){return s&&s->writers.markers!=0;}
void dvr_stream_semantic_writer_audit(const DvrStreamSemanticSet *s,DvrStreamWriterAudit *a){
    if(!s||!a)return;
    ++a->frames;a->markers+=s->writers.markers;a->values+=s->writers.count;
    a->proved_draws+=s->writer_proved;a->unknown_draws+=s->writer_unknown;a->sealed+=s->writer_sealed;
    a->invalid+=!!(s->invalid||s->overflow||s->writer_invalid||s->writers.overflow||s->writer_seen!=s->nd);
    for(unsigned i=0;i<s->writers.count;i++){
        const DvrWriterValue *v=s->writers.value+i;
        a->used+=v->uses!=0;a->grouped+=dvr_cmd_writer_group_valid(&v->group);
        a->blocked+=v->blocked!=0;a->conflicts+=v->conflict!=0;
    }
}
static int writer_camera_equal(const DvrCmdCameraWriter *a,const DvrCmdCameraWriter *b){
    return a->renderer_lifetime==b->renderer_lifetime&&a->pass_lifetime==b->pass_lifetime&&
        a->camera_lifetime==b->camera_lifetime&&a->projection_lifetime==b->projection_lifetime&&
        a->renderer==b->renderer&&a->camera==b->camera&&a->view_object==b->view_object&&
        a->projection_object==b->projection_object&&a->role==b->role&&a->eye==b->eye;
}
static enum DvrWriterGroupReject writer_draw_difference(const WriterDraw *a,const DvrWriterLedger *al,const WriterDraw *b,const DvrWriterLedger *bl){
    if(!a->proof||!b->proof)return DVR_WRITER_DRAW_PROOF;
    if(dvr_rigid_id_compare(&a->id,&b->id))return DVR_WRITER_DRAW_ID;
    if(!writer_camera_equal(&a->camera,&b->camera))return DVR_WRITER_DRAW_CAMERA;
    if(a->program!=b->program||a->variant!=b->variant||a->bools!=b->bools||memcmp(&a->frag,&b->frag,sizeof a->frag)||
       a->author.node!=b->author.node||a->author.resource!=b->author.resource||a->author.skeleton!=b->author.skeleton||
       a->author.flags!=b->author.flags||a->author.branch!=b->author.branch||a->author.submesh_key!=b->author.submesh_key||
       a->author.skin_mode!=b->author.skin_mode||a->author.palette_count!=b->author.palette_count||
       a->author.first_register!=b->author.first_register||memcmp(a->author.bone,b->author.bone,sizeof a->author.bone)||
       a->palette!=b->palette||memcmp(a->nonpalette,b->nonpalette,sizeof a->nonpalette))return DVR_WRITER_DRAW_STATE;
    if(!writer_draw_geometry(a,b))return DVR_WRITER_DRAW_GEOMETRY;
    /* Until the camera-wide writer plan exists, a changed dependent
     * view/projection/lighting/material uniform is NOT an independent
     * actor substitution. This is a local read-set comparison, not a
     * requirement to match unrelated operations or the entire pass. */
    for(unsigned row=0;row<96;row++)if((a->nonpalette[row/32]&(1u<<(row%32)))&&
        memcmp(a->nonpalette_value+4*row,b->nonpalette_value+4*row,4*sizeof(float)))
        return row>=86&&row<=92?DVR_WRITER_DRAW_VIEW:DVR_WRITER_DRAW_UNIFORM;
    for(unsigned i=0;i<DVR_STREAM_BONES;i++)if(a->palette&(1u<<i)){
        if(!a->value[i]||!b->value[i]||a->value[i]>al->count||b->value[i]>bl->count||
           !dvr_writer_key_equal(&al->value[a->value[i]-1].key,&bl->value[b->value[i]-1].key))return DVR_WRITER_DRAW_PALETTE;
    }
    return DVR_WRITER_ADMITTED;
}
static int writer_draw_equal(const WriterDraw *a,const DvrWriterLedger *al,const WriterDraw *b,const DvrWriterLedger *bl){
    return writer_draw_difference(a,al,b,bl)==DVR_WRITER_ADMITTED;
}
static unsigned writer_member(const DvrCmdWriterGroup *g,uint32_t owner){
    if(owner&&owner==g->primary)return 1;
    if(owner&&owner==g->secondary)return 2;
    if(owner&&owner==g->volume)return 4;
    return 0;
}
static enum DvrWriterGroupReject writer_group_draws(const DvrStreamSemanticSet *p,const DvrStreamSemanticSet *c,
        const DvrCmdWriterGroup *group,unsigned char *seen){
    memset(seen,0,p->nd);unsigned members=0;
    for(unsigned i=0;i<c->nd;i++){
        const WriterDraw *b=c->writer_draw+i;unsigned member=writer_member(group,b->author.owner);
        if(!member)continue;
        if(!b->proof)return DVR_WRITER_DRAW_PROOF;
        for(unsigned k=0;k<DVR_STREAM_BONES;k++)if(b->value[k]&&
           !dvr_cmd_writer_group_equal(group,&c->writers.value[b->value[k]-1].group))return DVR_WRITER_MEMBER;
        unsigned k=0;enum DvrWriterGroupReject why=DVR_WRITER_DRAW_ID;
        for(;k<p->nd;k++)if(!seen[k]){
            enum DvrWriterGroupReject diff=writer_draw_difference(p->writer_draw+k,&p->writers,b,&c->writers);
            if(diff==DVR_WRITER_ADMITTED)break;
            /* Report the most specific comparison reached among otherwise
             * eligible duplicate candidates, not the first unrelated draw. */
            if(diff>why)why=diff;
        }
        if(k==p->nd)return why;
        const WriterDraw *a=p->writer_draw+k;
        for(unsigned n=0;n<DVR_STREAM_BONES;n++)if(a->value[n]&&
           !dvr_cmd_writer_group_equal(group,&p->writers.value[a->value[n]-1].group))return DVR_WRITER_MEMBER;
        seen[k]=1;members|=member;
    }
    for(unsigned i=0;i<p->nd;i++)if(writer_member(group,p->writer_draw[i].author.owner)&&!seen[i])return DVR_WRITER_MEMBER;
    /* Both sealed inventories cover every actual draw, including nonworld
     * and nonpalette reads. A registered member that issues no draw in
     * EITHER endpoint has no raster dependency to substitute. The two
     * directed checks above still reject any appearance/disappearance;
     * writer_group_values rejects blocked/changed uses even for members
     * without their own draws. Do not require registration == issuance. */
    return members?DVR_WRITER_ADMITTED:DVR_WRITER_MEMBER;
}
static int writer_value_pair(const DvrWriterValue *a,const DvrWriterValue *b,const DvrCmdWriterGroup *group){
    return a&&b&&a->uses&&a->uses==b->uses&&a->rows==7&&b->rows==7&&!a->conflict&&!b->conflict&&!a->blocked&&!b->blocked&&
        dvr_cmd_writer_group_equal(group,&a->group)&&dvr_cmd_writer_group_equal(group,&b->group);
}
static int writer_matrix_sample(const float a[12],const float b[12],float turn,float translation,float alpha,float out[12]){
    if(!dvr_rt64_finite(a,12)||!dvr_rt64_finite(b,12))return 0;
    if(!memcmp(a,b,12*sizeof(float))){memcpy(out,b,12*sizeof(float));return 1;}
    double sq=0;for(unsigned k=3;k<12;k+=4){double d=(double)a[k]-b[k];sq+=d*d;}
    DvrRt64RigidPair pair;
    return isfinite(sq)&&sq<=(double)translation*translation&&
        dvr_rt64_prepare_matrix_pair(a,b,turn,&pair)==DVR_RIGID_OK&&dvr_rigid_eval_rt64(&pair,alpha,out);
}
static enum DvrWriterGroupReject writer_group_values(const DvrStreamSemanticSet *p,const DvrStreamSemanticSet *c,
        const DvrCmdWriterGroup *g,float turn,float translation,float alpha,DvrStreamWriterPlan *plan){
    unsigned changed=0;
    for(unsigned i=0;i<c->writers.count;i++){
        const DvrWriterValue *b=c->writers.value+i;
        if(!writer_member(g,b->key.owner)||(!b->uses&&!b->blocked))continue;
        unsigned k=dvr_writer_find(&p->writers,&b->key);
        if(!k)return DVR_WRITER_VALUE;
        const DvrWriterValue *a=p->writers.value+k-1;
        if(!writer_value_pair(a,b,g))return DVR_WRITER_VALUE;
        if(!writer_matrix_sample(a->matrix,b->matrix,turn,translation,alpha,plan->matrix[i]))return DVR_WRITER_MATH;
        /* A source bone used as both world and world*inverse-bind needs
         * a shared source-world interpolation, not two unrelated affine
         * interpolations. Reject that group until the original composition
         * writer supplies the shared dependency. */
        if(b->key.skeleton&&memcmp(a->matrix,b->matrix,sizeof b->matrix))for(unsigned j=0;j<c->writers.count;j++){
            const DvrWriterValue *x=c->writers.value+j;
            if(x->uses&&x->key.owner==b->key.owner&&x->key.skeleton==b->key.skeleton&&x->key.bone==b->key.bone&&x->key.kind!=b->key.kind)return DVR_WRITER_COMPOSITION;
        }
        changed+=memcmp(plan->matrix[i],b->matrix,sizeof b->matrix)!=0;
    }
    for(unsigned i=0;i<p->writers.count;i++){
        const DvrWriterValue *a=p->writers.value+i;
        if(!writer_member(g,a->key.owner)||(!a->uses&&!a->blocked))continue;
        unsigned k=dvr_writer_find(&c->writers,&a->key);
        if(!k||!writer_value_pair(a,c->writers.value+k-1,g))return DVR_WRITER_VALUE;
    }
    return changed?DVR_WRITER_ADMITTED:DVR_WRITER_UNCHANGED;
}
void dvr_stream_writer_plan_release(DvrStreamWriterPlan *p){
    if(p){dvr_writer_ledger_release(&p->replay);free(p->matrix);free(p->remaining);free(p->enabled);free(p->seen);free(p);}
}
static DvrStreamWriterPlan *writer_plan_build(const DvrStreamSemanticSet *p,const DvrStreamSemanticSet *c,
        const DvrCmdJournal *j,const DvrCmdLease *l,float turn,float translation,float alpha,DvrStreamWriterPlanAudit *audit,int early){
    if(audit)++audit->pairs;
    if(!p||!c||!p->writer_sealed||(!early&&!c->writer_sealed)||!l||!l->previous||!l->current||l->held_after_loss||
       !dvr_stream_semantic_ready(p,j,&l->previous->tick,l->previous->seal_ns)||
       (early?(c->invalid||c->journal!=j||!tick_equal(&c->tick,&l->current->tick)||c->seal_ns!=l->current->seal_ns):
          !dvr_stream_semantic_ready(c,j,&l->current->tick,l->current->seal_ns))||!observed_link(l->previous,l->current)||
       p->tick.tick==UINT64_MAX||c->tick.tick!=p->tick.tick+1||p->tick.scene!=c->tick.scene||p->tick.cut!=c->tick.cut||
       p->tick.time_ns>=c->tick.time_ns||!isfinite(turn)||turn<0||turn>3.14159265358979323846f||
       !isfinite(translation)||translation<0||!isfinite(alpha)||alpha<=0||alpha>=1){if(audit)++audit->pair_rejected;return NULL;}
    DvrStreamWriterPlan *plan=calloc(1,sizeof *plan);if(!plan){if(audit)++audit->allocation_failed;return NULL;}
    unsigned n=c->writers.count,groups=0;plan->current=c;
    if(early){plan->previous=p;plan->seen=calloc(p->nd,1);if(!plan->seen){dvr_stream_writer_plan_release(plan);if(audit)++audit->allocation_failed;return NULL;}}
    unsigned char *done=calloc(n,1),*seen=calloc(p->nd,1);
    plan->matrix=calloc(n,sizeof *plan->matrix);plan->remaining=calloc(n,sizeof *plan->remaining);plan->enabled=calloc(n,1);
    if(!done||!seen||!plan->matrix||!plan->remaining||!plan->enabled||!dvr_writer_ledger_init(&plan->replay,c->writers.capacity))goto fail;
    for(unsigned i=0;i<n;i++){
        const DvrWriterValue *v=c->writers.value+i;const DvrCmdWriterGroup *g=&v->group;
        if(done[i]||!v->uses||!dvr_cmd_writer_group_valid(g))continue;
        /* Every member of this original actor/shadow group is selected or
         * rejected together. The draw comparison is an unordered exact
         * multiset of original identities and actual immutable selections. */
        for(unsigned k=0;k<n;k++)if(writer_member(g,c->writers.value[k].key.owner))done[k]=1;
        enum DvrWriterGroupReject why=writer_group_draws(p,early?p:c,g,seen);
        if(why==DVR_WRITER_ADMITTED)why=writer_group_values(p,c,g,turn,translation,alpha,plan);
        if(audit){++audit->groups;++audit->outcome[why];}
        if(why!=DVR_WRITER_ADMITTED)continue;
        for(unsigned k=0;k<n;k++)if(writer_member(g,c->writers.value[k].key.owner)&&c->writers.value[k].uses){
            plan->enabled[k]=1;plan->remaining[k]=c->writers.value[k].uses;
        }
        ++groups;
    }
    free(done);free(seen);
    if(groups)return plan;
    dvr_stream_writer_plan_release(plan);return NULL;
fail:
    if(audit)++audit->allocation_failed;
    free(done);free(seen);dvr_stream_writer_plan_release(plan);return NULL;
}
DvrStreamWriterPlan *dvr_stream_writer_plan(const DvrStreamSemanticSet *p,const DvrStreamSemanticSet *c,
        const DvrCmdJournal *j,const DvrCmdLease *l,float turn,float translation,float alpha,DvrStreamWriterPlanAudit *audit){
    return writer_plan_build(p,c,j,l,turn,translation,alpha,audit,0);
}
static const DvrCmdEvent *writer_source_token(const DvrCmdJournal *j,const DvrCmdFrame *f,unsigned at){
    const DvrCmdLocation *a=&f->events[at].location;
    if(a->at.kind!=DVR_CMD_CURSOR_RAW)return NULL;
    uint32_t words[2];int found=0;
    /* A repeated marker need not repeat its immutable token definition.
     * Resolve the actual word pair in its occurrence/segment, then the
     * most recent in-band token binding. No address/ordinal guessing. */
    for(unsigned i=at;i--;){
        const DvrCmdEvent *e=f->events+i;const DvrCmdLocation *r=&e->location;
        if(r->kind!=DVR_CMD_RANGE||r->occurrence!=a->occurrence||r->at.segment!=a->at.segment)continue;
        if(r->at.kind!=DVR_CMD_CURSOR_RAW||r->at.offset||r->source>UINT64_MAX-a->at.offset||
           r->source+a->at.offset!=a->source)return NULL;
        const unsigned char *bytes;size_t n;
        if(e->version.generation){
            const DvrCmdVersion *v=dvr_cmd_event_version(j,e);
            if(e->size||!v||v->kind!=DVR_CMD_V_RANGE||v->key!=r->source||!v->data)return NULL;
            bytes=v->data;n=v->size;
        }else{
            if(e->offset>f->byte_count||e->size>f->byte_count-e->offset)return NULL;
            bytes=f->bytes+e->offset;n=e->size;
        }
        if(a->at.offset>n||sizeof words>n-a->at.offset)return NULL;
        memcpy(words,bytes+a->at.offset,sizeof words);found=words[1]==RENDER_MARK;break;
    }
    if(!found)return NULL;
    for(unsigned i=at;i--;){
        const DvrCmdEvent *e=f->events+i;
        if(e->location.kind==DVR_CMD_TOKEN&&e->location.source==words[0])return e->location.flags?NULL:e;
    }
    return NULL;
}

/* Direct source histories. Group relations are dependency edges, not matrix
 * identities. In particular a retained token need not have recorded a fresh
 * group relation. The same original live writer key still identifies its
 * value; a fresh original relation is required to select an actor group. */
struct DvrStreamWriterHistory {
    DvrWriterLedger history[2], routing;
    DvrCmdWriterGroup *relation[2];
    unsigned relations[2],capacity,index,valid,active,invalid,changed;
    unsigned char *selected;
    unsigned *group;
    float (*replacement)[12];
    const DvrCmdJournal *journal;
    DvrCmdTick tick;
    uint64_t seal;
};
DvrStreamWriterHistory *dvr_stream_writer_history_create(unsigned capacity){
    DvrStreamWriterHistory *h=calloc(1,sizeof *h);
    if(!h)return NULL;
    h->capacity=capacity;
    if(!dvr_writer_ledger_init(&h->history[0],capacity)||
       !dvr_writer_ledger_init(&h->history[1],capacity)||
       !dvr_writer_ledger_init(&h->routing,capacity))goto fail;
    for(unsigned i=0;i<2;i++)if(!(h->relation[i]=calloc(capacity,sizeof *h->relation[i])))goto fail;
    h->selected=calloc(capacity,1);h->group=calloc(capacity,sizeof *h->group);
    h->replacement=calloc(capacity,sizeof *h->replacement);
    if(!h->selected||!h->group||!h->replacement)goto fail;
    return h;
fail:
    dvr_stream_writer_history_destroy(h);return NULL;
}
void dvr_stream_writer_history_destroy(DvrStreamWriterHistory *h){
    if(!h)return;
    for(unsigned i=0;i<2;i++){dvr_writer_ledger_release(&h->history[i]);free(h->relation[i]);}
    dvr_writer_ledger_release(&h->routing);free(h->selected);free(h->group);free(h->replacement);free(h);
}
void dvr_stream_writer_history_reset(DvrStreamWriterHistory *h){if(h)h->valid=h->active=0;}
static int direct_group_key(const DvrCmdWriterGroup *g,const DvrWriterKey *k){
    if(k->owner==g->primary)return k->node==g->primary_node&&k->lifetime==g->primary_lifetime&&k->kind!=DVR_CMD_WRITER_SHADOW;
    if(g->secondary&&k->owner==g->secondary)return k->node==g->secondary_node&&k->lifetime==g->secondary_lifetime&&k->kind!=DVR_CMD_WRITER_SHADOW;
    return g->volume&&k->owner==g->volume&&k->node==g->volume&&k->lifetime==g->shadow_lifetime&&k->kind==DVR_CMD_WRITER_SHADOW;
}
static int direct_relation(DvrStreamWriterHistory *h,unsigned index,const DvrCmdWriterGroup *g){
    if(dvr_cmd_writer_group_empty(g))return 1;
    if(!dvr_cmd_writer_group_valid(g))return 0;
    for(unsigned i=0;i<h->relations[index];i++){
        const DvrCmdWriterGroup *a=h->relation[index]+i;
        if(dvr_cmd_writer_group_equal(a,g))return 1;
        /* Two incompatible original relations cannot authorize the same
         * live actor or related owner. Do not repair such source evidence. */
        if(a->actor==g->actor||writer_member(a,g->primary)||
           (g->secondary&&writer_member(a,g->secondary))||(g->volume&&writer_member(a,g->volume)))return 0;
    }
    if(h->relations[index]==h->capacity)return 0;
    h->relation[index][h->relations[index]++]=*g;return 1;
}
static void direct_write(DvrWriterLedger *l,const ROp *op,const DvrCmdTransformWriter *w){
    if(!op||op->type!=ROP_VS_FLOAT)return;
    DvrCmdTransformWriter original;
    if(w){original=*w;original.group=(DvrCmdWriterGroup){0};w=&original;}
    dvr_writer_ledger_write(l,op->u.vsf.reg,op->unit,op->u.vsf.v,w);
}
int dvr_stream_writer_history_begin(DvrStreamWriterHistory *h,const DvrCmdJournal *j,
        const DvrCmdFrame *f,float alpha,DvrStreamWriterPlanAudit *audit){
    if(!h||h->active||!j||!f||f->flags||!f->tick.tick||!f->events||!f->bytes||
       f->seal_ns<f->tick.time_ns||!isfinite(alpha)||alpha<0||alpha>=1)return -1;
    unsigned old=h->index,next=old^1u;
    int adjacent=h->valid&&h->journal==j&&f->tick.base_tick==h->tick.tick&&
        h->tick.tick!=UINT64_MAX&&f->tick.tick==h->tick.tick+1&&f->tick.scene==h->tick.scene&&
        f->tick.cut==h->tick.cut&&h->tick.time_ns<f->tick.time_ns&&h->seal<=f->tick.time_ns;
    if(adjacent){
        const DvrCmdEvent *e=f->events;DvrCmdObservation o;
        adjacent=e->location.kind==DVR_CMD_OBSERVATION&&inline_event(f,e,&o,sizeof o)&&
            o.kind==DVR_CMD_OBS_CONTINUITY&&o.flags==DVR_CMD_OBS_CONTINUITY_COVERED&&
            tick_equal(&o.u.continuity.previous,&h->tick)&&tick_equal(&o.u.continuity.current,&f->tick)&&
            o.u.continuity.previous_seal_ns==h->seal&&o.u.continuity.mutation_epoch;
    }
    h->index=next;h->valid=0;h->invalid=h->changed=0;
    DvrWriterLedger *c=h->history+next;const DvrWriterLedger *p=h->history+old;
    dvr_writer_ledger_begin(c);dvr_writer_ledger_begin(&h->routing);h->relations[next]=0;
    memset(h->selected,0,h->capacity);memset(h->group,0,h->capacity*sizeof *h->group);
    const DvrCmdEvent *token=NULL;unsigned consumed=0;
    for(unsigned i=0;i<f->event_count;i++){
        const DvrCmdEvent *e=f->events+i;const DvrCmdLocation *a=&e->location;
        if(a->kind==DVR_CMD_TOKEN){token=e;consumed=0;continue;}
        if(a->kind!=DVR_CMD_OBSERVATION)continue;
        DvrCmdObservation o;if(!inline_event(f,e,&o,sizeof o))return -1;
        if(o.kind!=DVR_CMD_OBS_TRANSFORM_WRITER)continue;
        const DvrCmdEvent *binding=token;
        if(o.flags!=DVR_CMD_OBS_EXECUTED||a->at.kind!=DVR_CMD_CURSOR_RAW)return -1;
        if(!binding||consumed||binding->location.flags||a->occurrence!=binding->location.occurrence||
           !cursor_equal(a->at,binding->location.at))binding=writer_source_token(j,f,i);
        if(!binding)return -1;
        const DvrCmdVersion *v=dvr_cmd_event_version(j,binding);ROp op;
        if(!v||v->kind!=DVR_CMD_V_TOKEN||v->key!=binding->location.source||v->generation!=binding->version.generation||
           !dvr_cmd_token_decode(v,&op)||!dvr_cmd_transform_writer_matches(&o.u.transform_writer,&op)||
           !direct_relation(h,next,&o.u.transform_writer.group))return -1;
        direct_write(c,&op,&o.u.transform_writer);consumed=1;
    }
    if(c->overflow)return -1;
    h->journal=j;h->tick=f->tick;h->seal=f->seal_ns;h->active=1;
    if(!adjacent||alpha==0||!c->count)return 0;
    if(audit)++audit->pairs;
    unsigned admitted=0;
    for(unsigned g=0;g<h->relations[next];g++){
        const DvrCmdWriterGroup *r=h->relation[next]+g;
        unsigned prior=0,changed=0,values=0;
        for(unsigned k=0;k<h->relations[old];k++)if(dvr_cmd_writer_group_equal(r,h->relation[old]+k)){prior=1;break;}
        enum DvrWriterGroupReject why=prior?DVR_WRITER_ADMITTED:DVR_WRITER_MEMBER;
        for(unsigned i=0;i<c->count&&why==DVR_WRITER_ADMITTED;i++){
            const DvrWriterValue *b=c->value+i;
            if(!writer_member(r,b->key.owner))continue;
            unsigned k=dvr_writer_find(p,&b->key);const DvrWriterValue *a=k?p->value+k-1:NULL;
            if(!direct_group_key(r,&b->key)||!a||a->rows!=7||b->rows!=7||a->conflict||b->conflict){why=DVR_WRITER_VALUE;break;}
            if(!dvr_rt64_finite(a->matrix,12)||!dvr_rt64_finite(b->matrix,12)){why=DVR_WRITER_MATH;break;}
            /* Original inverse-bind operands are not yet present in this
             * source ABI. Never invent a shared world from baked products. */
            if(b->key.kind==DVR_CMD_WRITER_BONE_BIND&&memcmp(a->matrix,b->matrix,sizeof b->matrix)){why=DVR_WRITER_COMPOSITION;break;}
            for(unsigned n=0;n<12;n++)h->replacement[i][n]=a->matrix[n]==b->matrix[n]?b->matrix[n]:(1.f-alpha)*a->matrix[n]+alpha*b->matrix[n];
            if(!dvr_rt64_finite(h->replacement[i],12)){why=DVR_WRITER_MATH;break;}
            changed+=memcmp(h->replacement[i],b->matrix,sizeof b->matrix)!=0;++values;
        }
        if(why==DVR_WRITER_ADMITTED&&(!changed||!values))why=DVR_WRITER_UNCHANGED;
        if(audit){++audit->groups;++audit->outcome[why];}
        if(why!=DVR_WRITER_ADMITTED)continue;
        for(unsigned i=0;i<c->count;i++)if(writer_member(r,c->value[i].key.owner)){
            h->selected[i]=1;h->group[i]=g+1;
        }
        ++admitted;
    }
    return admitted!=0;
}
void dvr_stream_writer_history_write(DvrStreamWriterHistory *h,const ROp *op,const DvrCmdTransformWriter *w){
    if(h&&h->active)direct_write(&h->routing,op,w);
}
static unsigned direct_selected(const DvrStreamWriterHistory *h,unsigned id){
    if(!id||id>h->routing.count)return 0;
    unsigned k=dvr_writer_find(h->history+h->index,&h->routing.value[id-1].key);
    return k&&h->selected[k-1]?k:0;
}
int dvr_stream_writer_history_draw(DvrStreamWriterHistory *h,const DvrCmdFrame *f,const DvrCmdLocation *loc,
        const DvrStreamState *s,const ROp *op,const DvrStreamGeometryView *g,const DvrCmdObservation *issued,
        const unsigned nonpalette[3],unsigned palette,float private_vsf[RENDER_VS_FLOATS*4]){
    if(!h||!h->active||h->invalid)return 0;
    const DvrWriterLedger *c=h->history+h->index;DvrWriterLedger *l=&h->routing;
    const DvrCmdDrawIssued *d=issued?&issued->u.draw:NULL;WriterDraw a={0};
    int authored=writer_author(f,loc,issued,&a);
    unsigned relation=0;
    if(authored)for(unsigned i=0;i<c->count;i++)if(h->selected[i]&&writer_member(h->relation[h->index]+h->group[i]-1,a.author.owner)){relation=h->group[i];break;}
    int any=0;for(unsigned i=0;i<c->count;i++)if(h->selected[i]){any=1;break;}
    if(!any)return 0;
    if(!authored&&!(d&&d->domain==DVR_CMD_DRAW_RECT_LAYOUT&&!d->camera_writer))goto reject;
    for(unsigned row=0;row<96;row++)if((nonpalette[row/32]&(1u<<(row%32)))&&direct_selected(h,l->row[row].value))goto reject;
    unsigned ids[DVR_STREAM_BONES]={0};int changed=0;
    for(unsigned i=0;i<DVR_STREAM_BONES;i++)if(palette&(1u<<i)){
        unsigned row=25+3*i,id=dvr_writer_ledger_matrix(l,row,s->vsf+4*row);
        unsigned k=direct_selected(h,id);
        for(unsigned n=0;n<3;n++){unsigned q=direct_selected(h,l->row[row+n].value);if(q&&q!=k)goto reject;}
        if(!k){if(relation)goto reject;continue;}
        if(!relation||h->group[k-1]!=relation||!authored||!writer_camera(f,d,&a)||!g||!g->layout.generation||!g->index.generation||
           op->type!=ROP_EXT||op->u.ext.kind!=H3D_DRAW||s->program!=RPROG_H3D_DEFAULT||d->instances||s->batch_count>=2||
           (op->flags&H3D_DRAW_DVR_SHADOW_RECEIVER)||(a.author.flags&(DVR_CMD_AUTHOR_CORRECTED|DVR_CMD_AUTHOR_PALETTE_CLAMPED))||a.author.first_register!=25||
           !writer_key_author(&c->value[k-1].key,&a.author,i)||memcmp(c->value[k-1].matrix,l->value[id-1].matrix,sizeof c->value[k-1].matrix))goto reject;
        ids[i]=k;changed|=memcmp(c->value[k-1].matrix,h->replacement[k-1],sizeof c->value[k-1].matrix)!=0;
    }
    if(relation&&!palette)goto reject;
    if(!changed)return 0;
    memcpy(private_vsf,s->vsf,sizeof s->vsf);
    for(unsigned i=0;i<DVR_STREAM_BONES;i++)if(ids[i])memcpy(private_vsf+(25+3*i)*4,h->replacement[ids[i]-1],12*sizeof(float));
    ++h->changed;return 1;
reject:
    h->invalid=1;return -1;
}
int dvr_stream_writer_history_end(DvrStreamWriterHistory *h,int executed){
    if(!h||!h->active)return -1;
    h->active=0;const DvrWriterLedger *c=h->history+h->index,*l=&h->routing;
    if(!executed||l->overflow||l->markers!=c->markers||l->count!=c->count){h->valid=0;return -1;}
    for(unsigned i=0;i<c->count;i++){
        const DvrWriterValue *v=c->value+i;unsigned k=dvr_writer_find(l,&v->key);
        if(!k||v->rows!=l->value[k-1].rows||v->conflict!=l->value[k-1].conflict||memcmp(v->matrix,l->value[k-1].matrix,sizeof v->matrix)){
            h->valid=0;return -1;
        }
    }
    h->valid=1;return !h->invalid&&h->changed?1:0;
}
/* Preflight source values, not reconstructed draw state. The token and the
 * original writer marker must belong to the same actual raw operation.
 * Expected use counts come from the checked predecessor; the current
 * scratch execution must independently prove every one of them. */
DvrStreamWriterPlan *dvr_stream_writer_propose(const DvrStreamSemanticSet *p,DvrStreamSemanticSet *c,
        const DvrCmdJournal *j,const DvrCmdLease *l,float turn,float translation,float alpha,DvrStreamWriterPlanAudit *audit){
    if(!p||!c||p==c||!p->writer_sealed||!l||!l->current||!l->previous||l->held_after_loss||c->invalid||
       c->journal!=j||!tick_equal(&c->tick,&l->current->tick)||c->seal_ns!=l->current->seal_ns)goto reject;
    const DvrCmdFrame *f=l->current;
    const DvrCmdEvent *token=NULL;
    unsigned consumed=0,draws=0;
    dvr_writer_ledger_begin(&c->writers);
    for(unsigned i=0;i<f->event_count;i++){
        const DvrCmdEvent *e=f->events+i;const DvrCmdLocation *a=&e->location;
        if(a->kind==DVR_CMD_TOKEN){token=e;consumed=0;continue;}
        if(a->kind!=DVR_CMD_OBSERVATION)continue;
        DvrCmdObservation o;if(!inline_event(f,e,&o,sizeof o))goto reject;
        if(o.kind==DVR_CMD_OBS_DRAW_ISSUED){
            WriterDraw r={0};
            if(draws>=c->nd||!same_issued(&o.u.draw,&c->issued[draws]))goto reject;
            if(!writer_author(f,&c->receipt[draws].at,&o,&r)&&
               !(o.u.draw.domain==DVR_CMD_DRAW_RECT_LAYOUT&&!o.u.draw.camera_writer))goto reject;
            ++draws;
        }
        if(o.kind!=DVR_CMD_OBS_TRANSFORM_WRITER)continue;
        if(o.flags!=DVR_CMD_OBS_EXECUTED||a->at.kind!=DVR_CMD_CURSOR_RAW)goto reject;
        const DvrCmdEvent *binding=token;
        if(!binding||consumed||binding->location.flags||a->occurrence!=binding->location.occurrence||
           !cursor_equal(a->at,binding->location.at))binding=writer_source_token(j,f,i);
        if(!binding)goto reject;
        const DvrCmdVersion *v=dvr_cmd_event_version(j,binding);ROp op;
        if(!v||v->kind!=DVR_CMD_V_TOKEN||v->key!=binding->location.source||v->generation!=binding->version.generation||
           !dvr_cmd_token_decode(v,&op)||!dvr_cmd_transform_writer_matches(&o.u.transform_writer,&op))goto reject;
        dvr_writer_ledger_write(&c->writers,op.u.vsf.reg,op.unit,op.u.vsf.v,&o.u.transform_writer);consumed=1;
    }
    if(draws!=c->nd||c->writers.overflow||!c->writers.markers)goto reject;
    for(unsigned i=0;i<c->writers.count;i++){
        DvrWriterValue *v=c->writers.value+i;unsigned k=dvr_writer_find(&p->writers,&v->key);
        if(k){v->uses=p->writers.value[k-1].uses;v->blocked=p->writers.value[k-1].blocked;}
    }
    return writer_plan_build(p,c,j,l,turn,translation,alpha,audit,1);
reject:
    if(audit){++audit->pairs;++audit->pair_rejected;}
    return NULL;
}
void dvr_stream_writer_plan_write(DvrStreamWriterPlan *p,const ROp *op,const DvrCmdTransformWriter *w){
    if(p&&op&&op->type==ROP_VS_FLOAT)dvr_writer_ledger_write(&p->replay,op->u.vsf.reg,op->unit,op->u.vsf.v,w);
}
static unsigned writer_plan_id(const DvrStreamWriterPlan *p,unsigned replay_id){
    if(!replay_id||replay_id>p->replay.count)return 0;
    unsigned id=dvr_writer_find(&p->current->writers,&p->replay.value[replay_id-1].key);
    return id&&p->enabled[id-1]?id:0;
}
static const DvrCmdWriterGroup *writer_plan_group(const DvrStreamWriterPlan *p,uint32_t owner){
    for(unsigned i=0;i<p->current->writers.count;i++)if(p->enabled[i]&&writer_member(&p->current->writers.value[i].group,owner))
        return &p->current->writers.value[i].group;
    return NULL;
}
int dvr_stream_writer_plan_draw(DvrStreamWriterPlan *p,const DvrCmdFrame *f,const DvrCmdLocation *loc,
        const DvrStreamState *s,const ROp *op,const DvrStreamGeometryView *g,const DvrCmdObservation *issued,
        const unsigned nonpalette[3],unsigned palette,float private_vsf[RENDER_VS_FLOATS*4]){
    if(!p||!loc||!s||!op||!issued||!private_vsf||p->draw>=p->current->nd)return -1;
    unsigned at=p->draw++;const DvrStreamSemanticSet *c=p->current;
    if(!location_equal(loc,&c->receipt[at].at)||!same_issued(&issued->u.draw,&c->issued[at]))return -1;
    WriterDraw actual;
    if(!writer_collect(&p->replay,&actual,f,loc,s,op,g,issued,nonpalette,palette)||p->replay.overflow)return -1;
    const WriterDraw *want=c->writer_draw+at;
    const DvrWriterLedger *expected=&c->writers;
    const DvrCmdWriterGroup *group=NULL;
    if(p->previous){
        const DvrStreamSemanticSet *old=p->previous;expected=&old->writers;
        group=writer_plan_group(p,actual.author.owner);want=NULL;
        if(group){
            unsigned k=0;
            for(;k<old->nd;k++)if(!p->seen[k]&&writer_draw_equal(old->writer_draw+k,expected,&actual,&p->replay))break;
            if(k==old->nd)return -1;
            want=old->writer_draw+k;p->seen[k]=1;
        }
    }
    for(unsigned row=0;row<96;row++)if((nonpalette[row/32]&(1u<<(row%32)))&&writer_plan_id(p,p->replay.row[row].value))return -1;
    int changed=0,verified=0;
    for(unsigned i=0;i<DVR_STREAM_BONES;i++){
        unsigned w=want?want->value[i]:0;
        if(p->previous&&w){w=dvr_writer_find(&c->writers,&expected->value[w-1].key);if(!w||!p->enabled[w-1])return -1;}
        if(w&&!p->enabled[w-1])w=0;
        unsigned id=writer_plan_id(p,actual.value[i]);
        if(palette&(1u<<i))for(unsigned k=0;k<3;k++){
            unsigned r=writer_plan_id(p,p->replay.row[25+3*i+k].value);if(r&&r!=id)return -1;
        }
        if(id!=w)return -1;
        if(!id)continue;
        if(!verified){if(!want||!writer_draw_equal(want,expected,&actual,&p->replay))return -1;verified=1;}
        const DvrWriterValue *v=c->writers.value+id-1,*a=p->replay.value+actual.value[i]-1;
        if(!p->remaining[id-1]||a->rows!=7||a->conflict||a->blocked||memcmp(v->matrix,a->matrix,sizeof v->matrix)||
           !dvr_cmd_writer_group_equal(&v->group,&a->group))return -1;
        --p->remaining[id-1];
        if(memcmp(v->matrix,p->matrix[id-1],sizeof v->matrix)){
            if(!changed)memcpy(private_vsf,s->vsf,sizeof s->vsf);
            memcpy(private_vsf+(25+3*i)*4,p->matrix[id-1],sizeof v->matrix);changed=1;
        }
    }
    p->changed+=changed;return changed;
}
int dvr_stream_writer_plan_end(const DvrStreamWriterPlan *p){
    if(!p||p->draw!=p->current->nd||!p->changed||p->replay.overflow)return 0;
    for(unsigned i=0;i<p->current->writers.count;i++)if(p->remaining[i])return 0;
    if(p->previous){
        for(unsigned i=0;i<p->previous->nd;i++)if(writer_plan_group(p,p->previous->writer_draw[i].author.owner)&&!p->seen[i])return 0;
        for(unsigned i=0;i<p->current->writers.count;i++)if(p->enabled[i]){
            const DvrWriterValue *v=p->current->writers.value+i;
            unsigned k=dvr_writer_find(&p->replay,&v->key);
            if(!k)return 0;
            const DvrWriterValue *a=p->replay.value+k-1;
            if(!writer_value_pair(v,a,&v->group)||memcmp(v->matrix,a->matrix,sizeof v->matrix))return 0;
        }
    }
    return 1;
}

static const Pass *camera_pass(const DvrStreamSemanticSet *s,uint64_t id){
    for(unsigned i=0;i<s->np;i++)if(s->pass[i].receipt.pass==id)return s->pass+i;
    return NULL;
}
int dvr_stream_semantic_camera_pair(const DvrStreamSemanticSet *p,const DvrStreamSemanticSet *c,const DvrCmdJournal *j,
        const DvrCmdLease *lease,uint64_t pass,float turn,float translation,DvrStreamCameraPair *out){
    if(!out)return 0;
    memset(out,0,sizeof *out);
    if(!endpoint_pair(p,c,j,lease)||!p->strict||!pass)return 0;
    const Pass *a=camera_pass(p,pass),*b=camera_pass(c,pass);
    if(!a||!b||!a->camera_ok||!b->camera_ok||!same_pass(&a->receipt,&b->receipt))return 0;
    DvrStreamCameraEndpoint x={.world=a->receipt.world,.camera=a->receipt.camera,.pass=pass,
        .projection_space=a->receipt.projection_space,.complete_pass=1,.known_rows={0,0,0x1fc00000u},.vsf=a->vsf};
    DvrStreamCameraEndpoint y=x;y.vsf=b->vsf;
    return dvr_stream_prepare_camera(&x,&y,1,turn,translation,out);
}
