/* Actual retained-geometry executor for the independent WGL owner. All
 * mutable state, programs, buffers, LUTs, samplers, VAOs, FBOs and texture
 * render targets belong to this context. The only shared GL names are the
 * producer's explicitly retained immutable texture versions. */
#include "dvr_scene_gl.h"
#include "dvr_projection.h"
#include "fraglight.h"
#include "../platform/gl.h"
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Desktop GL only; the independent context negotiates this profile. */
#define GL_READ_FRAMEBUFFER 0x8CA8
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#define GL_COLOR 0x1800
#define GL_DEPTH_STENCIL 0x84F9
#define GL_UNSIGNED_INT_24_8 0x84FA
#define GL_STENCIL_TEST 0x0B90
#define GL_POLYGON_OFFSET_FILL 0x8037
#define GL_COLOR_LOGIC_OP 0x0BF2
#define GL_TEXTURE_CUBE_MAP 0x8513
#define GL_TEXTURE_SWIZZLE_A 0x8E45
#define GL_TEXTURE_BORDER_COLOR 0x1004
#define GL_TEXTURE_WRAP_R 0x8072
#define GL_TEXTURE_MIN_LOD 0x813A
#define GL_TEXTURE_MAX_LOD 0x813B
#define GL_TEXTURE_BASE_LEVEL 0x813C
#define GL_TEXTURE_MAX_LEVEL 0x813D
#define GL_TEXTURE_LOD_BIAS 0x8501
#define GL_RG 0x8227
#define GL_RG32F 0x8230
#define GL_COPY_WRITE_BUFFER 0x8F37
#define GL_NO_ERROR 0

#define DVR_GL_EXTRA(X) \
    X(void,glBlitFramebuffer,(GLint,GLint,GLint,GLint,GLint,GLint,GLint,GLint,GLbitfield,GLenum)) \
    X(void,glColorMask,(GLboolean,GLboolean,GLboolean,GLboolean)) \
    X(void,glStencilFunc,(GLenum,GLint,GLuint)) \
    X(void,glStencilOp,(GLenum,GLenum,GLenum)) \
    X(void,glStencilMask,(GLuint)) \
    X(void,glBlendFuncSeparate,(GLenum,GLenum,GLenum,GLenum)) \
    X(void,glBlendEquationSeparate,(GLenum,GLenum)) \
    X(void,glBlendColor,(GLfloat,GLfloat,GLfloat,GLfloat)) \
    X(void,glCullFace,(GLenum)) \
    X(void,glFrontFace,(GLenum)) \
    X(void,glPolygonOffset,(GLfloat,GLfloat)) \
    X(void,glDepthRange,(double,double)) \
    X(void,glLogicOp,(GLenum)) \
    X(void,glClearBufferfv,(GLenum,GLint,const GLfloat *)) \
    X(void,glClearBufferfi,(GLenum,GLint,GLfloat,GLint)) \
    X(void,glUniform4iv,(GLint,GLsizei,const GLint *)) \
    X(void,glUniform2i,(GLint,GLint,GLint)) \
    X(void,glUniform4f,(GLint,GLfloat,GLfloat,GLfloat,GLfloat)) \
    X(void,glVertexAttrib4f,(GLuint,GLfloat,GLfloat,GLfloat,GLfloat)) \
    X(void,glDisableVertexAttribArray,(GLuint)) \
    X(void,glDrawElementsBaseVertex,(GLenum,GLsizei,GLenum,const void *,GLint)) \
    X(void,glDrawElementsInstancedBaseVertex,(GLenum,GLsizei,GLenum,const void *,GLsizei,GLint)) \
    X(void,glVertexAttribDivisor,(GLuint,GLuint)) \
    X(void,glDrawBuffers,(GLsizei,const GLenum *)) \
    X(void,glReadBuffer,(GLenum)) \
    X(void,glGenSamplers,(GLsizei,GLuint *)) \
    X(void,glDeleteSamplers,(GLsizei,const GLuint *)) \
    X(void,glBindSampler,(GLuint,GLuint)) \
    X(void,glSamplerParameteri,(GLuint,GLenum,GLint)) \
    X(void,glSamplerParameterf,(GLuint,GLenum,GLfloat)) \
    X(void,glSamplerParameterfv,(GLuint,GLenum,const GLfloat *)) \
    X(void,glDeleteVertexArrays,(GLsizei,const GLuint *)) \
    X(void,glDeleteProgram,(GLuint))

typedef struct {
#define DECL(r,n,a) r(GLPCS *p_##n)a;
    GL_FUNCS(DECL)
    DVR_GL_EXTRA(DECL)
#undef DECL
} SceneGL;
#define G(n) c->gl.p_gl##n

typedef struct { InterpSurfDesc desc;GLuint texture,fbo; } SceneTarget;
typedef struct { GLuint color,depth,fbo; } SceneFbo;
typedef struct {
    uint64_t id,lifetime,version,used;
    GLuint name;
    GLint regs,b,src,cmb,konst,buf,bufcol,alpha,texcfg,scale,ws,fog,fog_color;
    GLint batch,receiver,offset;
    GLint fl_cfg,fl_in,fl_scale,fl_amb,fl_light;
} SceneProgram;
enum { DVR_SCENE_MAX_PROGRAMS=512, DVR_SCENE_MAX_FBO=4096 };
struct DvrSceneGl {
    SceneGL gl;
    DvrSceneGlOptions opts;
    DvrScenePacketView view;
    DvrScenePacketInfo info;
    SceneTarget *targets;size_t target_count;
    SceneTarget panel[2];
    unsigned panel_draws[2],panel_flip[2];
    SceneFbo *fbos;size_t fbo_count,fbo_cap;
    SceneProgram programs[DVR_SCENE_MAX_PROGRAMS];
    uint64_t use_clock,epoch,scene;
    GLuint vao,vbo,ibo,samplers[4],fog,light,scan,scan_fbo;
    GLint scan_rot,scan_cursor;
    uint32_t light_rows[24],fog_offset;
    int active;
};

static GLenum errors(DvrSceneGl *c){
    /* Independent error domain: do not call the capture-window sticky
     * gl_err_drain() helper, whose globals belong to the native owner. */
    GLenum first=0;
    for(int i=0;i<16;i++){GLenum e=G(GetError)();if(!e)break;if(!first)first=e;}
    return first;
}

static GLuint shader(DvrSceneGl *c,GLenum stage,const char *source,size_t bytes){
    if(!source||!bytes||bytes>INT_MAX)return 0;
    GLuint s=G(CreateShader)(stage);if(!s)return 0;
    GLint len=(GLint)bytes,ok=0;
    G(ShaderSource)(s,1,&source,&len);G(CompileShader)(s);G(GetShaderiv)(s,GL_COMPILE_STATUS,&ok);
    if(!ok){char log[512]={0};G(GetShaderInfoLog)(s,sizeof log-1,NULL,log);fprintf(stderr,"DVR_SCENE_GL: shader %s\n",log);G(DeleteShader)(s);return 0;}
    return s;
}
static GLuint link_program(DvrSceneGl *c,const char *vs,size_t vn,const char *fs,size_t fn){
    GLuint v=shader(c,GL_VERTEX_SHADER,vs,vn),f=v?shader(c,GL_FRAGMENT_SHADER,fs,fn):0,p=0;
    if(v&&f){p=G(CreateProgram)();if(p){
        G(AttachShader)(p,v);G(AttachShader)(p,f);G(LinkProgram)(p);GLint ok=0;G(GetProgramiv)(p,GL_LINK_STATUS,&ok);
        if(!ok){char log[512]={0};G(GetProgramInfoLog)(p,sizeof log-1,NULL,log);fprintf(stderr,"DVR_SCENE_GL: link %s\n",log);G(DeleteProgram)(p);p=0;}
    }}
    if(v)G(DeleteShader)(v);
    if(f)G(DeleteShader)(f);
    return p;
}
static GLint loc(DvrSceneGl *c,GLuint p,const char *s){return G(GetUniformLocation)(p,s);}
static void uniform_i(DvrSceneGl *c,GLuint p,const char *s,int v){GLint l=loc(c,p,s);if(l>=0)G(Uniform1i)(l,v);}
static SceneProgram *program(DvrSceneGl *c,uint32_t index){
    const DvrSceneResource *r=&c->view.resources[index];
    SceneProgram *slot=NULL;
    for(unsigned i=0;i<DVR_SCENE_MAX_PROGRAMS;i++){
        SceneProgram *p=&c->programs[i];
        if(p->name&&p->id==r->producer_id&&p->lifetime==r->lifetime&&p->version==r->version){p->used=++c->use_clock;return p;}
        if(!slot||!p->name||(slot->name&&p->used<slot->used))slot=p;
    }
    const DvrSceneProgramRecipe *recipe=&r->program;
    GLuint name=link_program(c,recipe->vertex_source,recipe->vertex_bytes,recipe->fragment_source,recipe->fragment_bytes);
    if(!name)return NULL;
    if(slot->name)G(DeleteProgram)(slot->name);
    *slot=(SceneProgram){.id=r->producer_id,.lifetime=r->lifetime,.version=r->version,.used=++c->use_clock,.name=name};
    G(UseProgram)(name);
#define L(field,s) slot->field=loc(c,name,s)
    L(regs,"c");L(b,"b");L(src,"tev_src");L(cmb,"tev_cmb");L(konst,"tev_const");L(buf,"tev_buf");L(bufcol,"tev_bufcol");
    L(alpha,"alpha_test");L(texcfg,"texcfg");L(scale,"res_scale");L(ws,"u_ws");L(fog,"fog");L(fog_color,"fog_color");
    L(batch,"dvr_batch_active");L(receiver,"dvr_shadow_receiver");L(offset,"dvr_temporal_offset");
    L(fl_cfg,"fl_cfg");L(fl_in,"fl_in");L(fl_scale,"fl_scale");L(fl_amb,"fl_amb");L(fl_light,"fl_l");
#undef L
    uniform_i(c,name,"tex0",0);uniform_i(c,name,"tex1",1);uniform_i(c,name,"tex2",2);uniform_i(c,name,"texcube0",3);
    uniform_i(c,name,"fl_lut",4);uniform_i(c,name,"fog_lut",6);
    return slot;
}

static int new_tex(DvrSceneGl *c,GLuint *out,int depth,int fmt,int w,int h){
    GLuint t=0;G(GenTextures)(1,&t);if(!t)return 0;
    G(ActiveTexture)(GL_TEXTURE0);G(BindTexture)(GL_TEXTURE_2D,t);
    GLint bound=0;G(GetIntegerv)(0x8069,&bound);
    if((GLuint)bound!=t){G(DeleteTextures)(1,&t);return 0;}
    if(depth)G(TexImage2D)(GL_TEXTURE_2D,0,GL_DEPTH24_STENCIL8,w,h,0,GL_DEPTH_STENCIL,GL_UNSIGNED_INT_24_8,NULL);
    else{G(TexImage2D)(GL_TEXTURE_2D,0,GL_RGBA8,w,h,0,GL_RGBA,GL_UNSIGNED_BYTE,NULL);
        if(fmt==RFMT_RGB8||fmt==RFMT_RGB565)G(TexParameteri)(GL_TEXTURE_2D,GL_TEXTURE_SWIZZLE_A,1);}
    G(TexParameteri)(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);G(TexParameteri)(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    G(TexParameteri)(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);G(TexParameteri)(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    if(errors(c)){G(DeleteTextures)(1,&t);return 0;}
    *out=t;return 1;
}
static GLuint make_fbo(DvrSceneGl *c,GLuint color,GLuint depth){
    if(!color&&!depth)return 0;
    GLuint f=0;G(GenFramebuffers)(1,&f);if(!f)return 0;
    G(BindFramebuffer)(GL_FRAMEBUFFER,f);
    if(color)G(FramebufferTexture2D)(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,color,0);
    else{const GLenum none=0;G(DrawBuffers)(1,&none);G(ReadBuffer)(0);}
    if(depth)G(FramebufferTexture2D)(GL_FRAMEBUFFER,GL_DEPTH_STENCIL_ATTACHMENT,GL_TEXTURE_2D,depth,0);
    if(G(CheckFramebufferStatus)(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE||errors(c)){G(DeleteFramebuffers)(1,&f);return 0;}
    return f;
}
static void drop_fbos(DvrSceneGl *c,GLuint texture){
    for(size_t i=0;i<c->fbo_count;){SceneFbo *f=&c->fbos[i];
        if(!texture||f->color==texture||f->depth==texture){G(DeleteFramebuffers)(1,&f->fbo);*f=c->fbos[--c->fbo_count];}
        else i++;
    }
}
static void drop_target(DvrSceneGl *c,SceneTarget *t){
    if(t->texture)drop_fbos(c,t->texture);
    if(t->fbo)G(DeleteFramebuffers)(1,&t->fbo);
    if(t->texture)G(DeleteTextures)(1,&t->texture);
    memset(t,0,sizeof *t);
}
static int target_same(const InterpSurfDesc *a,const InterpSurfDesc *b){
    return a->w==b->w&&a->h==b->h&&a->ph==b->ph&&a->scale==b->scale&&a->depth==b->depth&&a->fmt==b->fmt;
}
static GLuint combined(DvrSceneGl *c,SceneTarget *a,SceneTarget *b){
    if(!a)return b?b->fbo:0;
    if(!b)return a->fbo;
    if(a->desc.w*a->desc.scale!=b->desc.w*b->desc.scale||a->desc.ph*a->desc.scale!=b->desc.ph*b->desc.scale)return 0;
    for(size_t i=0;i<c->fbo_count;i++)if(c->fbos[i].color==a->texture&&c->fbos[i].depth==b->texture)return c->fbos[i].fbo;
    if(c->fbo_count>=DVR_SCENE_MAX_FBO)return 0;
    if(c->fbo_count==c->fbo_cap){size_t cap=c->fbo_cap?2*c->fbo_cap:32;SceneFbo *p=realloc(c->fbos,cap*sizeof *p);if(!p)return 0;c->fbos=p;c->fbo_cap=cap;}
    GLuint f=make_fbo(c,a->texture,b->texture);if(!f)return 0;
    c->fbos[c->fbo_count++]=(SceneFbo){a->texture,b->texture,f};return f;
}
static void clear_masks(DvrSceneGl *c){G(Disable)(GL_SCISSOR_TEST);G(ColorMask)(1,1,1,1);G(DepthMask)(1);G(StencilMask)(255);}
static int scene_surface(void *ctx,uint32_t index,const DvrSceneSurface *s,const DvrSceneResource *seed){
    DvrSceneGl *c=ctx;SceneTarget *t=&c->targets[index];const InterpSurfDesc *d=&s->d;
    int w=d->w*d->scale,h=d->ph*d->scale;
    if(t->texture&&!target_same(&t->desc,d))drop_target(c,t);
    if(!t->texture){
        if(!new_tex(c,&t->texture,d->depth,d->fmt,w,h))return 0;
        t->fbo=make_fbo(c,d->depth?0:t->texture,d->depth?t->texture:0);
        if(!t->fbo){drop_target(c,t);return 0;}
    }
    t->desc=*d;
    if(seed){
        const DvrSceneTextureDesc *r=&seed->texture;
        if(r->target!=GL_TEXTURE_2D||r->width!=(uint32_t)w||r->height!=(uint32_t)h||r->base_level||
           r->internal_format!=(d->depth?GL_DEPTH24_STENCIL8:GL_RGBA8))return 0;
        GLuint f=make_fbo(c,d->depth?0:r->gl_name,d->depth?r->gl_name:0);if(!f)return 0;
        clear_masks(c);G(BindFramebuffer)(GL_READ_FRAMEBUFFER,f);G(BindFramebuffer)(GL_DRAW_FRAMEBUFFER,t->fbo);
        G(BlitFramebuffer)(0,0,w,h,0,0,w,h,d->depth?GL_DEPTH_BUFFER_BIT|GL_STENCIL_BUFFER_BIT:GL_COLOR_BUFFER_BIT,GL_NEAREST);
        G(DeleteFramebuffers)(1,&f);
        if(errors(c))return 0;
    }
    return 1;
}

static int scene_begin(void *ctx,const DvrScenePacketInfo *m,const DvrScenePacketView *v){
    DvrSceneGl *c=ctx;if(c->active)return 0;c->active=1;
    if(errors(c))return 0;
    if(v->surface_count<c->target_count)for(size_t i=v->surface_count;i<c->target_count;i++)drop_target(c,&c->targets[i]);
    if(v->surface_count!=c->target_count){
        SceneTarget *p=realloc(c->targets,(size_t)v->surface_count*sizeof *p);if(!p)return 0;
        if(v->surface_count>c->target_count)memset(p+c->target_count,0,(v->surface_count-c->target_count)*sizeof *p);
        c->targets=p;c->target_count=v->surface_count;
    }
    c->view=*v;c->info=*m;
    memset(c->panel_draws,0,sizeof c->panel_draws);
    memset(c->panel_flip,0,sizeof c->panel_flip);
    G(BindVertexArray)(c->vao);
    if(c->epoch!=m->world_epoch||c->scene!=m->scene_sequence){
        if(v->vertex_bytes>PTRDIFF_MAX||v->index_bytes>PTRDIFF_MAX)return 0;
        G(BindBuffer)(GL_COPY_WRITE_BUFFER,c->vbo);G(BufferData)(GL_COPY_WRITE_BUFFER,(GLsizeiptr)v->vertex_bytes,v->vertices,GL_STATIC_DRAW);
        G(BindBuffer)(GL_COPY_WRITE_BUFFER,c->ibo);G(BufferData)(GL_COPY_WRITE_BUFFER,(GLsizeiptr)v->index_bytes,v->indices,GL_STATIC_DRAW);
        if(errors(c))return 0;
        c->epoch=m->world_epoch;c->scene=m->scene_sequence;
        memset(c->light_rows,0xff,sizeof c->light_rows);c->fog_offset=0;
    }
    return 1;
}

/* Exact PICA values used by the existing canonical state conversion. No
 * render.c state/shadows are consulted by this function. */
static const GLenum testf[]={0x0200,0x0207,0x0202,0x0205,0x0201,0x0203,0x0204,0x0206};
static const GLenum beq[]={0x8006,0x800A,0x800B,0x8007,0x8008};
static const GLenum bf[]={0,1,0x0300,0x0301,0x0306,0x0307,0x0302,0x0303,0x0304,0x0305,0x8001,0x8002,0x8003,0x8004,0x0308};
static const GLenum sop[]={0x1E00,0,0x1E01,0x1E02,0x1E03,0x150A,0x8507,0x8508};
static const uint8_t logic[]={0,1,2,3,15,12,5,10,14,7,8,6,9,4,11,13};
static void toggle(DvrSceneGl *c,GLenum what,int on){if(on)G(Enable)(what);else G(Disable)(what);}
static float fragment(DvrSceneGl *c,const DvrSceneState *s,const SceneTarget *target,const InterpDraw *d){
    const RFragState *f=&s->frag;unsigned off=s->prog_id==RPROG_EFT&&d->kind==INTERP_DRAW_EXT?c->opts.eft_frag_mask|16u:0;
    toggle(c,GL_COLOR_LOGIC_OP,f->logic_enable);if(f->logic_enable)G(LogicOp)(0x1500+logic[f->logic_op&15]);
    int blend=f->blend_enable&&!f->logic_enable&&!(off&4);
    toggle(c,GL_BLEND,blend);if(blend){
        G(BlendEquationSeparate)(beq[f->eq_rgb<5?f->eq_rgb:0],beq[f->eq_a<5?f->eq_a:0]);
        G(BlendFuncSeparate)(bf[f->src_rgb%15],bf[f->dst_rgb%15],bf[f->src_a%15],bf[f->dst_a%15]);
        G(BlendColor)(f->blend_color[0]/255.f,f->blend_color[1]/255.f,f->blend_color[2]/255.f,f->blend_color[3]/255.f);
    }
    int dt=(f->depth_test||f->depth_write)&&!(off&1);toggle(c,GL_DEPTH_TEST,dt);
    if(dt)G(DepthFunc)(f->depth_test?testf[f->depth_func&7]:0x0207);
    G(DepthMask)(f->depth_write!=0);unsigned cm=f->color_mask;G(ColorMask)(cm&1,cm>>1&1,cm>>2&1,cm>>3&1);
    int st=f->stencil_test&&!(off&16);toggle(c,GL_STENCIL_TEST,st);
    if(st){G(StencilFunc)(testf[f->stencil_func&7],f->stencil_ref,f->stencil_mask);G(StencilOp)(sop[f->stencil_fail&7],sop[f->stencil_zfail&7],sop[f->stencil_zpass&7]);G(StencilMask)(f->stencil_write);}
    int cc=f->cull&&!(off&8);toggle(c,GL_CULL_FACE,cc);if(cc){G(FrontFace)(0x0901);G(CullFace)((f->cull==1)!=(c->opts.cull_flip!=0)?0x0404:0x0405);}
    float near=f->depth_near,far=f->depth_far;if(near==far){near=0;far=1;}
    G(DepthRange)(fminf(1,fmaxf(0,near)),fminf(1,fmaxf(0,far)));
    toggle(c,GL_POLYGON_OFFSET_FILL,f->poly_offset_enable||d->behind);
    if(f->poly_offset_enable||d->behind)G(PolygonOffset)(0,((f->poly_offset_enable?f->poly_offset_units*c->opts.polyofs_user_scale:0)+(d->behind?d->behind_units:0))*c->opts.polyofs_unit_scale);
    const InterpSurfDesc *t=&target->desc;float fy=t->ph!=t->h&&s->vp[1]==0&&s->vp[3]==t->h?(float)t->ph/t->h:1.f;
    int scale=t->scale;
    toggle(c,GL_SCISSOR_TEST,s->scissor);if(s->scissor)G(Scissor)(s->sc[0]*scale,(int)(s->sc[1]*fy*scale),s->sc[2]*scale,(int)(s->sc[3]*scale*fy+.5f));
    G(Viewport)(s->vp[0]*scale,(int)(s->vp[1]*fy*scale),s->vp[2]*scale,(int)(s->vp[3]*scale*fy+.5f));
    return fy;
}

static const GLenum wrap[]={GL_CLAMP_TO_EDGE,0x812D,0x2901,0x8370};
static const GLenum minf[]={GL_NEAREST,0x2700,0x2702,GL_LINEAR,0x2701,0x2703};
static void bind_tex(DvrSceneGl *c,unsigned i,GLenum target,GLuint tex){G(ActiveTexture)(GL_TEXTURE0+i);G(BindTexture)(target,tex);}
static int sampler(DvrSceneGl *c,unsigned i,const RTexUnit *u,int levels,float min_lod,float max_lod){
    GLuint s=c->samplers[i];if(!s)return 0;
    int m=u->min<6?u->min:3,g=u->mag&1;if(c->opts.force_linear){m=levels>1?5:3;g=1;}if(levels<=1)m=m>=3?3:0;
    G(SamplerParameteri)(s,GL_TEXTURE_WRAP_S,wrap[u->wrap_s&3]);G(SamplerParameteri)(s,GL_TEXTURE_WRAP_T,wrap[u->wrap_t&3]);
    G(SamplerParameteri)(s,GL_TEXTURE_MIN_FILTER,minf[m]);G(SamplerParameteri)(s,GL_TEXTURE_MAG_FILTER,g?GL_LINEAR:GL_NEAREST);
    if((u->wrap_s&3)==1||(u->wrap_t&3)==1){float color[4];for(int k=0;k<4;k++)color[k]=u->border[k]/255.f;G(SamplerParameterfv)(s,GL_TEXTURE_BORDER_COLOR,color);}
    G(SamplerParameterf)(s,GL_TEXTURE_LOD_BIAS,u->lod_bias+c->opts.texture_lod_bias);
    G(SamplerParameterf)(s,GL_TEXTURE_MIN_LOD,min_lod);G(SamplerParameterf)(s,GL_TEXTURE_MAX_LOD,max_lod);
    G(BindSampler)(i,s);return 1;
}
static int bind_unit(DvrSceneGl *c,unsigned i,const InterpUnit *u,const DvrSceneDrawResources *r){
    if(u->mode==INTERP_UNIT_NONE){bind_tex(c,i,GL_TEXTURE_2D,0);G(BindSampler)(i,0);return 1;}
    if(u->mode==INTERP_UNIT_RTT){bind_tex(c,i,GL_TEXTURE_2D,c->targets[u->surf].texture);return sampler(c,i,&u->u,1,-1000,1000);}
    const DvrSceneTextureDesc *t=&c->view.resources[r->texture[i]].texture;
    int cube=u->mode==INTERP_UNIT_CUBE;unsigned unit=cube?3:i;
    GLenum target=cube?GL_TEXTURE_CUBE_MAP:GL_TEXTURE_2D;
    if(t->target!=target||t->base_level||t->max_level<(uint32_t)u->eff-1)return 0;
    if(cube){
        GLuint pair=0;
        if(u->pair==INTERP_PAIR_TEX){
            const DvrSceneTextureDesc *p=&c->view.resources[r->paired_texture[i]].texture,*state=&r->paired_state[i];
            if(p->target!=GL_TEXTURE_2D||p->base_level!=state->base_level||p->max_level<state->max_level)return 0;
            if(memcmp(p->swizzle,state->swizzle,sizeof p->swizzle))return 0;
            pair=p->gl_name;GLuint s=c->samplers[i];
            if(!state->min_filter||!state->mag_filter||!state->wrap_s||!state->wrap_t)return 0;
            G(SamplerParameteri)(s,GL_TEXTURE_MIN_FILTER,state->min_filter);G(SamplerParameteri)(s,GL_TEXTURE_MAG_FILTER,state->mag_filter);
            G(SamplerParameteri)(s,GL_TEXTURE_WRAP_S,state->wrap_s);G(SamplerParameteri)(s,GL_TEXTURE_WRAP_T,state->wrap_t);
            if(state->wrap_r)G(SamplerParameteri)(s,GL_TEXTURE_WRAP_R,state->wrap_r);
            G(SamplerParameterf)(s,GL_TEXTURE_MIN_LOD,state->min_lod);
            G(SamplerParameterf)(s,GL_TEXTURE_MAX_LOD,state->max_lod);
            G(SamplerParameterf)(s,GL_TEXTURE_LOD_BIAS,state->lod_bias);
            G(SamplerParameterfv)(s,GL_TEXTURE_BORDER_COLOR,state->border_color);
            G(BindSampler)(i,s);
        }
        else if(u->pair==INTERP_PAIR_RTT)pair=c->targets[u->pair_surf].texture;
        bind_tex(c,i,GL_TEXTURE_2D,pair);
        if(u->pair!=INTERP_PAIR_TEX)G(BindSampler)(i,0);
    }
    bind_tex(c,unit,target,t->gl_name);
    float max_lod=u->eff>1&&t->max_level>(uint32_t)u->eff-1?(float)(u->eff-1):1000.f;
    return sampler(c,unit,&u->u,u->eff,(float)u->minl,max_lod);
}

static int lut_make(DvrSceneGl *c,GLuint *tex,int w,int h){
    G(GenTextures)(1,tex);if(!*tex)return 0;G(BindTexture)(GL_TEXTURE_2D,*tex);
    G(TexImage2D)(GL_TEXTURE_2D,0,GL_RG32F,w,h,0,GL_RG,GL_FLOAT,NULL);
    G(TexParameteri)(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);G(TexParameteri)(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    G(TexParameteri)(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);G(TexParameteri)(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    return !errors(c);
}
static int lighting(DvrSceneGl *c,SceneProgram *p,const InterpDraw *d){
    if(p->fl_light<0)return 1;
    DvrSceneLight l;
    if(!fraglight_scene_decode(c->view.arena,c->view.arena_bytes,d->blk[INTERP_BLK_FL],&l))return 0;
    G(ActiveTexture)(GL_TEXTURE0+4);G(BindSampler)(4,0);
    if(!c->light){if(!lut_make(c,&c->light,256,24))return 0;memset(c->light_rows,0xff,sizeof c->light_rows);}
    else G(BindTexture)(GL_TEXTURE_2D,c->light);
    static const float zero[256*2]={0};
    for(unsigned i=0;i<24;i++)if(c->light_rows[i]!=l.rows[i]){
        G(TexSubImage2D)(GL_TEXTURE_2D,0,0,(GLint)i,256,1,GL_RG,GL_FLOAT,l.rows[i]?c->view.arena+l.rows[i]:(const void *)zero);
        c->light_rows[i]=l.rows[i];
    }
    if(p->fl_cfg>=0)G(Uniform4iv)(p->fl_cfg,1,l.cfg);
    if(p->fl_in>=0)G(Uniform4iv)(p->fl_in,2,l.in);
    if(p->fl_scale>=0)G(Uniform4fv)(p->fl_scale,2,l.scale);
    if(p->fl_amb>=0)G(Uniform4fv)(p->fl_amb,1,l.ambient);
    if(l.count)G(Uniform4fv)(p->fl_light,(GLsizei)l.count*7,l.lights);
    return 1;
}
static int uniforms(DvrSceneGl *c,SceneProgram *p,const InterpDraw *d,const DvrSceneState *s,
        const DvrSceneVsf *v,const DvrSceneDrawResources *r,float fy,const float *affine,const float *clip){
    float regs[RENDER_VS_FLOATS*4];memcpy(regs,v->vsf,sizeof regs);
    if(affine){if(s->prog_id!=RPROG_H3D_DEFAULT||d->instance_count||d->shadow_receiver)return 0;memcpy(regs+25*4,affine,12*sizeof(float));}
    if(clip){if(s->prog_id!=RPROG_H3D_DEFAULT||!dvr_projection_for_target(regs+90*4,clip,regs+86*4))return 0;}
    if(p->regs>=0)G(Uniform4fv)(p->regs,RENDER_VS_FLOATS,regs);
    if(p->b>=0)G(Uniform1i)(p->b,(GLint)v->vsb);
    if(p->ws>=0)G(Uniform1f)(p->ws,fy);
    if(p->src>=0||p->cmb>=0||p->konst>=0){
        GLint src[24],cmb[24];float k[24];
        for(int i=0;i<6;i++){const RTevStage *t=&s->tev.stage[i];
            src[4*i]=t->src_rgb[0]|t->src_rgb[1]<<4|t->src_rgb[2]<<8;src[4*i+1]=t->src_a[0]|t->src_a[1]<<4|t->src_a[2]<<8;
            src[4*i+2]=t->op_rgb[0]|t->op_rgb[1]<<4|t->op_rgb[2]<<8;src[4*i+3]=t->op_a[0]|t->op_a[1]<<4|t->op_a[2]<<8;
            cmb[4*i]=t->combine_rgb;cmb[4*i+1]=t->combine_a;cmb[4*i+2]=t->scale_rgb;cmb[4*i+3]=t->scale_a;
            for(int j=0;j<4;j++)k[4*i+j]=t->konst[j]/255.f;
        }
        if(p->src>=0)G(Uniform4iv)(p->src,6,src);
        if(p->cmb>=0)G(Uniform4iv)(p->cmb,6,cmb);
        if(p->konst>=0)G(Uniform4fv)(p->konst,6,k);
    }
    if(p->buf>=0)G(Uniform2i)(p->buf,s->tev.buf_update_rgb,s->tev.buf_update_a);
    if(p->bufcol>=0)G(Uniform4f)(p->bufcol,s->tev.buf_color[0]/255.f,s->tev.buf_color[1]/255.f,s->tev.buf_color[2]/255.f,s->tev.buf_color[3]/255.f);
    if(p->alpha>=0){GLint a[]={s->frag.alpha_test,s->frag.alpha_func,s->frag.alpha_ref,0};if(s->prog_id==RPROG_EFT&&(c->opts.eft_frag_mask&2))a[0]=0;G(Uniform4iv)(p->alpha,1,a);}
    if(p->texcfg>=0){GLint a[]={s->tex_enable,s->tex2_tc1,(s->unit[0].type==1||s->unit[0].type==4)?1:s->unit[0].type==3?2:0,0};G(Uniform4iv)(p->texcfg,1,a);}
    if(p->fog>=0){int on=(r->flags&DVR_SCENE_DRAW_FOG)!=0&&s->fog.mode==5&&s->prog_id!=RPROG_FONT_RECT&&s->prog_id!=RPROG_CLIP;G(Uniform2i)(p->fog,on?5:0,s->fog.flip);
        if(on){G(ActiveTexture)(GL_TEXTURE0+6);G(BindSampler)(6,0);if(!c->fog){if(!lut_make(c,&c->fog,128,1))return 0;}else G(BindTexture)(GL_TEXTURE_2D,c->fog);
            if(c->fog_offset!=r->fog_offset){G(TexSubImage2D)(GL_TEXTURE_2D,0,0,0,128,1,GL_RG,GL_FLOAT,c->view.arena+r->fog_offset);c->fog_offset=r->fog_offset;}
            if(p->fog_color>=0)G(Uniform3f)(p->fog_color,s->fog.rgb[0],s->fog.rgb[1],s->fog.rgb[2]);
        }
    }
    return lighting(c,p,d);
}

static int draw_target(DvrSceneGl *c,const InterpDraw *d,const DvrSceneState *s,const DvrSceneVsf *v,
        const DvrSceneDrawResources *r,const float *affine,const float *clip,SceneTarget *a,SceneTarget *b){
    SceneProgram *p=program(c,r->program);if(!p)return 0;
    GLuint f=combined(c,a,b);if(!f)return 0;
    G(BindFramebuffer)(GL_FRAMEBUFFER,f);float fy=fragment(c,s,a?a:b,d);G(UseProgram)(p->name);
    if(!uniforms(c,p,d,s,v,r,fy,affine,clip))return 0;
    for(unsigned i=0;i<3;i++)if(!bind_unit(c,i,&d->unit[i],r))return 0;
    static const GLenum types[]={0x1400,GL_UNSIGNED_BYTE,0x1402,GL_FLOAT};
    static const GLenum prim[]={GL_TRIANGLES,GL_TRIANGLE_STRIP,0x0006};
    G(BindVertexArray)(c->vao);G(BindBuffer)(GL_ARRAY_BUFFER,c->vbo);
    for(unsigned i=0;i<RENDER_MAX_ATTRIBS;i++){
        const InterpAttr *a=&d->attr[i];if(a->enabled){G(VertexAttribPointer)(i,a->count,types[a->type],GL_FALSE,(GLsizei)a->stride,(const void *)(uintptr_t)a->offset);G(EnableVertexAttribArray)(i);}
        else{G(DisableVertexAttribArray)(i);G(VertexAttrib4f)(i,a->k[0],a->k[1],a->k[2],a->k[3]);}
    }
    GLenum type=d->index_type==2?GL_UNSIGNED_SHORT:GL_UNSIGNED_BYTE;
    if(p->offset>=0)G(Uniform3f)(p->offset,0,0,0);
    if(d->kind==INTERP_DRAW_ARRAYS)G(DrawArrays)(prim[d->prim%3],0,(GLsizei)d->count);
    else{
        G(BindBuffer)(GL_ELEMENT_ARRAY_BUFFER,c->ibo);
        if(d->kind==INTERP_DRAW_EXT&&d->instance_count){
            if(p->batch<0)return 0;
            G(Uniform1i)(p->batch,1);G(VertexAttribPointer)(12,3,GL_FLOAT,GL_FALSE,3*sizeof(float),(const void *)(uintptr_t)d->instance_offset);
            G(EnableVertexAttribArray)(12);G(VertexAttribDivisor)(12,1);
            G(DrawElementsInstancedBaseVertex)((GLenum)d->prim,(GLsizei)d->count,type,(const void *)(uintptr_t)d->ioff,(GLsizei)d->instance_count,d->basevertex);
            G(VertexAttribDivisor)(12,0);G(DisableVertexAttribArray)(12);G(Uniform1i)(p->batch,0);
        }else{
            if(d->shadow_receiver){if(p->receiver<0)return 0;G(Uniform1i)(p->receiver,1);}
            G(DrawElementsBaseVertex)(d->kind==INTERP_DRAW_EXT?(GLenum)d->prim:prim[d->prim%3],(GLsizei)d->count,type,(const void *)(uintptr_t)d->ioff,d->basevertex);
            if(d->shadow_receiver)G(Uniform1i)(p->receiver,0);
        }
    }
    return 1;
}
static int panel_prepare(DvrSceneGl *c,unsigned eye,const InterpSurfDesc *desc){
    SceneTarget *p=&c->panel[eye];
    InterpSurfDesc rgba=*desc;rgba.depth=0;rgba.fmt=RFMT_RGBA8;
    if(p->texture&&!target_same(&p->desc,&rgba))drop_target(c,p);
    if(!p->texture){
        if(!new_tex(c,&p->texture,0,RFMT_RGBA8,desc->w*desc->scale,desc->ph*desc->scale))return 0;
        p->fbo=make_fbo(c,p->texture,0);
        if(!p->fbo){drop_target(c,p);return 0;}
    }
    p->desc=rgba;
    G(BindFramebuffer)(GL_FRAMEBUFFER,p->fbo);clear_masks(c);
    static const float zero[4]={0};G(ClearBufferfv)(GL_COLOR,0,zero);
    return 1;
}
static int scene_draw(void *ctx,const InterpDraw *d,const DvrSceneState *s,const DvrSceneVsf *v,
        const DvrSceneDrawResources *r,unsigned eye_mask,const float *affine,const float *clip){
    DvrSceneGl *c=ctx;
    SceneTarget *a=d->surf_c>=0?&c->targets[d->surf_c]:NULL;
    SceneTarget *b=(d->rw&(INTERP_RW_D_READ|INTERP_RW_D_WRITE))?&c->targets[d->surf_d]:NULL;
    if(c->info.panel_enabled&&(r->flags&DVR_SCENE_DRAW_LAYOUT)){
        if(!a||(eye_mask!=1&&eye_mask!=2)||affine||clip)return 0;
        unsigned eye=eye_mask==2;
        if(!c->panel_draws[eye]&&!panel_prepare(c,eye,&a->desc))return 0;
        DvrSceneVsf panel=*v;memset(panel.vsf+16,0,4*sizeof(float));
        DvrSceneState state=*s;
        state.frag.depth_test=state.frag.depth_write=state.frag.stencil_test=0;
        state.frag.color_mask=15;state.frag.eq_a=0;
        state.frag.src_a=s->frag.dst_rgb==1?0:1;state.frag.dst_a=s->frag.dst_rgb==1?1:7;
        if(!draw_target(c,d,&state,&panel,r,NULL,NULL,&c->panel[eye],NULL))return 0;
        c->panel_draws[eye]++;
        /* Preserve original native depth side effects without duplicating
           panel color in either world eye. */
        if(s->frag.depth_write){
            state=*s;state.frag.color_mask=0;
            if(!draw_target(c,d,&state,v,r,NULL,NULL,a,b))return 0;
        }
        return 1;
    }
    return draw_target(c,d,s,v,r,affine,clip,a,b);
}

static void fill_color(int fmt,uint32_t v,int bits,float a[4]){
    if(fmt<0)fmt=bits==32?RFMT_RGBA8:bits==24?RFMT_RGB8:RFMT_RGB565;
    switch(fmt){
    case RFMT_RGBA8:a[0]=(v>>24&255)/255.f;a[1]=(v>>16&255)/255.f;a[2]=(v>>8&255)/255.f;a[3]=(v&255)/255.f;break;
    case RFMT_RGB8:a[0]=(v>>16&255)/255.f;a[1]=(v>>8&255)/255.f;a[2]=(v&255)/255.f;a[3]=1;break;
    case RFMT_RGB565:a[0]=(v>>11&31)/31.f;a[1]=(v>>5&63)/63.f;a[2]=(v&31)/31.f;a[3]=1;break;
    case RFMT_RGB5A1:a[0]=(v>>11&31)/31.f;a[1]=(v>>6&31)/31.f;a[2]=(v>>1&31)/31.f;a[3]=(float)(v&1);break;
    default:a[0]=(v>>12&15)/15.f;a[1]=(v>>8&15)/15.f;a[2]=(v>>4&15)/15.f;a[3]=(v&15)/15.f;break;
    }
}
static int scene_fill(void *ctx,const InterpFill *f){
    DvrSceneGl *c=ctx;SceneTarget *t=&c->targets[f->surf];if(!t->fbo)return 0;
    G(BindFramebuffer)(GL_FRAMEBUFFER,t->fbo);clear_masks(c);
    if(t->desc.depth){float z=t->desc.fmt==RDEPTH_D16?(f->value&65535)/65535.f:(f->value&0xffffff)/16777215.f;
        G(ClearBufferfi)(GL_DEPTH_STENCIL,0,z,t->desc.fmt==RDEPTH_D24S8?(int)(f->value>>24):0);}
    else{float a[4];fill_color(t->desc.fmt,f->value,f->bits,a);G(ClearBufferfv)(GL_COLOR,0,a);}
    return 1;
}
static int scene_blit(void *ctx,const InterpBlit *b){
    DvrSceneGl *c=ctx;SceneTarget *s=&c->targets[b->src],*t=&c->targets[b->dst];if(s->desc.depth||t->desc.depth||!s->fbo||!t->fbo)return 0;
    if(b->dst==c->info.left_output||b->dst==c->info.right_output)
        c->panel_flip[b->dst==c->info.right_output]=(b->s[3]<b->s[1])!=(b->d[3]<b->d[1]);
    clear_masks(c);G(BindFramebuffer)(GL_READ_FRAMEBUFFER,s->fbo);G(BindFramebuffer)(GL_DRAW_FRAMEBUFFER,t->fbo);
    G(BlitFramebuffer)(b->s[0],b->s[1],b->s[2],b->s[3],b->d[0],b->d[1],b->d[2],b->d[3],GL_COLOR_BUFFER_BIT,b->linear?GL_LINEAR:GL_NEAREST);return 1;
}
static int scene_clear(void *ctx,const InterpClear *x){
    DvrSceneGl *c=ctx;SceneTarget *t=&c->targets[x->surf];if(!t->fbo)return 0;
    G(BindFramebuffer)(GL_FRAMEBUFFER,t->fbo);clear_masks(c);G(Enable)(GL_SCISSOR_TEST);G(Scissor)(x->r[0],x->r[1],x->r[2],x->r[3]);
    static const float zero[4]={0};if(t->desc.depth)G(ClearBufferfi)(GL_DEPTH_STENCIL,0,1.f,0);else G(ClearBufferfv)(GL_COLOR,0,zero);
    G(Disable)(GL_SCISSOR_TEST);return 1;
}

/* Existing native raw portrait -> upright top-first export convention. */
static const char scan_vs[]="#version 330 core\nout vec2 uv;void main(){vec2 p=vec2(gl_VertexID&1,gl_VertexID>>1);uv=p;gl_Position=vec4(p*2.-1.,0.,1.);}";
static const char scan_fs[]="#version 330 core\nin vec2 uv;out vec4 o;uniform sampler2D img;uniform int rot;uniform vec4 dvr_cursor;void main(){vec2 q=rot>=3?vec2(uv.x,1.-uv.y):uv;int r=rot%3;vec2 t=r==0?q:r==1?vec2(q.y,1.-q.x):vec2(q.y,q.x);if(rot>=9)t.y=1.-t.y;vec4 v=texture(img,t);o=rot>=6?v:vec4(v.rgb,1.);if(dvr_cursor.z>.5){vec2 d=abs((uv-dvr_cursor.xy)*vec2(320.,240.));float k=d.x+d.y;if(k<7.)o=vec4(.12,.07,.02,1);if(k<5.)o=vec4(1.,.76,.22,1);if(k<1.6)o=vec4(1.,.98,.78,1);}}";
static int scan(DvrSceneGl *c,GLuint src,GLuint dst,uint32_t w,uint32_t h,int rot,int bottom,float x,float y){
    if(!src||!dst||src==dst||!w||!h||w>16384||h>16384)return 0;
    G(BindFramebuffer)(GL_FRAMEBUFFER,c->scan_fbo);G(FramebufferTexture2D)(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,dst,0);
    if(G(CheckFramebufferStatus)(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)return 0;
    clear_masks(c);G(Disable)(GL_DEPTH_TEST);G(Disable)(GL_BLEND);G(Disable)(GL_CULL_FACE);G(Disable)(GL_COLOR_LOGIC_OP);G(Disable)(GL_STENCIL_TEST);G(Disable)(GL_POLYGON_OFFSET_FILL);
    uint32_t width=w;if(bottom&&h*4/3<w)width=h*4/3;
    static const float zero[4]={0};G(ClearBufferfv)(GL_COLOR,0,zero);G(Viewport)((w-width)/2,0,width,h);
    G(UseProgram)(c->scan);G(Uniform1i)(c->scan_rot,rot);if(c->scan_cursor>=0)G(Uniform4f)(c->scan_cursor,x/320.f,y/240.f,bottom?1.f:0.f,0);
    bind_tex(c,0,GL_TEXTURE_2D,src);G(BindSampler)(0,0);G(BindVertexArray)(c->vao);G(DrawArrays)(GL_TRIANGLE_STRIP,0,4);
    G(FramebufferTexture2D)(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,0,0);return 1;
}
static int scene_output(void *ctx,const DvrScenePacketInfo *m,const DvrSceneRenderRequest *q,uint32_t *flags){
    DvrSceneGl *c=ctx;
    if(!scan(c,c->targets[m->left_output].texture,q->texture[0],q->width[0],q->height[0],4,0,0,0)||
       !scan(c,c->targets[m->right_output].texture,q->texture[1],q->width[1],q->height[1],4,0,0,0))return 0;
    *flags=DVR_SCENE_RENDER_PAIR;
    if(m->panel_enabled){
        if(m->panel_bottom){
            if(!(m->flags&DVR_SCENE_BOTTOM_VALID))return 0;
            GLuint tex=m->bottom_output>=0?c->targets[m->bottom_output].texture:c->view.resources[m->bottom_resource].texture.gl_name;
            if(!scan(c,tex,q->texture[2],q->width[2],q->height[2],4,1,m->panel_cursor_x,m->panel_cursor_y))return 0;
            *flags|=DVR_SCENE_RENDER_PANEL|DVR_SCENE_RENDER_BOTTOM;
        }else{
            unsigned eye=c->panel_draws[0]?0:c->panel_draws[1]?1:0;
            if(!c->panel_draws[eye]&&!panel_prepare(c,eye,&c->targets[m->left_output].desc))return 0;
            if(!scan(c,c->panel[eye].texture,q->texture[2],q->width[2],q->height[2],c->panel_flip[eye]?10:7,0,0,0))return 0;
            *flags|=DVR_SCENE_RENDER_PANEL;
        }
    }
    return 1;
}
static int scene_end(void *ctx,int success){
    DvrSceneGl *c=ctx;GLenum error=errors(c);if(error)fprintf(stderr,"DVR_SCENE_GL: retained closure error %#x\n",error);
    if(error||!success){c->epoch=c->scene=0;c->fog_offset=0;memset(c->light_rows,0xff,sizeof c->light_rows);}
    c->active=0;memset(&c->view,0,sizeof c->view);return !error;
}
static const DvrSceneRenderOps ops={scene_begin,scene_surface,scene_draw,scene_fill,scene_blit,scene_clear,scene_output,scene_end};
const DvrSceneRenderOps *dvr_scene_gl_ops(void){return &ops;}
DvrSceneGl *dvr_scene_gl_create(void *(*get_proc)(const char *),const DvrSceneGlOptions *o){
    if(!get_proc||!o||!isfinite(o->polyofs_unit_scale)||o->polyofs_unit_scale<=0)return NULL;
    DvrSceneGl *c=calloc(1,sizeof *c);if(!c)return NULL;c->opts=*o;
#define LOAD(r,n,a) c->gl.p_##n=(r(GLPCS *)a)get_proc(#n);if(!c->gl.p_##n){fprintf(stderr,"DVR_SCENE_GL: missing %s\n",#n);free(c);return NULL;}
    GL_FUNCS(LOAD)
    DVR_GL_EXTRA(LOAD)
#undef LOAD
    if(errors(c)){free(c);return NULL;}
    G(GenVertexArrays)(1,&c->vao);G(GenBuffers)(1,&c->vbo);G(GenBuffers)(1,&c->ibo);G(GenSamplers)(4,c->samplers);G(GenFramebuffers)(1,&c->scan_fbo);
    c->scan=link_program(c,scan_vs,sizeof scan_vs-1,scan_fs,sizeof scan_fs-1);
    if(!c->vao||!c->vbo||!c->ibo||!c->scan_fbo||!c->scan||!c->samplers[0]||!c->samplers[1]||!c->samplers[2]||!c->samplers[3]||errors(c)){
        dvr_scene_gl_destroy(c);return NULL;
    }
    G(UseProgram)(c->scan);uniform_i(c,c->scan,"img",0);c->scan_rot=loc(c,c->scan,"rot");c->scan_cursor=loc(c,c->scan,"dvr_cursor");
    memset(c->light_rows,0xff,sizeof c->light_rows);
    return c;
}
void dvr_scene_gl_destroy(DvrSceneGl *c){
    if(!c)return;
    drop_fbos(c,0);for(size_t i=0;i<c->target_count;i++)drop_target(c,&c->targets[i]);
    for(unsigned i=0;i<2;i++)drop_target(c,&c->panel[i]);
    for(unsigned i=0;i<DVR_SCENE_MAX_PROGRAMS;i++)if(c->programs[i].name)G(DeleteProgram)(c->programs[i].name);
    if(c->scan)G(DeleteProgram)(c->scan);
    if(c->scan_fbo)G(DeleteFramebuffers)(1,&c->scan_fbo);
    if(c->vbo)G(DeleteBuffers)(1,&c->vbo);
    if(c->ibo)G(DeleteBuffers)(1,&c->ibo);
    if(c->vao)G(DeleteVertexArrays)(1,&c->vao);
    G(DeleteSamplers)(4,c->samplers);
    if(c->fog)G(DeleteTextures)(1,&c->fog);
    if(c->light)G(DeleteTextures)(1,&c->light);
    free(c->fbos);free(c->targets);free(c);
}
