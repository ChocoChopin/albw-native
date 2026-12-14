#include "dvr_scene_executor.h"
#include "dvr_projection.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

struct DvrSceneExecutor {
    DvrSceneRenderOps ops;
    void *backend;
    DvrSceneLease held,pending;
    DvrSceneSample held_sample,pending_sample;
    int busy,pending_success,pending_new;
    uint32_t *versions;
    size_t version_capacity;
    uint64_t validated_epoch,validated_sequence;
};

/* The runtime projection maps seated metres to an upright [0,1] clip.
 * The captured stage maps native world to seated metres. The raw PICA
 * render target is portrait: upright (x,y) -> raw (y,-x), and GL depth is
 * [-1,1]. Match the canonical scan rotation (rot=4, top-first export). */
int dvr_scene_optical_clip(const DvrSceneCamera *c,const DvrSceneRenderRequest *q,unsigned eye,float out[16]){
    if(!c||!q||!out||eye>1||!c->valid||!isfinite(c->metres_per_unit)||c->metres_per_unit<=0.f||
       !dvr_finite_floats(c->world_to_seated,12)||!dvr_finite_floats(q->view[eye],16)||
       !dvr_finite_floats(q->projection[eye],16))return 0;
    double v[16]={0},p[16]={0};
    for(unsigned r=0;r<4;r++)for(unsigned col=0;col<4;col++)for(unsigned k=0;k<4;k++){
        double s=k<3?c->world_to_seated[k*4+col]:(col==3?1.:0.);
        v[4*r+col]+=(double)q->view[eye][4*k+r]*s;
    }
    for(unsigned r=0;r<4;r++)for(unsigned col=0;col<4;col++)for(unsigned k=0;k<4;k++)
        p[4*r+col]+=(double)q->projection[eye][4*k+r]*v[4*k+col];
    float clip[16];
    for(unsigned col=0;col<4;col++){
        clip[4*col]=(float)p[4+col];clip[4*col+1]=(float)-p[col];
        clip[4*col+2]=(float)(2*p[8+col]-p[12+col]);clip[4*col+3]=(float)p[12+col];
    }
    if(!dvr_finite_floats(clip,16))return 0;
    memcpy(out,clip,sizeof clip);return 1;
}

static int range(size_t bytes,uint32_t off,size_t size){return off&&off<=bytes&&size<=bytes-off;}
static int surface_ok(const DvrScenePacketView *v,int32_t i){return i>=0&&(uint32_t)i<v->surface_count&&v->surfaces[i].used;}
static int resource_ok(const DvrScenePacketView *v,uint32_t i,uint32_t kind){
    if(i>=v->resource_count)return 0;
    const DvrSceneResource *r=&v->resources[i];
    if(r->type!=kind||!r->producer_id||!r->lifetime||!r->version)return 0;
    if(kind==DVR_SCENE_RESOURCE_PROGRAM)return r->program.vertex_source&&r->program.fragment_source&&
        r->program.vertex_bytes&&r->program.fragment_bytes&&r->program.vertex_bytes<=INT32_MAX&&r->program.fragment_bytes<=INT32_MAX;
    return r->texture.gl_name&&r->texture.width&&r->texture.height&&r->texture.levels&&
        r->texture.base_level<=r->texture.max_level&&r->texture.max_level<r->texture.levels;
}
static int node_write(const DvrSceneNode *n,int32_t s){for(unsigned k=0;k<n->nw;k++)if(n->w[k].surf==s)return 1;return 0;}
static int node_read(const DvrSceneNode *n,int32_t s){for(unsigned k=0;k<n->nr;k++)if(n->r[k].surf==s)return 1;return 0;}
static int draw_geometry(const DvrScenePacketView *v,const InterpDraw *d){
    if(!d->count||d->count>INT32_MAX||d->instance_count>INT32_MAX||d->kind<INTERP_DRAW_ARRAYS||d->kind>INTERP_DRAW_EXT)return 0;
    int64_t lo=0,hi=(int64_t)d->count-1;
    if(d->kind!=INTERP_DRAW_ARRAYS){
        if((d->index_type!=1&&d->index_type!=2)||!v->indices||d->ioff>v->index_bytes||
           d->count>(v->index_bytes-d->ioff)/d->index_type)return 0;
        uint32_t mn=UINT32_MAX,mx=0;
        for(uint32_t i=0;i<d->count;i++){
            const uint8_t *p=v->indices+d->ioff+(size_t)i*d->index_type;
            uint32_t j=p[0];if(d->index_type==2)j|=(uint32_t)p[1]<<8;
            if(j<mn)mn=j;
            if(j>mx)mx=j;
        }
        lo=(int64_t)mn+d->basevertex;hi=(int64_t)mx+d->basevertex;
    }
    if(lo<0||hi<lo)return 0;
    static const uint32_t width[]={1,1,2,4};
    for(unsigned i=0;i<RENDER_MAX_ATTRIBS;i++){
        const InterpAttr *a=&d->attr[i];
        if(!a->enabled)continue;
        if(a->type>3||!a->count||a->count>4||a->stride>INT32_MAX||!v->vertices)return 0;
        uint64_t elem=(uint64_t)a->count*width[a->type],stride=a->stride?a->stride:elem;
        if((uint64_t)a->offset>v->vertex_bytes||elem>v->vertex_bytes-a->offset||
           (uint64_t)hi>(v->vertex_bytes-a->offset-elem)/stride)return 0;
    }
    if(d->instance_count&&(d->kind!=INTERP_DRAW_EXT||d->shadow_receiver||!v->vertices||
        d->instance_offset>v->vertex_bytes||d->instance_count>(v->vertex_bytes-d->instance_offset)/(3*sizeof(float))))return 0;
    return 1;
}
static int draw_decode(const DvrScenePacket *p,const DvrScenePacketView *v,uint32_t i,
        InterpDraw *d,DvrSceneState *st,DvrSceneVsf *vs,DvrSceneDrawResources *rs,int check_geometry){
    const DvrSceneNode *n=&v->nodes[i];
    if(!range(v->arena_bytes,n->rec,sizeof *d))return 0;
    memcpy(d,v->arena+n->rec,sizeof *d);
    if(!range(v->arena_bytes,d->blk[INTERP_BLK_STATE],sizeof *st)||!range(v->arena_bytes,d->blk[INTERP_BLK_VSF],sizeof *vs)||
       !dvr_scene_draw_resources(p,i,rs)||!resource_ok(v,rs->program,DVR_SCENE_RESOURCE_PROGRAM))return 0;
    memcpy(st,v->arena+d->blk[INTERP_BLK_STATE],sizeof *st);memcpy(vs,v->arena+d->blk[INTERP_BLK_VSF],sizeof *vs);
    /* Logical H3D program identity and resolved extension variant occupy
       different namespaces. spec_base_id() captures COUNT + variant;
       cur_program() normalizes an out-of-range variant to zero. */
    int base=v->resources[rs->program].program.base_id;
    int variant=st->prog_variant>=0&&st->prog_variant<RENDER_PROG_VARIANTS?st->prog_variant:0;
    int program_match=st->prog_id>=0&&st->prog_id<RPROG_COUNT&&
        (base==st->prog_id||(st->prog_id==RPROG_H3D_DEFAULT&&base==RPROG_COUNT+variant));
    if(!program_match||
       (rs->flags&~(DVR_SCENE_DRAW_OPTICAL|DVR_SCENE_DRAW_LAYOUT|DVR_SCENE_DRAW_FOG))||
       ((rs->flags&DVR_SCENE_DRAW_OPTICAL)&&
        ((rs->optical_eye!=1&&rs->optical_eye!=2)||!(n->eye_mask&rs->optical_eye)))||
       ((rs->flags&DVR_SCENE_DRAW_FOG)&&!range(v->arena_bytes,rs->fog_offset,128*2*sizeof(float))))return 0;
    if((d->surf_c>=0&&(!surface_ok(v,d->surf_c)||(!node_write(n,d->surf_c)&&!node_read(n,d->surf_c))))||
       ((d->rw&(INTERP_RW_D_READ|INTERP_RW_D_WRITE))&&(!surface_ok(v,d->surf_d)||(!node_write(n,d->surf_d)&&!node_read(n,d->surf_d))))||
       (d->surf_c<0&&!(d->rw&(INTERP_RW_D_READ|INTERP_RW_D_WRITE))))return 0;
    for(unsigned k=0;k<3;k++){
        const InterpUnit *u=&d->unit[k];
        switch(u->mode){
        case INTERP_UNIT_NONE:break;
        case INTERP_UNIT_RTT:if(!surface_ok(v,u->surf)||!node_read(n,u->surf)||u->surf==d->surf_c||u->surf==d->surf_d)return 0;break;
        case INTERP_UNIT_TEX2D:case INTERP_UNIT_CUBE:
            if(!resource_ok(v,rs->texture[k],DVR_SCENE_RESOURCE_TEXTURE)||u->eff<1)return 0;
            if(u->mode==INTERP_UNIT_CUBE){
                if(u->pair==INTERP_PAIR_TEX){if(!resource_ok(v,rs->paired_texture[k],DVR_SCENE_RESOURCE_TEXTURE))return 0;}
                else if(u->pair==INTERP_PAIR_RTT){if(!surface_ok(v,u->pair_surf)||!node_read(n,u->pair_surf)||u->pair_surf==d->surf_c||u->pair_surf==d->surf_d)return 0;}
                else if(u->pair!=INTERP_PAIR_ZERO)return 0;
            }
            break;
        default:return 0;
        }
    }
    /* Ignore legacy Program pointer and texture names: the backend only
     * receives typed immutable resource indices. */
    d->prog=0;d->prog_name=0;for(unsigned k=0;k<3;k++)d->unit[k].tex=d->unit[k].pair_tex=0;
    return !check_geometry||draw_geometry(v,d);
}

static int validate_graph(DvrSceneExecutor *e,const DvrScenePacket *p,const DvrScenePacketInfo *m,const DvrScenePacketView *v){
    if(!m||!v->arena||!v->nodes||!v->surfaces||!v->node_count||!v->surface_count||
       (v->resource_count&&!v->resources)||v->surface_count>65536||v->node_count>1000000||
       v->node_count!=m->node_count||v->surface_count!=m->surface_count||
       !surface_ok(v,m->left_output)||!surface_ok(v,m->right_output)||m->left_output==m->right_output)return 0;
    if(m->flags&DVR_SCENE_BOTTOM_VALID){
        if(m->bottom_output>=0){
            if(!surface_ok(v,m->bottom_output)||m->bottom_output==m->left_output||m->bottom_output==m->right_output)return 0;
        }else if(!resource_ok(v,m->bottom_resource,DVR_SCENE_RESOURCE_TEXTURE))return 0;
    }
    if(m->panel_enabled&&m->panel_bottom&&!(m->flags&DVR_SCENE_BOTTOM_VALID))return 0;
    if(e->version_capacity<v->surface_count){
        uint32_t *n=realloc(e->versions,(size_t)v->surface_count*sizeof *n);if(!n)return 0;
        e->versions=n;e->version_capacity=v->surface_count;
    }
    uint32_t *ver=e->versions;
    for(uint32_t i=0;i<v->surface_count;i++){
        const DvrSceneSurface *s=&v->surfaces[i];ver[i]=UINT32_MAX;
        if(!s->used)continue;
        if(s->d.w<=0||s->d.h<=0||s->d.ph<=0||s->d.scale<=0||(int64_t)s->d.w*s->d.scale>16384||
           (int64_t)s->d.ph*s->d.scale>16384)return 0;
        if(s->seed_resource!=DVR_SCENE_NO_RESOURCE){if(!resource_ok(v,s->seed_resource,DVR_SCENE_RESOURCE_SEED))return 0;ver[i]=s->seed_version;}
    }
    unsigned optical=0;
    for(uint32_t i=0;i<v->node_count;i++){
        const DvrSceneNode *n=&v->nodes[i];if(!n->keep)continue;
        if(n->nr>6||!n->nw||n->nw>2||!n->eye_mask||(n->eye_mask&~7u))return 0;
        for(unsigned k=0;k<n->nr;k++)if(!surface_ok(v,n->r[k].surf)||ver[n->r[k].surf]!=n->r[k].ver)return 0;
        for(unsigned k=0;k<n->nw;k++){
            int32_t s=n->w[k].surf;uint32_t w=n->w[k].ver;
            if(!surface_ok(v,s)||!w||w==UINT32_MAX||(ver[s]!=UINT32_MAX&&w<=ver[s])||
               (n->w[k].load&&(ver[s]==UINT32_MAX||ver[s]!=w-1)))return 0;
        }
        switch(n->type){
        case DVR_SCENE_REC_DRAW:{InterpDraw d;DvrSceneState st;DvrSceneVsf vs;DvrSceneDrawResources rs;
            if(!draw_decode(p,v,i,&d,&st,&vs,&rs,1))return 0;
            if(rs.flags&DVR_SCENE_DRAW_OPTICAL)optical|=rs.optical_eye;
            break;}
        case DVR_SCENE_REC_FILL:{InterpFill f;if(!range(v->arena_bytes,n->rec,sizeof f))return 0;memcpy(&f,v->arena+n->rec,sizeof f);if(n->nw!=1||!node_write(n,f.surf))return 0;break;}
        case DVR_SCENE_REC_CLEAR:{InterpClear c;if(!range(v->arena_bytes,n->rec,sizeof c))return 0;memcpy(&c,v->arena+n->rec,sizeof c);if(n->nw!=1||!node_write(n,c.surf))return 0;break;}
        case DVR_SCENE_REC_BLIT:{InterpBlit b;if(!range(v->arena_bytes,n->rec,sizeof b))return 0;memcpy(&b,v->arena+n->rec,sizeof b);if(n->nw!=1||!node_write(n,b.dst)||!node_read(n,b.src)||b.src==b.dst)return 0;break;}
        default:return 0;
        }
        for(unsigned k=0;k<n->nw;k++)ver[n->w[k].surf]=n->w[k].ver;
    }
    int32_t outputs[3]={m->left_output,m->right_output,m->bottom_output};
    unsigned count=(m->flags&DVR_SCENE_BOTTOM_VALID)&&m->bottom_output>=0?3:2;
    for(unsigned i=0;i<count;i++){
        int32_t s=outputs[i];if(v->surfaces[s].d.depth||ver[s]==UINT32_MAX||ver[s]!=v->surfaces[s].final_version)return 0;
    }
    return optical==3; /* actual geometry in both eyes; no raster-only success */
}

static int sample_valid(const DvrSceneLease *l,const DvrSceneSample *s,uint64_t hz){
    if(!l->current||!s->current||(s->current!=l->current&&s->current!=l->previous)||
       (s->previous&&s->previous!=l->previous&&s->previous!=l->current)||
       !s->epoch||!s->sample_qpc||!s->current_tick||!isfinite(s->alpha)||s->alpha<0||s->alpha>1)return 0;
    const DvrScenePacketInfo *m=dvr_scene_packet_info(s->current);
    if(!m||m->world_epoch!=s->epoch||m->tick!=s->current_tick||m->qpc_hz!=hz||
       (m->flags&(DVR_SCENE_COMPLETE|DVR_SCENE_ELIGIBLE|DVR_SCENE_CAMERA_VALID))!=(DVR_SCENE_COMPLETE|DVR_SCENE_ELIGIBLE|DVR_SCENE_CAMERA_VALID)||
       !dvr_scene_packet_admissible(s->current)||!dvr_scene_packet_ready(s->current))return 0;
    if(s->mode==DVR_SCENE_INTERPOLATED){
        const DvrScenePacketInfo *a=s->previous?dvr_scene_packet_info(s->previous):NULL;
        if(!a||a->world_epoch!=s->epoch||a->tick!=s->previous_tick||s->current_tick-s->previous_tick!=1||
           s->alpha<=0||s->alpha>=1||!dvr_scene_packet_admissible(s->previous)||!dvr_scene_packet_ready(s->previous))return 0;
    }else if((s->mode!=DVR_SCENE_ENDPOINT&&s->mode!=DVR_SCENE_HELD_WORLD)||
             s->previous_tick!=s->current_tick||s->alpha!=1.f)return 0;
    return 1;
}

DvrSceneExecutor *dvr_scene_executor_create(const DvrSceneRenderOps *o,void *b){
    if(!o||!o->begin||!o->surface||!o->draw||!o->fill||!o->clear||!o->blit||!o->output||!o->end)return NULL;
    DvrSceneExecutor *e=calloc(1,sizeof *e);if(e){e->ops=*o;e->backend=b;}return e;
}

int dvr_scene_executor_render(DvrSceneExecutor *e,const DvrSceneRenderRequest *q,DvrSceneRenderResult *out){
    if(out)memset(out,0,sizeof *out);
    if(!e||!q||!out||e->busy||!q->target_world_qpc||!q->qpc_hz||!q->texture[0]||!q->texture[1]||q->texture[0]==q->texture[1])return 0;
    DvrSceneSample sample={0};int fresh=0;
    if(dvr_scene_try_acquire(&e->pending)){
        if(dvr_scene_sample(&e->pending,q->target_world_qpc,&sample)&&sample_valid(&e->pending,&sample,q->qpc_hz)&&
           (!e->held.current||sample.epoch>e->held_sample.epoch||(sample.epoch==e->held_sample.epoch&&sample.sample_qpc>e->held_sample.sample_qpc)))fresh=1;
        if(!fresh)dvr_scene_release(&e->pending);
    }
    const DvrScenePacketInfo *m=NULL;DvrScenePacketView v={0};float clip[2][16];
    for(;;){
        if(!fresh){if(!sample_valid(&e->held,&e->held_sample,q->qpc_hz))return 0;sample=e->held_sample;}
        m=dvr_scene_packet_info(sample.current);
        int valid=m&&dvr_scene_packet_view(sample.current,&v);
        if(valid&&(e->validated_epoch!=m->world_epoch||e->validated_sequence!=m->scene_sequence)){
            valid=validate_graph(e,sample.current,m,&v);
            if(valid){e->validated_epoch=m->world_epoch;e->validated_sequence=m->scene_sequence;}
        }
        if(valid&&dvr_scene_optical_clip(&m->camera,q,0,clip[0])&&dvr_scene_optical_clip(&m->camera,q,1,clip[1]))break;
        if(!fresh)return 0;
        dvr_scene_release(&e->pending);fresh=0;
    }
    e->busy=1;e->pending_new=fresh;e->pending_sample=sample;e->pending_success=0;
    const DvrSceneRenderOps *o=&e->ops;void *b=e->backend;
    int ok=o->begin(b,m,&v);uint32_t flags=0,draws=0,optical=0;
    for(uint32_t i=0;i<v.surface_count&&ok;i++)if(v.surfaces[i].used){
        const DvrSceneSurface *s=&v.surfaces[i];ok=o->surface(b,i,s,s->seed_resource==DVR_SCENE_NO_RESOURCE?NULL:&v.resources[s->seed_resource]);
    }
    for(uint32_t i=0;i<v.node_count&&ok;i++){
        const DvrSceneNode *n=&v.nodes[i];if(!n->keep)continue;
        switch(n->type){
        case DVR_SCENE_REC_DRAW:{InterpDraw d;DvrSceneState st;DvrSceneVsf vs;DvrSceneDrawResources rs;
            float affine[12];uint32_t af=0;
            ok=draw_decode(sample.current,&v,i,&d,&st,&vs,&rs,0)&&dvr_scene_sample_draw(&sample,i,affine,&af)&&
                !(af&DVR_SCENE_DRAW_UNSUPPORTED)&&((af&DVR_SCENE_DRAW_AFFINE)==0||dvr_finite_floats(affine,12));
            if(ok){const float *target=(rs.flags&DVR_SCENE_DRAW_OPTICAL)?clip[rs.optical_eye==2]:NULL;
                unsigned eye=rs.optical_eye?rs.optical_eye:n->eye_mask;
                ok=o->draw(b,&d,&st,&vs,&rs,eye,(af&DVR_SCENE_DRAW_AFFINE)?affine:NULL,target);draws++;optical+=target!=NULL;}
            break;}
        case DVR_SCENE_REC_FILL:{InterpFill f;memcpy(&f,v.arena+n->rec,sizeof f);ok=o->fill(b,&f);break;}
        case DVR_SCENE_REC_BLIT:{InterpBlit x;memcpy(&x,v.arena+n->rec,sizeof x);ok=o->blit(b,&x);break;}
        case DVR_SCENE_REC_CLEAR:{InterpClear x;memcpy(&x,v.arena+n->rec,sizeof x);ok=o->clear(b,&x);break;}
        default:ok=0;break;
        }
    }
    if(ok)ok=o->output(b,m,q,&flags)&&(flags&DVR_SCENE_RENDER_PAIR);
    if(!o->end(b,ok))ok=0;
    if(ok)ok=dvr_scene_packet_admissible(sample.current)&&(!sample.previous||dvr_scene_packet_admissible(sample.previous));
    if(!ok)return 0;
    e->pending_success=1;
    *out=(DvrSceneRenderResult){sample.epoch,m->scene_sequence,sample.sample_qpc,sample.previous_tick,sample.current_tick,
        sample.alpha,m->area,fresh?sample.mode:DVR_SCENE_HELD_WORLD,flags,draws,optical};
    return 1;
}
int dvr_scene_executor_busy(const DvrSceneExecutor *e){return e&&e->busy;}
int dvr_scene_executor_pending_admissible(const DvrSceneExecutor *e){
    return e&&e->busy&&e->pending_success&&dvr_scene_packet_admissible(e->pending_sample.current)&&
        (!e->pending_sample.previous||dvr_scene_packet_admissible(e->pending_sample.previous));
}
void dvr_scene_executor_retire(DvrSceneExecutor *e,int gpu_success){
    if(!e||!e->busy)return;
    if(e->pending_new){
        if(gpu_success&&dvr_scene_executor_pending_admissible(e)){
            if(e->held.current)dvr_scene_release(&e->held);
            e->held=e->pending;memset(&e->pending,0,sizeof e->pending);e->held_sample=e->pending_sample;
        }else dvr_scene_release(&e->pending);
    }
    e->busy=e->pending_new=e->pending_success=0;memset(&e->pending_sample,0,sizeof e->pending_sample);
    if(e->held.current&&!dvr_scene_packet_admissible(e->held_sample.current)){dvr_scene_release(&e->held);memset(&e->held_sample,0,sizeof e->held_sample);}
}
int dvr_scene_executor_destroy(DvrSceneExecutor *e){
    if(!e)return 1;
    if(e->busy)return 0;
    if(e->held.current)dvr_scene_release(&e->held);
    free(e->versions);free(e);return 1;
}
