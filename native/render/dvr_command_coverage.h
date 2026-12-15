/* Private, conservative proof of original writes and full surface contents.
 * No pixel, resolved draw, uniform, GL handle or guest pointer is retained.
 * Unknown/unsupported reads fail closed; the independent renderer verifies
 * the ordered operations and actual private GL execution separately. */
#ifndef DVR_COMMAND_COVERAGE_H
#define DVR_COMMAND_COVERAGE_H
#include "dvr_command_payloads.h"
#include "fraglight.h"
#include <math.h>

enum {
    NC_PROGRAM=1u<<0, NC_VIEWPORT=1u<<1, NC_SCISSOR=1u<<2, NC_BOOL=1u<<3,
    NC_TEXCFG=1u<<4, NC_LAYOUT=1u<<5, NC_BATCH=1u<<6, NC_MATERIAL=1u<<7,
    NC_FL_ENV=1u<<8, NC_FL_ABS=1u<<9
};
enum {
    NF_BLEND=1u<<0, NF_LOGIC=1u<<1, NF_ALPHA=1u<<2, NF_STENCIL=1u<<3,
    NF_DEPTH=1u<<4, NF_MASK=1u<<5, NF_CULL=1u<<6, NF_RANGE=1u<<7,
    NF_POLY=1u<<8, NF_COLOR=1u<<9, NF_ALL=(1u<<10)-1
};
typedef struct {
    unsigned state,frag,attrs,tev,constants,tev_buffer,fog,tex[3],rows[3];
    unsigned light_parts[8],light_pos,light_spot,light_inputs,light_bind;
} DvrNativeWriters;
static void nc_write(DvrNativeWriters *w,const ROp *op) {
    unsigned u=op->unit;
    switch(op->type) {
    case ROP_VIEWPORT:w->state|=NC_VIEWPORT;break;
    case ROP_SCISSOR:w->state|=NC_SCISSOR;break;
    case ROP_PROGRAM:w->state|=NC_PROGRAM;break;
    case ROP_VS_BOOL:w->state|=NC_BOOL;break;
    case ROP_VS_FLOAT:
        if(u<=16)for(unsigned i=op->u.vsf.reg;i<RENDER_VS_FLOATS&&i<op->u.vsf.reg+u;i++)
            w->rows[i/32]|=1u<<(i%32);
        break;
    case ROP_FRAG:w->frag=NF_ALL;break;
    case ROP_BLEND:w->frag|=NF_BLEND|NF_COLOR|NF_LOGIC;break;
    case ROP_LOGICOP:w->frag|=NF_LOGIC;break;
    case ROP_ALPHATEST:w->frag|=NF_ALPHA;break;
    case ROP_STENCIL:w->frag|=NF_STENCIL;break;
    case ROP_DEPTH:w->frag|=NF_DEPTH|NF_MASK;break;
    case ROP_COLORMASK:w->frag|=NF_MASK;break;
    case ROP_CULL:w->frag|=NF_CULL;break;
    case ROP_DEPTHMAP:w->frag|=NF_RANGE|NF_POLY;break;
    case ROP_TEXCONFIG:w->state|=NC_TEXCFG;break;
    case ROP_TEXUNIT:if(u<3)w->tex[u]=15;break;
    case ROP_TEV:w->tev=w->constants=63;w->tev_buffer=3;break;
    case ROP_TEV_CONST:w->constants|=op->u.tev_const.stage_mask&63;break;
    case ROP_TEV_STAGES:w->tev|=op->flags&63;w->constants|=op->flags&63;w->tev_buffer|=u&3;break;
    case ROP_ATTRIB:if(u<RENDER_MAX_ATTRIBS)w->attrs|=1u<<u;break;
    case ROP_FOG:{
        unsigned mask=op->flags?op->flags:63;
        if(op->u.fog.key)mask|=RFOG_LUT;else mask&=~RFOG_LUT;
        w->fog|=mask;break;}
    case ROP_EXT:
        if(u>=3)u=0;
        switch(op->u.ext.kind) {
        case H3D_VTX:w->state|=NC_LAYOUT;break;
        case H3D_DVR_BATCH:w->state|=NC_BATCH;break;
        case H3D_PROGRAM:w->state|=NC_PROGRAM|NC_MATERIAL;break;
        case H3D_TEXCFG:w->state|=NC_TEXCFG;break;
        case H3D_TEXADDR:w->tex[u]|=1;break;
        case H3D_TEXPARAM:w->tex[u]|=6;break;
        case H3D_TEXBORDER:w->tex[u]|=4;break;
        case H3D_BLENDCOLOR:w->frag|=NF_COLOR;break;
        default:break;
        }break;
    case ROP_FL:
        switch(op->u.fl.kind) {
        case FL_ENV:w->state|=NC_FL_ENV;break;
        case FL_LIGHT:{FLLight l;memcpy(&l,op->u.fl.data,sizeof l);w->light_parts[l.id&7]|=l.parts;break;}
        case FL_POS:{FLPos l;memcpy(&l,op->u.fl.data,sizeof l);for(unsigned i=0;i<l.n&&i<8;i++){
            unsigned id=l.l[i].id&7;w->light_pos|=1u<<id;w->light_spot|=1u<<id;}break;}
        case FL_EYE_POS:{FLEyePos l;memcpy(&l,op->u.fl.data,sizeof l);unsigned seen=0;
            if(!l.n||l.n>8)break;
            for(unsigned i=0;i<l.n;i++){
                unsigned id=l.l[i].id;if(id>=8||l.l[i].has_spot>1||(seen&(1u<<id)))return;
                for(unsigned k=0;k<3;k++)if(!isfinite(l.l[i].pos[k])||(l.l[i].has_spot&&!isfinite(l.l[i].spot[k])))return;
                seen|=1u<<id;
            }
            for(unsigned i=0;i<l.n;i++){unsigned id=l.l[i].id;w->light_pos|=1u<<id;
                if(l.l[i].has_spot)w->light_spot|=1u<<id;}break;}
        case FL_LUTCFG:{FLLutCfg l;memcpy(&l,op->u.fl.data,sizeof l);w->state|=NC_FL_ABS;w->light_inputs|=l.set;break;}
        case FL_LUT:{FLLutBind l;memcpy(&l,op->u.fl.data,sizeof l);if(l.id<24)w->light_bind|=1u<<l.id;break;}
        case FL_POLYOFFSET:w->frag|=NF_POLY;break;
        default:break;
        }break;
    default:break;
    }
}
typedef struct {unsigned category,detail;} DvrNativeReadFailure;
static int nc_fail(DvrNativeReadFailure *f,unsigned category,unsigned detail) {
    if(!f->category)*f=(DvrNativeReadFailure){category,detail};
    return 0;
}
static int nc_rows(const DvrNativeWriters *w,unsigned first,unsigned n,DvrNativeReadFailure *f) {
    if(first>RENDER_VS_FLOATS||n>RENDER_VS_FLOATS-first)return nc_fail(f,DVR_NATIVE_READ_ROW,first);
    for(unsigned i=first;i<first+n;i++)if(!(w->rows[i/32]&(1u<<(i%32))))return nc_fail(f,DVR_NATIVE_READ_ROW,i);
    return 1;
}
static unsigned nc_light_luts(unsigned n) {
    const unsigned d0=1u<<FLI_D0,d1=1u<<FLI_D1,sp=1u<<FLI_SP,fr=1u<<FLI_FR,rb=1u<<FLI_RB,rg=1u<<FLI_RG,rr=1u<<FLI_RR;
    switch(n){case 0:return d0|rr|sp;case 1:return rr|fr|sp;case 2:return rr|d0|d1;case 3:return d0|d1|fr;
    case 4:return rr|rg|rb|d0|d1|sp;case 5:return rr|rg|rb|d0|fr|sp;case 6:return rr|d0|d1|fr|sp;default:return 127;}
}
static int nc_light(const DvrNativeWriters *w,const FLEnv *e) {
    if(!(w->state&NC_FL_ENV))return 0;
    if(!e->enable)return 1;
    unsigned n=e->nlights?e->nlights:1,luts=nc_light_luts(e->config),rows=0;
    const unsigned off[]={FLI_D0,FLI_D1,FLI_FR,FLI_RR,FLI_RG,FLI_RB},ids[]={0,1,0,3,4,5,6};
    if(n>8)n=8;
    for(unsigned i=0;i<6;i++)if(e->lut_off&(1u<<i))luts&=~(1u<<off[i]);
    if(!(w->state&NC_FL_ABS)||(w->light_inputs&luts)!=luts)return 0;
    for(unsigned i=0;i<FLI_COUNT;i++)if(i!=FLI_SP&&(luts&(1u<<i)))rows|=1u<<ids[i];
    for(unsigned i=0;i<n;i++){
        unsigned id=e->perm[i]&7,parts=FLL_COLOR|FLL_CONFIG;
        if(e->da_mask&(1u<<id)){parts|=FLL_DIST;rows|=1u<<(16+id);}
        if((w->light_parts[id]&parts)!=parts||!(w->light_pos&(1u<<id)))return 0;
        if((luts&(1u<<FLI_SP))&&(e->spot_mask&(1u<<id))){
            if(!(w->light_spot&(1u<<id)))return 0;
            rows|=1u<<(8+id);
        }
    }
    return (w->light_bind&rows)==rows;
}
/* Strict sufficient read sets. For dynamically indexed shader rows, require
 * the entire possible range until the exact selected immutable geometry
 * read set is available here. Never substitute unwritten reset values. */
static int nc_draw(const DvrNativeWriters *w,const ROp *op,int program,int variant,
                   unsigned tex_enable,const RTexUnit *units,unsigned fog_mode,
                   const float *vsf,unsigned bools,const FLEnv *light,unsigned palette,DvrNativeReadFailure *f) {
#define ROWS(first,n) nc_rows(w,first,n,f)
    int ext=op->type==ROP_EXT;
    unsigned need=NC_VIEWPORT|NC_SCISSOR|NC_PROGRAM|NC_TEXCFG;
    /* Batch selection is proved by this draw's actual issue receipt,
     * never by seeding the persistent authored batch state. */
    if(ext)need|=NC_LAYOUT;
    if(ext&&!(op->flags&2u))need|=NC_MATERIAL;
    if((w->state&need)!=need)return nc_fail(f,DVR_NATIVE_READ_WRITER,need&~w->state);
    if(w->frag!=NF_ALL)return nc_fail(f,DVR_NATIVE_READ_FRAGMENT,NF_ALL&~w->frag);
    if(w->tev!=63)return nc_fail(f,DVR_NATIVE_READ_TEV_STAGE,63&~w->tev);
    if(w->constants!=63)return nc_fail(f,DVR_NATIVE_READ_TEV_CONSTANT,63&~w->constants);
    if(w->tev_buffer!=3)return nc_fail(f,DVR_NATIVE_READ_TEV_BUFFER,3&~w->tev_buffer);
    for(unsigned i=0;i<3;i++)if(tex_enable&(1u<<i)){
        unsigned mask=(units[i].type==1||units[i].type==4)?15:7;
        if((w->tex[i]&mask)!=mask)return nc_fail(f,DVR_NATIVE_READ_TEXTURE,i);
        /* A cube with no selected payload would retain prior GL binding. */
        if(mask==15&&(!units[i].addr||!units[i].w||!units[i].h))return nc_fail(f,DVR_NATIVE_READ_TEXTURE,i);
    }
    if(program!=RPROG_CLIP&&program!=RPROG_FONT_RECT){
        if(!(w->fog&RFOG_MODE)||(fog_mode==5&&(w->fog&63)!=63))return nc_fail(f,DVR_NATIVE_READ_FOG,fog_mode==5?63&~w->fog:RFOG_MODE);
    }
    if(!nc_light(w,light))return nc_fail(f,DVR_NATIVE_READ_LIGHT,light->enable);
    if(!ext){
        unsigned attrs=program==RPROG_FONT_RECT?1u:program==RPROG_PRIMITIVE?3u:7u;
        if(op->u.draw.indexed&&(op->flags&0x80))attrs=4095;
        if((w->attrs&attrs)!=attrs)return nc_fail(f,DVR_NATIVE_READ_ATTRIB,attrs&~w->attrs);
    }
    switch(program){
    case RPROG_CLIP:return !ext||nc_fail(f,DVR_NATIVE_READ_PROGRAM,program);
    case RPROG_GR_DEFAULT:return (!ext||nc_fail(f,DVR_NATIVE_READ_PROGRAM,program))&&ROWS(0,8);
    case RPROG_PRIMITIVE:return (!ext||nc_fail(f,DVR_NATIVE_READ_PROGRAM,program))&&ROWS(0,12);
    case RPROG_FONT_RECT:return (!ext||nc_fail(f,DVR_NATIVE_READ_PROGRAM,program))&&
        ((w->state&NC_BOOL)||nc_fail(f,DVR_NATIVE_READ_WRITER,NC_BOOL))&&ROWS(0,5);
    case RPROG_EFT:return ((w->state&NC_BOOL)||nc_fail(f,DVR_NATIVE_READ_WRITER,NC_BOOL))&&ROWS(82,11)&&
        ((bools&16u)||ROWS(1,10));
    case RPROG_H3D_DEFAULT:
        if(!ext)return nc_fail(f,DVR_NATIVE_READ_PROGRAM,program);
        if(!(w->state&NC_BOOL))return nc_fail(f,DVR_NATIVE_READ_WRITER,NC_BOOL);
        if(!ROWS(6,2)||!ROWS(86,7)||!ROWS(21,1))return 0;
        if(vsf[7*4+1]!=0.f&&!ROWS(3,3))return 0;
        if(vsf[7*4+3]!=0.f&&!ROWS(20,1))return 0;
        {unsigned skin=(unsigned)variant&7,lit=((unsigned)variant>>3)&3,prog=(unsigned)variant>>5;
        int smooth=skin==H3D_SKIN_SS||skin==H3D_SKIN_S2||((skin==H3D_SKIN_ANY||skin==H3D_SKIN_U2)&&(bools&2u));
        if(smooth&&!ROWS(8,1))return 0;
        if((lit==H3D_LIGHT_HS||(lit==H3D_LIGHT_ANY&&(bools&(1u<<5))))&&!ROWS(22,3))return 0;
        if(lit==H3D_LIGHT_ANY&&(bools&(1u<<12))&&(!ROWS(20,1)||!ROWS(79,6)))return 0;
        if(prog<=2){
            if(!ROWS(10,1))return 0;
            for(unsigned u=0;u+prog<3;u++){
                unsigned row=11+3*u;
                if(bools&(1u<<(9+u))){if(!ROWS(8,1)||!ROWS(row,2))return 0;continue;}
                if(u&&!(bools&(1u<<(12+u))))continue;
                float map=vsf[40+u];
                if(!ROWS(row,(u<2&&map!=4.f)?3:2))return 0;
                if(u<2&&map!=3.f&&map!=4.f&&!ROWS(19,1))return 0;
            }
        }
        if(!palette)return nc_fail(f,DVR_NATIVE_READ_PALETTE,0);
        for(unsigned i=0;i<20;i++)if((palette&(1u<<i))&&!ROWS(25+3*i,3))return 0;
        return 1;}
    default:return nc_fail(f,DVR_NATIVE_READ_PROGRAM,program);
    }
#undef ROWS
}

static int nc_font_rows(const DvrNativeWriters *w,int first,unsigned n,DvrNativeReadFailure *f){
    for(unsigned i=0;i<n;i++){
        int row=first+(int)i;
        if(row<0)row=0;
        if(row>95)row=95;
        if(!nc_rows(w,(unsigned)row,1,f))return 0;
    }
    return 1;
}
static int nc_font_index(float x,int *i){
    if(!isfinite(x)||x<0.f||x>95.f)return 0;
    *i=(int)x;return 1;
}
static float nc_fract(float x){return x-floorf(x);}
/* Shader-authored FONT_RECT record layout. Branches depend only on rows
 * already proved written, so unknown reset/default values never select a
 * smaller read set. Keep the exact clamp semantics of M(r). */
static int nc_font_record(const DvrNativeWriters *w,const float *vsf,unsigned bools,unsigned coordinates,unsigned slot,DvrNativeReadFailure *f){
    unsigned row=9+slot;
    if(row>31)return nc_fail(f,DVR_NATIVE_READ_DYNAMIC,slot);
    if(!nc_rows(w,row,1,f))return 0;
    const float *r=vsf+row*4;
    float x=r[3],y=r[2],z=r[1],a=r[0];int ia,ib,ix,ic;
    if(!nc_font_index(x,&ia)||!nc_font_index(y,&ib)||!nc_font_index(z,&ix)||!isfinite(a))
        return nc_fail(f,DVR_NATIVE_READ_DYNAMIC,row);
    if(!nc_font_rows(w,32+ib,1,f)||!nc_font_rows(w,32+ia,3,f))return 0;
    if(bools&1u){
        if(!nc_font_rows(w,35+ia,2,f))return 0;
        if(bools&4u)ic=ia+5;
        else if(!nc_font_index(a,&ic))return nc_fail(f,DVR_NATIVE_READ_DYNAMIC,row);
        return (!coordinates||nc_font_rows(w,32+ix,1,f))&&nc_font_rows(w,32+ic,2,f);
    }
    if(a>1.f){
        if(!nc_font_index(a,&ic))return nc_fail(f,DVR_NATIVE_READ_DYNAMIC,row);
        if(nc_fract(y)>=.5f&&!nc_font_rows(w,31+ia,1,f))return 0;
        if(!nc_font_rows(w,32+ic,4,f))return 0;
    }
    float t=z,flags=z;int fit=nc_fract(x)>=.5f;
    for(unsigned u=0;u<3;u++){
        float fy=2.f*nc_fract(flags),fx=2.f*nc_fract(2.f*flags);
        unsigned n=fy<1.f?1u:2u;
        if(coordinates&(1u<<u)){
            if(!nc_font_index(t,&ix))return nc_fail(f,DVR_NATIVE_READ_DYNAMIC,row);
            if(fit&&(!nc_rows(w,6,1,f)||((fy<1.f||fx<1.f)&&!nc_rows(w,6+u,1,f))))return 0;
            if(!nc_font_rows(w,32+ix,n,f))return 0;
        }
        t+=(float)n;flags=fx;
    }
    return 1;
}

/* Bounded private surface ledger; a generation is not content knowledge.
 * Root registry entries begin unknown, irrespective of native READY/VALID.
 * Whole clears or full writes from already known sources prove content.
 * known=2 carries a conditional depth overwrite obligation; the consumer
 * verifies actual complete coverage before admitting a root or descendant. */
enum { NC_SURFACE_CAP=512 };
typedef struct { DvrCmdSurfaceDesc desc; uint64_t image; unsigned known,seen; } DvrNativeSurface;
typedef struct {
    DvrNativeWriters writes;
    DvrNativeSurface surfaces[NC_SURFACE_CAP];
    unsigned n,registry,ready,depth_attached,linked,range_seed;
    uint64_t color,depth;
} DvrNativeCoverage;
static DvrNativeSurface *nc_surface(DvrNativeCoverage *c,uint64_t g) {
    if(g)for(unsigned i=0;i<c->n;i++)if(c->surfaces[i].desc.generation==g)return c->surfaces+i;
    return NULL;
}
static int nc_same_shape(const DvrCmdSurfaceDesc *a,const DvrCmdSurfaceDesc *b) {
    return a->generation==b->generation&&a->key==b->key&&a->bytes==b->bytes&&a->w==b->w&&a->h==b->h&&
        a->physical_h==b->physical_h&&a->fmt==b->fmt&&a->scale==b->scale&&a->kind==b->kind;
}
static DvrNativeSurface *nc_entry(DvrNativeCoverage *c,const DvrCmdSurfaceDesc *d,int registry) {
    if(!d->generation||!d->key||!d->w||!d->h||!d->physical_h||!d->scale)return NULL;
    DvrNativeSurface *s=nc_surface(c,d->generation);
    if(s){
        if(!registry||!c->linked||s->seen||!nc_same_shape(&s->desc,d)||s->desc.flags!=d->flags)return NULL;
    }else{
        if((registry&&c->linked)||c->n==NC_SURFACE_CAP)return NULL;
        s=c->surfaces+c->n++;*s=(DvrNativeSurface){.desc=*d};
    }
    s->seen=1;return s;
}
static void nc_begin(DvrNativeCoverage *c,int linked) {
    if(!linked)memset(c,0,sizeof *c);
    else for(unsigned i=0;i<c->n;i++)c->surfaces[i].seen=0;
    c->registry=0;c->linked=linked;
}
static int nc_known(DvrNativeCoverage *c,uint64_t g) {
    DvrNativeSurface *s=nc_surface(c,g);
    return s&&s->known&&(s->desc.flags&DVR_CMD_SURF_READY);
}
static int nc_observation(DvrNativeCoverage *c,const DvrCmdObservation *o) {
    const DvrCmdSurfaceDesc *sd=&o->u.surface.src,*dd=&o->u.surface.dst;
    DvrNativeSurface *s,*d;
    switch(o->kind){
    case DVR_CMD_OBS_REGISTRY_BEGIN:if(c->registry)return 0;c->registry=1;return 1;
    case DVR_CMD_OBS_RETAINED_RANGE:
        if(c->registry!=1||c->linked||c->range_seed||!dvr_cmd_retained_range_valid(&o->u.range))return 0;
        c->range_seed=1;c->writes.frag|=NF_RANGE;return 1;
    case DVR_CMD_OBS_RETAINED_CLEAR:{
        const DvrCmdRetainedClear *r=&o->u.retained_clear;
        if(c->registry!=1||c->linked||!dvr_cmd_retained_clear_valid(r)||
           !(d=nc_surface(c,r->surface.generation))||d->known||!nc_same_shape(&d->desc,&r->surface)||
           d->desc.flags!=r->surface.flags)return 0;
        d->known=1;return 1;}
    case DVR_CMD_OBS_SURFACE:
        if(c->registry!=1||!(d=nc_entry(c,dd,1)))return 0;
        if(dd->kind==DVR_CMD_SURF_DISPLAY_REG){
            if(c->linked&&d->image!=sd->generation)return 0;
            if(sd->generation&&!nc_entry(c,sd,1))return 0;
            d->image=sd->generation;
        }
        return 1;
    case DVR_CMD_OBS_REGISTRY_END:
        if(c->registry!=1)return 0;
        for(unsigned i=0;i<c->n;i++)if(!c->surfaces[i].seen)return 0;
        c->registry=2;return 1;
    case DVR_CMD_OBS_TARGET:{
        unsigned ready=!!(o->flags&DVR_CMD_OBS_EXECUTED),depth=!!(o->flags&DVR_CMD_OBS_DEPTH_ATTACHED);
        if(!c->registry||(sd->generation&&!nc_surface(c,sd->generation))||(dd->generation&&!nc_surface(c,dd->generation)))return 0;
        if(c->registry==1&&c->linked&&(c->color!=sd->generation||c->depth!=dd->generation||c->ready!=ready||c->depth_attached!=depth))return 0;
        c->color=sd->generation;c->depth=dd->generation;c->ready=ready;c->depth_attached=depth;return 1;}
    case DVR_CMD_OBS_ALLOC:return c->registry==2&&nc_entry(c,dd,0)!=NULL;
    case DVR_CMD_OBS_RETIRE:case DVR_CMD_OBS_DISPLAY_UNREGISTER:
        if(o->flags&DVR_CMD_OBS_SKIPPED)return 1;
        if(!(d=nc_surface(c,dd->generation)))return 0;
        if(c->color==dd->generation){c->color=0;c->ready=0;}
        if(c->depth==dd->generation){c->depth=0;c->ready=c->depth_attached=0;}
        for(unsigned i=0;i<c->n;i++)if(c->surfaces[i].image==dd->generation){
            c->surfaces[i].image=0;c->surfaces[i].desc.flags&=~DVR_CMD_SURF_VALID;}
        *d=c->surfaces[--c->n];return 1;
    case DVR_CMD_OBS_DISPLAY_REGISTER:
        if(!(d=nc_entry(c,dd,0)))return 0;
        if(sd->generation){if(!(s=nc_surface(c,sd->generation)))return 0;s->desc.flags&=~DVR_CMD_SURF_VALID;}
        d->image=sd->generation;return 1;
    case DVR_CMD_OBS_CLEAR:
        if(!(d=nc_surface(c,dd->generation))||!nc_same_shape(&d->desc,dd))return 0;
        if(o->flags&DVR_CMD_OBS_EXECUTED){if(!(dd->flags&DVR_CMD_SURF_READY))return 0;d->known=1;}
        else d->known=0;
        return 1;
    case DVR_CMD_OBS_TRANSFER:case DVR_CMD_OBS_COPY:
        if(!(o->flags&DVR_CMD_OBS_EXECUTED))return 1;
        if(!(s=nc_surface(c,sd->generation))||!(d=nc_surface(c,dd->generation))||s==d||
           !nc_same_shape(&s->desc,sd)||!nc_same_shape(&d->desc,dd)||!nc_known(c,sd->generation)||
           !(dd->flags&DVR_CMD_SURF_READY))return 0;
        if(o->flags&DVR_CMD_OBS_FULL_DST)d->known=1;
        else if(!d->known)return 0;
        if(dd->kind==DVR_CMD_SURF_DISPLAY_IMAGE){
            unsigned found=0;
            for(unsigned i=0;i<c->n;i++){
                DvrNativeSurface *r=c->surfaces+i;
                if(r->desc.kind==DVR_CMD_SURF_DISPLAY_REG&&o->u.surface.end>=r->desc.key&&
                   o->u.surface.end-r->desc.key<r->desc.bytes){
                    if(r->image&&r->image!=dd->generation)return 0;
                    r->image=dd->generation;r->desc.flags|=DVR_CMD_SURF_VALID;found=1;break;
                }
            }
            if(!found)return 0;
            /* The native registry reports image allocation READY; validity
             * is an association property of the display registration. */
        }
        return 1;
    case DVR_CMD_OBS_RTT:
        return (o->flags&DVR_CMD_OBS_EXECUTED)&&nc_known(c,sd->generation)&&sd->generation!=c->color&&
            (!c->depth_attached||sd->generation!=c->depth);
    case DVR_CMD_OBS_SCANOUT:
        if(!(o->flags&DVR_CMD_OBS_EXECUTED))return 0;
        d=nc_surface(c,dd->generation);
        return d&&d->image==sd->generation&&(d->desc.flags&DVR_CMD_SURF_VALID)&&nc_known(c,sd->generation);
    default:return 1;
    }
}
#endif
