#include "dvr_stream_state.h"
#include <string.h>

void dvr_stream_state_reset(DvrStreamState *s) {
    memset(s,0,sizeof *s);
    s->frag.color_mask=15;
    s->frag.depth_func=s->frag.alpha_func=s->frag.stencil_func=1;
    s->frag.src_rgb=s->frag.src_a=1; s->frag.depth_far=1.f;
    for (unsigned i=0;i<6;++i) s->tev.stage[i].src_rgb[0]=s->tev.stage[i].src_a[0]=i?15:0;
    for (unsigned i=0;i<RENDER_MAX_ATTRIBS;++i) s->attr[i].k[3]=1.f;
    s->program=RPROG_CLIP;
    /* Unknown rows remain explicitly unknown for interpolation; the zero
     * values reproduce startup defaults only when a complete rebase is
     * proven by the publication contract. */
}

static int program(DvrStreamState *s,int p,int v) {
    if(p<0||p>=RPROG_COUNT) p=RPROG_CLIP;
    if(p==RPROG_H3D_DEFAULT&&(v<0||v>=RENDER_PROG_VARIANTS)) return 0;
    s->program=p; s->variant=v; return 1;
}

static void texconfig(DvrStreamState *s,int en,int t2) {
    s->tex_enable=(uint8_t)(en&7); s->tex2_tc1=(uint8_t)(t2!=0);
}

static int ext(DvrStreamState *s,const DvrCmdLocation *loc,const ROp *op,
        const DvrStreamStateOps *ops,void *ctx) {
    const uint32_t a=op->u.ext.a,b=op->u.ext.b,c=op->u.ext.c;
    unsigned u=op->unit<3?op->unit:0; RTexUnit *t=&s->unit[u];
    switch(op->u.ext.kind) {
    case H3D_VTX: s->h3d_layout=op->u.ext.ptr; s->h3d_layout_flags=op->flags; return 1;
    case H3D_DVR_BATCH: s->batch=op->u.ext.ptr; s->batch_count=a; return 1;
    case H3D_DRAW: {
        if(!(op->flags&2u)&&s->program!=RPROG_H3D_DEFAULT&&
            !program(s,RPROG_H3D_DEFAULT,s->material_variant)) return 0;
        uint16_t saved=s->bools;
        if((op->flags&2u)&&s->program==RPROG_EFT&&!(saved&16u)) s->bools|=32u;
        int ok=ops->draw(ctx,loc,s,op);
        s->bools=saved; return ok;
    }
    case H3D_TEXADDR: t->addr=(uintptr_t)a; t->w=(uint16_t)b; t->h=(uint16_t)(b>>16);
        t->fmt=(uint8_t)c; t->max_level=(uint8_t)((c>>8)&15u); t->min_level=(uint8_t)((c>>12)&15u); return 1;
    case H3D_TEXPARAM: t->wrap_s=a&3u; t->wrap_t=(a>>4)&3u; t->mag=(a>>8)&1u;
        t->min=(a>>12)&7u; t->type=(a>>16)&7u; memcpy(t->border,&b,4); t->lod_bias=op->u.ext.f[0]; return 1;
    case H3D_TEXCFG: texconfig(s,(int)a,(int)b); return 1;
    case H3D_PROGRAM: s->material_variant=(int)a; return program(s,RPROG_H3D_DEFAULT,(int)a);
    case H3D_BLENDCOLOR: memcpy(s->frag.blend_color,&a,4); return 1;
    case H3D_TEXBORDER: memcpy(t->border,&a,4); return 1;
    case H3D_FRAGLIGHT_UNUSED: case H3D_DVR_FOG_TAG: return 1;
    default: return 0; /* unsupported extension cannot silently omit work */
    }
}

int dvr_stream_state_op(DvrStreamState *s,const DvrCmdLocation *loc,const ROp *op,
        const DvrStreamStateOps *ops,void *ctx) {
    if(!s||!loc||!op||!ops||!ops->alias||!ops->lighting||!ops->draw) return 0;
    const RFragState *f=&op->u.frag;
    switch(op->type) {
    case ROP_NONE: case ROP_CALL: return 1; /* the walker expands CALL */
    case ROP_TARGET:
        if(op->u.target.has_color&&op->u.target.color)
            s->color=(DvrStreamTarget){op->u.target.color,op->u.target.w,op->u.target.h,op->u.target.cfmt};
        if(op->u.target.has_depth&&op->u.target.depth)
            s->depth=(DvrStreamTarget){op->u.target.depth,op->u.target.w,op->u.target.h,op->u.target.dfmt};
        return 1;
    case ROP_VIEWPORT: s->vp[0]=op->u.rect.x; s->vp[1]=op->u.rect.y; s->vp[2]=op->u.rect.w; s->vp[3]=op->u.rect.h; return 1;
    case ROP_SCISSOR: s->scissor=op->u.rect.enable!=0; s->sc[0]=op->u.rect.x; s->sc[1]=op->u.rect.y;
        s->sc[2]=op->u.rect.w>0?op->u.rect.w:0; s->sc[3]=op->u.rect.h>0?op->u.rect.h:0; return 1;
    case ROP_FRAG: s->frag=*f; return 1;
    case ROP_BLEND: s->frag.blend_enable=f->blend_enable; s->frag.eq_rgb=f->eq_rgb; s->frag.eq_a=f->eq_a;
        s->frag.src_rgb=f->src_rgb; s->frag.dst_rgb=f->dst_rgb; s->frag.src_a=f->src_a; s->frag.dst_a=f->dst_a;
        memcpy(s->frag.blend_color,f->blend_color,4); s->frag.logic_enable=0; return 1;
    case ROP_LOGICOP: s->frag.logic_enable=f->logic_enable; s->frag.logic_op=f->logic_op; return 1;
    case ROP_ALPHATEST: s->frag.alpha_test=f->alpha_test; s->frag.alpha_func=f->alpha_func; s->frag.alpha_ref=f->alpha_ref; return 1;
    case ROP_STENCIL: s->frag.stencil_test=f->stencil_test; s->frag.stencil_func=f->stencil_func;
        s->frag.stencil_ref=f->stencil_ref; s->frag.stencil_mask=f->stencil_mask; s->frag.stencil_write=f->stencil_write;
        s->frag.stencil_fail=f->stencil_fail; s->frag.stencil_zfail=f->stencil_zfail; s->frag.stencil_zpass=f->stencil_zpass; return 1;
    case ROP_DEPTH: s->frag.depth_test=f->depth_test; s->frag.depth_func=f->depth_func;
        s->frag.depth_write=f->depth_write; s->frag.color_mask=f->color_mask; return 1;
    case ROP_COLORMASK: s->frag.color_mask=f->color_mask; return 1;
    case ROP_CULL: s->frag.cull=f->cull; return 1;
    case ROP_DEPTHMAP: s->frag.depth_near=f->depth_near; s->frag.depth_far=f->depth_far;
        s->frag.poly_offset_enable=f->poly_offset_enable; s->frag.poly_offset_units=f->poly_offset_units;
        s->frag.wbuffer=f->wbuffer; return 1;
    case ROP_TEXUNIT: if(op->unit<3) s->unit[op->unit]=op->u.tex; return 1;
    case ROP_TEXCONFIG: texconfig(s,op->u.texcfg.enable_mask,op->u.texcfg.tex2_from_tc1); return 1;
    case ROP_TEV: s->tev=op->u.tev; return 1;
    case ROP_TEV_CONST:
        for(unsigned i=0;i<6;++i) if(op->u.tev_const.stage_mask&(1u<<i))
            memcpy(s->tev.stage[i].konst,op->u.tev_const.rgba,4);
        return 1;
    case ROP_TEV_STAGES: for(unsigned i=0;i<6;++i) if(op->flags&(1u<<i)) s->tev.stage[i]=op->u.tev.stage[i];
        if(op->unit&1u){s->tev.buf_update_rgb=op->u.tev.buf_update_rgb;s->tev.buf_update_a=op->u.tev.buf_update_a;}
        if(op->unit&2u)memcpy(s->tev.buf_color,op->u.tev.buf_color,4);
        return 1;
    case ROP_PROGRAM: {int p=(int)op->u.program.id,v=0;
        if(op->u.program.key&&!ops->alias(ctx,op->u.program.key,&p,&v))return 0;
        return program(s,p,v);}
    case ROP_EXT: return ext(s,loc,op,ops,ctx);
    case ROP_FL:
        if(op->u.fl.kind==FL_POLYOFFSET){FLPoly x;memcpy(&x,op->u.fl.data,sizeof x);
            s->frag.poly_offset_enable=x.enable;s->frag.poly_offset_units=x.units;}
        return ops->lighting(ctx,loc,op);
    case ROP_FOG: {
        unsigned mask=op->flags?op->flags:(RFOG_MODE|RFOG_FLIP|RFOG_R|RFOG_G|RFOG_B|RFOG_LUT);
        if(mask&RFOG_MODE)s->fog.mode=op->u.fog.mode;
        if(mask&RFOG_FLIP)s->fog.flip=op->u.fog.flip;
        for(unsigned i=0;i<3;++i)if(mask&(RFOG_R<<i))s->fog.rgb[i]=op->u.fog.rgb[i]/255.f;
        if(op->u.fog.key)s->fog.key=op->u.fog.key;
        return 1;}
    case ROP_VS_FLOAT: {
        unsigned reg=op->u.vsf.reg,n=op->unit;
        if(reg>=RENDER_VS_FLOATS)return 1;
        if(n>16)return 0;
        if(n>RENDER_VS_FLOATS-reg)n=RENDER_VS_FLOATS-reg;
        memcpy(s->vsf+reg*4,op->u.vsf.v,n*4*sizeof(float));
        for(unsigned i=reg;i<reg+n;++i)s->known_rows[i/32]|=1u<<(i%32);
        return 1;}
    case ROP_VS_BOOL: s->bools=op->u.vsb.mask; return 1;
    case ROP_ATTRIB: if(op->unit<RENDER_MAX_ATTRIBS){DvrStreamAttr *a=&s->attr[op->unit];
        if(op->u.attrib.ptr){a->key=op->u.attrib.ptr;a->type=op->u.attrib.type&3u;
            a->count=op->u.attrib.count<1?1:op->u.attrib.count>4?4:op->u.attrib.count;
            a->stride=op->u.attrib.stride;a->array=1;}
        else{a->array=0;memcpy(a->k,op->u.attrib.konst,sizeof a->k);}} return 1;
    case ROP_DRAW: return ops->draw(ctx,loc,s,op);
    default: return 0;
    }
}
