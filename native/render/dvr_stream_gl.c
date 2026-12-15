#include "dvr_stream_gl.h"
#include "dvr_stream_state.h"
#include "dvr_stream_shader.h"
#include "dvr_stream_semantics.h"
#include "dvr_command_payloads.h"
#include "../platform/gl.h"
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Desktop core GL dispatch, private to the consumer context. */
#define EXTRA(X) \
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
 X(void,glGenQueries,(GLsizei,GLuint *)) \
 X(void,glDeleteQueries,(GLsizei,const GLuint *)) \
 X(void,glBeginQuery,(GLenum,GLuint)) \
 X(void,glEndQuery,(GLenum)) \
 X(void,glGetQueryObjectuiv,(GLuint,GLenum,GLuint *)) \
 X(void,glUniform4iv,(GLint,GLsizei,const GLint *)) \
 X(void,glUniform2i,(GLint,GLint,GLint)) \
 X(void,glUniform4f,(GLint,GLfloat,GLfloat,GLfloat,GLfloat)) \
 X(void,glVertexAttrib4f,(GLuint,GLfloat,GLfloat,GLfloat,GLfloat)) \
 X(void,glDisableVertexAttribArray,(GLuint)) \
 X(void,glDrawElementsInstanced,(GLenum,GLsizei,GLenum,const void *,GLsizei)) \
 X(void,glDrawElementsBaseVertex,(GLenum,GLsizei,GLenum,const void *,GLint)) \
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
 X(void,glDeleteProgram,(GLuint)) \
 X(void *,glFenceSync,(GLenum,GLbitfield)) \
 X(GLenum,glClientWaitSync,(void *,GLbitfield,uint64_t)) \
 X(void,glDeleteSync,(void *))
typedef struct {
#define DECL(r,n,a) r(GLPCS *p_##n)a;
 GL_FUNCS(DECL)
 EXTRA(DECL)
#undef DECL
} Dispatch;
#define G(n) c->gl.p_gl##n
#define READ_FBO 0x8CA8
#define DRAW_FBO 0x8CA9
#define COLOR 0x1800
#define DEPTH_STENCIL 0x84F9
#define STENCIL_TEST 0x0B90
#define POLYGON_OFFSET_FILL 0x8037
#define COLOR_LOGIC_OP 0x0BF2
#define CUBE 0x8513
#define RG32F 0x8230
#define RG 0x8227

typedef struct { int x0,y0,x1,y1; } KnownRect;
typedef struct {
    uint64_t key,bytes; size_t gpu_bytes; unsigned w,h,ph,fmt,depth,display,valid,known; GLuint tex,fbo;
    uint64_t native_generation,image_generation;
    unsigned native_kind,native_flags,nrect,fill_serial,initial_clear,registry_seen;
    KnownRect rect[12];
    unsigned fractional;
    KnownRect fractional_rect;
} Target;
typedef struct { uint64_t start,end; uint32_t value; unsigned bits; } PendingFill;
typedef struct {
    uint64_t generation,source,bytes;
    size_t gpu_bytes;
    unsigned flags,w,h,levels,encoding,uploaded_levels,selected_mask,defined;
} TextureLevel;
typedef struct { GLuint tex; DvrCmdResourceBinding b; TextureLevel level[6][16]; unsigned levels[6],touched; } Texture;
typedef struct {
    DvrCmdResourceBinding b; uint64_t generation;
    size_t bytes,accounted; GLuint buffer; void *cpu;
    unsigned min_index,max_index;
    unsigned selected;
    DvrCmdLocation selected_at;
} Resource;
typedef struct {
    GLuint name; GLint regs,b,src,cmb,konst,buf,bufcol,alpha,texcfg,scale,ws,fog,fog_color;
    GLint batch,receiver,offset,fl_cfg,fl_in,fl_scale,fl_amb,fl_light;
} Program;
typedef struct {
    uint8_t diffuse[3],ambient[3],spec0[3],spec1[3],directional,two_sided,geo0,geo1;
    float pos[3],spot[3],da_scale,da_bias;
} Light;
/* Values in DvrStreamState are never evidence of initial state. Only these
 * explicit source writes provide knowledge in diagnostic mode. */
enum {
    K_PROGRAM=1u<<0,K_VIEWPORT=1u<<1,K_SCISSOR=1u<<2,K_BOOL=1u<<3,
    K_COLOR=1u<<4,K_DEPTH=1u<<5,K_TEXCFG=1u<<6,K_LAYOUT=1u<<7,
    K_BATCH=1u<<8,K_MATERIAL=1u<<9,K_FL_ENV=1u<<10,K_FL_ABS=1u<<11
};
enum {
    F_BLEND=1u<<0,F_LOGIC=1u<<1,F_ALPHA=1u<<2,F_STENCIL=1u<<3,
    F_DEPTH=1u<<4,F_MASK=1u<<5,F_CULL=1u<<6,F_RANGE=1u<<7,F_POLY=1u<<8,
    F_COLOR=1u<<9,F_ALL=(1u<<10)-1
};
typedef struct {
    unsigned state,frag,attrs,tev,tev_const,tev_buf,fog,tex[3];
    unsigned fl_parts[8],fl_pos,fl_spot,fl_inputs,fl_bind;
} Closure;
typedef struct {
    uint64_t occurrence,child;
    DvrCmdCursor at;
    unsigned branch,event;
} AuthorAncestor;
typedef struct {
    unsigned mode,registry,expected_surfaces,expected_displays,surfaces,displays,pending_mask;
    unsigned target_ready,depth_attached,target_seen,scan_seen,scan_valid;
    uint64_t max_generation,color,depth,rtt[3],scan_key[2];
    uint64_t scan_generation[2];
    unsigned scan_rotation[2];
    DvrCmdLocation target_at,rtt_at[3];
    unsigned rtt_executed;
    uint64_t request_id;
    const DvrCmdFrame *frame;
    size_t request_event;
    DvrCmdGraphicsRequest request;
    unsigned request_outcomes,fill_done,fill_count,fill_pending,fill_serial;
    unsigned request_seen,seed_range;
    uint64_t seed_surface;
    size_t seed_surface_event;
    uint64_t retired_key;
    unsigned retired_kind;
    DvrCmdAuthoredCall authored;
    DvrCmdLocation authored_at;
    uint64_t authored_child;
    unsigned authored_pending, authored_palette_modified,authored_event;
    AuthorAncestor author_path[DVR_STREAM_CALL_DEPTH+1];
    DvrCmdAuthoredRange range_author;
    DvrCmdLocation range_at;
    unsigned range_pending,range_event;
    AuthorAncestor direct_author;
    DvrCmdCameraWriter camera_group,camera_marker;
    DvrCmdLocation camera_projection_at,camera_marker_at;
    uint64_t camera_generation,camera_last;
    unsigned camera_pending,camera_wait_view,camera_draws,camera_event,camera_marker_event;
    DvrCmdTransformWriter transform_marker;
    DvrCmdLocation transform_marker_at;
    unsigned transform_pending,operand_count;
    DvrCmdBoneOperands operands[6];
    Resource *instance_at_draw; /* private dictionary entry, consumed once */
    DvrCmdObservation issued;
    DvrCmdLocation issued_at;
    unsigned issued_pending;
} Observed;
/* Exact verified private state, separately rooted for normal execution
 * and candidate inspection. No frame, version or native GL handle is
 * borrowed beyond the source lease. */
typedef struct {
    const DvrCmdJournal *journal;
    DvrCmdTick tick;
    uint64_t seal_ns,max_generation,color,depth,mutation_epoch;
    unsigned target_ready,depth_attached,normal;
} VerifiedPredecessor;
struct DvrStreamGl {
    Dispatch gl; DvrStreamGlOptions opt; DvrStreamInterpreter *interpreter; DvrStreamState state;
    Resource *res; unsigned nr; size_t resource_bytes;
    Texture *textures; unsigned nt;
    Target *targets; unsigned ns;
    PendingFill pending[16]; unsigned np;
    Program program[RPROG_COUNT][RENDER_PROG_VARIANTS];
    FLEnv light_env; Light lights[8]; FLLutCfg light_in; uint32_t light_bound[24];
    GLuint vao,combined,scan,scan_fbo,samplers[4],fog,light,depth_proof_program,depth_proof_query;
    GLuint combined_color,combined_depth;
    unsigned depth_proof_reports;
    GLint scan_rot;
    DvrStreamGlOutput staged;
    DvrCmdTick tick; uint64_t generation;
    const DvrStreamGlMatches *matches; const uint32_t *match_map;
    DvrStreamSemanticSet *collector;
    Closure closure; Observed obs; DvrStreamCandidateReport *diagnostic;
    unsigned normal_observed,observed_endpoint_only;
    VerifiedPredecessor predecessor;
    const DvrCmdJournal *inspection_journal;
    unsigned lineage_only,lineage_attempt,linked,boundary_seen;
    uint64_t boundary_epoch;
    unsigned sample_applied; uint64_t sample_previous; float sample_alpha;
    unsigned scratch_only,linked_sample;
    const DvrStreamGl *scratch_owner;
    const DvrStreamGl *scratch_storage_owner;
    const DvrCmdJournal *scratch_storage_journal;
    uint64_t scratch_storage_scene,scratch_storage_cut;
    const DvrStreamSemanticSet *sample_set;
    DvrStreamSemanticReplay sample_replay;
    DvrStreamWriterPlan *writer_plan;
    DvrStreamWriterPlanAudit writer_plan_audit;
    DvrStreamWriterHistory *writer_history;
    DvrStreamResidentAudit resident_audit;
    unsigned resident_owned,resident_active,resident_advance,resident_rtt_fractional;
    DvrStreamCandidateReport resident_report;
    DvrCmdFrame resident_frame;
    unsigned read_rows[3];
    int active,presented; const char *error;
};

static int fail(DvrStreamGl *c,const char *why){if(!c->error)c->error=why;return 0;}
static int missing(DvrStreamGl *c,const char *why,uint64_t key,unsigned detail){
    if(c->diagnostic&&!c->diagnostic->reason){
        c->diagnostic->reason=why;c->diagnostic->dependency=key;c->diagnostic->detail=detail;
    }
    return fail(c,why);
}
static int known(DvrStreamGl *c,unsigned have,unsigned want,const char *why){
    if((have&want)==want)return 1;
    unsigned absent=want&~have,i=0;while(!(absent&(1u<<i)))++i;
    return missing(c,why,0,i);
}
static int known_rows(DvrStreamGl *c,const DvrStreamState *s,unsigned lo,unsigned n){
    for(unsigned i=lo;i<lo+n;i++)if(!(s->known_rows[i/32]&(1u<<(i%32))))
        return missing(c,"unknown vertex uniform row",0,i);
    if(c->collector||c->writer_plan||c->resident_active)for(unsigned i=lo;i<lo+n;i++)c->read_rows[i/32]|=1u<<(i%32);
    return 1;
}
static void observe(DvrStreamGl *c,const ROp *op){
    Closure *k=&c->closure;unsigned u=op->unit;
    switch(op->type){
    case ROP_TARGET:if(op->u.target.has_color&&op->u.target.color)k->state|=K_COLOR;
        if(op->u.target.has_depth&&op->u.target.depth)k->state|=K_DEPTH;
        break;
    case ROP_VIEWPORT:k->state|=K_VIEWPORT;break;
    case ROP_SCISSOR:k->state|=K_SCISSOR;break;
    case ROP_PROGRAM:k->state|=K_PROGRAM;break;
    case ROP_VS_BOOL:k->state|=K_BOOL;break;
    case ROP_FRAG:k->frag|=F_ALL;break;
    case ROP_BLEND:k->frag|=F_BLEND|F_COLOR|F_LOGIC;break;
    case ROP_LOGICOP:k->frag|=F_LOGIC;break;
    case ROP_ALPHATEST:k->frag|=F_ALPHA;break;
    case ROP_STENCIL:k->frag|=F_STENCIL;break;
    case ROP_DEPTH:k->frag|=F_DEPTH|F_MASK;break;
    case ROP_COLORMASK:k->frag|=F_MASK;break;
    case ROP_CULL:k->frag|=F_CULL;break;
    case ROP_DEPTHMAP:k->frag|=F_RANGE|F_POLY;break;
    case ROP_TEXCONFIG:k->state|=K_TEXCFG;break;
    case ROP_TEXUNIT:if(u<3)k->tex[u]=7;break;
    case ROP_TEV:k->tev=k->tev_const=63;k->tev_buf=3;break;
    case ROP_TEV_CONST:k->tev_const|=op->u.tev_const.stage_mask&63;break;
    case ROP_TEV_STAGES:k->tev|=op->flags&63;k->tev_const|=op->flags&63;k->tev_buf|=u&3;break;
    case ROP_ATTRIB:if(u<12)k->attrs|=1u<<u;break;
    case ROP_FOG:{unsigned mask=op->flags?op->flags:(RFOG_MODE|RFOG_FLIP|RFOG_R|RFOG_G|RFOG_B|RFOG_LUT);
        if(!op->u.fog.key)mask&=~RFOG_LUT;
        k->fog|=mask;break;}
    case ROP_EXT:
        if(u>=3)u=0;
        switch(op->u.ext.kind){
        case H3D_VTX:k->state|=K_LAYOUT;break;
        case H3D_DVR_BATCH:k->state|=K_BATCH;break;
        case H3D_PROGRAM:k->state|=K_PROGRAM|K_MATERIAL;break;
        case H3D_TEXCFG:k->state|=K_TEXCFG;break;
        case H3D_TEXADDR:k->tex[u]|=1;break;
        case H3D_TEXPARAM:k->tex[u]|=2|4;break;
        case H3D_TEXBORDER:k->tex[u]|=4;break;
        case H3D_BLENDCOLOR:k->frag|=F_COLOR;break;
        default:break;
        }break;
    case ROP_FL:if(op->u.fl.kind==FL_POLYOFFSET)k->frag|=F_POLY;break;
    default:break;
    }
}
static unsigned errors(DvrStreamGl *c){unsigned first=0;for(unsigned i=0;i<16;i++){unsigned e=G(GetError)();if(!e)break;if(!first)first=e;}return first;}
static void toggle(DvrStreamGl *c,GLenum k,int on){if(on)G(Enable)(k);else G(Disable)(k);}
static void clear_masks(DvrStreamGl *c){G(Disable)(GL_SCISSOR_TEST);G(ColorMask)(1,1,1,1);G(DepthMask)(1);G(StencilMask)(255);}
static GLint loc(DvrStreamGl *c,GLuint p,const char *n){return G(GetUniformLocation)(p,n);}
static GLuint shader(DvrStreamGl *c,GLenum stage,const char *src){
    GLuint s=G(CreateShader)(stage);if(!s)return 0;
    G(ShaderSource)(s,1,&src,NULL);G(CompileShader)(s);GLint ok=0;G(GetShaderiv)(s,GL_COMPILE_STATUS,&ok);
    if(!ok){char log[512]={0};G(GetShaderInfoLog)(s,sizeof log-1,NULL,log);fprintf(stderr,"DVR_STREAM_GL shader: %s\n",log);G(DeleteShader)(s);return 0;}return s;
}
static GLuint link_program(DvrStreamGl *c,const char *vs,const char *fs){
    GLuint v=shader(c,GL_VERTEX_SHADER,vs),f=v?shader(c,GL_FRAGMENT_SHADER,fs):0,p=0;
    if(v&&f){p=G(CreateProgram)();if(p){G(AttachShader)(p,v);G(AttachShader)(p,f);G(LinkProgram)(p);GLint ok=0;G(GetProgramiv)(p,GL_LINK_STATUS,&ok);
        if(!ok){char log[512]={0};G(GetProgramInfoLog)(p,sizeof log-1,NULL,log);fprintf(stderr,"DVR_STREAM_GL link: %s\n",log);G(DeleteProgram)(p);p=0;}}}
    if(v)G(DeleteShader)(v);
    if(f)G(DeleteShader)(f);
    return p;
}
static Program *program(DvrStreamGl *c,int id,int variant){
    if(id<0||id>=RPROG_COUNT)return NULL;
    if(id!=RPROG_H3D_DEFAULT)variant=0;
    if(variant<0||variant>=RENDER_PROG_VARIANTS)return NULL;
    Program *p=&c->program[id][variant];if(p->name)return p;
    char defines[160];snprintf(defines,sizeof defines,"#define H3D_SKIN %d\n#define H3D_LIGHT %d\n#define H3D_PROG %d\n%s",variant&7,(variant>>3)&3,(variant>>5)&3,c->opt.h3d_flipv?"#define H3D_FLIPV 1\n":"");
    char *vs=NULL,*fs=NULL;if(!render_stream_shader_sources(id,RENDER_VS_H3D,defines,0,&vs,&fs))return NULL;
    GLuint n=link_program(c,vs,fs);free(vs);free(fs);if(!n)return NULL;p->name=n;G(UseProgram)(n);
#define L(field,s) p->field=loc(c,n,s)
    L(regs,"c");L(b,"b");L(src,"tev_src");L(cmb,"tev_cmb");L(konst,"tev_const");L(buf,"tev_buf");L(bufcol,"tev_bufcol");
    L(alpha,"alpha_test");L(texcfg,"texcfg");L(scale,"res_scale");L(ws,"u_ws");L(fog,"fog");L(fog_color,"fog_color");
    L(batch,"dvr_batch_active");L(receiver,"dvr_shadow_receiver");L(offset,"dvr_temporal_offset");
    L(fl_cfg,"fl_cfg");L(fl_in,"fl_in");L(fl_scale,"fl_scale");L(fl_amb,"fl_amb");L(fl_light,"fl_l");
#undef L
    const char *names[]={"tex0","tex1","tex2","texcube0","fl_lut","fog_lut"};const int units[]={0,1,2,3,4,6};
    for(unsigned i=0;i<6;i++)G(Uniform1i)(loc(c,n,names[i]),units[i]);
    return p;
}

static int color_bytes(unsigned fmt){return fmt==RFMT_RGBA8?4:fmt==RFMT_RGB8?3:2;}
static unsigned physical_rows(DvrStreamGl *c,unsigned w,unsigned h){return w>=120&&w*5==h*3?(unsigned)((uint64_t)h*c->opt.wide_rows/400):h;}
static int new_tex(DvrStreamGl *c,GLuint *out,unsigned depth,unsigned fmt,unsigned w,unsigned h){
    if(!w||!h||w>16384||h>16384)return 0;
    GLuint t=0;G(GenTextures)(1,&t);if(!t)return 0;G(ActiveTexture)(GL_TEXTURE0);G(BindTexture)(GL_TEXTURE_2D,t);
    if(depth)G(TexImage2D)(GL_TEXTURE_2D,0,GL_DEPTH24_STENCIL8,w,h,0,DEPTH_STENCIL,0x84FA,NULL);
    else {G(TexImage2D)(GL_TEXTURE_2D,0,GL_RGBA8,w,h,0,GL_RGBA,GL_UNSIGNED_BYTE,NULL);
        if(fmt==RFMT_RGB8||fmt==RFMT_RGB565)G(TexParameteri)(GL_TEXTURE_2D,0x8E45,1);}
    G(TexParameteri)(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);G(TexParameteri)(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    G(TexParameteri)(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);G(TexParameteri)(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    if(errors(c)){G(DeleteTextures)(1,&t);return 0;}*out=t;return 1;
}
static GLuint make_fbo(DvrStreamGl *c,GLuint tex,unsigned depth){
    GLuint f=0;G(GenFramebuffers)(1,&f);if(!f)return 0;G(BindFramebuffer)(GL_FRAMEBUFFER,f);
    G(FramebufferTexture2D)(GL_FRAMEBUFFER,depth?GL_DEPTH_STENCIL_ATTACHMENT:GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,tex,0);
    if(depth){const GLenum none=0;G(DrawBuffers)(1,&none);G(ReadBuffer)(0);}
    if(G(CheckFramebufferStatus)(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE||errors(c)){G(DeleteFramebuffers)(1,&f);return 0;}return f;
}
static void target_drop(DvrStreamGl *c,Target *t){
    if(t->tex&&(t->tex==c->combined_color||t->tex==c->combined_depth))
        c->combined_color=c->combined_depth=0;
    if(t->fbo)G(DeleteFramebuffers)(1,&t->fbo);
    if(t->tex)G(DeleteTextures)(1,&t->tex);
    c->resource_bytes-=t->gpu_bytes;memset(t,0,sizeof *t);
}
static Target *find_target(DvrStreamGl *c,uint64_t addr,int depth,int display,int contain){
    Target *best=NULL;
    for(unsigned i=0;i<c->ns;i++){Target *t=&c->targets[i];if(!t->key||t->depth!=(unsigned)depth||t->display!=(unsigned)display)continue;
        if(t->key==addr)return t;
        if(contain&&addr>t->key&&addr-t->key<t->bytes&&!best)best=t;}
    return best;
}
static void fill_color(unsigned fmt,uint32_t v,float a[4]){
    switch(fmt){
    case RFMT_RGBA8:a[0]=(v>>24&255)/255.f;a[1]=(v>>16&255)/255.f;a[2]=(v>>8&255)/255.f;a[3]=(v&255)/255.f;break;
    case RFMT_RGB8:a[0]=(v>>16&255)/255.f;a[1]=(v>>8&255)/255.f;a[2]=(v&255)/255.f;a[3]=1;break;
    case RFMT_RGB565:a[0]=(v>>11&31)/31.f;a[1]=(v>>5&63)/63.f;a[2]=(v&31)/31.f;a[3]=1;break;
    case RFMT_RGB5A1:a[0]=(v>>11&31)/31.f;a[1]=(v>>6&31)/31.f;a[2]=(v>>1&31)/31.f;a[3]=(float)(v&1);break;
    default:a[0]=(v>>12&15)/15.f;a[1]=(v>>8&15)/15.f;a[2]=(v>>4&15)/15.f;a[3]=(v&15)/15.f;break;}
}
static void clear_target(DvrStreamGl *c,Target *t,uint32_t value){
    G(BindFramebuffer)(GL_FRAMEBUFFER,t->fbo);clear_masks(c);
    if(t->depth){float z=t->fmt==RDEPTH_D16?(value&65535)/65535.f:(value&0xffffff)/16777215.f;G(ClearBufferfi)(DEPTH_STENCIL,0,z,t->fmt==RDEPTH_D24S8?(int)(value>>24):0);}
    else{float a[4];fill_color(t->fmt,value,a);G(ClearBufferfv)(COLOR,0,a);}
}
static int resource_room(DvrStreamGl *c,size_t bytes);
static Target *target(DvrStreamGl *c,uint64_t key,unsigned w,unsigned h,unsigned fmt,unsigned depth,unsigned display){
    if(!key||!w||!h||w>4096||h>4096||(!depth&&fmt>RFMT_RGBA4))return NULL;
    Target *t=find_target(c,key,depth,display,0);
    /* display_image reuses an existing image on equal dimensions even if
     * a later request names another format. surface_get does not. */
    if(t&&t->tex&&t->w==w&&t->h==h&&(display||t->fmt==fmt))return t;
    int recreated=t&&t->tex;
    uint64_t regbytes=t&&display?t->bytes:0;
    if(t){
        /* Native fbo_forget clears current attachment pointers when a
         * surface changes shape, including a reshape by transfer/copy.
         * Do not resurrect the discarded allocation at the next draw. */
        if(recreated&&!display){
            DvrStreamTarget *selected=depth?&c->state.depth:&c->state.color;
            if(selected->key==key)*selected=(DvrStreamTarget){0};
        }
        target_drop(c,t);
    }
    else{for(unsigned i=0;i<c->ns;i++)if(!c->targets[i].key){t=&c->targets[i];break;}if(!t){if(c->ns==c->opt.max_surfaces)return NULL;t=&c->targets[c->ns++];}}
    unsigned ph=physical_rows(c,w,h),scale=c->opt.scale;
    uint64_t gpu=(uint64_t)w*ph*scale*scale*4;
    if(gpu>SIZE_MAX||!resource_room(c,(size_t)gpu))return NULL;
    *t=(Target){.key=key,.w=w,.h=h,.ph=ph,.fmt=fmt,.depth=depth,.display=display,
        .bytes=regbytes?regbytes:(uint64_t)w*h*(depth?(fmt==RDEPTH_D16?2:fmt==RDEPTH_D24?3:4):color_bytes(fmt)),.gpu_bytes=(size_t)gpu};
    c->resource_bytes+=t->gpu_bytes;
    if(!new_tex(c,&t->tex,depth,fmt,w*scale,ph*scale)||(t->fbo=make_fbo(c,t->tex,depth))==0){target_drop(c,t);return NULL;}
    /* surface_get clears only a genuinely NEW surface, never a reshape;
     * display_image allocates without clearing. A complete independent
     * base must prove the registry and pending-fill lineage. Candidates
     * cannot infer a new native surface from a first observed selection. */
    if(!c->diagnostic&&!display&&!recreated){
        uint32_t v=depth?0x00ffffffu:0x000000ffu;
        for(unsigned i=1;i<=16&&i<=c->np;i++){PendingFill *p=&c->pending[(c->np-i)%16];if(key>=p->start&&key<p->end){v=p->value;break;}}
        clear_target(c,t,v);t->known=1;
    }
    return t;
}

static Target *selected_target(DvrStreamGl *c,const DvrStreamTarget *s,unsigned depth){
    if(!s->key)return NULL;
    Target *t=find_target(c,s->key,depth,0,0);
    return t&&t->tex&&t->w==s->w&&t->h==s->h&&t->fmt==s->fmt?t:NULL;
}

/* Observations describe actual allocation identity, not a second copy of
 * native draw state. Preexisting allocations are metadata only until an
 * issued clear or a proven transfer establishes contents. */
static Target *observed_generation(DvrStreamGl *c,uint64_t gen){
    if(!gen)return NULL;
    for(unsigned i=0;i<c->ns;i++)if(c->targets[i].native_generation==gen)return &c->targets[i];
    return NULL;
}
static int observed_desc_valid(DvrStreamGl *c,const DvrCmdSurfaceDesc *d){
    if(!d->generation||!d->key||!d->bytes||d->bytes>UINT64_MAX-d->key||d->scale!=c->opt.scale||
       d->kind<DVR_CMD_SURF_COLOR||d->kind>DVR_CMD_SURF_DISPLAY_IMAGE||(d->flags&~(DVR_CMD_SURF_READY|DVR_CMD_SURF_VALID))||
       !d->w||!d->h||d->w>4096||d->h>4096)return 0;
    if(d->kind==DVR_CMD_SURF_DISPLAY_REG)return d->physical_h==d->h&&!(d->flags&DVR_CMD_SURF_READY);
    if(!d->physical_h||d->w*d->scale>16384||d->physical_h>16384/d->scale)return 0;
    if(d->physical_h!=physical_rows(c,d->w,d->h))return 0;
    if(d->kind==DVR_CMD_SURF_DEPTH)return d->fmt==RDEPTH_D16||d->fmt==RDEPTH_D24||d->fmt==RDEPTH_D24S8;
    return d->fmt<=RFMT_RGBA4;
}
static Target *observed_lookup(DvrStreamGl *c,const DvrCmdSurfaceDesc *d){
    Target *t=observed_generation(c,d->generation);
    if(!t||!observed_desc_valid(c,d)||t->key!=d->key||t->bytes!=d->bytes||t->native_kind!=d->kind||
       t->w!=d->w||t->h!=d->h||t->ph!=d->physical_h||t->fmt!=d->fmt||
       (t->native_flags&DVR_CMD_SURF_READY)!=(d->flags&DVR_CMD_SURF_READY))return NULL;
    return t;
}
static Target *observed_add(DvrStreamGl *c,const DvrCmdSurfaceDesc *d,int initial){
    if(!observed_desc_valid(c,d)||observed_generation(c,d->generation)||
       (!initial&&d->generation<=c->obs.max_generation))return NULL;
    for(unsigned i=0;i<c->ns;i++)if(c->targets[i].native_kind==d->kind&&c->targets[i].key==d->key)return NULL;
    Target *t=NULL;
    for(unsigned i=0;i<c->ns;i++)if(!c->targets[i].key){t=&c->targets[i];break;}
    if(!t){if(c->ns==c->opt.max_surfaces)return NULL;t=&c->targets[c->ns++];}
    *t=(Target){.key=d->key,.bytes=d->bytes,.w=d->w,.h=d->h,.ph=d->physical_h,.fmt=d->fmt,
        .depth=d->kind==DVR_CMD_SURF_DEPTH,.display=d->kind>=DVR_CMD_SURF_DISPLAY_REG,
        .valid=(d->flags&DVR_CMD_SURF_VALID)!=0,.native_generation=d->generation,.native_kind=d->kind,.native_flags=d->flags};
    if(d->generation>c->obs.max_generation)c->obs.max_generation=d->generation;
    return t;
}
/* Reconcile a complete initial registry before the linked tick can use
 * predecessor content. No address-only match, no new allocation on a
 * mismatch and no restoration of validity by the registry itself. */
static Target *observed_registry_entry(DvrStreamGl *c,const DvrCmdSurfaceDesc *d){
    Target *t=c->linked?observed_lookup(c,d):observed_add(c,d,1);
    if(!t||t->registry_seen)return NULL;
    if(c->linked&&t->native_kind==DVR_CMD_SURF_DISPLAY_REG&&t->valid!=!!(d->flags&DVR_CMD_SURF_VALID))return NULL;
    t->registry_seen=1;return t;
}
static int observed_materialize(DvrStreamGl *c,Target *t){
    if(!t||t->native_kind==DVR_CMD_SURF_DISPLAY_REG||!(t->native_flags&DVR_CMD_SURF_READY))return 0;
    if(t->tex&&t->fbo)return 1;
    unsigned scale=c->opt.scale,w=t->w*scale,h=t->ph*scale;
    uint64_t gpu=(uint64_t)w*h*4;
    if(gpu>SIZE_MAX||!resource_room(c,(size_t)gpu))return 0;
    GLuint tex=0,fbo=0;
    if(!new_tex(c,&tex,t->depth,t->fmt,w,h)||(fbo=make_fbo(c,tex,t->depth))==0){if(tex)G(DeleteTextures)(1,&tex);return 0;}
    t->tex=tex;t->fbo=fbo;t->gpu_bytes=(size_t)gpu;c->resource_bytes+=t->gpu_bytes;
    return 1;
}
static KnownRect rect_full(DvrStreamGl *c,const Target *t){return (KnownRect){0,0,(int)(t->w*c->opt.scale),(int)(t->ph*c->opt.scale)};}
static KnownRect rect_from(const int32_t r[4]){
    return (KnownRect){r[0]<r[2]?r[0]:r[2],r[1]<r[3]?r[1]:r[3],r[0]>r[2]?r[0]:r[2],r[1]>r[3]?r[1]:r[3]};
}
static int rect_contains(KnownRect a,KnownRect b){return a.x0<=b.x0&&a.y0<=b.y0&&a.x1>=b.x1&&a.y1>=b.y1;}
static int rect_nonempty(KnownRect a){return a.x0<a.x1&&a.y0<a.y1;}
/* Fractional content is valid for this execution but is not exact native
 * predecessor content. Track a conservative affected rectangle, and only
 * withdraw it after an actual covering overwrite. */
static void fractional_write(DvrStreamGl *c,Target *t,KnownRect r){
    if(!t)return;
    KnownRect full=rect_full(c,t);
    if(r.x0<full.x0)r.x0=full.x0;
    if(r.y0<full.y0)r.y0=full.y0;
    if(r.x1>full.x1)r.x1=full.x1;
    if(r.y1>full.y1)r.y1=full.y1;
    if(!rect_nonempty(r))return;
    if(t->fractional){KnownRect a=t->fractional_rect;
        if(a.x0<r.x0)r.x0=a.x0;
        if(a.y0<r.y0)r.y0=a.y0;
        if(a.x1>r.x1)r.x1=a.x1;
        if(a.y1>r.y1)r.y1=a.y1;
    }
    t->fractional=1;t->fractional_rect=r;
}
static void fractional_clear(Target *t,KnownRect r){
    if(t&&t->fractional&&rect_contains(r,t->fractional_rect))t->fractional=0;
}
static void forget_contents(Target *t){if(t)t->known=t->nrect=t->fractional=0;}
static void resident_block(DvrStreamGl *c,const char *why,const Target *t){
    if(!c->resident_active||c->resident_advance)return;
    if(c->resident_audit.retained_blockers++<8)fprintf(stderr,"DVR120_RESIDENT_DEPENDENCY: tick=%llu generation=%llu key=%llx kind=%u reason=%s\n",
        (unsigned long long)c->tick.tick,(unsigned long long)(t?t->native_generation:0),
        (unsigned long long)(t?t->key:0),t?t->native_kind:0,why);
    c->resident_advance=1;
}
static int coverage_known(const Target *t,KnownRect r){
    if(t->known)return 1;
    for(unsigned i=0;i<t->nrect;i++)if(rect_contains(t->rect[i],r))return 1;
    return 0;
}
/* Only merge exact rectangular unions. Exhausting the bounded set loses
 * proof of a new region; it never rounds a partially known surface up. */
static void coverage_add(DvrStreamGl *c,Target *t,KnownRect r){
    if(t->known||!rect_nonempty(r))return;
    for(unsigned i=0;i<t->nrect;){KnownRect a=t->rect[i];
        if(rect_contains(a,r))return;
        int same_x=a.x0==r.x0&&a.x1==r.x1&&a.y0<=r.y1&&r.y0<=a.y1;
        int same_y=a.y0==r.y0&&a.y1==r.y1&&a.x0<=r.x1&&r.x0<=a.x1;
        if(rect_contains(r,a)||same_x||same_y){
            if(a.x0<r.x0)r.x0=a.x0;
            if(a.y0<r.y0)r.y0=a.y0;
            if(a.x1>r.x1)r.x1=a.x1;
            if(a.y1>r.y1)r.y1=a.y1;
            t->rect[i]=t->rect[--t->nrect];i=0;
        }else ++i;
    }
    if(rect_contains(r,rect_full(c,t))){t->known=1;t->nrect=0;}
    else if(t->nrect<sizeof t->rect/sizeof *t->rect)t->rect[t->nrect++]=r;
}
static Target *observed_display(DvrStreamGl *c,uint64_t addr){
    Target *found=NULL;
    for(unsigned i=0;i<c->ns;i++){Target *t=&c->targets[i];
        if(t->native_kind!=DVR_CMD_SURF_DISPLAY_REG||addr<t->key||addr-t->key>=t->bytes)continue;
        if(found)return NULL;
        found=t;}
    return found;
}

static GLuint bind_targets(DvrStreamGl *c,Target *a,Target *b){
    if(!a)return b?b->fbo:0;
    if(!b||a->w!=b->w||a->h!=b->h)return a->fbo;
    /* Like the native FBO cache, retain attachment identity for consecutive
     * draws. Retirement invalidates the cached names before GL can reuse them. */
    if(a->tex==c->combined_color&&b->tex==c->combined_depth)return c->combined;
    G(BindFramebuffer)(GL_FRAMEBUFFER,c->combined);
    G(FramebufferTexture2D)(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,a->tex,0);
    G(FramebufferTexture2D)(GL_FRAMEBUFFER,GL_DEPTH_STENCIL_ATTACHMENT,GL_TEXTURE_2D,b->tex,0);
    if(G(CheckFramebufferStatus)(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE){
        c->combined_color=c->combined_depth=0;return 0;
    }
    c->combined_color=a->tex;c->combined_depth=b->tex;return c->combined;
}

static int buffer_kind(unsigned k){return k==DVR_CMD_RES_VERTEX||k==DVR_CMD_RES_INDEX||k==DVR_CMD_RES_STREAM||k==DVR_CMD_RES_INSTANCE;}
static int same_resource(const DvrCmdResourceBinding *a,const DvrCmdResourceBinding *b){
    if(a->kind!=b->kind||a->source!=b->source||a->bytes!=b->bytes||a->flags!=b->flags)return 0;
    if(buffer_kind(a->kind))return a->u.buffer.layout==b->u.buffer.layout&&a->u.buffer.buffer==b->u.buffer.buffer&&
        a->u.buffer.index_u16==b->u.buffer.index_u16&&a->u.buffer.element_count==b->u.buffer.element_count&&
        a->u.buffer.stride==b->u.buffer.stride&&a->u.buffer.dst_offset==b->u.buffer.dst_offset;
    return 1;
}
static Resource *find_resource(DvrStreamGl *c,unsigned kind,uint64_t src,uint64_t layout,unsigned buffer){
    Resource *found=NULL;
    for(unsigned i=0;i<c->nr;i++){
        Resource *r=&c->res[i];if(!r->selected||r->b.kind!=kind||r->b.source!=src)continue;
        if(buffer_kind(kind)&&(r->b.u.buffer.layout!=layout||r->b.u.buffer.buffer!=buffer))continue;
        if(found)return NULL; /* ambiguous is not a retained proof */
        found=r;
    }return found;
}
static void resource_drop(DvrStreamGl *c,Resource *r){if(r->buffer)G(DeleteBuffers)(1,&r->buffer);free(r->cpu);c->resource_bytes-=r->accounted;memset(r,0,sizeof *r);}
static void texture_drop(DvrStreamGl *c,Texture *t);
/* Cache residency is not a binding. Only current-frame typed resource
 * receipts may select a cached generation. Reclaim only unselected objects
 * when necessary; never evict an actual current-frame dependency. */
static int resource_room(DvrStreamGl *c,size_t bytes){
    for(unsigned i=0;bytes>c->opt.max_resource_bytes-c->resource_bytes&&i<c->nr;i++){
        Resource *r=&c->res[i];if(r->b.kind&&!r->selected)resource_drop(c,r);
    }
    for(unsigned i=0;bytes>c->opt.max_resource_bytes-c->resource_bytes&&i<c->nt;i++){
        Texture *t=&c->textures[i];if(t->tex&&!t->touched)texture_drop(c,t);
    }
    return bytes<=c->opt.max_resource_bytes-c->resource_bytes;
}
static int same_texture(const DvrCmdResourceBinding *a,const DvrCmdResourceBinding *b){
    return a->u.texture.base==b->u.texture.base&&a->u.texture.w==b->u.texture.w&&a->u.texture.h==b->u.texture.h&&
        a->u.texture.fmt==b->u.texture.fmt&&a->u.texture.cube==b->u.texture.cube&&
        (!a->u.texture.cube||!memcmp(a->u.texture.faces,b->u.texture.faces,sizeof a->u.texture.faces));
}
static int same_level(const TextureLevel *l,const DvrCmdResourceBinding *b){
    return l->source==b->source&&l->bytes==b->bytes&&l->flags==b->flags&&
        l->w==b->u.texture.level_w&&l->h==b->u.texture.level_h&&
        l->levels==b->u.texture.levels&&l->encoding==b->u.texture.encoding;
}
static void level_selection(TextureLevel *l,const DvrCmdResourceBinding *b){
    unsigned up=b->u.texture.uploaded_levels,sel=b->u.texture.selected_levels;
    if(l->uploaded_levels!=up)l->selected_mask=0;
    l->uploaded_levels=up;l->defined=1;
    if(sel)l->selected_mask|=1u<<(sel-1);
}
static void texture_drop(DvrStreamGl *c,Texture *t){
    if(t->tex)G(DeleteTextures)(1,&t->tex);
    for(unsigned f=0;f<6;f++)for(unsigned l=0;l<16;l++)c->resource_bytes-=t->level[f][l].gpu_bytes;
    memset(t,0,sizeof *t);
}
static int texture_event(DvrStreamGl *c,const DvrCmdResourceBinding *b,const DvrCmdVersion *v){
    unsigned face=b->u.texture.face,l=b->u.texture.level,w=b->u.texture.level_w,h=b->u.texture.level_h;
    if(l>=16||b->u.texture.levels>16||w>16384||h>16384||(uint64_t)w*h*4>c->opt.max_resource_bytes)return fail(c,"texture dimensions");
    Texture *t=NULL;for(unsigned i=0;i<c->nt;i++)if(c->textures[i].tex&&same_texture(&c->textures[i].b,b)){t=&c->textures[i];break;}
    if(!t){for(unsigned i=0;i<c->nt;i++)if(!c->textures[i].tex){t=&c->textures[i];break;}
        if(!t&&c->nt==c->opt.max_resources)for(unsigned i=0;i<c->nt;i++)if(!c->textures[i].touched){t=&c->textures[i];texture_drop(c,t);break;}
        if(!t){if(c->nt==c->opt.max_resources)return fail(c,"texture capacity");t=&c->textures[c->nt++];}
        memset(t,0,sizeof *t);t->b=*b;G(GenTextures)(1,&t->tex);if(!t->tex)return fail(c,"texture allocation");}
    t->touched=1;
    TextureLevel *old=&t->level[face][l];
    if(old->generation==v->generation){if(!same_level(old,b))return fail(c,"texture binding descriptor mismatch");level_selection(old,b);t->b.u.texture.levels=b->u.texture.levels;return 1;}
    if(old->defined&&!same_level(old,b))return fail(c,"texture binding requires explicit unbind");
    size_t gpu=(size_t)w*h*4;
    if(gpu>old->gpu_bytes&&!resource_room(c,gpu-old->gpu_bytes))return fail(c,"texture byte capacity");
    const void *pixels=v->data;uint8_t *decoded=NULL;
    if(b->u.texture.encoding==DVR_CMD_TEX_TILED){decoded=malloc((size_t)w*h*4);if(!decoded)return fail(c,"texture decode allocation");
        if(tex_decode(b->u.texture.fmt,v->data,w,h,decoded)){free(decoded);return fail(c,"texture decode");}pixels=decoded;}
    GLenum target=b->u.texture.cube?CUBE:GL_TEXTURE_2D;
    G(ActiveTexture)(GL_TEXTURE0);G(BindTexture)(target,t->tex);G(PixelStorei)(GL_UNPACK_ALIGNMENT,1);
    G(TexImage2D)(b->u.texture.cube?0x8515+face:target,l,GL_RGBA8,w,h,0,GL_RGBA,GL_UNSIGNED_BYTE,pixels);free(decoded);
    if(errors(c))return fail(c,"texture upload");
    c->resource_bytes=c->resource_bytes-old->gpu_bytes+gpu;
    *old=(TextureLevel){.generation=v->generation,.source=b->source,.bytes=b->bytes,.gpu_bytes=gpu,.flags=b->flags,
        .w=w,.h=h,.levels=b->u.texture.levels,.encoding=b->u.texture.encoding};
    level_selection(old,b);
    t->levels[face]|=1u<<l;t->b.u.texture.levels=b->u.texture.levels;return 1;
}
static int same_selected_site(const DvrCmdLocation *a,const DvrCmdLocation *b);
static int resource_event(DvrStreamGl *c,const DvrCmdLocation *locn,const DvrCmdResourceBinding *b,const DvrCmdVersion *v){
    if(!dvr_cmd_resource_size_valid(b,v))return fail(c,"resource payload");
    if(b->kind==DVR_CMD_RES_TEXTURE_LEVEL)return texture_event(c,b,v);
    /* These retained bytes create a fresh consumer buffer. A partial native
     * sub-upload needs an explicitly complete prior backing-store proof;
     * never reinterpret a nonzero destination offset as buffer origin. */
    if(buffer_kind(b->kind)&&b->u.buffer.dst_offset)return fail(c,"partial buffer upload lacks complete backing store");
    Resource *r=NULL;for(unsigned i=0;i<c->nr;i++)if(same_resource(&c->res[i].b,b)){r=&c->res[i];break;}
    if(c->normal_observed&&b->kind==DVR_CMD_RES_STREAM&&r&&r->selected&&same_selected_site(&r->selected_at,locn))return missing(c,"duplicate generic upload group",b->source,b->u.buffer.buffer);
    int instance=c->obs.mode&&b->kind==DVR_CMD_RES_INSTANCE;
    if(instance&&c->obs.issued_pending)return missing(c,"instance selection after issued receipt",b->source,b->u.buffer.element_count);
    if(instance&&c->obs.instance_at_draw)
        return missing(c,"duplicate selected instance resource",b->source,b->u.buffer.element_count);
    if(r&&r->generation==v->generation){r->selected=1;r->selected_at=*locn;if(instance)c->obs.instance_at_draw=r;return 1;}
    if(r)resource_drop(c,r);
    else{
        for(unsigned i=0;i<c->nr;i++)if(!c->res[i].b.kind){r=&c->res[i];break;}
        if(!r&&c->nr<c->opt.max_resources)r=&c->res[c->nr++];
        if(!r)for(unsigned i=0;i<c->nr;i++)if(!c->res[i].selected){r=&c->res[i];resource_drop(c,r);break;}
        if(!r)return fail(c,"resource capacity");
    }
    /* Keep one consumer-only immutable source copy per index/vertex
     * version for actual shader attribute inspection. Never per draw. */
    unsigned inspect=b->kind==DVR_CMD_RES_INDEX||b->kind==DVR_CMD_RES_VERTEX||
        (c->diagnostic&&b->kind==DVR_CMD_RES_STREAM);
    if(v->size>PTRDIFF_MAX||v->size>c->opt.max_resource_bytes/(1u+inspect)||!resource_room(c,v->size*(1u+inspect)))return fail(c,"resource byte capacity");
    r->b=*b;r->generation=v->generation;r->bytes=v->size;r->accounted=v->size*(1u+inspect);r->selected=1;r->selected_at=*locn;c->resource_bytes+=r->accounted;
    if(buffer_kind(b->kind)){
        G(GenBuffers)(1,&r->buffer);if(!r->buffer)return fail(c,"buffer allocation");
        G(BindBuffer)(0x8F37,r->buffer);G(BufferData)(0x8F37,(GLsizeiptr)v->size,v->data,GL_STATIC_DRAW);
        if(b->kind==DVR_CMD_RES_INDEX){const uint8_t *p=v->data;r->min_index=UINT_MAX;r->max_index=0;
            for(unsigned i=0;i<b->u.buffer.element_count;i++){unsigned x=b->u.buffer.index_u16?(unsigned)p[2*i]|(unsigned)p[2*i+1]<<8:p[i];if(x<r->min_index)r->min_index=x;if(x>r->max_index)r->max_index=x;}}
    }
    if(inspect||!buffer_kind(b->kind)){r->cpu=malloc(v->size);if(!r->cpu)return fail(c,"resource copy");memcpy(r->cpu,v->data,v->size);}
    if(instance)c->obs.instance_at_draw=r;
    return errors(c)?fail(c,"buffer upload"):1;
}
static int resource_unbind(DvrStreamGl *c,const DvrCmdResourceBinding *b){
    if(b->flags!=DVR_CMD_UNBIND_EXACT)return fail(c,"unsupported unbind flags");
    if(c->obs.instance_at_draw&&b->kind==DVR_CMD_RES_INSTANCE)return missing(c,"instance retired before observed draw",b->source,0);
    if(b->kind==DVR_CMD_RES_TEXTURE_LEVEL){
        unsigned f=b->u.texture.face,l=b->u.texture.level;
        if(f>=6||l>=16)return fail(c,"unbind texture level bounds");
        for(unsigned i=0;i<c->nt;i++){Texture *t=&c->textures[i];
            if(!t->tex||!same_texture(&t->b,b)||!t->level[f][l].defined||!t->level[f][l].generation||!same_level(&t->level[f][l],b))continue;
            t->level[f][l].generation=0;t->level[f][l].defined=0;t->levels[f]&=~(1u<<l);
            unsigned live=0;for(unsigned face=0;face<6;face++)live|=t->levels[face];
            if(!live)texture_drop(c,t);
            return 1;
        }
    }else for(unsigned i=0;i<c->nr;i++)if(c->res[i].selected&&same_resource(&c->res[i].b,b)){resource_drop(c,&c->res[i]);return 1;}
    return fail(c,"unbind missing exact descriptor");
}
static int alias(void *ctx,uintptr_t key,int *id,int *variant){
    DvrStreamGl *c=ctx;Resource *r=find_resource(c,DVR_CMD_RES_PROGRAM_ALIAS,key,0,0);
    if(!r)return missing(c,"missing program alias",key,0);
    const DvrCmdProgramAlias *a=r->cpu;*id=(int)a->program;*variant=(int)a->variant;return 1;
}

static int lighting_op(void *ctx,const DvrCmdLocation *where,const ROp *op){
    (void)where;DvrStreamGl *c=ctx;const void *p=op->u.fl.data;
    switch(op->u.fl.kind){
    case FL_ENV:memcpy(&c->light_env,p,sizeof c->light_env);if(c->diagnostic)c->closure.state|=K_FL_ENV;break;
    case FL_LIGHT:{FLLight l;memcpy(&l,p,sizeof l);Light *s=&c->lights[l.id&7];
        if(l.parts&FLL_COLOR){memcpy(s->diffuse,l.diffuse,3);memcpy(s->ambient,l.ambient,3);memcpy(s->spec0,l.spec0,3);memcpy(s->spec1,l.spec1,3);}
        if(l.parts&FLL_CONFIG){s->directional=l.directional;s->two_sided=l.two_sided;s->geo0=l.geo0;s->geo1=l.geo1;}
        if(l.parts&FLL_DIST){s->da_scale=l.da_scale;s->da_bias=l.da_bias;}
        if(c->diagnostic)c->closure.fl_parts[l.id&7]|=l.parts;
        break;}
    case FL_POS:{FLPos l;memcpy(&l,p,sizeof l);for(unsigned i=0;i<l.n&&i<8;i++){unsigned id=l.l[i].id&7;Light *s=&c->lights[id];memcpy(s->pos,l.l[i].pos,sizeof s->pos);memcpy(s->spot,l.l[i].spot,sizeof s->spot);s->directional=l.l[i].directional;
        if(c->diagnostic){c->closure.fl_pos|=1u<<id;c->closure.fl_spot|=1u<<id;}}break;}
    case FL_EYE_POS:{FLEyePos l;memcpy(&l,p,sizeof l);if(!l.n||l.n>8)break;unsigned seen=0;
        for(unsigned i=0;i<l.n;i++){unsigned id=l.l[i].id;if(id>=8||l.l[i].has_spot>1||(seen&(1u<<id)))return 1;
            for(unsigned k=0;k<3;k++)if(!isfinite(l.l[i].pos[k])||(l.l[i].has_spot&&!isfinite(l.l[i].spot[k])))return 1;
            seen|=1u<<id;}
        for(unsigned i=0;i<l.n;i++){unsigned id=l.l[i].id;Light *s=&c->lights[id];memcpy(s->pos,l.l[i].pos,sizeof s->pos);if(l.l[i].has_spot)memcpy(s->spot,l.l[i].spot,sizeof s->spot);
            if(c->diagnostic){c->closure.fl_pos|=1u<<id;if(l.l[i].has_spot)c->closure.fl_spot|=1u<<id;}}break;}
    case FL_LUTCFG:{FLLutCfg l;memcpy(&l,p,sizeof l);c->light_in.abs=l.abs;for(unsigned i=0;i<FLI_COUNT;i++)if(l.set&(1u<<i)){c->light_in.sel[i]=l.sel[i];c->light_in.scale[i]=l.scale[i];}
        if(c->diagnostic){c->closure.state|=K_FL_ABS;c->closure.fl_inputs|=l.set;}break;}
    case FL_LUT:{FLLutBind l;memcpy(&l,p,sizeof l);if(l.id<24){c->light_bound[l.id]=l.lut;if(c->diagnostic)c->closure.fl_bind|=1u<<l.id;}break;}
    case FL_POLYOFFSET:break; /* reducer owns fragment state */
    default:return fail(c,"unknown lighting op");
    }return 1;
}

static int lut_make(DvrStreamGl *c,GLuint *tex,int w,int h){
    G(GenTextures)(1,tex);if(!*tex)return 0;G(BindTexture)(GL_TEXTURE_2D,*tex);G(TexImage2D)(GL_TEXTURE_2D,0,RG32F,w,h,0,RG,GL_FLOAT,NULL);
    G(TexParameteri)(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);G(TexParameteri)(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    G(TexParameteri)(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);G(TexParameteri)(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);return !errors(c);
}
static unsigned light_config(unsigned n){
    const unsigned d0=1u<<FLI_D0,d1=1u<<FLI_D1,sp=1u<<FLI_SP,fr=1u<<FLI_FR,rb=1u<<FLI_RB,rg=1u<<FLI_RG,rr=1u<<FLI_RR;
    switch(n){case 0:return d0|rr|sp;case 1:return rr|fr|sp;case 2:return rr|d0|d1;case 3:return d0|d1|fr;case 4:return rr|rg|rb|d0|d1|sp;case 5:return rr|rg|rb|d0|fr|sp;case 6:return rr|d0|d1|fr|sp;default:return 0x7f;}
}
static int lighting_upload(DvrStreamGl *c,Program *p){
    if(p->fl_light<0)return 1;
    const FLEnv *e=&c->light_env;unsigned n=e->enable?(e->nlights?e->nlights:1):0;if(n>8)n=8;
    unsigned luts=light_config(e->config);const unsigned off[]={FLI_D0,FLI_D1,FLI_FR,FLI_RR,FLI_RG,FLI_RB};
    for(unsigned i=0;i<6;i++)if(e->lut_off&(1u<<i))luts&=~(1u<<off[i]);
    if(c->diagnostic){
        Closure *k=&c->closure;
        if(!known(c,k->state,K_FL_ENV,"unknown fragment-light environment"))return 0;
        if(n){
            if(!known(c,k->state,K_FL_ABS,"unknown light LUT abs flags")||
               !known(c,k->fl_inputs,luts,"unknown light LUT input selector"))return 0;
            unsigned rows=0;const unsigned ids[]={0,1,0,3,4,5,6};
            for(unsigned i=0;i<FLI_COUNT;i++)if(i!=FLI_SP&&(luts&(1u<<i)))rows|=1u<<ids[i];
            for(unsigned i=0;i<n;i++){
                unsigned id=e->perm[i]&7,parts=FLL_COLOR|FLL_CONFIG;
                if(e->da_mask&(1u<<id)){parts|=FLL_DIST;rows|=1u<<(16+id);}
                if((k->fl_parts[id]&parts)!=parts)return missing(c,"unknown fragment-light fields",id,parts&~k->fl_parts[id]);
                if(!(k->fl_pos&(1u<<id)))return missing(c,"unknown fragment-light position",id,0);
                if((luts&(1u<<FLI_SP))&&(e->spot_mask&(1u<<id))){
                    if(!(k->fl_spot&(1u<<id)))return missing(c,"unknown fragment-light spot",id,0);
                    rows|=1u<<(8+id);
                }
            }
            if(!known(c,k->fl_bind,rows,"unknown light LUT binding"))return 0;
        }
    }
    GLint cfg[4]={(GLint)n,(GLint)luts,(e->fresnel_sel&3)|(e->clamp_highlights?4:0)|((e->bump_mode&3)<<4)|((e->bump_sel&3)<<6)|(e->bump_renorm?256:0),c->light_in.abs};
    GLint in[8]={0};float scale[8]={0};const float scales[8]={1,2,4,8,1,1,.25f,.5f};
    for(unsigned i=0;i<FLI_COUNT;i++){in[i]=c->light_in.sel[i]&7;scale[i]=scales[c->light_in.scale[i]&7];}
    G(Uniform4iv)(p->fl_cfg,1,cfg);G(Uniform4iv)(p->fl_in,2,in);G(Uniform4fv)(p->fl_scale,2,scale);
    float amb[]={e->ambient[0]/255.f,e->ambient[1]/255.f,e->ambient[2]/255.f,0};G(Uniform4fv)(p->fl_amb,1,amb);
    if(!n)return 1;
    G(ActiveTexture)(GL_TEXTURE0+4);G(BindSampler)(4,0);
    if(!c->light){if(!lut_make(c,&c->light,256,24))return fail(c,"light LUT texture");}else G(BindTexture)(GL_TEXTURE_2D,c->light);
    static const float zero[512]={0};
    for(unsigned i=0;i<24;i++){
        const float *data=zero;
        if(c->light_bound[i]){Resource *r=find_resource(c,DVR_CMD_RES_LIGHT_LUT,c->light_bound[i],0,0);if(!r)return missing(c,"missing light LUT",c->light_bound[i],i);data=r->cpu;}
        G(TexSubImage2D)(GL_TEXTURE_2D,0,0,(GLint)i,256,1,RG,GL_FLOAT,data);
    }
    float values[224]={0};for(unsigned k=0;k<n;k++){unsigned id=e->perm[k]&7;const Light *s=&c->lights[id];float *v=values+k*28;
        for(unsigned j=0;j<3;j++){v[j]=s->diffuse[j]/255.f;v[4+j]=s->ambient[j]/255.f;v[8+j]=s->spec0[j]/255.f;v[12+j]=s->spec1[j]/255.f;v[16+j]=s->pos[j];v[20+j]=s->spot[j];}
        v[19]=s->directional?1.f:0.f;v[23]=(float)((s->two_sided?1:0)|(s->geo0?2:0)|(s->geo1?4:0)|((e->spot_mask>>id&1)&&(luts>>FLI_SP&1)?8:0)|(e->da_mask>>id&1?16:0));
        v[24]=s->da_scale;v[25]=s->da_bias;v[26]=(float)id;}
    G(Uniform4fv)(p->fl_light,(GLsizei)n*7,values);return 1;
}

static const GLenum testf[]={0x0200,0x0207,0x0202,0x0205,0x0201,0x0203,0x0204,0x0206};
static const GLenum beq[]={0x8006,0x800A,0x800B,0x8007,0x8008};
static const GLenum bf[]={0,1,0x0300,0x0301,0x0306,0x0307,0x0302,0x0303,0x0304,0x0305,0x8001,0x8002,0x8003,0x8004,0x0308};
static const GLenum sop[]={0x1E00,0,0x1E01,0x1E02,0x1E03,0x150A,0x8507,0x8508};
static const unsigned logic[]={0,1,2,3,15,12,5,10,14,7,8,6,9,4,11,13};
static float fragment(DvrStreamGl *c,const DvrStreamState *s,const Target *t,unsigned off){
    const RFragState *f=&s->frag;unsigned cm=f->color_mask;
    toggle(c,COLOR_LOGIC_OP,f->logic_enable);if(f->logic_enable)G(LogicOp)(0x1500+logic[f->logic_op&15]);
    int blend=f->blend_enable&&!f->logic_enable&&!(off&4);toggle(c,GL_BLEND,blend);
    if(blend){G(BlendEquationSeparate)(beq[f->eq_rgb<5?f->eq_rgb:0],beq[f->eq_a<5?f->eq_a:0]);G(BlendFuncSeparate)(bf[f->src_rgb%15],bf[f->dst_rgb%15],bf[f->src_a%15],bf[f->dst_a%15]);G(BlendColor)(f->blend_color[0]/255.f,f->blend_color[1]/255.f,f->blend_color[2]/255.f,f->blend_color[3]/255.f);}
    int dt=(f->depth_test||f->depth_write)&&!(off&1);toggle(c,GL_DEPTH_TEST,dt);if(dt)G(DepthFunc)(f->depth_test?testf[f->depth_func&7]:0x0207);
    G(DepthMask)(f->depth_write!=0);G(ColorMask)(cm&1,cm>>1&1,cm>>2&1,cm>>3&1);
    int st=f->stencil_test&&!(off&16);toggle(c,STENCIL_TEST,st);if(st){G(StencilFunc)(testf[f->stencil_func&7],f->stencil_ref,f->stencil_mask);G(StencilOp)(sop[f->stencil_fail&7],sop[f->stencil_zfail&7],sop[f->stencil_zpass&7]);G(StencilMask)(f->stencil_write);}
    int cc=f->cull&&!(off&8);toggle(c,GL_CULL_FACE,cc);if(cc){G(FrontFace)(0x0901);G(CullFace)((f->cull==1)!=(c->opt.cull_flip!=0)?0x0404:0x0405);}
    float near=f->depth_near,far=f->depth_far;if(near==far){near=0;far=1;}G(DepthRange)(fminf(1,fmaxf(0,near)),fminf(1,fmaxf(0,far)));
    toggle(c,POLYGON_OFFSET_FILL,f->poly_offset_enable);if(f->poly_offset_enable)G(PolygonOffset)(0,f->poly_offset_units*c->opt.polyofs_scale);
    float fy=t->ph!=t->h&&s->vp[1]==0&&s->vp[3]==(int)t->h?(float)t->ph/t->h:1.f;int z=(int)c->opt.scale;
    toggle(c,GL_SCISSOR_TEST,s->scissor);if(s->scissor)G(Scissor)(s->sc[0]*z,(int)(s->sc[1]*fy*z),s->sc[2]*z,(int)(s->sc[3]*fy*z+.5f));
    G(Viewport)(s->vp[0]*z,(int)(s->vp[1]*fy*z),s->vp[2]*z,(int)(s->vp[3]*fy*z+.5f));return fy;
}
static void bind_tex(DvrStreamGl *c,unsigned unit,GLenum kind,GLuint tex){G(ActiveTexture)(GL_TEXTURE0+unit);G(BindTexture)(kind,tex);}
static const GLenum wraps[]={GL_CLAMP_TO_EDGE,0x812D,0x2901,0x8370};
static const GLenum minf[]={GL_NEAREST,0x2700,0x2702,GL_LINEAR,0x2701,0x2703};
static void sampler(DvrStreamGl *c,unsigned i,const RTexUnit *u,unsigned levels){
    GLuint s=c->samplers[i];unsigned m=u->min<6?u->min:3,g=u->mag&1;
    if(c->opt.force_linear){m=levels>1?5:3;g=1;}if(levels<=1)m=m>=3?3:0;
    G(SamplerParameteri)(s,GL_TEXTURE_WRAP_S,wraps[u->wrap_s&3]);G(SamplerParameteri)(s,GL_TEXTURE_WRAP_T,wraps[u->wrap_t&3]);
    G(SamplerParameteri)(s,GL_TEXTURE_MIN_FILTER,minf[m]);G(SamplerParameteri)(s,GL_TEXTURE_MAG_FILTER,g?GL_LINEAR:GL_NEAREST);
    float border[4];for(unsigned j=0;j<4;j++)border[j]=u->border[j]/255.f;G(SamplerParameterfv)(s,0x1004,border);
    G(SamplerParameterf)(s,0x8501,u->lod_bias+c->opt.texture_lod_bias);
    G(SamplerParameterf)(s,0x813A,levels>1?fminf((float)u->min_level,(float)(levels-1)):-1000.f);
    G(SamplerParameterf)(s,0x813B,(float)(levels-1));G(BindSampler)(i,s);
}
static int same_cursor(const DvrCmdLocation *a,const DvrCmdLocation *b);
/* A resource event's source is its key, not the command segment address.
 * Prove membership using the whole invocation/caller and executed cursor. */
static int same_selected_site(const DvrCmdLocation *a,const DvrCmdLocation *b){
    return same_cursor(a,b)&&a->parent==b->parent&&a->world==b->world&&a->camera==b->camera&&a->pass==b->pass&&
        a->flags==b->flags&&a->caller.kind==b->caller.kind&&a->caller.segment==b->caller.segment&&a->caller.offset==b->caller.offset;
}
typedef struct {GLuint texture;unsigned unit;} DrawBinding;
static int stream_bind_unit(DvrStreamGl *c,unsigned i,const DvrStreamState *s,const DvrCmdLocation *locn,DvrStreamUVProof *proof,DrawBinding *bound){
    const RTexUnit *u=&s->unit[i];
    int cube=u->type==1||u->type==4;
    if(c->obs.mode&&c->obs.rtt[i]&&(!(s->tex_enable&(1u<<i))||cube||!u->addr||!u->w||!u->h||u->type==5))return missing(c,"unexpected observed RTT selection",u->addr,i);
    if(!(s->tex_enable&(1u<<i))||!u->addr||!u->w||!u->h||u->type==5){
        if((s->tex_enable&(1u<<i))&&cube)return missing(c,"unproved retained cube binding",u->addr,i);
        bind_tex(c,i,GL_TEXTURE_2D,0);G(BindSampler)(i,0);return 1;
    }
    if(cube&&i!=0)return fail(c,"unsupported cube unit");
    if(!cube){
        /* Match native bind_unit: a containing COLOR surface suppresses the
         * depth lookup, and an exact start selects the surface irrespective
         * of texture-unit width/height/format. No memory-texture fallback
         * after an exact surface selection. */
        Target *t=find_target(c,u->addr,0,0,1);
        if(!t)t=find_target(c,u->addr,1,0,1);
        if(c->obs.mode&&c->obs.rtt[i]){
            Target *chosen=observed_generation(c,c->obs.rtt[i]);
            if(!same_cursor(locn,&c->obs.rtt_at[i])||!chosen||chosen!=t||chosen->key!=u->addr||!(c->obs.rtt_executed&(1u<<i)))return missing(c,"unproved observed RTT binding",u->addr,i);
            if(!chosen->known||!observed_materialize(c,chosen))return missing(c,"unknown render-to-texture contents",u->addr,i);
            if(c->obs.color==chosen->native_generation||(c->obs.depth_attached&&c->obs.depth==chosen->native_generation))return missing(c,"unproved render-target feedback",u->addr,i);
            if(c->resident_active&&chosen->fractional)c->resident_rtt_fractional=1;
            bind_tex(c,i,GL_TEXTURE_2D,chosen->tex);sampler(c,i,u,1);*bound=(DrawBinding){chosen->tex,i};c->obs.rtt[i]=0;c->obs.rtt_executed&=~(1u<<i);return 1;
        }
        if(t&&t->key==u->addr){
            if(c->obs.mode)return missing(c,"missing observed RTT selection",u->addr,i);
            if(c->diagnostic&&t->depth)return missing(c,"unproved depth render-to-texture selection",u->addr,i);
            if(!t->tex||!t->known)return missing(c,"unknown render-to-texture contents",u->addr,i);
            if((t->depth?s->depth.key:s->color.key)==t->key)return missing(c,"unproved render-target feedback",u->addr,i);
            bind_tex(c,i,GL_TEXTURE_2D,t->tex);sampler(c,i,u,1);*bound=(DrawBinding){t->tex,i};return 1;
        }
    }
    Texture *t=NULL;for(unsigned k=0;k<c->nt;k++){Texture *q=&c->textures[k];const DvrCmdResourceBinding *b=&q->b;
        if(!q->tex||!q->touched||b->u.texture.base!=u->addr||b->u.texture.w!=u->w||b->u.texture.h!=u->h||b->u.texture.fmt!=u->fmt||b->u.texture.cube!=(unsigned)cube)continue;
        if(cube){int same=1;for(unsigned f=0;f<6;f++)if(b->u.texture.faces[f]!=u->cube[f])same=0;if(!same)continue;}
        if(t)return fail(c,"ambiguous texture tuple");
        t=q;}
    if(!t)return missing(c,"missing texture version",u->addr,i);
    unsigned levels=t->b.u.texture.levels;
    unsigned wanted=(u->min==0||u->min==3)?1u:(unsigned)u->max_level+1;
    if(c->obs.mode){
        unsigned have=t->level[0][0].uploaded_levels;
        if(!have||have>levels)return missing(c,"unknown uploaded texture levels",u->addr,i);
        levels=have;
    }
    if(wanted<levels)levels=wanted;
    if(!levels||levels>16)return fail(c,"texture levels");
    unsigned mask=(1u<<levels)-1;
    for(unsigned f=0;f<(cube?6u:1u);f++)if((t->levels[f]&mask)!=mask){
        unsigned l=0;while(t->levels[f]&(1u<<l))++l;
        return missing(c,"missing texture level",u->addr,f*16+l);}
    if(c->obs.mode)for(unsigned f=0;f<(cube?6u:1u);f++)for(unsigned l=0;l<levels;l++){
        const TextureLevel *v=&t->level[f][l];
        if(!v->defined||v->uploaded_levels!=t->level[0][0].uploaded_levels||!(v->selected_mask&(1u<<(levels-1))))return missing(c,"unproved selected texture level",u->addr,f*16+l);
    }
    unsigned unit=cube?3:i;GLenum kind=cube?CUBE:GL_TEXTURE_2D;bind_tex(c,unit,kind,t->tex);
    G(TexParameteri)(kind,0x813C,0);G(TexParameteri)(kind,0x813D,(GLint)levels-1);sampler(c,unit,u,levels);
    *bound=(DrawBinding){t->tex,unit};
    if(proof&&!cube&&u->type==0){
        proof->unit=*u;proof->levels=levels;proof->force_linear=c->opt.force_linear;
        proof->tex2_tc1=s->tex2_tc1;proof->flipv=c->opt.h3d_flipv;proof->extra_lod_bias=c->opt.texture_lod_bias;
        for(unsigned l=0;l<levels;l++){
            const TextureLevel *x=&t->level[0][l];
            proof->level[l]=(DvrStreamTexLevelProof){x->generation,x->source,x->bytes,x->flags,x->w,x->h,x->encoding};
        }
    }
    if(cube){bind_tex(c,i,GL_TEXTURE_2D,0);G(BindSampler)(i,0);}return 1;
}
static int uniforms(DvrStreamGl *c,Program *p,const DvrStreamState *s,const float *vsf,float fy,unsigned off,unsigned batch,unsigned receiver,uint16_t bools){
    G(Uniform4fv)(p->regs,RENDER_VS_FLOATS,vsf);G(Uniform1i)(p->b,bools);G(Uniform1f)(p->ws,fy);G(Uniform1f)(p->scale,(float)c->opt.scale);
    GLint src[24],cmb[24];float k[24];for(unsigned i=0;i<6;i++){const RTevStage *t=&s->tev.stage[i];
        src[4*i]=t->src_rgb[0]|t->src_rgb[1]<<4|t->src_rgb[2]<<8;src[4*i+1]=t->src_a[0]|t->src_a[1]<<4|t->src_a[2]<<8;
        src[4*i+2]=t->op_rgb[0]|t->op_rgb[1]<<4|t->op_rgb[2]<<8;src[4*i+3]=t->op_a[0]|t->op_a[1]<<4|t->op_a[2]<<8;
        cmb[4*i]=t->combine_rgb;cmb[4*i+1]=t->combine_a;cmb[4*i+2]=t->scale_rgb;cmb[4*i+3]=t->scale_a;
        for(unsigned j=0;j<4;j++)k[4*i+j]=t->konst[j]/255.f;}
    G(Uniform4iv)(p->src,6,src);G(Uniform4iv)(p->cmb,6,cmb);G(Uniform4fv)(p->konst,6,k);
    G(Uniform2i)(p->buf,s->tev.buf_update_rgb,s->tev.buf_update_a);G(Uniform4f)(p->bufcol,s->tev.buf_color[0]/255.f,s->tev.buf_color[1]/255.f,s->tev.buf_color[2]/255.f,s->tev.buf_color[3]/255.f);
    GLint a[]={s->frag.alpha_test&&!(off&2),s->frag.alpha_func,s->frag.alpha_ref,0};G(Uniform4iv)(p->alpha,1,a);
    GLint tc[]={s->tex_enable,s->tex2_tc1,(s->unit[0].type==1||s->unit[0].type==4)?1:s->unit[0].type==3?2:0,0};G(Uniform4iv)(p->texcfg,1,tc);
    int fog=s->fog.mode==5&&s->program!=RPROG_FONT_RECT&&s->program!=RPROG_CLIP;G(Uniform2i)(p->fog,fog?5:0,s->fog.flip);
    if(fog){Resource *r=find_resource(c,DVR_CMD_RES_FOG_LUT,s->fog.key,0,0);if(!r)return missing(c,"missing fog LUT",s->fog.key,0);G(ActiveTexture)(GL_TEXTURE0+6);G(BindSampler)(6,0);
        if(!c->fog){if(!lut_make(c,&c->fog,128,1))return fail(c,"fog texture");}else G(BindTexture)(GL_TEXTURE_2D,c->fog);
        G(TexSubImage2D)(GL_TEXTURE_2D,0,0,0,128,1,RG,GL_FLOAT,r->cpu);G(Uniform3f)(p->fog_color,s->fog.rgb[0],s->fog.rgb[1],s->fog.rgb[2]);}
    G(Uniform1i)(p->batch,batch!=0);G(Uniform1i)(p->receiver,receiver!=0);G(Uniform3f)(p->offset,0,0,0);
    return lighting_upload(c,p);
}

static const GLenum attr_type[]={0x1400,GL_UNSIGNED_BYTE,0x1402,GL_FLOAT};
static const unsigned attr_size[]={1,1,2,4};
static const GLenum prim_type[]={GL_TRIANGLES,GL_TRIANGLE_STRIP,6};
static Resource *index_resource(DvrStreamGl *c,const DvrCmdLocation *locn,uint64_t layout,uint64_t address,unsigned u16,unsigned count){
    Resource *exact=NULL,*at_draw=NULL;
    for(unsigned i=0;i<c->nr;i++){
        Resource *r=&c->res[i];if(!r->selected||r->b.kind!=DVR_CMD_RES_INDEX||r->b.u.buffer.layout!=layout||r->b.u.buffer.index_u16!=u16||r->b.u.buffer.element_count!=count)continue;
        if(r->b.source==address){if(exact)return NULL;exact=r;}
        if(same_selected_site(&r->selected_at,locn)){if(at_draw)return NULL;at_draw=r;}
    }
    /* The observed producer emits index selection at every executed draw,
     * even when the immutable definition did not change. A prior exact
     * address can be the wrong native selected generation or substitution. */
    return c->normal_observed?at_draw:at_draw?at_draw:exact;
}
/* An issued draw proves the actual branch at this precise site. The typed
 * INSTANCE event must agree with its immutable key/generation/count. Legacy
 * diagnostics may separately inspect an explicit writer or positive upload;
 * absence of either never proves the ordinary path. */
static int selected_instance(DvrStreamGl *c,const DvrCmdLocation *locn,int ext,
        const DvrStreamState *s,int issued,Resource **out){
    *out=NULL;
    Resource *r=c->obs.instance_at_draw;
    if(r){
        if(!same_selected_site(&r->selected_at,locn))return missing(c,"selected instance draw scope mismatch",r->b.source,locn->at.offset);
        unsigned count=r->b.u.buffer.element_count;
        if(!ext||r->b.kind!=DVR_CMD_RES_INSTANCE||!r->b.source||r->b.source>UINTPTR_MAX||!r->generation||!r->buffer||r->b.flags||
           count<2||count>INT_MAX||r->b.u.buffer.layout||r->b.u.buffer.buffer||r->b.u.buffer.index_u16||
           r->b.u.buffer.dst_offset||r->b.u.buffer.stride!=3*sizeof(float)||
           r->b.bytes!=(uint64_t)count*3*sizeof(float)||r->bytes!=r->b.bytes)
            return missing(c,"invalid selected instance resource",r->b.source,count);
        *out=r;
        c->obs.instance_at_draw=NULL;
    }
    if(issued){
        const DvrCmdObservation *o=&c->obs.issued;
        if(o->u.draw.instances){
            if(!*out)return missing(c,"missing issued instance selection",o->u.draw.instance_key,o->u.draw.instances);
            if((*out)->b.source!=o->u.draw.instance_key||(*out)->generation!=o->u.draw.instance_generation||
               (*out)->b.u.buffer.element_count!=o->u.draw.instances)
                return missing(c,"issued instance selection mismatch",o->u.draw.instance_key,o->u.draw.instances);
        }else if(*out)return missing(c,"issued ordinary draw has instance selection",(*out)->b.source,0);
    }
    if(!ext)return 1;
    if(c->closure.state&K_BATCH){
        unsigned authored=s->batch&&s->batch_count>=2?s->batch_count:0;
        if(*out){if(authored!=(*out)->b.u.buffer.element_count||s->batch!=(*out)->b.source)
            return missing(c,"selected instance contradicts batch writer",(*out)->b.source,authored);}
        else if(authored)return missing(c,"missing current selected instance resource",s->batch,authored);
    }else if(!*out&&!issued)return missing(c,"unproved ordinary H3D batch selection",locn->source,locn->at.offset);
    return 1;
}
static int bind_attrib(DvrStreamGl *c,unsigned reg,Resource *r,unsigned type,unsigned count,unsigned stride,size_t offset,unsigned max){
    if(!r||!r->buffer||type>3||count<1||count>4||!stride||stride>INT_MAX||offset>r->bytes||
       (uint64_t)max*stride+(uint64_t)count*attr_size[type]>r->bytes-offset)return fail(c,"vertex span");
    G(BindBuffer)(GL_ARRAY_BUFFER,r->buffer);G(VertexAttribPointer)(reg,count,attr_type[type],GL_FALSE,(GLsizei)stride,(const void *)(uintptr_t)offset);G(EnableVertexAttribArray)(reg);return 1;
}
static void constant_attr(DvrStreamGl *c,unsigned i,const float *v){G(DisableVertexAttribArray)(i);G(VertexAttrib4f)(i,v[0],v[1],v[2],v[3]);}
static DvrStreamSourceView source_view(const Resource *r){
    return (DvrStreamSourceView){r->b,r->generation,r->cpu};
}
static int h3d_geometry(DvrStreamGl *c,const DvrCmdLocation *locn,const DvrStreamState *s,const ROp *op,Resource **index,unsigned *u16,DvrStreamGeometryView *proof){
    Resource *layout=find_resource(c,DVR_CMD_RES_H3D_LAYOUT,s->h3d_layout,0,0);if(!layout)return missing(c,"missing H3D layout",s->h3d_layout,0);
    const DvrCmdH3dLayout *v=layout->cpu;if(v->nattr>12||v->nbuffers>H3D_MAX_VBUF)return fail(c,"H3D layout bounds");
    *u16=(op->flags&1)?(op->unit!=0):(op->u.ext.a>>31);
    uint64_t address=(op->flags&1)?op->u.ext.a:(uint32_t)(v->base+(op->u.ext.a&0x7fffffffu));
    *index=index_resource(c,locn,s->h3d_layout,address,*u16,op->u.ext.b);if(!*index)return missing(c,"missing H3D index",address,*u16);
    if((op->flags&1)&&(*index)->b.source!=address)return fail(c,"H3D absolute index mismatch");
    if(proof){proof->layout=source_view(layout);proof->index=source_view(*index);}
    static const float def[4]={0,0,0,1};for(unsigned i=0;i<12;i++)constant_attr(c,i,def);
    for(unsigned i=0;i<v->nattr;i++){const H3dAttr *a=&v->attr[i];if(a->reg>=12)continue;if(a->fixed){constant_attr(c,a->reg,a->value);continue;}
        unsigned b=v->nbuffers>1&&a->buf<v->nbuffers?a->buf:0;
        uint32_t src=v->nbuffers>1?v->baddr[b]:v->addr;unsigned stride=v->nbuffers>1?v->bstride[b]:v->stride;
        Resource *r=find_resource(c,DVR_CMD_RES_VERTEX,src,s->h3d_layout,b);
        if(!r)return missing(c,"missing H3D vertex version",src,b);
        if(!bind_attrib(c,a->reg,r,a->type,a->comps,stride,a->offset,(*index)->max_index))return 0;
        if(proof){proof->vertex[b]=source_view(r);proof->used_vertices|=1u<<b;}
    }return 1;
}
static Resource *generic_span(DvrStreamGl *c,uint64_t start,size_t bytes){
    Resource *found=NULL;for(unsigned i=0;i<c->nr;i++){Resource *r=&c->res[i];if(!r->selected||r->b.kind!=DVR_CMD_RES_STREAM||start<r->b.source||start-r->b.source>r->bytes||bytes>r->bytes-(size_t)(start-r->b.source))continue;if(found)return NULL;found=r;}return found;
}
/* Reconstruct only the original generic upload grouping (render.c:vtx_plan),
 * never infer a draw's source from a containing address in the dictionary.
 * Both native grouping options are accepted only by exact current-site
 * descriptors. Equal descriptors from earlier draws cannot certify this one. */
static int generic_groups(const DvrStreamState *s,unsigned mn,unsigned nv,int opt,Resource *const uploads[12],unsigned nu,Resource *selected[12]){
    unsigned ord[12],na=0,stride[12],esz[12];uint64_t need=0;
    for(unsigned i=0;i<12;i++)if(s->attr[i].array){
        const DvrStreamAttr *a=&s->attr[i];
        if(a->type>3||!a->count||a->count>4)return 0;
        esz[i]=attr_size[a->type]*a->count;stride[i]=a->stride?a->stride:esz[i];
        if(!stride[i]||(uint64_t)(nv-1)*stride[i]+esz[i]>(4u<<20))return 0;
        unsigned k=na++;
        while(opt&&k&&s->attr[ord[k-1]].key>a->key){ord[k]=ord[k-1];--k;}ord[k]=i;
    }
    unsigned g=0;
    for(unsigned k=0;k<na;){
        unsigned i=ord[k],st=stride[i],m=k+1;uint64_t base=s->attr[i].key,end=(uint64_t)(nv-1)*st+esz[i];
        for(;opt&&m<na;m++){
            unsigned j=ord[m];uint64_t d=s->attr[j].key-base;
            if(stride[j]!=st||d>=st||d>end||d%attr_size[s->attr[j].type])break;
            uint64_t ej=d+(uint64_t)(nv-1)*st+esz[j];if(ej>(4u<<20))break;if(ej>end)end=ej;
        }
        if(g>=nu||!uploads[g]||base>UINT64_MAX-(uint64_t)mn*st)return 0;
        Resource *r=uploads[g++];const DvrCmdResourceBinding *b=&r->b;
        if(b->source!=base+(uint64_t)mn*st||r->bytes!=end||b->u.buffer.stride!=st||b->u.buffer.element_count!=nv||b->u.buffer.layout||b->u.buffer.index_u16||b->u.buffer.dst_offset)return 0;
        for(;k<m;k++)selected[ord[k]]=r;
        need+=(end+15)&~UINT64_C(15);
    }
    return g==nu&&need<=(8u<<20);
}
static int generic_geometry(DvrStreamGl *c,const DvrCmdLocation *locn,const DvrStreamState *s,const ROp *op,Resource **index,unsigned *u16,unsigned *minimum,Resource **attr0){
    unsigned mn=op->u.draw.first,mx=0,count=op->u.draw.count;*index=NULL;*u16=op->u.draw.index_u16!=0;
    if(op->u.draw.indexed){uint64_t address=op->u.draw.indices;
        if(op->flags&0x80){uintptr_t low=op->u.draw.indices&0x0fffffffu,ia=low;
            for(unsigned i=0;i<12;i++)if(s->attr[i].array&&s->attr[i].key){uintptr_t p=s->attr[i].key,top=p&~(uintptr_t)0x0fffffffu,best=top|low;
                for(int k=-1;k<=1;k+=2){uintptr_t x=(uintptr_t)((intptr_t)top+k*(intptr_t)0x10000000)|low;uintptr_t dx=x>p?x-p:p-x,db=best>p?best-p:p-best;if(dx<db)best=x;}ia=best;break;}
            if(ia==low)return fail(c,"unresolved generic index");
            address=ia;}
        *index=index_resource(c,locn,0,address,*u16,count);if(!*index||(*index)->b.source!=address)return missing(c,"missing generic index",address,*u16);
        mn=(*index)->min_index;mx=(*index)->max_index;
    }else{if(!count||count-1>UINT_MAX-mn)return fail(c,"generic draw count");mx=mn+count-1;}
    if(mn>mx||mn>INT_MAX)return fail(c,"generic vertex index range");
    *minimum=mn;
    Resource *selected[12]={0};*attr0=NULL;
    if(c->normal_observed){
        Resource *uploads[12]={0},*alternate[12]={0};unsigned nu=0;
        for(unsigned i=0;i<c->nr;i++){
            Resource *r=&c->res[i];if(!r->selected||r->b.kind!=DVR_CMD_RES_STREAM||!same_selected_site(&r->selected_at,locn))continue;
            unsigned g=r->b.u.buffer.buffer;if(g>=12||uploads[g])return missing(c,"ambiguous generic upload group",r->b.source,g);
            uploads[g]=r;++nu;
        }
        int sorted=generic_groups(s,mn,mx-mn+1,1,uploads,nu,selected),plain=generic_groups(s,mn,mx-mn+1,0,uploads,nu,alternate);
        if(!sorted&&!plain)return missing(c,"missing generic vertex span",locn->source,locn->at.offset);
        if(sorted&&plain&&memcmp(selected,alternate,sizeof selected))return missing(c,"ambiguous generic upload plan",locn->source,locn->at.offset);
        if(!sorted)memcpy(selected,alternate,sizeof selected);
    }
    for(unsigned i=0;i<12;i++){const DvrStreamAttr *a=&s->attr[i];if(!a->array){constant_attr(c,i,a->k);continue;}
        unsigned es=a->count*attr_size[a->type&3],st=a->stride?a->stride:es;uint64_t start=(uint64_t)a->key+(uint64_t)mn*st,n=(uint64_t)(mx-mn)*st+es;
        if(start<(uint64_t)a->key||n>SIZE_MAX)return fail(c,"generic vertex span overflow");
        Resource *r=c->normal_observed?selected[i]:generic_span(c,start,(size_t)n);if(!r||start<r->b.source||start-r->b.source>r->bytes||!bind_attrib(c,i,r,a->type,a->count,st,(size_t)(start-r->b.source),mx-mn))return missing(c,"missing generic vertex span",start,i);
        if(!i)*attr0=r;
    }return 1;
}
/* Read the same immutable generic attribute bytes as the bound VAO. The
 * logical vertex index is the original index, not the rebased GL index. */
static int generic_component(const Resource *r,const DvrStreamAttr *a,unsigned vertex,unsigned component,float *out){
    if(component>=4)return 0;
    if(!a->array){*out=a->k[component];return 1;}
    if(a->type>3||!a->count||a->count>4)return 0;
    if(component>=a->count){*out=component==3?1.f:0.f;return 1;}
    unsigned sz=attr_size[a->type],stride=a->stride?a->stride:a->count*sz;
    uint64_t off=(uint64_t)vertex*stride+component*sz;
    if(off>UINT64_MAX-a->key)return 0;
    uint64_t start=a->key+off;
    if(!r||!r->cpu||start<r->b.source||start-r->b.source>r->bytes||sz>r->bytes-(size_t)(start-r->b.source))return 0;
    const unsigned char *p=(const unsigned char*)r->cpu+(size_t)(start-r->b.source);
    if(a->type==RATTR_BYTE){int8_t x;memcpy(&x,p,1);*out=x;}
    else if(a->type==RATTR_UBYTE)*out=*p;
    else if(a->type==RATTR_SHORT){int16_t x;memcpy(&x,p,2);*out=x;}
    else memcpy(out,p,4);
    return 1;
}
static int font_rows(DvrStreamGl *c,const DvrStreamState *s,int first,unsigned n){
    /* The authored shader M(r) clamps its row index. Reject arithmetic
     * outside the finite authored index domain before converting to int. */
    for(unsigned i=0;i<n;i++){
        int row=first+(int)i;
        if(row<0)row=0;
        if(row>95)row=95;
        if(!known_rows(c,s,(unsigned)row,1))return 0;
    }
    return 1;
}
static int font_index(float x,int *i){
    if(!isfinite(x)||x<0.f||x>95.f)return 0;
    *i=(int)x;return 1;
}
static float fractf_(float x){return x-floorf(x);}
static int font_record(DvrStreamGl *c,const DvrStreamState *s,unsigned slot){
    unsigned row=9+slot;if(row>31)return missing(c,"unproved font record index",0,slot);
    if(!known_rows(c,s,row,1))return 0;
    const float *r=s->vsf+row*4; /* M(row) = register.wzyx */
    float x=r[3],y=r[2],z=r[1],w=r[0];int ia,ib,ix,ic;
    unsigned coordinates=dvr_cmd_font_texcoord_mask(s->tex_enable,s->tex2_tc1);
    if(!font_index(x,&ia)||!font_index(y,&ib)||!font_index(z,&ix)||!isfinite(w))
        return missing(c,"unproved font pool index",0,row);
    if(!font_rows(c,s,32+ib,1)||!font_rows(c,s,32+ia,3))return 0;
    if(s->bools&1u){
        if(!font_rows(c,s,35+ia,2))return 0;
        if(s->bools&4u)ic=ia+5;
        else if(!font_index(w,&ic))return missing(c,"unproved font color index",0,row);
        return (!coordinates||font_rows(c,s,32+ix,1))&&font_rows(c,s,32+ic,2);
    }
    if(w>1.f){
        if(!font_index(w,&ic))return missing(c,"unproved font color index",0,row);
        if(fractf_(y)>=.5f&&!font_rows(c,s,31+ia,1))return 0;
        if(!font_rows(c,s,32+ic,4))return 0;
    }
    /* Exact three TexCoord calls: each consumes one or two pool rows,
     * advancing its own t, while flags advance through the fraction of z. */
    float t=z,f=z;int fit=fractf_(x)>=.5f;
    for(unsigned u=0;u<3;u++){
        float fy=2.f*fractf_(f),fx=2.f*fractf_(2.f*f);
        unsigned n=fy<1.f?1u:2u;
        if(coordinates&(1u<<u)){
            if(!font_index(t,&ix))return missing(c,"unproved font texture index",0,row);
            if(fit&&(!known_rows(c,s,6,1)||((fy<1.f||fx<1.f)&&!known_rows(c,s,6+u,1))))return 0;
            if(!font_rows(c,s,32+ix,n))return 0;
        }
        t+=(float)n;f=fx;
    }
    return 1;
}
static int dynamic_rows(DvrStreamGl *c,const DvrStreamState *s,const ROp *op,const DvrStreamGeometryView *geo,const Resource *index,const Resource *attr0,unsigned u16,unsigned mn,unsigned count){
    int font=s->program==RPROG_FONT_RECT,ext=op->type==ROP_EXT;
    if(!font&&(s->program!=RPROG_EFT||!(s->bools&16u)))return 1;
    if(count>(1u<<20))return missing(c,"dynamic shader index budget",0,count);
    unsigned seen[3]={0};
    for(unsigned i=0;i<count;i++){
        unsigned vertex=mn+i;
        if(index){const unsigned char *p=index->cpu;if(!p)return missing(c,"missing dynamic shader index bytes",index->b.source,i);
            vertex=u16?(unsigned)p[2*i]|(unsigned)p[2*i+1]<<8:p[i];}
        float x;
        if(ext){float a[4];if(!dvr_stream_geometry_attribute(geo,0,vertex,a))return missing(c,"unproved dynamic H3D attribute",s->h3d_layout,vertex);x=a[font?0:2];}
        else if(!generic_component(attr0,&s->attr[0],vertex,font?0:2,&x))return missing(c,"unproved dynamic generic attribute",s->attr[0].key,vertex);
        if(!font)x+=.5f;
        if(!isfinite(x)||x<0.f||x>(font?22.f:86.f))return missing(c,"dynamic shader register index out of range",0,vertex);
        unsigned slot=(unsigned)x,bit=1u<<(slot%32);
        if(seen[slot/32]&bit)continue;
        seen[slot/32]|=bit;
        if(font){if(!font_record(c,s,slot))return 0;}
        else if(!known_rows(c,s,1+slot,10))return 0;
    }
    return 1;
}
static int same_draw_location(const DvrCmdLocation *a,const DvrCmdLocation *b){
    return a->occurrence==b->occurrence&&a->source==b->source&&a->at.kind==b->at.kind&&
        a->at.segment==b->at.segment&&a->at.offset==b->at.offset&&
        a->world==b->world&&a->camera==b->camera&&a->pass==b->pass;
}
static const float *sample_rows(DvrStreamGl *c,const DvrCmdLocation *where,const DvrStreamState *s,float *private_vsf){
    if(!c->matches)return s->vsf;
    const DvrStreamGlMatches *m=c->matches;unsigned found=UINT_MAX;
    for(unsigned i=0;i<m->nc;i++)if(same_draw_location(where,&m->current_locations[i])){
        if(found!=UINT_MAX){fail(c,"ambiguous sample draw location");return NULL;}
        found=i;
    }
    if(found==UINT_MAX||c->match_map[found]==DVR_RIGID_NO_MATCH)return s->vsf;
    const DvrStreamTransformEndpoint *cur=&m->current[found],*prev=&m->previous[c->match_map[found]];
    if(!cur->eligible||!prev->eligible||!cur->geometry||cur->geometry!=prev->geometry)return s->vsf;
    if(s->program!=cur->program||s->variant!=cur->variant||s->bools!=cur->bools||s->batch_count>=2||!cur->vsf){
        fail(c,"sample current shader mismatch");return NULL;
    }
    for(unsigned row=0;row<RENDER_VS_FLOATS;row++)if(cur->known_rows[row/32]&(1u<<(row%32))){
        if(!(s->known_rows[row/32]&(1u<<(row%32)))||memcmp(s->vsf+row*4,cur->vsf+row*4,4*sizeof(float))){
            fail(c,"sample current register mismatch");return NULL;
        }
    }
    DvrStreamTransformPair pair;
    if(!dvr_stream_prepare_transforms(prev,cur,1,m->max_turn_rad,m->max_translation,&pair))return s->vsf;
    memcpy(private_vsf,s->vsf,sizeof s->vsf);
    if(!dvr_stream_apply_transforms(&pair,c->sample_alpha,private_vsf)){fail(c,"sample evaluation");return NULL;}
    ++c->sample_applied;return private_vsf;
}
/* Prove explicit writes before evaluating any draw. Dynamic-index shaders
 * need a separately proven read set; absence of that proof is reported as
 * such, not misrepresented as a read of every possible register. */
static int draw_closure(DvrStreamGl *c,const DvrStreamState *s,const ROp *op,int batch_selected){
    Closure *k=&c->closure;int ext=op->type==ROP_EXT;
    if(ext&&!(op->flags&2u)&&s->program==RPROG_H3D_DEFAULT){
        if(!known(c,k->state,K_MATERIAL,"unknown H3D material program"))return 0;
    }else if(!known(c,k->state,K_PROGRAM,"unknown vertex program"))return 0;
    if(!known(c,k->state,K_VIEWPORT|K_SCISSOR,"unknown viewport/scissor"))return 0;
    if(!known(c,k->frag,F_ALL,"unknown fragment state"))return 0;
    if(s->frag.color_mask&&!known(c,k->state,K_COLOR,"unknown color attachment selection"))return 0;
    if((s->frag.depth_test||s->frag.depth_write||s->frag.stencil_test)&&
        !known(c,k->state,K_DEPTH,"unknown depth attachment selection"))return 0;
    if(!known(c,k->state,K_TEXCFG,"unknown texture configuration")||
       !known(c,k->tev,63,"unknown TEV stage")||
       !known(c,k->tev_const,63,"unknown TEV constant")||
       !known(c,k->tev_buf,3,"unknown TEV buffer"))return 0;
    for(unsigned i=0;i<3;i++)if(s->tex_enable&(1u<<i))
        if(k->tex[i]!=7)return missing(c,"unknown enabled texture state",s->unit[i].addr,i);
    if(s->program!=RPROG_FONT_RECT&&s->program!=RPROG_CLIP){
        if(!known(c,k->fog,RFOG_MODE,"unknown fog mode"))return 0;
        if(s->fog.mode==5&&!known(c,k->fog,RFOG_FLIP|RFOG_R|RFOG_G|RFOG_B|RFOG_LUT,"unknown fog fields"))return 0;
    }
    if(ext){
        if(!known(c,k->state,K_LAYOUT|(batch_selected?0:K_BATCH),"unknown H3D layout/batch state"))return 0;
    }else{
        unsigned attrs=s->program==RPROG_FONT_RECT?1u:s->program==RPROG_PRIMITIVE?3u:7u;
        if(op->u.draw.indexed&&(op->flags&0x80))attrs=4095;
        if(!known(c,k->attrs,attrs,"unknown generic vertex attribute"))return 0;
    }
    if(s->program==RPROG_CLIP)return 1;
    if(s->program==RPROG_GR_DEFAULT)return known_rows(c,s,0,8);
    if(s->program==RPROG_PRIMITIVE)return known_rows(c,s,0,12);
    if(!known(c,k->state,K_BOOL,"unknown vertex boolean uniforms"))return 0;
    if(s->program==RPROG_EFT)
        return known_rows(c,s,82,11)&&((s->bools&16u)||known_rows(c,s,1,10));
    if(s->program==RPROG_FONT_RECT)return known_rows(c,s,0,5);
    if(s->program!=RPROG_H3D_DEFAULT)return missing(c,"unproved shader register read set",0,s->program);
    if(!ext)return missing(c,"unproved generic H3D register read set",0,0);
    if(!known_rows(c,s,6,2)||!known_rows(c,s,86,7)||!known_rows(c,s,21,1))return 0;
    if(s->vsf[7*4+1]!=0.f&&!known_rows(c,s,3,3))return 0;
    if(s->vsf[7*4+3]!=0.f&&!known_rows(c,s,20,1))return 0;
    unsigned skin=(unsigned)s->variant&7,light=((unsigned)s->variant>>3)&3,prog=(unsigned)s->variant>>5;
    int smooth=skin==H3D_SKIN_SS||skin==H3D_SKIN_S2||((skin==H3D_SKIN_ANY||skin==H3D_SKIN_U2)&&(s->bools&2u));
    if(smooth&&!known_rows(c,s,8,1))return 0;
    if(light==H3D_LIGHT_HS||(light==H3D_LIGHT_ANY&&(s->bools&(1u<<5))))
        if(!known_rows(c,s,22,3))return 0;
    if(light==H3D_LIGHT_ANY&&(s->bools&(1u<<12))){
        /* i0 has no original ROp writer: authored shader's linked default
         * is fixed zero in both renderers. Its first vertex light reads 79..84. */
        if(!known_rows(c,s,20,1)||!known_rows(c,s,79,6))return 0;
    }
    if(prog<=2){
        if(!known_rows(c,s,10,1))return 0;
        for(unsigned u=0;u+prog<3;u++){
            unsigned row=11+3*u;int direct=(s->bools&(1u<<(9+u)))!=0;
            if(direct){if(!known_rows(c,s,8,1)||!known_rows(c,s,row,2))return 0;continue;}
            if(u&&!(s->bools&(1u<<(12+u))))continue;
            float map=s->vsf[40+u];
            if(!known_rows(c,s,row,(u<2&&map!=4.f)?3:2))return 0;
            if(u<2&&map!=3.f&&map!=4.f&&!known_rows(c,s,19,1))return 0;
        }
    }
    return 1;
}
/* A sentinel is placed ONLY in the independent renderer's unknown depth
 * attachment. ALWAYS/ZERO makes every actual surviving fragment replace
 * both depth and stencil regardless of the initial values. Query the
 * entire physical attachment for any nonzero stencil after the real draw.
 * No native context work, readback of native pixels or guessed coverage. */
static int depth_overwrite_begin(DvrStreamGl *c,Target *b){
    G(BindFramebuffer)(GL_FRAMEBUFFER,b->fbo);clear_masks(c);
    G(ClearBufferfi)(DEPTH_STENCIL,0,0.f,255);
    return !errors(c)||fail(c,"depth overwrite sentinel clear");
}
static int depth_overwrite_end(DvrStreamGl *c,Target *b){
    if(!c->depth_proof_program)c->depth_proof_program=link_program(c,
        "#version 330 core\nvoid main(){vec2 p=vec2(gl_VertexID==1?3.:-1.,gl_VertexID==2?3.:-1.);gl_Position=vec4(p,0.,1.);}",
        "#version 330 core\nvoid main(){}");
    if(!c->depth_proof_query)G(GenQueries)(1,&c->depth_proof_query);
    if(!c->depth_proof_program||!c->depth_proof_query)return fail(c,"depth overwrite proof allocation");
    G(BindFramebuffer)(GL_FRAMEBUFFER,b->fbo);
    G(Disable)(GL_SCISSOR_TEST);G(Disable)(GL_DEPTH_TEST);G(Disable)(GL_CULL_FACE);
    G(Disable)(GL_BLEND);G(Disable)(COLOR_LOGIC_OP);G(Disable)(POLYGON_OFFSET_FILL);
    G(Enable)(STENCIL_TEST);G(StencilFunc)(0x0205,0,255);G(StencilMask)(0);
    G(StencilOp)(0x1e00,0x1e00,0x1e00);G(DepthMask)(0);G(ColorMask)(0,0,0,0);
    G(Viewport)(0,0,b->w*c->opt.scale,b->ph*c->opt.scale);
    G(UseProgram)(c->depth_proof_program);G(BindVertexArray)(c->vao);
    if(errors(c))return fail(c,"depth overwrite proof state");
    G(BeginQuery)(0x8914,c->depth_proof_query); /* GL_SAMPLES_PASSED */
    G(DrawArrays)(GL_TRIANGLES,0,3);G(EndQuery)(0x8914);
    GLuint holes=UINT_MAX;
    G(GetQueryObjectuiv)(c->depth_proof_query,0x8866,&holes); /* GL_QUERY_RESULT */
    if(errors(c))return fail(c,"depth overwrite proof query");
    if(c->depth_proof_reports++<4)fprintf(stderr,"DVR_DEPTH_OVERWRITE: generation=%llu size=%ux%u uncovered=%u\n",
        (unsigned long long)b->native_generation,b->w*c->opt.scale,b->ph*c->opt.scale,holes);
    if(holes)return missing(c,"incomplete depth overwrite coverage",b->key,holes);
    b->known=1;return 1;
}
/* The original commands still advance register and resource state when a
 * sample is unavailable. A skipped raster must never establish pixel
 * authority. Validate and consume the actual selected surface receipts. */
static int resident_skip_draw(DvrStreamGl *c,const DvrCmdLocation *where,const DvrStreamState *s,
        Target *a,Target *b,unsigned off){
    for(unsigned i=0;i<3;i++)if(c->obs.rtt[i]){
        const RTexUnit *u=s->unit+i;Target *t=observed_generation(c,c->obs.rtt[i]);
        if(!t||!same_cursor(where,&c->obs.rtt_at[i])||!(c->obs.rtt_executed&(1u<<i))||
           !(s->tex_enable&(1u<<i))||u->type==1||u->type==4||u->type==5||!u->w||!u->h||u->addr!=t->key||
           t==a||t==b)return missing(c,"invalid skipped RTT selection",u->addr,i);
        c->obs.rtt[i]=0;c->obs.rtt_executed&=~(1u<<i);
    }
    if(a&&s->frag.color_mask)forget_contents(a);
    if(b&&((s->frag.depth_write&&!(off&1u))||(s->frag.stencil_test&&s->frag.stencil_write&&!(off&16u))))forget_contents(b);
    ++c->resident_audit.skipped_draws;return 1;
}
static int draw(void *ctx,const DvrCmdLocation *locn,const DvrStreamState *s,const ROp *op){
    DvrStreamGl *c=ctx;int ext=op->type==ROP_EXT;unsigned count=ext?op->u.ext.b:op->u.draw.count;
    if(!count)return c->obs.issued_pending||c->obs.instance_at_draw?missing(c,"observed selection on empty draw",locn->source,0):1;
    if(count>INT_MAX)return fail(c,"draw count");
    memset(c->read_rows,0,sizeof c->read_rows);
    c->resident_rtt_fractional=0;
    Resource *instance=NULL;DvrStreamState selected;int issued=0;
    if(c->obs.mode){
        if(c->obs.issued_pending){
            const DvrCmdObservation *o=&c->obs.issued;
            if(!same_selected_site(&c->obs.issued_at,locn)||c->obs.issued_at.source!=locn->source||
               !dvr_cmd_draw_matches(dvr_cmd_draw_shape(op),o->u.draw))
                return missing(c,"issued draw scope mismatch",locn->source,locn->at.offset);
            Observed *obs=&c->obs;
            const DvrCmdDrawIssued *d=&o->u.draw;
            if(d->camera_writer){
                if(d->camera_writer!=obs->camera_generation||!d->camera_event||d->camera_event!=obs->camera_event||obs->camera_draws==UINT_MAX)
                    return missing(c,"issued draw camera writer mismatch",locn->source,locn->at.offset);
                ++obs->camera_draws;
            }else if(d->camera_event)return missing(c,"orphan camera event",locn->source,locn->at.offset);
            else if(obs->camera_generation){
                /* The native pass may have ended without a complete receipt.
                 * Zero membership remains a valid exact draw, but prevents
                 * closing the old writer group over this unknown draw. */
                obs->camera_generation=0;obs->camera_draws=obs->camera_event=0;
            }
            const DvrStreamCommandLocation *path=&c->diagnostic->cursor.command;
            AuthorAncestor nearest=obs->direct_author;
            /* Only the immediate immutable decoded CALL body inherits its
             * original submesh evidence. Raw command lists and nested
             * unannotated invocations remain independent unknown draws. */
            if(!nearest.branch&&path->depth&&locn->at.kind==DVR_CMD_CURSOR_DECODED){
                unsigned n=path->depth;
                const AuthorAncestor *a=&obs->author_path[n-1];
                const DvrStreamCommandSite *p=&path->path[n-1],*ch=&path->path[n];
                if(a->branch&&a->child&&p->version&&ch->version&&
                   p->version<=obs->frame->event_count&&ch->version<=obs->frame->event_count){
                    const DvrCmdLocation *parent=&obs->frame->events[p->version-1].location;
                    const DvrCmdLocation *child=&obs->frame->events[ch->version-1].location;
                    if(child->kind==DVR_CMD_BLOB&&a->occurrence==parent->occurrence&&a->child==child->occurrence&&
                       a->at.kind==parent->at.kind&&a->at.segment==parent->at.segment&&a->at.offset==p->offset)nearest=*a;
                }
            }
            if(d->author_occurrence!=nearest.occurrence||d->branch!=nearest.branch||d->author_event!=nearest.event||
               d->author_at.kind!=nearest.at.kind||d->author_at.segment!=nearest.at.segment||
               d->author_at.offset!=nearest.at.offset)
                return missing(c,"issued draw authored ancestry mismatch",locn->source,locn->at.offset);
            if(nearest.branch)++c->diagnostic->authored_memberships_checked;
            issued=1;
        }else if(c->normal_observed)return missing(c,"missing issued draw receipt",locn->source,locn->at.offset);
        if(!selected_instance(c,locn,ext,s,issued,&instance))return 0;
        c->obs.issued_pending=0;
        if(ext){
            /* Draw-local proof, never a persistent inferred batch writer.
             * The selected branch also governs semantic eligibility. */
            selected=*s;selected.batch=instance?(uintptr_t)instance->b.source:0;
            selected.batch_count=instance?instance->b.u.buffer.element_count:0;s=&selected;
        }
    }
    if(c->diagnostic&&!draw_closure(c,s,op,issued||instance!=NULL))return 0;
    unsigned off=ext&&s->program==RPROG_EFT?c->opt.eft_frag_mask|16u:0;
    if(s->program==RPROG_EFT)off|=c->opt.eft_frag_mask&2u;
    Target *a=NULL,*b=NULL;int depth_overwrite=0;
    if(c->obs.mode){
        if(c->obs.registry!=2||!c->obs.target_ready)return missing(c,"unproved observed draw framebuffer",s->color.key,0);
        a=observed_generation(c,c->obs.color);b=c->obs.depth_attached?observed_generation(c,c->obs.depth):NULL;
        if((c->obs.color&&!a)||(c->obs.depth_attached&&!b)||(!a&&!b))return missing(c,"unknown observed attachment allocation",s->color.key,0);
        if(c->resident_active){
            if(a&&s->frag.color_mask&&!a->known)resident_block(c,"retained color read",a);
            if(b&&!b->known&&(((s->frag.depth_test||s->frag.depth_write)&&!(off&1u))||(s->frag.stencil_test&&!(off&16u)))&&
               (!issued||b->fmt!=RDEPTH_D24S8||s->program==RPROG_EFT||off||!dvr_cmd_depth_overwrite(&s->frag)))
                resident_block(c,"retained depth/stencil read",b);
            for(unsigned i=0;i<3;i++)if(c->obs.rtt[i]){
                Target *t=observed_generation(c,c->obs.rtt[i]);
                if(t&&!t->known)resident_block(c,"retained texture read",t);
            }
            if(c->resident_advance)return resident_skip_draw(c,locn,s,a,b,off);
        }
        if((a&&!observed_materialize(c,a))||(b&&!observed_materialize(c,b)))return missing(c,"unknown observed attachment allocation",s->color.key,0);
        if(a&&s->frag.color_mask&&!a->known)return missing(c,"unknown color attachment contents",a->key,0);
        if(b&&(((s->frag.depth_test||s->frag.depth_write)&&!(off&1u))||(s->frag.stencil_test&&!(off&16u)))&&!b->known){
            if(!issued||b->fmt!=RDEPTH_D24S8||s->program==RPROG_EFT||off||!dvr_cmd_depth_overwrite(&s->frag))
                return missing(c,"unknown depth/stencil attachment contents",b->key,0);
            depth_overwrite=1;
            if(!depth_overwrite_begin(c,b))return 0;
        }
    }else{
        a=selected_target(c,&s->color,0);b=selected_target(c,&s->depth,1);
        if((s->color.key&&!a)||(s->depth.key&&!b)||(!a&&!b))return fail(c,"draw target");
        if(s->frag.color_mask&&(!a||!a->known))return missing(c,"unknown color attachment contents",s->color.key,0);
        if((s->frag.depth_test||s->frag.depth_write||s->frag.stencil_test)&&(!b||!b->known))return missing(c,"unknown depth/stencil attachment contents",s->depth.key,0);
    }
    GLuint f=bind_targets(c,a,b);if(!f)return fail(c,"combined framebuffer");G(BindFramebuffer)(GL_FRAMEBUFFER,f);
    Program *p=program(c,s->program,s->variant);if(!p)return fail(c,"shader program");G(UseProgram)(p->name);
    float fy=fragment(c,s,a?a:b,off);uint16_t bools=s->bools;
    if(!ext&&op->u.draw.indexed&&s->program==RPROG_EFT&&!(bools&16))bools|=32;
    unsigned batch=ext&&s->batch_count>=2?s->batch_count:0;
    if(batch&&s->program!=RPROG_H3D_DEFAULT)return fail(c,"non-H3D batch");
    /* Native desktop path uses its ordinary authored shadow geometry. The
     * VR-only receiver correction is not enabled by this executor. */
    float private_vsf[RENDER_VS_FLOATS*4];
    const float *vsf=sample_rows(c,locn,s,private_vsf);
    if(!vsf||(!c->resident_active&&!uniforms(c,p,s,vsf,fy,off,batch,0,bools)))return 0;
    DvrStreamUVProof uv[3]={0};DvrStreamGeometryView geo={0};DrawBinding bound[3]={0};
    for(unsigned i=0;i<3;i++)if(!stream_bind_unit(c,i,s,locn,(c->collector||c->sample_set)?uv+i:NULL,bound+i))return 0;
    /* Native writes sampler parameters on the shared texture object in
     * ascending texture-unit order. If two units select the same object,
     * the last binding determines sampling for BOTH; do not preserve two
     * independent sampler states that the native draw cannot have. */
    for(unsigned i=0;i<3;i++)if(bound[i].texture){
        unsigned last=i;for(unsigned k=i+1;k<3;k++)if(bound[k].texture==bound[i].texture)last=k;
        if(last!=i){G(BindSampler)(bound[i].unit,c->samplers[bound[last].unit]);memset(uv+i,0,sizeof uv[i]);memset(uv+last,0,sizeof uv[last]);}
    }
    G(BindVertexArray)(c->vao);Resource *index=NULL,*attr0=NULL;unsigned u16=0,mn=0;
    if(ext){if(!h3d_geometry(c,locn,s,op,&index,&u16,(c->collector||c->diagnostic)?&geo:NULL))return 0;}
    else if(!generic_geometry(c,locn,s,op,&index,&u16,&mn,&attr0))return 0;
    if(issued&&(c->obs.issued.u.draw.indexed!=(index!=NULL)||c->obs.issued.u.draw.index_u16!=(index?!!u16:0)))
        return missing(c,"issued draw geometry mismatch",locn->source,locn->at.offset);
    if(c->diagnostic&&!dynamic_rows(c,s,op,&geo,index,attr0,u16,mn,count))return 0;
    unsigned nonpalette[3];memcpy(nonpalette,c->read_rows,sizeof nonpalette);
    unsigned mask=0;
    if(c->diagnostic&&ext&&s->program==RPROG_H3D_DEFAULT){
        if(!dvr_stream_selected_palette(s,&geo,issued?&c->obs.issued.u.draw:NULL,&mask))return missing(c,"unproved H3D palette register read set",s->h3d_layout,0);
        for(unsigned i=0;i<DVR_STREAM_BONES;i++)if(mask&(1u<<i))if(!known_rows(c,s,25+3*i,3))return 0;
    }
    if(c->collector){
        dvr_stream_semantic_writer_draw(c->collector,c->obs.frame,locn,s,op,ext?&geo:NULL,
            issued?&c->obs.issued:NULL,nonpalette,mask);
        dvr_stream_semantic_draw(c->collector,locn,s,op,ext?&geo:NULL,uv,issued?&c->obs.issued.u.draw:NULL);
        if(c->light_env.enable||s->fog.mode==5)dvr_stream_semantic_camera_inhibit_last(c->collector);
    }
    if(c->sample_set&&!dvr_stream_semantic_replay_draw(c->sample_set,&c->sample_replay,locn,s,op,ext?&geo:NULL,uv,issued?&c->obs.issued.u.draw:NULL))
        return missing(c,"scratch semantic draw mismatch",locn->source,locn->at.offset);
    if(c->writer_plan){
        int changed=dvr_stream_writer_plan_draw(c->writer_plan,c->obs.frame,locn,s,op,ext?&geo:NULL,
            issued?&c->obs.issued:NULL,nonpalette,mask,private_vsf);
        if(changed<0)return missing(c,"scratch writer dependency mismatch",locn->source,locn->at.offset);
        if(changed){G(Uniform4fv)(p->regs,RENDER_VS_FLOATS,private_vsf);++c->sample_applied;}
    }
    int resident_changed=0;
    if(c->resident_active){
        resident_changed=dvr_stream_writer_history_uniforms(c->writer_history,s,c->read_rows,private_vsf);
        if(resident_changed)vsf=private_vsf;
        if(!uniforms(c,p,s,vsf,fy,off,batch,0,bools))return 0;
    }
    GLenum mode=prim_type[(ext?op->u.ext.c:op->u.draw.prim)%3];
    G(DisableVertexAttribArray)(12);G(VertexAttribDivisor)(12,0);
    if(index){G(BindBuffer)(GL_ELEMENT_ARRAY_BUFFER,index->buffer);GLenum type=u16?GL_UNSIGNED_SHORT:GL_UNSIGNED_BYTE;
        if(batch){Resource *r=c->obs.mode?instance:find_resource(c,DVR_CMD_RES_INSTANCE,s->batch,0,0);if(!r||r->b.u.buffer.element_count!=batch||batch>INT_MAX||!bind_attrib(c,12,r,RATTR_FLOAT,3,12,0,batch-1))return missing(c,"missing instance offsets",s->batch,batch);
            G(VertexAttribDivisor)(12,1);G(DrawElementsInstanced)(mode,count,type,NULL,batch);G(VertexAttribDivisor)(12,0);G(DisableVertexAttribArray)(12);}
        else G(DrawElementsBaseVertex)(mode,count,type,NULL,ext?0:-(GLint)mn);
    }else G(DrawArrays)(mode,0,count);
    if(errors(c))return fail(c,"draw GL error");
    if(depth_overwrite){
        if(!depth_overwrite_end(c,b))return 0;
        G(BindFramebuffer)(GL_FRAMEBUFFER,f);G(UseProgram)(p->name);fragment(c,s,a?a:b,off);
        if(errors(c))return fail(c,"depth overwrite state restore");
    }
    if(c->resident_active){
        ++c->resident_audit.raster_draws;
        if(resident_changed||c->resident_rtt_fractional||(a&&a->fractional)||(b&&b->fractional)){
            Target *dst[2]={s->frag.color_mask?a:NULL,
                ((s->frag.depth_write&&!(off&1u))||(s->frag.stencil_test&&s->frag.stencil_write&&!(off&16u)))?b:NULL};
            for(unsigned i=0;i<2;i++)if(dst[i]){
                KnownRect r=rect_full(c,dst[i]);
                if(s->scissor){int z=(int)c->opt.scale,x=s->sc[0]*z,y=(int)(s->sc[1]*fy*z);
                    r=(KnownRect){x,y,x+s->sc[2]*z,y+(int)(s->sc[3]*fy*z+.5f)};}
                fractional_write(c,dst[i],r);
            }
        }
    }
    if(c->diagnostic){
        ++c->diagnostic->draws_checked;
        if(issued){++c->diagnostic->issued_draws_checked;if(batch)++c->diagnostic->issued_batches_checked;}
        if(c->obs.mode&&c->obs.authored_child==locn->occurrence&&ext&&op->u.ext.kind==H3D_DRAW){
            const DvrCmdAuthoredCall *a=&c->obs.authored;
            ++c->diagnostic->authored_draws_checked;
            if(!a->pass||!a->camera)++c->diagnostic->authored_unscoped;
            /* Verify the actual indexed shader read set against the authored
             * slots. This is local evidence only, not palette equivalence
             * across endpoints or proof of a world-space render pass. */
            unsigned skin=(unsigned)s->variant&7u;
            int smooth=skin==H3D_SKIN_SS||skin==H3D_SKIN_S2||((skin==H3D_SKIN_ANY||skin==H3D_SKIN_U2)&&(s->bools&2));
            if(mask&&!c->obs.authored_palette_modified&&(a->flags&DVR_CMD_AUTHOR_SKINNED)&&!(a->flags&(DVR_CMD_AUTHOR_CORRECTED|DVR_CMD_AUTHOR_PALETTE_CLAMPED))&&
               smooth==!!(a->skin_mode&1u)&&
               a->skeleton&&a->first_register==25&&a->palette_count&&!(mask&~((1u<<a->palette_count)-1)))
                ++c->diagnostic->authored_palette_checked;
        }
    }
    return 1;
}

static const DvrStreamStateOps state_ops={alias,lighting_op,draw};
static void camera_invalidate(Observed *s){
    s->camera_generation=0;s->camera_wait_view=0;s->camera_draws=s->camera_event=0;
}
static int camera_op(DvrStreamGl *c,const DvrCmdLocation *loc,const ROp *op){
    Observed *s=&c->obs;
    int next_view=op->type==ROP_VS_FLOAT&&op->u.vsf.reg==90&&op->unit==3&&
        loc->at.kind==DVR_CMD_CURSOR_RAW&&loc->occurrence==s->camera_projection_at.occurrence&&
        loc->at.segment==s->camera_projection_at.at.segment&&
        loc->at.offset==(uint64_t)s->camera_projection_at.at.offset+8;
    if(!next_view)s->camera_wait_view=0;
    if(op->type==ROP_VS_FLOAT&&op->u.vsf.reg<93&&op->u.vsf.reg+op->unit>86){
        s->camera_generation=0;s->camera_draws=s->camera_event=0;
    }else if(op->type==ROP_TARGET)camera_invalidate(s);
    if(!s->camera_pending){
        /* An ordinary view writer cannot consume an unmatched projection. */
        if(next_view)s->camera_wait_view=0;
        return 1;
    }
    const DvrCmdCameraWriter *w=&s->camera_marker;
    if(op->type!=ROP_VS_FLOAT||op->u.vsf.reg!=w->reg||op->unit!=w->count||
       !same_selected_site(loc,&s->camera_marker_at)||
       loc->source>UINT64_MAX-loc->at.offset||s->camera_marker_at.source!=loc->source+loc->at.offset)
        return missing(c,"camera writer marker mismatch",s->camera_marker_at.source,loc->at.offset);
    if(w->part==DVR_CMD_CAMERA_PROJECTION){
        if(w->generation<=s->camera_last)return fail(c,"camera writer generation order");
        s->camera_group=*w;s->camera_projection_at=*loc;s->camera_last=w->generation;s->camera_wait_view=1;
    }else{
        if(!next_view||!s->camera_wait_view||!dvr_cmd_camera_same_group(&s->camera_group,w))
            return fail(c,"camera writer pair mismatch");
        s->camera_generation=w->generation;s->camera_wait_view=0;s->camera_draws=0;s->camera_event=s->camera_marker_event;
        ++c->diagnostic->camera_pairs_checked;
    }
    s->camera_pending=0;return 1;
}
static int transform_op(DvrStreamGl *c,const DvrCmdLocation *loc,const ROp *op,const DvrCmdCameraWriter *camera){
    Observed *s=&c->obs;
    const DvrCmdTransformWriter *w=s->transform_pending?&s->transform_marker:NULL;
    if(w&&(!dvr_cmd_transform_writer_matches(w,op)||
       !same_selected_site(loc,&s->transform_marker_at)||loc->at.kind!=DVR_CMD_CURSOR_RAW||
       loc->source>UINT64_MAX-loc->at.offset||s->transform_marker_at.source!=loc->source+loc->at.offset))
        return missing(c,"transform writer marker mismatch",s->transform_marker_at.source,loc->at.offset);
    /* An ordinary uniform write invalidates prior authored destinations,
     * including writes inside decoded material and retained command lists. */
    if(c->collector)dvr_stream_semantic_writer_write(c->collector,op,w);
    if(c->writer_plan)dvr_stream_writer_plan_write(c->writer_plan,op,w);
    if(c->resident_active&&!dvr_stream_writer_history_write(c->writer_history,op,w,camera,s->operands,s->operand_count))
        return fail(c,"invalid original matrix load");
    s->transform_pending=s->operand_count=0;return 1;
}
static int interpret(void *ctx,const DvrCmdLocation *locn,const ROp *op){
    DvrStreamGl *c=ctx;
    if(c->obs.mode&&c->presented)return fail(c,"command after observed present");
    if(c->normal_observed&&(c->obs.scan_seen||c->obs.registry!=2||!c->obs.request_id||
       c->obs.request.kind!=DVR_CMD_REQ_COMMAND))
        return missing(c,"command outside complete observed request",locn->source,0);
    if(c->linked&&c->obs.registry!=2)return missing(c,"predecessor registry not reconciled",locn->source,0);
    if(c->obs.issued_pending&&op->type!=ROP_DRAW&&!(op->type==ROP_EXT&&op->u.ext.kind==H3D_DRAW))
        return missing(c,"issued receipt outside draw",locn->source,locn->at.offset);
    if(c->obs.instance_at_draw&&!(op->type==ROP_EXT&&op->u.ext.kind==H3D_DRAW))
        return missing(c,"selected instance outside H3D draw",locn->source,locn->at.offset);
    unsigned depth=0;
    if(c->obs.mode){
        depth=c->diagnostic->cursor.command.depth;
        const DvrCmdCameraWriter *camera=c->obs.camera_pending?&c->obs.camera_marker:NULL;
        if(depth>DVR_STREAM_CALL_DEPTH||!camera_op(c,locn,op)||!transform_op(c,locn,op,camera))return 0;
        c->obs.author_path[depth]=(AuthorAncestor){0};
        c->obs.direct_author=(AuthorAncestor){0};
        if(c->obs.range_pending){
            Observed *s=&c->obs;const DvrCmdAuthoredRange *a=&s->range_author;
            if(!same_cursor(locn,&s->range_at)||locn->at.kind!=DVR_CMD_CURSOR_RAW||
               locn->source>UINT64_MAX-locn->at.offset||s->range_at.source!=locn->source+locn->at.offset||
               !dvr_cmd_authored_range_matches(a,op))return missing(c,"authored raw range mismatch",locn->source,locn->at.offset);
            s->range_pending=0;
            if(a->branch)s->direct_author=(AuthorAncestor){locn->occurrence,0,locn->at,a->branch,s->range_event};
        }
    }
    if(c->diagnostic)observe(c,op);
    if(c->obs.authored_pending){
        Observed *s=&c->obs;const DvrCmdAuthoredCall *a=&s->authored;
        if(op->type!=ROP_CALL||!same_cursor(locn,&s->authored_at)||locn->source>UINT64_MAX-locn->at.offset||
           s->authored_at.source!=locn->source+locn->at.offset||a->blob!=op->u.call.addr||a->bytes!=op->u.call.size)
            return missing(c,"authored CALL marker mismatch",s->authored_at.source,0);
        s->authored_pending=0;s->authored_child=0;s->authored_palette_modified=0;
        ++c->diagnostic->authored_calls_checked;
        /* Only the immediate validated child inherits this evidence. A
         * nested or subsequent invocation is not the same authored draw. */
        size_t i=c->diagnostic->cursor.next_event;
        if(i<s->frame->event_count){
            const DvrCmdLocation *ch=&s->frame->events[i].location;
            if(ch->kind==DVR_CMD_BLOB&&ch->parent==locn->occurrence&&
               ch->occurrence!=locn->occurrence&&ch->source==a->blob&&ch->caller.kind==locn->at.kind&&
               ch->caller.segment==locn->at.segment&&ch->caller.offset==locn->at.offset){
                s->authored_child=ch->occurrence;
                s->author_path[depth]=(AuthorAncestor){locn->occurrence,ch->occurrence,locn->at,a->branch,a->branch?s->authored_event:0};
            }
        }
    }
    if(c->obs.authored_child&&op->type==ROP_VS_FLOAT&&op->u.vsf.reg<85&&
       (unsigned)op->u.vsf.reg+op->unit>25)c->obs.authored_palette_modified=1;
    /* Allocate only the attachments explicitly selected by this original
     * command, before updating state. A reshape may clear an old selection;
     * the current ROP_TARGET then selects the newly created object. */
    if(op->type==ROP_TARGET){
        if(c->obs.mode){
            if(c->obs.registry!=2||!c->obs.target_seen||!same_cursor(locn,&c->obs.target_at))return missing(c,"missing observed target selection",op->u.target.color,0);
            const DvrStreamTarget *a=&c->state.color,*b=&c->state.depth;
            if((op->u.target.has_color&&op->u.target.color&&(a->key!=op->u.target.color||a->w!=op->u.target.w||a->h!=op->u.target.h||a->fmt!=op->u.target.cfmt))||
               (op->u.target.has_depth&&op->u.target.depth&&(b->key!=op->u.target.depth||b->w!=op->u.target.w||b->h!=op->u.target.h||b->fmt!=op->u.target.dfmt)))return missing(c,"observed target command mismatch",op->u.target.color,0);
            c->obs.target_seen=0;return 1;
        }
        if(op->u.target.has_color&&op->u.target.color&&!target(c,op->u.target.color,op->u.target.w,op->u.target.h,op->u.target.cfmt,0,0))return fail(c,"color target");
        if(op->u.target.has_depth&&op->u.target.depth&&!target(c,op->u.target.depth,op->u.target.w,op->u.target.h,op->u.target.dfmt,1,0))return fail(c,"depth target");
    }
    if(!dvr_stream_state_op(&c->state,locn,op,&state_ops,c))return fail(c,"ROp state");
    return 1;
}
static int fill(DvrStreamGl *c,uint64_t start,uint32_t size,uint32_t value,unsigned bits){
    if(!start||!size)return 1;
    if(size>UINT64_MAX-start)return fail(c,"fill overflow");
    int done=0;
    for(unsigned i=0;i<c->ns;i++){Target *t=&c->targets[i];if(t->key&&!t->display&&t->key>=start&&t->key-start<size){clear_target(c,t,value);t->known=1;done=1;}}
    if(c->diagnostic){
        /* Native fallback selects an exact/containing surface from its full
         * registry, not merely the surfaces seen during this candidate.
         * Don't guess which interior-only surface that fill touched. */
        if(!done)for(unsigned i=0;i<c->ns;i++){
            Target *t=&c->targets[i];
            if(t->key&&!t->display&&start>t->key&&start-t->key<t->bytes)t->known=0;
        }
        return 1;
    }
    if(!done){Target *t=find_target(c,start,0,0,1);if(!t)t=find_target(c,start,1,0,1);if(t){clear_target(c,t,value);t->known=1;done=1;}}
    if(!done)c->pending[c->np++%16]=(PendingFill){start,start+size,value,bits};
    return 1;
}
static int transfer(DvrStreamGl *c,const DvrCmdGraphicsRequest *q){
    uint64_t addr=q->u.transfer.src,dst=q->u.transfer.dst;int sw=q->u.transfer.sw,sh=q->u.transfer.sh,dw=q->u.transfer.dw,dh=q->u.transfer.dh;
    if(!addr||!dst||!sw||!sh||!dw||!dh)return 1;
    Target *s=find_target(c,addr,0,0,1);int off=0;
    if(s&&s->key!=addr){uint64_t row=(uint64_t)s->w*color_bytes(s->fmt),d=addr-s->key;if(d%row||d/row>=s->h)s=NULL;else off=(int)(d/row);}
    if(!s)s=target(c,addr,sw,sh,q->u.transfer.sfmt,0,0);
    if(!s||!s->known)return missing(c,"unknown transfer source contents",addr,0);
    Target *d=find_target(c,dst,0,1,1);
    if(c->diagnostic&&!d)return missing(c,"unknown transfer destination classification",dst,0);
    Target *t=target(c,d?d->key:dst,dw,dh,q->u.transfer.dfmt,0,d!=NULL);
    if(!s||!t)return fail(c,"transfer target");
    if(s==t)return 1;
    int ax=q->u.transfer.aa>=1?2:1,ay=q->u.transfer.aa>=2?2:1,bw=dw*ax,bh=dh*ay;
    if(bw>sw)bw=sw;
    if(bh>sh)bh=sh;
    if(bw>(int)s->w)bw=(int)s->w;
    if(bh>(int)s->h-off)bh=(int)s->h-off;
    int ow=bw/ax,oh=bh/ay,z=(int)c->opt.scale;
    if(!t->known&&(ow!=(int)t->w||oh!=(int)t->h))
        return missing(c,"unknown partial transfer destination contents",dst,0);
    float sy1=(float)s->h-off,sy0=sy1-bh,dy1=(float)dh,dy0=dy1-oh;
    if(!off&&s->ph!=s->h){float k=(float)s->ph/s->h;sy0*=k;sy1*=k;}
    if(t->ph!=t->h){float k=(float)t->ph/t->h;dy0*=k;dy1*=k;}
    if(q->u.transfer.flip){float x=dy0;dy0=dy1;dy1=x;}
    clear_masks(c);G(BindFramebuffer)(READ_FBO,s->fbo);G(BindFramebuffer)(DRAW_FBO,t->fbo);
    G(BlitFramebuffer)(0,(int)(sy0*z),bw*z,(int)(sy1*z),0,(int)(dy0*z),ow*z,(int)(dy1*z),GL_COLOR_BUFFER_BIT,ax>1||ay>1?GL_LINEAR:GL_NEAREST);
    if(errors(c))return fail(c,"transfer GL error");
    if(s->known&&ow==(int)t->w&&oh==(int)t->h)t->known=1;
    if(d){t->valid=1;if(!c->opt.keep_scanout){static const float black[4]={0};G(BindFramebuffer)(GL_FRAMEBUFFER,s->fbo);clear_masks(c);G(Enable)(GL_SCISSOR_TEST);G(Scissor)(0,(int)(sy0*z),bw*z,(int)((sy1-sy0)*z));G(ClearBufferfv)(COLOR,0,black);G(ClearBufferfi)(DEPTH_STENCIL,0,1,0);G(Disable)(GL_SCISSOR_TEST);}}
    return 1;
}
static int copy(DvrStreamGl *c,const DvrCmdGraphicsRequest *q){
    Target *s=find_target(c,q->u.copy.src,0,0,0);
    if(c->diagnostic&&!s)return missing(c,"unknown block-copy source classification",q->u.copy.src,0);
    if(!s||q->u.copy.size<s->bytes/2)return 1;
    if(!s->known)return missing(c,"unknown block-copy source contents",q->u.copy.src,0);
    Target *d=find_target(c,q->u.copy.dst,0,1,1);
    if(c->diagnostic&&!d)return missing(c,"unknown block-copy destination classification",q->u.copy.dst,0);
    Target *t=target(c,d?d->key:q->u.copy.dst,s->w,s->h,s->fmt,0,d!=NULL);
    if(!t)return fail(c,"copy target");
    if(s==t)return 1;
    int z=(int)c->opt.scale;
    clear_masks(c);G(BindFramebuffer)(READ_FBO,s->fbo);G(BindFramebuffer)(DRAW_FBO,t->fbo);
    G(BlitFramebuffer)(0,0,s->w*z,s->ph*z,0,0,t->w*z,t->ph*z,GL_COLOR_BUFFER_BIT,GL_NEAREST);
    if(errors(c))return fail(c,"copy GL error");
    if(s->known)t->known=1;
    if(d)t->valid=1;
    return 1;
}
static int request(DvrStreamGl *c,const DvrCmdGraphicsRequest *q){
    switch(q->kind){
    case DVR_CMD_REQ_COMMAND:return 1; /* following RANGE is the actual command */
    case DVR_CMD_REQ_FILL:for(unsigned i=0;i<2;i++)if(!fill(c,q->u.fill.start[i],q->u.fill.size[i],q->u.fill.value[i],q->u.fill.bits[i]))return 0;return 1;
    case DVR_CMD_REQ_TRANSFER:return transfer(c,q);
    case DVR_CMD_REQ_COPY:return copy(c,q);
    case DVR_CMD_REQ_DISPLAY_REGISTER:{
        uint64_t addr=q->u.display.addr;if(!addr||!q->u.display.bytes)return fail(c,"display register");
        uint64_t bytes=q->u.display.bytes;
        if(bytes>UINT64_MAX-addr)return fail(c,"display range overflow");
        Target *t=find_target(c,addr,0,1,0);
        for(unsigned i=0;i<c->ns;i++){
            Target *other=&c->targets[i];
            if(other!=t&&other->key&&other->display&&addr<other->key+other->bytes&&other->key<addr+bytes)
                return missing(c,"unproved overlapping display registration",addr,0);
        }
        /* Native register invalidates scanout but preserves the existing
         * image. A later partial transfer can retain its established pixels. */
        if(t){t->bytes=bytes;t->valid=0;return 1;}
        if(!t){for(unsigned i=0;i<c->ns;i++)if(!c->targets[i].key){t=&c->targets[i];break;}if(!t){if(c->ns==c->opt.max_surfaces)return fail(c,"display capacity");t=&c->targets[c->ns++];}}
        *t=(Target){.key=addr,.bytes=bytes,.display=1};return 1;}
    case DVR_CMD_REQ_DISPLAY_UNREGISTER:{Target *t=find_target(c,q->u.display.addr,0,1,0);if(t)target_drop(c,t);return 1;}
    default:return fail(c,"unknown graphics request");
    }
}

static int same_cursor(const DvrCmdLocation *a,const DvrCmdLocation *b){
    return a->occurrence==b->occurrence&&a->at.kind==b->at.kind&&a->at.segment==b->at.segment&&a->at.offset==b->at.offset;
}
static int obs_request(DvrStreamGl *c,const DvrCmdLocation *locn,const DvrCmdGraphicsRequest *q){
    Observed *s=&c->obs;
    if(c->normal_observed&&s->registry!=2)return fail(c,"request before complete initial registry");
    if(s->request_id||!locn->occurrence||q->kind<DVR_CMD_REQ_COMMAND||q->kind>DVR_CMD_REQ_DISPLAY_UNREGISTER)return fail(c,"observed request order");
    s->request_id=locn->occurrence;s->request=*q;s->request_outcomes=s->fill_done=s->fill_count=s->fill_pending=0;
    if(q->kind!=DVR_CMD_REQ_COMMAND)camera_invalidate(s);
    s->camera_wait_view=0;
    memset(s->author_path,0,sizeof s->author_path);
    s->request_seen=1;
    if(q->kind==DVR_CMD_REQ_FILL)++s->fill_serial;
    s->request_event=c->diagnostic->cursor.next_event;
    return 1;
}
static int obs_request_end(DvrStreamGl *c,const DvrCmdObservation *o){
    Observed *s=&c->obs;const DvrCmdGraphicsRequest *q=&s->request;
    if(!s->request_id||o->u.surface.value!=q->kind||s->authored_pending||s->range_pending||s->instance_at_draw||s->issued_pending||s->camera_pending||s->transform_pending)return fail(c,"observed request end mismatch");
    if(q->kind==DVR_CMD_REQ_COMMAND){
        unsigned n=0;
        for(size_t i=s->request_event+1;i<c->diagnostic->cursor.next_event;i++){
            const DvrCmdEvent *e=&s->frame->events[i];
            if(e->location.kind!=DVR_CMD_RANGE||e->location.parent||e->location.at.segment)continue;
            if(e->location.source!=q->u.command.addr||e->size!=q->u.command.size||e->version.generation)return fail(c,"observed command range mismatch");
            ++n;
        }
        if(n!=1)return missing(c,"unknown command request outcome",q->u.command.addr,n);
    }else if(q->kind==DVR_CMD_REQ_FILL){
        unsigned want=(q->u.fill.start[0]&&q->u.fill.size[0]?1u:0)|(q->u.fill.start[1]&&q->u.fill.size[1]?2u:0);
        if(s->fill_done!=want||s->fill_count||s->fill_pending)return missing(c,"unknown fill request outcome",q->u.fill.start[0],want^s->fill_done);
    }else if(s->request_outcomes!=1)return missing(c,"unknown graphics request outcome",s->request_id,q->kind);
    s->request_id=0;s->authored_child=0;s->camera_wait_view=0;return 1;
}
static int obs_fill_index(DvrStreamGl *c,const DvrCmdObservation *o){
    Observed *s=&c->obs;const DvrCmdGraphicsRequest *q=&s->request;
    if(!s->request_id||q->kind!=DVR_CMD_REQ_FILL)return -1;
    for(unsigned i=0;i<2;i++)if(!(s->fill_done&(1u<<i))&&q->u.fill.start[i]&&q->u.fill.size[i]){
        if(q->u.fill.start[i]!=o->u.surface.start||q->u.fill.size[i]>UINT64_MAX-q->u.fill.start[i]||
           q->u.fill.start[i]+q->u.fill.size[i]!=o->u.surface.end||q->u.fill.value[i]!=o->u.surface.value||q->u.fill.bits[i]!=o->u.surface.bits)return -1;
        return (int)i;
    }
    return -1;
}
static int obs_pending(DvrStreamGl *c,const DvrCmdObservation *o,int initial){
    unsigned slot=o->u.surface.slot;uint64_t start=o->u.surface.start,end=o->u.surface.end;
    if(slot>=16||!start||end<=start)return fail(c,"observed pending fill descriptor");
    if(initial){
        if(c->obs.pending_mask&(1u<<slot))return fail(c,"duplicate pending fill slot");
        c->obs.pending_mask|=1u<<slot;
        if(c->linked){const PendingFill *p=c->pending+slot;
            if(p->start!=start||p->end!=end||p->value!=o->u.surface.value||p->bits!=o->u.surface.bits)
                return missing(c,"predecessor pending fill mismatch",start,slot);
            return 1;
        }
    }
    else{
        if(obs_fill_index(c,o)<0||c->obs.fill_count||c->obs.fill_pending||slot!=c->np%16)return fail(c,"observed pending fill outcome");
        ++c->np;c->obs.fill_pending=1;
    }
    c->pending[slot]=(PendingFill){start,end,o->u.surface.value,o->u.surface.bits};return 1;
}
static int obs_clear(DvrStreamGl *c,const DvrCmdObservation *o){
    const DvrCmdSurfaceDesc *d=&o->u.surface.dst;Target *t=observed_lookup(c,d);
    if(!t||t->display)return missing(c,"unknown clear allocation generation",d->key,0);
    unsigned cause=o->flags&(DVR_CMD_OBS_CLEAR_DEFAULT|DVR_CMD_OBS_CLEAR_PENDING|DVR_CMD_OBS_CLEAR_RANGE|DVR_CMD_OBS_CLEAR_CONTAINING);
    if(cause==DVR_CMD_OBS_CLEAR_DEFAULT||cause==DVR_CMD_OBS_CLEAR_PENDING){
        if(!t->initial_clear)return fail(c,"initial clear without new allocation");
        t->initial_clear=0;
        const PendingFill *found=NULL;unsigned slot=0;
        for(unsigned k=1;k<=16;k++){slot=(c->np-k)%16;const PendingFill *p=c->pending+slot;
            if(p->end&&d->key>=p->start&&d->key<p->end){found=p;break;}}
        if(cause==DVR_CMD_OBS_CLEAR_PENDING){if(!found||slot!=o->u.surface.slot||found->start!=o->u.surface.start||found->end!=o->u.surface.end||found->value!=o->u.surface.value||found->bits!=o->u.surface.bits)return fail(c,"observed pending selection mismatch");}
        else if(found||o->u.surface.value!=(t->depth?0x00ffffffu:0x000000ffu)||o->u.surface.bits!=32)return fail(c,"observed default clear mismatch");
    }else if(cause==DVR_CMD_OBS_CLEAR_RANGE||cause==DVR_CMD_OBS_CLEAR_CONTAINING){
        uint64_t start=o->u.surface.start,end=o->u.surface.end;
        if(obs_fill_index(c,o)<0||c->obs.fill_pending||o->u.surface.count!=++c->obs.fill_count)return fail(c,"observed fill clear order");
        if(t->fill_serial==c->obs.fill_serial)return fail(c,"duplicate observed fill target");
        t->fill_serial=c->obs.fill_serial;
        if(cause==DVR_CMD_OBS_CLEAR_RANGE){if(t->key<start||t->key>=end)return fail(c,"observed fill range mismatch");}
        else if(c->obs.fill_count!=1||start<t->key||start-t->key>=t->bytes)return fail(c,"observed containing fill mismatch");
    }else return fail(c,"observed clear cause");
    if(!(o->flags&DVR_CMD_OBS_EXECUTED))return 1;
    if(!observed_materialize(c,t))return missing(c,"unknown clear framebuffer",d->key,0);
    clear_target(c,t,o->u.surface.value);if(errors(c))return fail(c,"observed clear GL error");
    t->known=1;t->nrect=0;t->fractional=0;return 1;
}
static int obs_fill_end(DvrStreamGl *c,const DvrCmdObservation *o){
    int i=obs_fill_index(c,o);if(i<0)return fail(c,"observed fill request mismatch");
    if(o->u.surface.count!=c->obs.fill_count)return fail(c,"observed fill count mismatch");
    if(o->flags&DVR_CMD_OBS_SKIPPED){if(c->obs.fill_count||c->obs.fill_pending)return fail(c,"observed skipped fill executed");}
    else{
        unsigned starts=0,contains=0;uint64_t start=o->u.surface.start,end=o->u.surface.end;
        for(unsigned n=0;n<c->ns;n++){Target *t=c->targets+n;
            if(!t->key||t->display)continue;
            if(t->key>=start&&t->key<end)++starts;
            if(start>=t->key&&start-t->key<t->bytes)++contains;}
        unsigned expected=starts?starts:contains?1:0;
        if(c->obs.fill_count!=expected||c->obs.fill_pending!=(expected==0))return missing(c,"incomplete observed fill coverage",start,expected);
    }
    c->obs.fill_done|=1u<<i;c->obs.fill_count=c->obs.fill_pending=0;++c->obs.fill_serial;return 1;
}
static int obs_blit(DvrStreamGl *c,const DvrCmdObservation *o){
    Observed *s=&c->obs;const DvrCmdGraphicsRequest *q=&s->request;
    int copy_op=o->kind==DVR_CMD_OBS_COPY;
    if(!s->request_id||q->kind!=(copy_op?DVR_CMD_REQ_COPY:DVR_CMD_REQ_TRANSFER)||s->request_outcomes++)return fail(c,"observed blit request order");
    uint64_t a=copy_op?q->u.copy.src:q->u.transfer.src,b=copy_op?q->u.copy.dst:q->u.transfer.dst;
    if(o->u.surface.start!=a||o->u.surface.end!=b||(copy_op&&o->u.surface.count!=q->u.copy.size))return fail(c,"observed blit request mismatch");
    const DvrCmdSurfaceDesc *sd=&o->u.surface.src,*dd=&o->u.surface.dst;
    Target *src=sd->generation?observed_lookup(c,sd):NULL,*dst=dd->generation?observed_lookup(c,dd):NULL;
    if((sd->generation&&!src)||(dd->generation&&!dst))return missing(c,"unknown blit allocation generation",sd->generation&&!src?sd->key:dd->key,0);
    if(!(o->flags&DVR_CMD_OBS_EXECUTED))return 1;
    if(!src||!dst||src==dst||src->native_kind!=DVR_CMD_SURF_COLOR||
       (dst->native_kind!=DVR_CMD_SURF_COLOR&&dst->native_kind!=DVR_CMD_SURF_DISPLAY_IMAGE)||
       !observed_materialize(c,src)||!observed_materialize(c,dst))return missing(c,"unknown executed blit framebuffer",a,0);
    if(a<src->key||a-src->key>=src->bytes||(copy_op&&(a!=src->key||q->u.copy.size<src->bytes/2)))return fail(c,"observed blit source selection");
    Target *reg=observed_display(c,b);
    if(dst->native_kind==DVR_CMD_SURF_DISPLAY_IMAGE){
        if(!reg||(reg->image_generation&&reg->image_generation!=dst->native_generation)||(!reg->image_generation&&reg->key!=dst->key))return missing(c,"unknown selected display image generation",b,0);
        reg->image_generation=dst->native_generation;
        if(!(dd->flags&DVR_CMD_SURF_VALID))return fail(c,"observed display validity");
    }else if(reg||dst->key!=b)return fail(c,"observed blit destination selection");
    KnownRect sr=rect_from(o->u.surface.src_rect),dr=rect_from(o->u.surface.dst_rect),sf=rect_full(c,src),df=rect_full(c,dst);
    if(!rect_nonempty(sr)||!rect_nonempty(dr)||!rect_contains(sf,sr)||!rect_contains(df,dr))return fail(c,"observed blit rectangle bounds");
    int full=rect_contains(dr,df);
    if(full!=!!(o->flags&DVR_CMD_OBS_FULL_DST)||(copy_op&&(!full||(o->flags&(DVR_CMD_OBS_LINEAR|DVR_CMD_OBS_POST_CLEAR)))))return fail(c,"observed blit flags");
    int contents=coverage_known(src,(o->flags&DVR_CMD_OBS_LINEAR)?sf:sr);
    if(!contents){
        if(!c->resident_active)return missing(c,"unknown observed blit source contents",src->key,0);
        resident_block(c,"retained transfer source",src);
    }
    const int32_t *x=o->u.surface.src_rect,*y=o->u.surface.dst_rect;
    if(contents&&!(c->resident_active&&c->resident_advance&&src->fractional)){
        clear_masks(c);G(BindFramebuffer)(READ_FBO,src->fbo);G(BindFramebuffer)(DRAW_FBO,dst->fbo);
        G(BlitFramebuffer)(x[0],x[1],x[2],x[3],y[0],y[1],y[2],y[3],GL_COLOR_BUFFER_BIT,(o->flags&DVR_CMD_OBS_LINEAR)?GL_LINEAR:GL_NEAREST);
        if(errors(c))return fail(c,"observed blit GL error");
        coverage_add(c,dst,dr);fractional_clear(dst,dr);
        if(src->fractional)fractional_write(c,dst,dr);
    }else forget_contents(dst);
    if(reg){reg->valid=dst->valid=1;}
    if(o->flags&DVR_CMD_OBS_POST_CLEAR){
        if(!reg)return fail(c,"observed post-clear without display");
        /* The issued GL scissor is authoritative. Its independently rounded
         * height need not equal the difference of the two blit endpoints. */
        const int32_t *cr=o->u.surface.post_clear_rect;
        if(cr[0]!=sr.x0||cr[1]!=sr.y0||cr[2]!=sr.x1-sr.x0||cr[3]<0||cr[3]>sf.y1-cr[1])return fail(c,"observed post-clear rectangle mismatch");
        KnownRect clear={cr[0],cr[1],cr[0]+cr[2],cr[1]+cr[3]};
        const float black[4]={0};G(BindFramebuffer)(GL_FRAMEBUFFER,src->fbo);clear_masks(c);G(Enable)(GL_SCISSOR_TEST);
        G(Scissor)(clear.x0,clear.y0,clear.x1-clear.x0,clear.y1-clear.y0);G(ClearBufferfv)(COLOR,0,black);G(ClearBufferfi)(DEPTH_STENCIL,0,1,0);G(Disable)(GL_SCISSOR_TEST);
        if(errors(c))return fail(c,"observed post-clear GL error");
        if(rect_nonempty(clear)){coverage_add(c,src,clear);fractional_clear(src,clear);}
    }
    return 1;
}
/* Initial retained writers reconstruct only the exact state/content they
 * prove. A registry declaration by itself never establishes pixel contents.
 * A linked replay must use its already verified predecessor instead. */
static int retained_root(const DvrStreamGl *c,const DvrCmdLocation *l,const DvrCmdObservation *o){
    return !c->linked&&!c->tick.base_tick&&c->obs.registry==1&&!c->obs.request_seen&&
        !o->request&&o->flags==DVR_CMD_OBS_EXECUTED&&l->occurrence&&!l->parent&&!l->flags&&
        !l->at.kind&&!l->at.segment&&!l->at.offset&&!l->caller.kind&&!l->caller.segment&&!l->caller.offset;
}
static int retained_range(DvrStreamGl *c,const DvrCmdLocation *l,const DvrCmdObservation *o){
    const DvrCmdRetainedRange *r=&o->u.range;
    if(!retained_root(c,l,o)||l->source||c->obs.seed_range||!dvr_cmd_retained_range_valid(r))
        return fail(c,"invalid retained range writer");
    c->state.frag.depth_near=r->near_value;c->state.frag.depth_far=r->far_value;
    c->state.frag.wbuffer=(uint8_t)r->wbuffer;c->closure.frag|=F_RANGE;c->obs.seed_range=1;
    return 1;
}
static int retained_clear(DvrStreamGl *c,const DvrCmdLocation *l,const DvrCmdObservation *o){
    const DvrCmdRetainedClear *r=&o->u.retained_clear;const DvrCmdSurfaceDesc *d=&r->surface;
    if(!retained_root(c,l,o)||!dvr_cmd_retained_clear_valid(r)||r->epoch!=c->tick.cut||
       l->source!=d->key||c->obs.seed_surface!=d->generation||
       c->diagnostic->cursor.next_event!=c->obs.seed_surface_event+1)
        return fail(c,"invalid retained clear writer");
    Target *t=observed_lookup(c,d);
    if(!t||!t->registry_seen||t->native_flags!=d->flags||t->display||t->known||t->nrect||
       !observed_materialize(c,t))return missing(c,"retained clear allocation mismatch",d->key,0);
    switch(r->writer){
    case DVR_CMD_CLEAR_FILL:clear_target(c,t,r->value);break;
    case DVR_CMD_CLEAR_POST_TRANSFER:
    case DVR_CMD_CLEAR_POST_TRANSFER_COMPOSED:{
        /* A composed producer proof certifies the same whole-surface
         * literal RGBA zero as a single original post-transfer clear.
         * It is not a format-specific decoded fill or a guessed rectangle. */
        const float black[4]={0};G(BindFramebuffer)(GL_FRAMEBUFFER,t->fbo);clear_masks(c);
        G(ClearBufferfv)(COLOR,0,black);
        break;}
    default:return fail(c,"unknown retained clear writer");
    }
    if(errors(c))return fail(c,"retained clear GL error");
    t->known=1;t->nrect=0;t->fractional=0;c->obs.seed_surface=0;return 1;
}
static int observation(DvrStreamGl *c,const DvrCmdLocation *locn,const DvrCmdObservation *o){
    Observed *s=&c->obs;const DvrCmdSurfaceDesc *sd=&o->u.surface.src,*dd=&o->u.surface.dst;
    if(!s->mode||!c->diagnostic||o->request!=s->request_id)return fail(c,"observed request association");
    if(o->kind==DVR_CMD_OBS_MISSING){const DvrCmdResourceBinding *b=&o->u.missing.binding;
        return missing(c,o->u.missing.reason==DVR_CMD_MISSING_SELECTED_RESOURCE?"native selected resource generation unknown":"native source dependency unknown",b->source,b->kind);}
    switch(o->kind){
    case DVR_CMD_OBS_CONTINUITY:
        /* Preflight has already proved this first root event. No late or
         * duplicate receipt can establish state after interpretation starts. */
        if(!c->boundary_seen||c->diagnostic->cursor.next_event!=0||s->registry)return fail(c,"unexpected continuity receipt");
        return 1;
    case DVR_CMD_OBS_REGISTRY_BEGIN:
        if(s->registry)return fail(c,"duplicate surface registry");
        if(c->linked&&c->np!=o->u.surface.slot)return missing(c,"predecessor pending ring index mismatch",0,o->u.surface.slot);
        s->registry=1;s->expected_surfaces=o->u.surface.count;s->expected_displays=o->u.surface.value;c->np=o->u.surface.slot;
        if((uint64_t)s->expected_surfaces+s->expected_displays>c->opt.max_surfaces)return fail(c,"observed surface registry capacity");
        return 1;
    case DVR_CMD_OBS_SURFACE:{
        if(s->registry!=1)return fail(c,"surface outside initial registry");
        Target *t=observed_registry_entry(c,dd);if(!t)return missing(c,c->linked?"predecessor surface identity mismatch":"invalid initial surface identity",dd->key,0);
        if(dd->kind==DVR_CMD_SURF_DISPLAY_REG){
            ++s->displays;
            if(c->linked&&t->image_generation!=sd->generation)return missing(c,"predecessor display image association mismatch",dd->key,0);
            if(sd->generation){Target *img=observed_registry_entry(c,sd);if(!img||img->native_kind!=DVR_CMD_SURF_DISPLAY_IMAGE)return missing(c,c->linked?"predecessor display image identity mismatch":"initial display image identity",sd->key,0);
                if(c->linked&&img->valid!=t->valid)return missing(c,"predecessor display image validity mismatch",sd->key,0);
                t->image_generation=img->native_generation;img->valid=t->valid;
            }
        }
        else if(dd->kind==DVR_CMD_SURF_COLOR||dd->kind==DVR_CMD_SURF_DEPTH){
            ++s->surfaces;s->seed_surface=dd->generation;
            s->seed_surface_event=c->diagnostic->cursor.next_event;
        }
        else return fail(c,"unexpected initial surface kind");
        return 1;}
    case DVR_CMD_OBS_RETAINED_RANGE:return retained_range(c,locn,o);
    case DVR_CMD_OBS_RETAINED_CLEAR:return retained_clear(c,locn,o);
    case DVR_CMD_OBS_PENDING_SLOT:if(s->registry!=1)return fail(c,"pending slot outside registry");return obs_pending(c,o,1);
    case DVR_CMD_OBS_REGISTRY_END:
        if(s->registry!=1||s->surfaces!=s->expected_surfaces||s->displays!=s->expected_displays||!s->target_seen)return fail(c,"incomplete initial surface registry");
        /* Native has a 16-slot append-only wrapping fill ring. Before its
         * first wrap the occupied prefix is exact; after wrap all slots
         * remain occupied, including unsigned counter wraparound. */
        if(s->pending_mask!=0xffffu&&s->pending_mask!=(c->np>=16?0xffffu:(1u<<c->np)-1u))return missing(c,"incomplete initial pending fill ring",0,s->pending_mask);
        if(c->linked){
            for(unsigned i=0;i<c->ns;i++)if(c->targets[i].key&&!c->targets[i].registry_seen)return missing(c,"predecessor surface absent from registry",c->targets[i].key,0);
            unsigned mask=0;for(unsigned i=0;i<16;i++)if(c->pending[i].end)mask|=1u<<i;
            if(mask!=s->pending_mask)return missing(c,"predecessor pending slot absent from registry",0,mask^s->pending_mask);
            c->diagnostic->predecessor_tick=c->predecessor.tick.tick;
        }
        s->registry=2;s->target_seen=0;return 1;
    case DVR_CMD_OBS_TARGET:{
        if(!s->registry)return fail(c,"target before surface registry");
        if(s->registry==1&&s->target_seen)return fail(c,"duplicate initial attachment selection");
        Target *a=sd->generation?observed_lookup(c,sd):NULL,*b=dd->generation?observed_lookup(c,dd):NULL;
        if((sd->generation&&(!a||a->native_kind!=DVR_CMD_SURF_COLOR))||(dd->generation&&(!b||b->native_kind!=DVR_CMD_SURF_DEPTH)))return missing(c,"unknown selected attachment generation",sd->generation&&!a?sd->key:dd->key,0);
        if(c->linked&&s->registry==1){const VerifiedPredecessor *p=&c->predecessor;
            if(s->target_seen||p->color!=sd->generation||p->depth!=dd->generation||p->target_ready!=!!(o->flags&DVR_CMD_OBS_EXECUTED)||p->depth_attached!=!!(o->flags&DVR_CMD_OBS_DEPTH_ATTACHED))
                return missing(c,"predecessor attachment selection mismatch",sd->key?sd->key:dd->key,0);
        }
        s->color=sd->generation;s->depth=dd->generation;s->target_ready=!!(o->flags&DVR_CMD_OBS_EXECUTED);s->depth_attached=!!(o->flags&DVR_CMD_OBS_DEPTH_ATTACHED);
        if(s->depth_attached&&(!b||!s->target_ready|| (a&&(a->w!=b->w||a->h!=b->h))))return fail(c,"observed attachment pairing");
        if(s->target_ready&&!a&&!b)return fail(c,"observed empty framebuffer");
        c->state.color=a?(DvrStreamTarget){a->key,a->w,a->h,a->fmt}:(DvrStreamTarget){0};
        c->state.depth=b?(DvrStreamTarget){b->key,b->w,b->h,b->fmt}:(DvrStreamTarget){0};
        c->closure.state|=K_COLOR|K_DEPTH;s->target_seen=s->registry==1||locn->at.kind!=DVR_CMD_CURSOR_NONE;s->target_at=*locn;return 1;}
    case DVR_CMD_OBS_REQUEST_END:return obs_request_end(c,o);
    default:break;
    }
    if(s->registry!=2){if(c->linked||!(o->flags&DVR_CMD_OBS_SKIPPED))return missing(c,"missing initial surface registry",locn->source,0);}
    switch(o->kind){
    case DVR_CMD_OBS_TRANSFORM_WRITER:
        if(s->registry!=2||!s->request_id||s->request.kind!=DVR_CMD_REQ_COMMAND||s->transform_pending||s->camera_pending||
           o->flags!=DVR_CMD_OBS_EXECUTED||!locn->occurrence||!locn->source||locn->at.kind!=DVR_CMD_CURSOR_RAW||
           !dvr_cmd_transform_writer_valid(&o->u.transform_writer))
            return missing(c,"invalid transform writer receipt",locn->source,locn->at.offset);
        s->transform_marker=o->u.transform_writer;s->transform_marker_at=*locn;s->transform_pending=1;return 1;
    case DVR_CMD_OBS_BONE_OPERANDS:
        if(!s->transform_pending||o->flags!=DVR_CMD_OBS_EXECUTED||
           !same_selected_site(locn,&s->transform_marker_at)||locn->source!=s->transform_marker_at.source||
           !dvr_cmd_bone_operands_match(&s->transform_marker,&o->u.bone_operands))
            return missing(c,"invalid original bone operands",locn->source,locn->at.offset);
        if(s->operand_count==6)return fail(c,"too many original bone operands");
        s->operands[s->operand_count++]=o->u.bone_operands;
        return 1;
    case DVR_CMD_OBS_CAMERA_WRITER:
        if(s->registry!=2||!s->request_id||s->request.kind!=DVR_CMD_REQ_COMMAND||
           s->camera_pending||s->transform_pending||o->flags!=DVR_CMD_OBS_EXECUTED||!locn->occurrence||!locn->source||
           locn->at.kind!=DVR_CMD_CURSOR_RAW||!dvr_cmd_camera_writer_valid(&o->u.camera_writer))
            return missing(c,"invalid camera writer receipt",locn->source,locn->at.offset);
        s->camera_marker=o->u.camera_writer;s->camera_marker_at=*locn;s->camera_pending=1;
        s->camera_marker_event=c->diagnostic->cursor.next_event+1;return 1;
    case DVR_CMD_OBS_PASS_END:{
        const DvrCmdPassEnd *p=&o->u.pass_end;
        if(s->registry!=2||s->request_id||s->camera_pending||s->camera_wait_view||
           o->flags!=DVR_CMD_OBS_EXECUTED||!locn->occurrence||locn->source||locn->parent||locn->flags||
           locn->at.kind||locn->at.segment||locn->at.offset||locn->caller.kind||locn->caller.segment||locn->caller.offset||
           !p->generation||p->generation!=s->camera_generation||p->renderer!=s->camera_group.renderer||
           p->role!=s->camera_group.role||p->eye!=s->camera_group.eye||p->draws!=s->camera_draws||
           p->renderer_lifetime!=s->camera_group.renderer_lifetime||p->pass_lifetime!=s->camera_group.pass_lifetime||
           p->camera_lifetime!=s->camera_group.camera_lifetime||p->projection_lifetime!=s->camera_group.projection_lifetime)
            return missing(c,"unproved complete camera pass",0,p->draws);
        ++c->diagnostic->complete_passes_checked;c->diagnostic->complete_pass_draws+=p->draws;
        camera_invalidate(s);return 1;}
    case DVR_CMD_OBS_DRAW_ISSUED:
        if(s->issued_pending||!s->request_id||s->request.kind!=DVR_CMD_REQ_COMMAND||
           !locn->occurrence||!locn->source||(o->flags!=DVR_CMD_OBS_EXECUTED&&
               !(c->resident_active&&o->flags==DVR_CMD_OBS_SUBMITTED))||
           (locn->at.kind!=DVR_CMD_CURSOR_RAW&&locn->at.kind!=DVR_CMD_CURSOR_DECODED)||
           (locn->at.kind==DVR_CMD_CURSOR_DECODED&&locn->at.segment)||
           !o->u.draw.count||o->u.draw.count>INT_MAX||o->u.draw.primitive>2||
           o->u.draw.ext>1||o->u.draw.indexed>1||o->u.draw.index_u16>1||
           (o->u.draw.ext&&!o->u.draw.indexed)||(!o->u.draw.indexed&&o->u.draw.index_u16)||
           (o->u.draw.instances?(!o->u.draw.ext||o->u.draw.instances<2||o->u.draw.instances>INT_MAX||
               !o->u.draw.instance_key||!o->u.draw.instance_generation):
               (o->u.draw.instance_key||o->u.draw.instance_generation)))
            return missing(c,"invalid issued draw receipt",locn->source,locn->at.offset);
        s->issued=*o;s->issued_at=*locn;s->issued_pending=1;return 1;
    case DVR_CMD_OBS_AUTHORED_CALL:{
        const DvrCmdAuthoredCall *a=&o->u.authored;
        if(s->authored_pending||s->range_pending||locn->at.kind!=DVR_CMD_CURSOR_RAW||!locn->occurrence||o->flags||
           !dvr_cmd_authored_call_owner_valid(a)||!a->mesh||!a->submesh||!a->blob||!a->bytes||a->palette_count>20||
           a->pass||a->camera||a->branch>DVR_CMD_BRANCH_OTHER_WORLD||
           (a->flags&~(DVR_CMD_AUTHOR_SKINNED|DVR_CMD_AUTHOR_CORRECTED|DVR_CMD_AUTHOR_PALETTE_CLAMPED)))
            return missing(c,"invalid authored CALL receipt",locn->source,0);
        s->authored=*a;s->authored_at=*locn;s->authored_pending=1;s->authored_child=0;
        s->authored_event=c->diagnostic->cursor.next_event+1;return 1;}
    case DVR_CMD_OBS_AUTHORED_RANGE:{
        if(s->authored_pending||s->range_pending||s->issued_pending||!s->request_id||
           s->request.kind!=DVR_CMD_REQ_COMMAND||o->request!=s->request_id||
           locn->at.kind!=DVR_CMD_CURSOR_RAW||!locn->occurrence||!locn->source||o->flags||
           !dvr_cmd_authored_range_valid(&o->u.range_author))return missing(c,"invalid authored raw range receipt",locn->source,0);
        s->range_author=o->u.range_author;s->range_at=*locn;s->range_pending=1;
        s->range_event=c->diagnostic->cursor.next_event+1;return 1;}
    case DVR_CMD_OBS_ALLOC:{
        Target *t=dd->kind!=DVR_CMD_SURF_DISPLAY_REG?observed_add(c,dd,0):NULL;
        if(!t)return missing(c,"invalid allocation generation",dd->key,0);
        t->initial_clear=!t->display&&!(s->retired_key==t->key&&s->retired_kind==t->native_kind);
        s->retired_key=0;s->retired_kind=0;return 1;}
    case DVR_CMD_OBS_RETIRE:{
        Target *t=observed_lookup(c,dd);if(!t||t->native_kind==DVR_CMD_SURF_DISPLAY_REG)return missing(c,"unknown retired allocation generation",dd->key,0);
        s->retired_key=t->key;s->retired_kind=t->native_kind;
        if(s->color==t->native_generation){s->color=0;s->target_ready=0;c->state.color=(DvrStreamTarget){0};}
        if(s->depth==t->native_generation){s->depth=0;s->depth_attached=s->target_ready=0;c->state.depth=(DvrStreamTarget){0};}
        for(unsigned i=0;i<c->ns;i++)if(c->targets[i].image_generation==t->native_generation){c->targets[i].image_generation=0;c->targets[i].valid=0;}
        target_drop(c,t);return 1;}
    case DVR_CMD_OBS_CLEAR:return obs_clear(c,o);
    case DVR_CMD_OBS_FILL_PENDING:return obs_pending(c,o,0);
    case DVR_CMD_OBS_FILL_END:return obs_fill_end(c,o);
    case DVR_CMD_OBS_TRANSFER:case DVR_CMD_OBS_COPY:return obs_blit(c,o);
    case DVR_CMD_OBS_DISPLAY_REGISTER:{
        const DvrCmdGraphicsRequest *q=&s->request;
        if(!s->request_id||q->kind!=DVR_CMD_REQ_DISPLAY_REGISTER||s->request_outcomes++||dd->kind!=DVR_CMD_SURF_DISPLAY_REG||dd->key!=q->u.display.addr||dd->bytes!=q->u.display.bytes||dd->w!=q->u.display.w||dd->h!=q->u.display.h||dd->fmt!=q->u.display.fmt||(dd->flags&DVR_CMD_SURF_VALID))return fail(c,"observed display registration mismatch");
        Target *t=observed_add(c,dd,0);if(!t)return missing(c,"invalid display registration generation",dd->key,0);
        if(sd->generation){Target *img=observed_lookup(c,sd);if(!img||img->native_kind!=DVR_CMD_SURF_DISPLAY_IMAGE)return missing(c,"unknown retained display image generation",sd->key,0);t->image_generation=img->native_generation;img->valid=0;}
        return 1;}
    case DVR_CMD_OBS_DISPLAY_UNREGISTER:{
        const DvrCmdGraphicsRequest *q=&s->request;
        if(!s->request_id||(q->kind!=DVR_CMD_REQ_DISPLAY_REGISTER&&q->kind!=DVR_CMD_REQ_DISPLAY_UNREGISTER))return fail(c,"observed display unregistration request");
        if(q->kind==DVR_CMD_REQ_DISPLAY_UNREGISTER){if(s->request_outcomes++)return fail(c,"duplicate display unregister outcome");if(o->flags&DVR_CMD_OBS_SKIPPED)return 1;}
        Target *t=observed_lookup(c,dd);if(!t||t->native_kind!=DVR_CMD_SURF_DISPLAY_REG||t->image_generation!=sd->generation)return missing(c,"unknown retired display registration",dd->key,0);
        if(q->kind==DVR_CMD_REQ_DISPLAY_UNREGISTER?q->u.display.addr!=t->key:q->u.display.addr<t->key||q->u.display.addr-t->key>=t->bytes)return fail(c,"observed unregister selection");
        target_drop(c,t);return 1;}
    case DVR_CMD_OBS_RTT:{
        unsigned i=o->u.surface.slot;Target *t=observed_lookup(c,sd);
        if(i>=3||!t||t->display||t->key!=o->u.surface.start||locn->at.kind==DVR_CMD_CURSOR_NONE||s->rtt[i])return missing(c,"unknown observed RTT selection",sd->key,i);
        s->rtt[i]=t->native_generation;s->rtt_at[i]=*locn;if(o->flags&DVR_CMD_OBS_EXECUTED)s->rtt_executed|=1u<<i;return 1;}
    case DVR_CMD_OBS_SCANOUT:{
        camera_invalidate(s);
        unsigned i=o->u.surface.slot;if(i>=2)return fail(c,"observed scanout slot");
        if(c->normal_observed&&((s->scan_seen&(1u<<i))||s->request_id||locn->at.kind!=DVR_CMD_CURSOR_NONE||
           locn->parent||locn->source!=o->u.surface.start||o->u.surface.count!=2||o->flags!=DVR_CMD_OBS_EXECUTED))
            return missing(c,"invalid complete LCD scanout receipt",o->u.surface.start,i);
        s->scan_seen|=1u<<i;s->scan_valid&=~(1u<<i);s->scan_key[i]=o->u.surface.start;
        if(!(o->flags&DVR_CMD_OBS_EXECUTED))return 1;
        Target *reg=observed_lookup(c,dd),*img=observed_lookup(c,sd);
        if(!reg||!img||reg->native_kind!=DVR_CMD_SURF_DISPLAY_REG||img->native_kind!=DVR_CMD_SURF_DISPLAY_IMAGE||reg->image_generation!=img->native_generation||!reg->valid||!(dd->flags&DVR_CMD_SURF_VALID)||observed_display(c,o->u.surface.start)!=reg||o->u.surface.value>2)return missing(c,"unknown observed scanout image",o->u.surface.start,i);
        if(!img->known||!img->tex){
            if(!c->resident_active)return missing(c,"unknown observed scanout contents",img->key,i);
            resident_block(c,"retained LCD image",img);
        }
        s->scan_generation[i]=img->native_generation;s->scan_rotation[i]=o->u.surface.value;
        s->scan_valid|=1u<<i;return 1;}
    default:return fail(c,"unsupported native observation");
    }
}
static const char scan_vs[]="#version 330 core\nout vec2 uv;void main(){vec2 p=vec2(gl_VertexID&1,gl_VertexID>>1);uv=p;gl_Position=vec4(p*2.-1.,0.,1.);}";
static const char scan_fs[]="#version 330 core\nin vec2 uv;out vec4 o;uniform sampler2D img;uniform int rot;void main(){vec2 t=rot==0?uv:rot==1?vec2(uv.y,1.-uv.x):vec2(uv.y,uv.x);o=vec4(texture(img,t).rgb,1.);}";
static int present(DvrStreamGl *c,const DvrCmdPresent *p){
    if(c->presented||(p->valid_mask&~3u))return fail(c,"presentation selection");
    Target *selected[2]={0};
    if(c->obs.mode){
        Observed *s=&c->obs;
        if(s->request_id||s->registry!=2||s->target_seen||s->rtt[0]||s->rtt[1]||s->rtt[2]||s->authored_pending||s->range_pending||s->camera_pending||s->transform_pending)return missing(c,"incomplete observed command closure",s->request_id,0);
        if(s->scan_valid!=p->valid_mask)return missing(c,"unproved observed scanout mask",0,s->scan_valid^p->valid_mask);
        for(unsigned i=0;i<2;i++)if((p->valid_mask&(1u<<i))&&s->scan_key[i]!=p->display[i])return missing(c,"observed scanout selection mismatch",p->display[i],i);
        if(!c->normal_observed){c->presented=1;++c->diagnostic->presents_checked;return 1;}
        if(s->scan_seen!=3||s->scan_valid!=3||p->valid_mask!=3)return missing(c,"incomplete two LCD scanout",0,s->scan_valid);
        if((size_t)c->diagnostic->cursor.next_event+1!=s->frame->event_count)return fail(c,"complete present must be final event");
        /* Prove both images before allocating either output. No observed
         * image may be replaced by a legacy address or fallback clear. */
        for(unsigned i=0;i<2;i++){
            Target *t=selected[i]=observed_generation(c,s->scan_generation[i]);
            if(!t||!t->valid)return missing(c,"missing selected display",p->display[i],i);
            if(!t->tex||!t->known){
                if(!c->resident_active)return missing(c,"missing selected display",p->display[i],i);
                resident_block(c,"retained selected LCD",t);
            }
        }
    }
    if(c->resident_active&&c->resident_advance){c->presented=1;++c->diagnostic->presents_checked;return 1;}
    if(c->diagnostic&&!c->normal_observed){
        for(unsigned i=0;i<2;i++)if(p->valid_mask&(1u<<i)){
            Target *t=find_target(c,p->display[i],0,1,1);
            if(!t)return missing(c,"unknown display registration",p->display[i],i);
            if(!t->valid||!t->tex||!t->known)return missing(c,"unknown display contents",p->display[i],i);
        }
        c->presented=1;++c->diagnostic->presents_checked;
        return 1; /* never allocate an output texture/fence for candidates */
    }
    for(unsigned i=0;i<2;i++){
        Target *t=NULL;unsigned w=(i?320:c->opt.wide_rows)*c->opt.scale,h=240*c->opt.scale;
        if(p->valid_mask&(1u<<i)){
            if(c->normal_observed)t=selected[i];
            else t=find_target(c,p->display[i],0,1,1);
            if(!t||!t->valid||!t->tex||!t->known)return fail(c,"missing selected display");
        }
        if(!new_tex(c,&c->staged.texture[i],0,RFMT_RGBA8,w,h))return fail(c,"output texture");
        c->staged.width[i]=w;c->staged.height[i]=h;
        G(BindFramebuffer)(GL_FRAMEBUFFER,c->scan_fbo);G(FramebufferTexture2D)(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,c->staged.texture[i],0);
        if(G(CheckFramebufferStatus)(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)return fail(c,"output FBO");
        clear_masks(c);G(Disable)(GL_DEPTH_TEST);G(Disable)(GL_BLEND);G(Disable)(GL_CULL_FACE);G(Disable)(COLOR_LOGIC_OP);G(Disable)(STENCIL_TEST);G(Disable)(POLYGON_OFFSET_FILL);G(Viewport)(0,0,w,h);
        if(t){G(UseProgram)(c->scan);int rot=c->normal_observed?(int)c->obs.scan_rotation[i]:c->opt.scanout_mode==1?0:c->opt.scanout_mode==2?1:c->opt.scanout_mode==3?2:t->w<t->h?1:0;
            G(Uniform1i)(c->scan_rot,rot);bind_tex(c,0,GL_TEXTURE_2D,t->tex);G(BindSampler)(0,0);G(BindVertexArray)(c->vao);G(DrawArrays)(GL_TRIANGLE_STRIP,0,4);}
        else G(ClearBufferfv)(COLOR,0,p->clear[i]);
        G(FramebufferTexture2D)(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,0,0);
    }
    if(c->normal_observed)++c->diagnostic->presents_checked;
    c->presented=1;return !errors(c)||fail(c,"output GL error");
}
static int event(void *ctx,const DvrCmdEvent *e,const void *bytes,const DvrCmdVersion *v){
    DvrStreamGl *c=ctx;
    if(c->obs.mode&&c->presented)return fail(c,"event after observed present");
    if(c->normal_observed&&c->obs.scan_seen&&e->location.kind!=DVR_CMD_PRESENT){
        DvrCmdObservation o;
        if(e->location.kind!=DVR_CMD_OBSERVATION||e->size!=sizeof o||!bytes)
            return fail(c,"mutation after complete LCD scanout");
        memcpy(&o,bytes,sizeof o);
        if(o.kind!=DVR_CMD_OBS_SCANOUT)return fail(c,"mutation after complete LCD scanout");
    }
    switch(e->location.kind){
    case DVR_CMD_RESOURCE:{DvrCmdResourceBinding b;if(e->size!=sizeof b||!bytes||!v)return fail(c,"resource event shape");memcpy(&b,bytes,sizeof b);return resource_event(c,&e->location,&b,v);}
    case DVR_CMD_REQUEST:{DvrCmdGraphicsRequest q;if(e->size!=sizeof q||!bytes)return fail(c,"request shape");memcpy(&q,bytes,sizeof q);return c->obs.mode?obs_request(c,&e->location,&q):request(c,&q);}
    case DVR_CMD_OBSERVATION:{DvrCmdObservation o;if(e->size!=sizeof o||!bytes||v)return fail(c,"observation shape");memcpy(&o,bytes,sizeof o);return observation(c,&e->location,&o);}
    case DVR_CMD_PRESENT:{DvrCmdPresent p;if(e->size!=sizeof p||!bytes)return fail(c,"present shape");memcpy(&p,bytes,sizeof p);return present(c,&p);}
    case DVR_CMD_UNBIND:{DvrCmdResourceBinding b;if(e->size!=sizeof b||!bytes||v)return fail(c,"unbind event shape");memcpy(&b,bytes,sizeof b);return resource_unbind(c,&b);}
    default:return fail(c,"unknown journal event");
    }
}
static void reset_resources(DvrStreamGl *c){
    for(unsigned i=0;i<c->nr;i++)resource_drop(c,&c->res[i]);
    c->nr=0;
    for(unsigned i=0;i<c->nt;i++)texture_drop(c,&c->textures[i]);
    c->nt=0;
}
static void reset_state(DvrStreamGl *c){
    c->np=0;
    memset(c->pending,0,sizeof c->pending);dvr_stream_state_reset(&c->state);
    memset(&c->closure,0,sizeof c->closure);
    memset(&c->obs,0,sizeof c->obs);
    memset(&c->predecessor,0,sizeof c->predecessor);
    memset(&c->light_env,0,sizeof c->light_env);memset(c->lights,0,sizeof c->lights);memset(&c->light_in,0,sizeof c->light_in);memset(c->light_bound,0,sizeof c->light_bound);
    c->light_in.abs=(1u<<FLI_COUNT)-1;
}
static void reset(DvrStreamGl *c){
    reset_resources(c);
    for(unsigned i=0;i<c->ns;i++)target_drop(c,&c->targets[i]);
    c->ns=0;c->resource_bytes=0;
    c->scratch_storage_owner=NULL;c->scratch_storage_journal=NULL;
    c->scratch_storage_scene=c->scratch_storage_cut=0;
    reset_state(c);
}
static void withdraw_resources(DvrStreamGl *c){
    for(unsigned i=0;i<c->nr;i++){c->res[i].selected=0;c->res[i].selected_at=(DvrCmdLocation){0};}
    for(unsigned i=0;i<c->nt;i++){
        Texture *t=&c->textures[i];t->touched=0;
        for(unsigned f=0;f<6;f++)for(unsigned l=0;l<16;l++)if(t->levels[f]&(1u<<l)){
            TextureLevel *v=&t->level[f][l];v->defined=v->uploaded_levels=v->selected_mask=0;
        }
    }
}
static void begin_linked(DvrStreamGl *c){
    /* Current-tick receipts alone can select resident immutable storage. */
    withdraw_resources(c);
    memset(&c->obs,0,sizeof c->obs);
    c->obs.max_generation=c->predecessor.max_generation;
    for(unsigned i=0;i<c->ns;i++){
        if(c->resident_active&&c->targets[i].fractional)forget_contents(&c->targets[i]);
        c->targets[i].registry_seen=0;c->targets[i].fill_serial=0;c->targets[i].initial_clear=0;
    }
}
static int tick_exact(const DvrCmdTick *a,const DvrCmdTick *b){
    return a->tick==b->tick&&a->scene==b->scene&&a->cut==b->cut&&a->time_ns==b->time_ns&&a->base_tick==b->base_tick;
}
/* No out-of-band assertion or comparison of addresses can substitute for
 * the producer's complete mutation-coverage receipt. The receipt is inline
 * in the current lease; the prior frame is neither leased nor retained. */
static int preflight_link(DvrStreamGl *c,const DvrCmdFrame *f){
    c->linked=c->boundary_seen=0;c->boundary_epoch=0;
    if(!c->diagnostic||!f->event_count)return 1;
    const DvrCmdEvent *e=f->events;
    if(e->location.kind!=DVR_CMD_OBSERVATION||e->size!=sizeof(DvrCmdObservation)||!f->bytes||
       e->offset>f->byte_count||e->size>f->byte_count-e->offset)return 1;
    DvrCmdObservation o;memcpy(&o,f->bytes+e->offset,sizeof o);
    if(o.kind!=DVR_CMD_OBS_CONTINUITY)return 1;
    c->diagnostic->cursor.location=e->location;c->diagnostic->cursor.next_event=0;
    const VerifiedPredecessor *p=&c->predecessor;
    const DvrCmdLocation *l=&e->location;
    if(e->version.generation||l->source||l->occurrence!=1||l->parent||l->at.kind||l->at.segment||l->at.offset||
       l->caller.kind||l->caller.segment||l->caller.offset||l->flags||o.request||o.flags!=DVR_CMD_OBS_CONTINUITY_COVERED||
       !o.u.continuity.mutation_epoch)
        return missing(c,"invalid continuity receipt",0,0);
    const DvrCmdTick *prior=&o.u.continuity.previous;
    uint64_t seal=o.u.continuity.previous_seal_ns;
    if(!tick_exact(&f->tick,&o.u.continuity.current)||!prior->tick||
       (c->normal_observed?f->tick.base_tick!=prior->tick:prior->base_tick||f->tick.base_tick)||
       prior->tick==UINT64_MAX||f->tick.tick!=prior->tick+1||f->tick.scene!=prior->scene||f->tick.cut!=prior->cut||
       f->tick.time_ns<=prior->time_ns||seal<prior->time_ns||seal>f->tick.time_ns||
       ((!c->resident_active||f->seal_ns)&&f->seal_ns<f->tick.time_ns))
        return missing(c,"invalid continuity tick lineage",prior->tick,0);
    c->boundary_seen=1;
    /* The original scratch inspector may still inspect a linked source as
     * an independent root. It never acquires predecessor knowledge. */
    if(!c->lineage_attempt&&!c->normal_observed)return 1;
    if(!p->tick.tick||p->normal!=c->normal_observed||p->journal!=c->inspection_journal||!tick_exact(&p->tick,prior)||p->seal_ns!=seal||
       (p->mutation_epoch&&p->mutation_epoch!=o.u.continuity.mutation_epoch))
        return missing(c,"unverified continuity predecessor",o.u.continuity.previous.tick,0);
    c->linked=1;c->boundary_epoch=o.u.continuity.mutation_epoch;return 1;
}
static int begin(void *ctx,const DvrCmdFrame *frame){
    DvrStreamGl *c=ctx;if(c->active)return fail(c,"nested replay");c->active=1;c->tick=frame->tick;c->presented=0;
    if(errors(c))return fail(c,"initial GL error");
    if(!preflight_link(c,frame))return 0;
    if(c->linked)begin_linked(c);
    else if(!frame->tick.base_tick)reset(c);
    if(c->normal_observed){
        size_t first=c->linked?1:0;
        if(frame->tick.base_tick&&!c->linked)return fail(c,"missing verified normal continuity");
        if(((c->matches||c->writer_plan)&&(!c->linked_sample||!c->linked||(!c->sample_set&&!c->writer_plan)))||frame->event_count<=first||!frame->events)
            return fail(c,"missing independent observed root");
        const DvrCmdEvent *e=frame->events+first;DvrCmdObservation o;
        if(e->location.kind!=DVR_CMD_OBSERVATION||e->location.occurrence!=first+1||e->location.source||
           e->location.at.kind!=DVR_CMD_CURSOR_NONE||e->location.at.offset||e->location.at.segment||
           e->location.parent||e->location.flags||e->version.generation||e->size!=sizeof o||!frame->bytes||
           e->offset>frame->byte_count||e->size>frame->byte_count-e->offset)
            return fail(c,"missing independent observed root");
        memcpy(&o,frame->bytes+e->offset,sizeof o);
        if(o.kind!=DVR_CMD_OBS_REGISTRY_BEGIN||o.request||o.flags)
            return fail(c,"missing initial observed registry");
    }
    for(size_t i=0;i<frame->event_count;i++)if(frame->events[i].location.kind==DVR_CMD_OBSERVATION){
        if(!c->diagnostic||(frame->tick.base_tick&&!c->linked))return fail(c,"observed stream lacks verified base");
        c->obs.mode=1;c->obs.frame=frame;break;
    }
    for(unsigned i=0;i<c->nr;i++)c->res[i].selected_at=(DvrCmdLocation){0};
    return 1;
}
void dvr_stream_gl_output_release(DvrStreamGl *c,DvrStreamGlOutput *o){
    if(!c||!o)return;
    if(o->fence)G(DeleteSync)(o->fence);
    G(DeleteTextures)(2,o->texture);memset(o,0,sizeof *o);
}
int dvr_stream_gl_output_ready(DvrStreamGl *c,const DvrStreamGlOutput *o){
    if(!c||!o||!o->fence)return -1;
    GLenum r=G(ClientWaitSync)(o->fence,0,0);
    return r==0x911A||r==0x911C?1:r==0x911B?0:-1;
}
static int end(void *ctx,int success){
    DvrStreamGl *c=ctx;c->active=0;
    if(success&&!c->presented){success=0;fail(c,"missing present event");}
    if(success&&c->obs.issued_pending){success=0;fail(c,"unconsumed issued draw receipt");}
    if(success&&c->obs.instance_at_draw){success=0;fail(c,"unconsumed selected instance resource");}
    if(success&&(c->matches||c->writer_plan)&&!c->sample_applied){success=0;fail(c,"no admitted fractional substitution");}
    if(success&&c->sample_set&&!dvr_stream_semantic_replay_end(c->sample_set,&c->sample_replay)){
        success=0;fail(c,"scratch incomplete semantic inventory");
    }
    if(success&&c->writer_plan&&!dvr_stream_writer_plan_end(c->writer_plan)){
        success=0;fail(c,"scratch incomplete writer dependency closure");
    }
    if(c->resident_active){
        int history=dvr_stream_writer_history_end(c->writer_history,success,c->obs.frame?c->obs.frame->seal_ns:0);
        if(history<0){success=0;fail(c,"invalid original writer history");}
        if(history<=0||c->resident_advance){
            dvr_stream_gl_output_release(c,&c->staged);c->resident_advance=1;
        }
    }
    if(errors(c)){success=0;fail(c,"endpoint GL error");}
    if(c->diagnostic&&!c->normal_observed){
        if(success&&c->lineage_attempt&&c->obs.mode&&c->obs.registry==2){
            c->predecessor=(VerifiedPredecessor){.journal=c->inspection_journal,.tick=c->tick,.seal_ns=c->obs.frame->seal_ns,
                .max_generation=c->obs.max_generation,.color=c->obs.color,.depth=c->obs.depth,
                .target_ready=c->obs.target_ready,.depth_attached=c->obs.depth_attached,.mutation_epoch=c->boundary_epoch};
            c->diagnostic->retained_tick=c->tick.tick;
            /* The lease is released immediately by the caller. Keep only
             * private allocations and copied state, not frame pointers. */
            memset(&c->obs,0,sizeof c->obs);
        }else reset(c);
        return success;
    }
    if(success&&(!c->resident_active||!c->resident_advance)){c->staged.fence=G(FenceSync)(0x9117,0);if(!c->staged.fence){success=0;fail(c,"output fence");}else G(Flush)();}
    if(success&&c->normal_observed&&errors(c)){success=0;fail(c,"output fence GL error");}
    if(!success){dvr_stream_gl_output_release(c,&c->staged);reset(c);return 0;}
    if(!c->resident_active||!c->resident_advance){
        c->staged.tick=c->tick.tick;c->staged.scene=c->tick.scene;c->staged.cut=c->tick.cut;
        c->staged.alpha=(c->matches||c->writer_plan||c->resident_active)?c->sample_alpha:1.f;
        c->staged.previous_tick=(c->matches||c->writer_plan||c->resident_active)?c->sample_previous:0;
        c->staged.generation=++c->generation;
    }
    if(c->resident_active){++c->resident_audit.advanced;if(c->staged.fence)++c->resident_audit.raster_frames;}
    if(c->normal_observed&&!c->linked_sample){
        c->predecessor=(VerifiedPredecessor){.journal=c->inspection_journal,.tick=c->tick,.seal_ns=c->obs.frame->seal_ns,
            .max_generation=c->obs.max_generation,.color=c->obs.color,.depth=c->obs.depth,
            .target_ready=c->obs.target_ready,.depth_attached=c->obs.depth_attached,.mutation_epoch=c->boundary_epoch,.normal=1};
        memset(&c->obs,0,sizeof c->obs); /* no borrowed lease data */
    }
    return 1;
}
static const DvrStreamInterpreterOps replay_ops={.begin=begin,.event=event,.op=interpret,.end=end};
static const DvrStreamInterpreterOps resident_ops={.begin=begin,.event=event,.op=interpret,.end=end};
static DvrStreamFrameResult inspect(DvrStreamGl *c,const DvrCmdJournal *j,const DvrCmdLease *lease,
        size_t budget,DvrStreamWalkStats *stats,DvrStreamCandidateReport *report,int lineage){
    if(report)memset(report,0,sizeof *report);
    if(stats)memset(stats,0,sizeof *stats);
    if(!c||!report||!j||!lease||c->active||c->diagnostic||c->collector||c->matches||c->scratch_only||c->observed_endpoint_only||c->opt.require_observed||
        dvr_stream_interpreter_applied(c->interpreter))return DVR_STREAM_FRAME_BASE;
    if(!lineage&&c->lineage_only)return DVR_STREAM_FRAME_BASE;
    if(lineage)c->lineage_only=1;
    c->error=NULL;c->diagnostic=report;c->lineage_attempt=lineage;c->inspection_journal=j;
    DvrStreamFrameResult r=dvr_stream_interpreter_inspect_candidate(c->interpreter,j,lease,&replay_ops,c,budget,stats,&report->cursor);
    c->diagnostic=NULL;c->lineage_attempt=c->linked=c->boundary_seen=0;c->inspection_journal=NULL;c->boundary_epoch=0;
    /* Lease/base rejection occurs before begin/end; it must invalidate a
     * retained predecessor as decisively as an interpreter/read failure. */
    if(r!=DVR_STREAM_FRAME_OK&&lineage)reset(c);
    if(r!=DVR_STREAM_FRAME_OK&&!report->reason){
        report->reason=c->error?c->error:r==DVR_STREAM_FRAME_BASE?"not an independent candidate lease":
            r==DVR_STREAM_FRAME_WALK?"unproved command walk":"unproved journal event";
        report->dependency=report->cursor.key;
    }
    return r;
}
DvrStreamFrameResult dvr_stream_gl_inspect_candidate(DvrStreamGl *c,const DvrCmdJournal *j,const DvrCmdLease *lease,
        size_t budget,DvrStreamWalkStats *stats,DvrStreamCandidateReport *report){
    return inspect(c,j,lease,budget,stats,report,0);
}
DvrStreamFrameResult dvr_stream_gl_inspect_candidate_lineage(DvrStreamGl *c,const DvrCmdJournal *j,const DvrCmdLease *lease,
        size_t budget,DvrStreamWalkStats *stats,DvrStreamCandidateReport *report){
    return inspect(c,j,lease,budget,stats,report,1);
}
void dvr_stream_gl_candidate_lineage_reset(DvrStreamGl *c){
    if(c&&c->lineage_only&&!c->active&&!c->diagnostic){reset(c);dvr_stream_interpreter_invalidate(c->interpreter);}
}
DvrStreamFrameResult dvr_stream_gl_endpoint(DvrStreamGl *c,const DvrCmdJournal *j,const DvrCmdFrame *f,DvrStreamGlOutput *out,size_t budget,DvrStreamWalkStats *stats){
    if(c&&(c->lineage_only||(c->scratch_only&&!c->linked_sample)||(c->resident_owned&&!c->resident_active)))return DVR_STREAM_FRAME_BASE;
    if(!c||!out||out->texture[0]||out->texture[1]||out->fence)return DVR_STREAM_FRAME_BACKEND;
    c->error=NULL;
    /* A rejected candidate call must not convert a diagnostic executor
     * into a normal one, or establish any predecessor or output. */
    if(!f||f->flags){
        if(c->observed_endpoint_only||c->opt.require_observed)dvr_stream_gl_endpoint_invalidate(c);
        return DVR_STREAM_FRAME_BASE;
    }
    unsigned observed=c->opt.require_observed||c->observed_endpoint_only;
    if(f&&f->events)for(size_t i=0;i<f->event_count&&!observed;i++)observed=f->events[i].location.kind==DVR_CMD_OBSERVATION;
    DvrStreamCandidateReport report={0};DvrStreamFrameResult r;
    if(observed){
        c->normal_observed=c->observed_endpoint_only=1;c->diagnostic=&report;c->inspection_journal=j;
        r=dvr_stream_interpreter_apply_checked(c->interpreter,j,f,&replay_ops,c,budget,stats,&report.cursor);
        c->normal_observed=0;c->diagnostic=NULL;c->linked=c->boundary_seen=0;c->boundary_epoch=0;c->inspection_journal=NULL;
        if(r!=DVR_STREAM_FRAME_OK){reset(c);dvr_stream_interpreter_invalidate(c->interpreter);}
    }else r=dvr_stream_interpreter_apply(c->interpreter,j,f,&replay_ops,c,budget,stats);
    if(r==DVR_STREAM_FRAME_OK){*out=c->staged;memset(&c->staged,0,sizeof c->staged);}return r;
}
void dvr_stream_gl_endpoint_invalidate(DvrStreamGl *c){
    if(c&&c->resident_active)dvr_stream_gl_resident_cancel(c);
    if(c&&!c->active&&!c->diagnostic&&!c->lineage_only){reset(c);dvr_stream_interpreter_invalidate(c->interpreter);c->scratch_owner=NULL;dvr_stream_writer_history_reset(c->writer_history);}
}
static void resident_finished(DvrStreamGl *c){
    c->resident_active=c->resident_advance=c->normal_observed=0;
    c->diagnostic=NULL;c->inspection_journal=NULL;c->linked=c->boundary_seen=0;c->boundary_epoch=0;
    c->resident_frame=(DvrCmdFrame){0};
}
void dvr_stream_gl_resident_cancel(DvrStreamGl *c){
    if(!c||!c->resident_active)return;
    dvr_stream_interpreter_cancel_submission(c->interpreter,&resident_ops,c);
    resident_finished(c);
    dvr_stream_writer_history_reset(c->writer_history);
}
DvrStreamFrameResult dvr_stream_gl_resident_submit(DvrStreamGl *c,const DvrCmdJournal *j,const DvrCmdFrame *f,
        int final,float alpha,DvrStreamGlOutput *out,size_t budget){
    if(!c||!j||!f||!out||out->texture[0]||out->texture[1]||out->fence||!budget||
       c->scratch_only||c->lineage_only||c->collector||c->matches||c->writer_plan||!c->opt.require_observed||
       (!c->resident_owned&&c->observed_endpoint_only))return DVR_STREAM_FRAME_BASE;
    if(!c->resident_active){
        if(c->active||c->diagnostic)return DVR_STREAM_FRAME_BASE;
        c->error=NULL;
        if(!c->writer_history)c->writer_history=dvr_stream_writer_history_create(DVR_RIGID_MATCH_MAX*4);
        if(!c->writer_history)return DVR_STREAM_FRAME_BACKEND;
        c->resident_owned=1;
        int plan=dvr_stream_writer_history_begin(c->writer_history,j,f,alpha,&c->writer_plan_audit);
        if(plan<0){dvr_stream_gl_endpoint_invalidate(c);return DVR_STREAM_FRAME_BASE;}
        c->resident_active=1;c->resident_advance=!plan;c->sample_alpha=alpha;c->sample_previous=f->tick.base_tick;
        c->normal_observed=c->observed_endpoint_only=1;
        c->resident_report=(DvrStreamCandidateReport){0};c->diagnostic=&c->resident_report;c->inspection_journal=j;
    }else if(c->inspection_journal!=j||!tick_exact(&c->resident_frame.tick,&f->tick)||c->sample_alpha!=alpha){
        dvr_stream_gl_resident_cancel(c);dvr_stream_gl_endpoint_invalidate(c);return DVR_STREAM_FRAME_BASE;
    }
    c->resident_frame=*f;
    DvrStreamFrameResult result=dvr_stream_interpreter_submit_checked(c->interpreter,j,&c->resident_frame,final,
        &resident_ops,c,budget,NULL,&c->resident_report.cursor);
    if(result!=DVR_STREAM_FRAME_OK){
        dvr_stream_gl_resident_cancel(c);dvr_stream_gl_endpoint_invalidate(c);return result;
    }
    if(final){
        *out=c->staged;memset(&c->staged,0,sizeof c->staged);resident_finished(c);
    }
    return result;
}
DvrStreamFrameResult dvr_stream_gl_resident(DvrStreamGl *c,const DvrCmdJournal *j,const DvrCmdFrame *f,
        float alpha,DvrStreamGlOutput *out,size_t budget){
    return dvr_stream_gl_resident_submit(c,j,f,1,alpha,out,budget);
}
void dvr_stream_gl_resident_audit(const DvrStreamGl *c,DvrStreamResidentAudit *out){
    if(!c||!out)return;
#define ADD(field) out->field+=c->resident_audit.field
    ADD(advanced);ADD(raster_frames);ADD(raster_draws);ADD(skipped_draws);ADD(retained_blockers);ADD(dependency_rejections);
#undef ADD
}
DvrStreamFrameResult dvr_stream_gl_endpoint_collect(DvrStreamGl *c,const DvrCmdJournal *j,const DvrCmdFrame *f,DvrStreamGlOutput *out,size_t budget,DvrStreamWalkStats *stats,DvrStreamSemanticSet *set){
    if(!c||!j||!f||!set||c->collector||c->matches)return DVR_STREAM_FRAME_BACKEND;
    dvr_stream_semantic_begin(set,j,&f->tick);c->collector=set;
    DvrStreamFrameResult r=dvr_stream_gl_endpoint(c,j,f,out,budget,stats);
    c->collector=NULL;dvr_stream_semantic_end(set,r==DVR_STREAM_FRAME_OK);return r;
}
DvrStreamFrameResult dvr_stream_gl_endpoint_collect_observed(DvrStreamGl *c,const DvrCmdJournal *j,const DvrCmdFrame *f,
        DvrStreamGlOutput *out,size_t budget,DvrStreamWalkStats *stats,DvrStreamSemanticSet *set,
        const DvrStreamSemanticPassReceipt *p,unsigned np,const DvrStreamSemanticDrawReceipt *d,unsigned nd){
    if(!c||!j||!f||!set||c->collector||c->matches||c->scratch_only||(!c->opt.require_observed&&!c->observed_endpoint_only))return DVR_STREAM_FRAME_BASE;
    int valid=dvr_stream_semantic_begin_observed(set,j,f,p,np,d,nd);
    if(valid)c->collector=set;
    DvrStreamFrameResult r=dvr_stream_gl_endpoint(c,j,f,out,budget,stats);
    c->collector=NULL;dvr_stream_semantic_end(set,valid&&r==DVR_STREAM_FRAME_OK);return r;
}
DvrStreamFrameResult dvr_stream_gl_sample(DvrStreamGl *c,const DvrCmdJournal *j,const DvrCmdLease *lease,
        const DvrStreamGlMatches *m,float alpha,DvrStreamGlOutput *out,size_t budget,DvrStreamWalkStats *stats){
    if(!c||c->scratch_only||!lease||!m||!m->current_locations||!lease->previous||!lease->current||lease->held_after_loss||
       !m->np||!m->nc||m->np>DVR_RIGID_MATCH_MAX||m->nc>DVR_RIGID_MATCH_MAX||!isfinite(alpha)||alpha<0||alpha>=1||
       !isfinite(m->max_turn_rad)||m->max_turn_rad<0||!isfinite(m->max_translation)||m->max_translation<0||
       dvr_stream_interpreter_applied(c->interpreter))return DVR_STREAM_FRAME_BASE;
    const DvrCmdTick *p=&lease->previous->tick,*q=&lease->current->tick;
    if(q->base_tick||p->tick==UINT64_MAX||q->tick!=p->tick+1||p->scene!=q->scene||p->cut!=q->cut||
       p->time_ns>=q->time_ns)return DVR_STREAM_FRAME_BASE;
    DvrRigidMatchScratch *scratch=malloc(sizeof *scratch);uint32_t *map=malloc(m->nc*sizeof *map);
    if(!scratch||!map){free(scratch);free(map);return DVR_STREAM_FRAME_BACKEND;}
    if(!dvr_stream_match(m->previous,m->np,m->current,m->nc,scratch,map,NULL)){
        free(scratch);free(map);return DVR_STREAM_FRAME_BASE;
    }
    free(scratch);c->matches=m;c->match_map=map;c->sample_alpha=alpha;c->sample_previous=p->tick;c->sample_applied=0;
    DvrStreamFrameResult result=dvr_stream_gl_endpoint(c,j,lease->current,out,budget,stats);
    c->matches=NULL;c->match_map=NULL;free(map);
    dvr_stream_interpreter_invalidate(c->interpreter);reset(c);
    return result;
}
/* The scratch and ordinary executors have separate GL objects in the same
 * current context. Never copy undefined contents or borrow mutable images.
 * Copy only the proven full surface or exact proved subrectangles. */
static int scratch_copy_targets(DvrStreamGl *c,const DvrStreamGl *source,const DvrCmdFrame *current){
    if(source->ns>c->opt.max_surfaces)return 0;
    /* Only omit a predecessor copy for an exact whole-surface clear in
     * the prefix before any possible read. This prepass grants no pixel
     * authority: obs_clear must still execute and prove those contents. */
    unsigned char cleared[4096]={0};
    for(unsigned i=0;i<current->event_count;i++){
        const DvrCmdEvent *e=current->events+i;
        if(e->location.kind==DVR_CMD_PRESENT)break;
        if(e->location.kind!=DVR_CMD_OBSERVATION)continue;
        DvrCmdObservation o;
        if(e->size!=sizeof o||e->offset>current->byte_count||e->size>current->byte_count-e->offset)break;
        memcpy(&o,current->bytes+e->offset,sizeof o);
        if(o.kind==DVR_CMD_OBS_DRAW_ISSUED||o.kind==DVR_CMD_OBS_RTT||o.kind==DVR_CMD_OBS_TRANSFER||
           o.kind==DVR_CMD_OBS_COPY||o.kind==DVR_CMD_OBS_SCANOUT||o.kind==DVR_CMD_OBS_MISSING)break;
        if(o.kind!=DVR_CMD_OBS_CLEAR||!(o.flags&DVR_CMD_OBS_EXECUTED))continue;
        const DvrCmdSurfaceDesc *d=&o.u.surface.dst;
        for(unsigned k=0;k<source->ns;k++){
            const Target *t=source->targets+k;
            if(t->native_generation&&t->native_generation==d->generation&&t->key==d->key&&t->w==d->w&&
               t->h==d->h&&t->ph==d->physical_h&&t->fmt==d->fmt&&t->native_kind==d->kind&&!t->display)
                cleared[k]=1;
        }
    }
    unsigned old_ns=c->ns;
    for(unsigned i=source->ns;i<old_ns;i++)target_drop(c,&c->targets[i]);
    c->ns=source->ns;
    for(unsigned i=0;i<source->ns;i++){
        const Target *a=source->targets+i;Target *b=c->targets+i;
        /* Reuse private allocation only, never its previous fractional
         * pixels or proof. Exact predecessor metadata replaces all state. */
        if(i<old_ns&&(!a->native_generation||a->native_generation!=b->native_generation||
           a->key!=b->key||a->w!=b->w||a->h!=b->h||a->ph!=b->ph||a->fmt!=b->fmt||
           a->depth!=b->depth||a->display!=b->display||a->native_kind!=b->native_kind))target_drop(c,b);
        GLuint tex=b->tex,fbo=b->fbo;size_t gpu_bytes=b->gpu_bytes;
        *b=*a;b->tex=tex;b->fbo=fbo;b->gpu_bytes=gpu_bytes;
        if(cleared[i]){b->known=b->nrect=0;continue;}
        if(!a->key||(!a->known&&!a->nrect))continue;
        if(!a->native_generation||!a->tex||!a->fbo||a->nrect>sizeof a->rect/sizeof *a->rect||!observed_materialize(c,b))return 0;
        KnownRect full=rect_full(c,b);
        clear_masks(c);G(BindFramebuffer)(READ_FBO,a->fbo);G(BindFramebuffer)(DRAW_FBO,b->fbo);
        GLbitfield mask=a->depth?GL_DEPTH_BUFFER_BIT|GL_STENCIL_BUFFER_BIT:GL_COLOR_BUFFER_BIT;
        for(unsigned k=0;k<(a->known?1:a->nrect);k++){
            KnownRect r=a->known?full:a->rect[k];
            if(!rect_nonempty(r)||!rect_contains(full,r))return 0;
            G(BlitFramebuffer)(r.x0,r.y0,r.x1,r.y1,r.x0,r.y0,r.x1,r.y1,mask,GL_NEAREST);
        }
        if(errors(c))return 0;
    }
    return 1;
}
static int same_options(const DvrStreamGlOptions *a,const DvrStreamGlOptions *b){
    return a->scale==b->scale&&a->wide_rows==b->wide_rows&&a->scanout_mode==b->scanout_mode&&
        a->force_linear==b->force_linear&&a->h3d_flipv==b->h3d_flipv&&a->cull_flip==b->cull_flip&&
        a->keep_scanout==b->keep_scanout&&a->eft_frag_mask==b->eft_frag_mask&&a->polyofs_scale==b->polyofs_scale&&
        a->texture_lod_bias==b->texture_lod_bias;
}
static int exact_normal(const DvrStreamGl *c,const DvrCmdJournal *j,const DvrCmdFrame *f){
    if(!c||!j||!f||f->flags||c->active||c->diagnostic||c->scratch_only||c->resident_owned||!c->observed_endpoint_only||!c->predecessor.normal||
       c->predecessor.journal!=j||c->predecessor.seal_ns!=f->seal_ns||!tick_exact(&c->predecessor.tick,&f->tick))return 0;
    const DvrCmdTick *t=dvr_stream_interpreter_applied(c->interpreter);
    return t&&tick_exact(t,&f->tick);
}
void dvr_stream_gl_discard_linked_scratch(DvrStreamGl *c){
    if(c&&c->scratch_only&&!c->active&&!c->diagnostic&&!c->linked_sample){
        /* Only allocation residency survives. There is no applied tick,
         * selected resource, known pixel, or retained source lease. */
        withdraw_resources(c);
        for(unsigned i=0;i<c->ns;i++){
            Target *t=c->targets+i;t->known=t->nrect=t->valid=t->registry_seen=0;
        }
        reset_state(c);dvr_stream_interpreter_invalidate(c->interpreter);c->scratch_owner=NULL;
    }
}
int dvr_stream_gl_prepare_linked_scratch(DvrStreamGl *c,const DvrStreamGl *source,const DvrCmdJournal *j,const DvrCmdLease *lease){
    if(!c||!source||c==source||c->active||c->diagnostic||c->collector||c->matches||c->lineage_only||!c->opt.require_observed||
       (!c->scratch_only&&(c->observed_endpoint_only||dvr_stream_interpreter_applied(c->interpreter))))return 0;
    c->scratch_only=1;dvr_stream_gl_discard_linked_scratch(c);c->error=NULL;
    if(!lease||!lease->previous||!lease->current||!lease->previous_slot||!lease->current_slot||lease->held_after_loss||
       !exact_normal(source,j,lease->previous)||lease->current->flags||!same_options(&c->opt,&source->opt)||
       !dvr_cmd_can_apply(lease->current,&source->predecessor.tick)||!lease->current->tick.base_tick)return 0;
    if(c->scratch_storage_owner!=source||c->scratch_storage_journal!=j||
       c->scratch_storage_scene!=lease->current->tick.scene||c->scratch_storage_cut!=lease->current->tick.cut){
        reset(c);c->scratch_storage_owner=source;c->scratch_storage_journal=j;
        c->scratch_storage_scene=lease->current->tick.scene;c->scratch_storage_cut=lease->current->tick.cut;
    }
    c->predecessor=source->predecessor;
    DvrStreamCandidateReport report={0};c->diagnostic=&report;c->normal_observed=1;c->inspection_journal=j;
    int linked=preflight_link(c,lease->current)&&c->linked;
    c->diagnostic=NULL;c->normal_observed=0;c->inspection_journal=NULL;c->linked=c->boundary_seen=0;c->boundary_epoch=0;
    if(!linked||errors(c)||!scratch_copy_targets(c,source,lease->current)||!dvr_stream_interpreter_clone_observed_base(c->interpreter,source->interpreter)){
        reset(c);dvr_stream_interpreter_invalidate(c->interpreter);return fail(c,"unproved scratch predecessor clone");
    }
    c->state=source->state;c->closure=source->closure;c->np=source->np;memcpy(c->pending,source->pending,sizeof c->pending);
    c->light_env=source->light_env;memcpy(c->lights,source->lights,sizeof c->lights);c->light_in=source->light_in;
    memcpy(c->light_bound,source->light_bound,sizeof c->light_bound);
    /* Resources and token bindings MUST be reselected by the current strict
     * journal. Fog/light GPU LUT scratch textures are rebuilt on use. */
    c->scratch_owner=source;return 1;
}
DvrStreamFrameResult dvr_stream_gl_sample_observed(DvrStreamGl *c,const DvrStreamGl *normal,const DvrCmdJournal *j,
        const DvrCmdLease *lease,const DvrStreamSemanticSet *p,const DvrStreamSemanticSet *q,float turn,float translation,
        float alpha,DvrStreamGlOutput *out,size_t budget,DvrStreamWalkStats *stats){
    if(!c||!c->scratch_only||c->active||c->diagnostic||c->matches||c->writer_plan||c->linked_sample)return DVR_STREAM_FRAME_BASE;
    DvrStreamFrameResult result=DVR_STREAM_FRAME_BASE;DvrStreamSemanticMatches matches={0};
    DvrRigidMatchScratch *scratch=NULL;uint32_t *map=NULL;
    if(!normal||c->scratch_owner!=normal||!lease||!lease->previous||!lease->current||!lease->previous_slot||!lease->current_slot||
       lease->held_after_loss||!exact_normal(normal,j,lease->current)||!lease->current->tick.base_tick||
       c->predecessor.journal!=j||c->predecessor.seal_ns!=lease->previous->seal_ns||!tick_exact(&c->predecessor.tick,&lease->previous->tick)||
       !isfinite(alpha)||alpha<0||alpha>=1||!out||out->texture[0]||out->texture[1]||out->fence)goto done;
    c->writer_plan=dvr_stream_writer_plan(p,q,j,lease,turn,translation,alpha,&c->writer_plan_audit);
    if(c->writer_plan){
        c->sample_alpha=alpha;c->sample_previous=lease->previous->tick.tick;c->sample_applied=0;c->linked_sample=1;
        result=dvr_stream_gl_endpoint(c,j,lease->current,out,budget,stats);
        c->linked_sample=0;dvr_stream_writer_plan_release(c->writer_plan);c->writer_plan=NULL;goto done;
    }
    /* Once original writer evidence participates, a failed dependency plan
     * must not be bypassed by the older full-pass correspondence route. */
    if(dvr_stream_semantic_has_writer(p)||dvr_stream_semantic_has_writer(q))goto done;
    if(!dvr_stream_semantic_matches(p,q,j,lease,turn,translation,&matches))goto done;
    const DvrStreamGlMatches *m=&matches.view;
    scratch=malloc(sizeof *scratch);map=malloc(m->nc*sizeof *map);
    if(!scratch||!map){result=DVR_STREAM_FRAME_BACKEND;goto done;}
    if(!dvr_stream_match(m->previous,m->np,m->current,m->nc,scratch,map,NULL))goto done;
    c->matches=m;c->match_map=map;c->sample_alpha=alpha;c->sample_previous=lease->previous->tick.tick;c->sample_applied=0;
    c->sample_set=q;c->sample_replay=(DvrStreamSemanticReplay){0};c->linked_sample=1;
    result=dvr_stream_gl_endpoint(c,j,lease->current,out,budget,stats);
    c->matches=NULL;c->match_map=NULL;c->sample_set=NULL;c->linked_sample=0;
done:
    free(scratch);free(map);dvr_stream_semantic_matches_release(&matches);dvr_stream_gl_discard_linked_scratch(c);return result;
}
DvrStreamFrameResult dvr_stream_gl_sample_before_normal(DvrStreamGl *c,const DvrStreamGl *normal,const DvrCmdJournal *j,
        const DvrCmdLease *lease,const DvrStreamSemanticSet *p,DvrStreamSemanticSet *q,
        const DvrStreamSemanticPassReceipt *passes,unsigned np,const DvrStreamSemanticDrawReceipt *draws,unsigned nd,
        float turn,float translation,float alpha,DvrStreamGlOutput *out,size_t budget,DvrStreamWriterAudit *audit){
    if(!c||c->active||c->diagnostic||c->collector||c->matches||c->writer_plan||c->linked_sample||!lease||
       !lease->previous||!lease->current||!lease->previous_slot||!lease->current_slot||lease->held_after_loss||
       !exact_normal(normal,j,lease->previous)||!out||out->texture[0]||out->texture[1]||out->fence||!budget||p==q)
        return DVR_STREAM_FRAME_BASE;
    if(!dvr_stream_semantic_begin_observed(q,j,lease->current,passes,np,draws,nd))return DVR_STREAM_FRAME_BASE;
    DvrStreamWriterPlan *plan=dvr_stream_writer_propose(p,q,j,lease,turn,translation,alpha,&c->writer_plan_audit);
    if(!plan)return DVR_STREAM_FRAME_BASE;
    if(audit)++audit->clone_attempts;
    DvrStreamFrameResult result=DVR_STREAM_FRAME_BASE;
    if(dvr_stream_gl_prepare_linked_scratch(c,normal,j,lease)){
        if(audit){++audit->cloned;++audit->sample_attempts;}
        c->writer_plan=plan;c->sample_alpha=alpha;c->sample_previous=lease->previous->tick.tick;c->sample_applied=0;c->linked_sample=1;
        result=dvr_stream_gl_endpoint(c,j,lease->current,out,budget,NULL);
        c->linked_sample=0;c->writer_plan=NULL;
        if(result==DVR_STREAM_FRAME_OK&&audit)++audit->sample_rasters;
    }
    dvr_stream_writer_plan_release(plan);dvr_stream_gl_discard_linked_scratch(c);return result;
}
const char *dvr_stream_gl_error(const DvrStreamGl *c){return c&&c->error?c->error:"";}
void dvr_stream_gl_audit_writer_pair(DvrStreamGl *c,const DvrCmdJournal *j,const DvrCmdLease *lease,
        const DvrStreamSemanticSet *p,const DvrStreamSemanticSet *q,float turn,float translation,float alpha){
    if(!c||!p||!q||!lease||!lease->previous||!lease->current||c->active||c->writer_plan||
       !dvr_stream_semantic_has_writer(p)||!dvr_stream_semantic_has_writer(q))return;
    DvrStreamWriterPlan *plan=dvr_stream_writer_plan(p,q,j,lease,turn,translation,alpha,&c->writer_plan_audit);
    dvr_stream_writer_plan_release(plan);
}
void dvr_stream_gl_writer_plan_audit(const DvrStreamGl *c,DvrStreamWriterPlanAudit *a){
    if(!c||!a)return;
    a->pairs+=c->writer_plan_audit.pairs;a->pair_rejected+=c->writer_plan_audit.pair_rejected;
    a->allocation_failed+=c->writer_plan_audit.allocation_failed;a->groups+=c->writer_plan_audit.groups;
    a->matched_operations+=c->writer_plan_audit.matched_operations;
    a->unmatched_operations+=c->writer_plan_audit.unmatched_operations;
    a->camera_matched+=c->writer_plan_audit.camera_matched;
    a->camera_admitted+=c->writer_plan_audit.camera_admitted;
    for(unsigned i=0;i<DVR_WRITER_REJECT_COUNT;i++)a->outcome[i]+=c->writer_plan_audit.outcome[i];
}
DvrStreamGl *dvr_stream_gl_create(void *(*get_proc)(const char *),const DvrStreamGlOptions *o){
    if(!get_proc||!o||!o->scale||o->scale>8||o->wide_rows<400||o->wide_rows>800||!o->max_resources||o->max_resources>32768||!o->max_surfaces||o->max_surfaces>4096||!o->max_resource_bytes||!isfinite(o->polyofs_scale)||o->polyofs_scale<=0||!isfinite(o->texture_lod_bias))return NULL;
    DvrStreamGl *c=calloc(1,sizeof *c);if(!c)return NULL;c->opt=*o;
#define LOAD(r,n,a) c->gl.p_##n=(r(GLPCS *)a)get_proc(#n);if(!c->gl.p_##n){free(c);return NULL;}
    GL_FUNCS(LOAD) EXTRA(LOAD)
#undef LOAD
    c->interpreter=dvr_stream_interpreter_create(32768);c->res=calloc(o->max_resources,sizeof *c->res);c->textures=calloc(o->max_resources,sizeof *c->textures);c->targets=calloc(o->max_surfaces,sizeof *c->targets);
    if(!c->interpreter||!c->res||!c->textures||!c->targets){dvr_stream_gl_destroy(c);return NULL;}
    G(GenVertexArrays)(1,&c->vao);G(GenFramebuffers)(1,&c->combined);G(GenFramebuffers)(1,&c->scan_fbo);G(GenSamplers)(4,c->samplers);
    c->scan=link_program(c,scan_vs,scan_fs);if(!c->vao||!c->combined||!c->scan_fbo||!c->scan||!c->samplers[0]||!c->samplers[1]||!c->samplers[2]||!c->samplers[3]||errors(c)){dvr_stream_gl_destroy(c);return NULL;}
    G(UseProgram)(c->scan);G(Uniform1i)(loc(c,c->scan,"img"),0);c->scan_rot=loc(c,c->scan,"rot");return c;
}
void dvr_stream_gl_destroy(DvrStreamGl *c){
    if(!c)return;
    reset(c);dvr_stream_gl_output_release(c,&c->staged);
    dvr_stream_writer_history_destroy(c->writer_history);
    for(unsigned p=0;p<RPROG_COUNT;p++)for(unsigned v=0;v<RENDER_PROG_VARIANTS;v++)if(c->program[p][v].name)G(DeleteProgram)(c->program[p][v].name);
    if(c->scan)G(DeleteProgram)(c->scan);
    if(c->depth_proof_program)G(DeleteProgram)(c->depth_proof_program);
    if(c->depth_proof_query)G(DeleteQueries)(1,&c->depth_proof_query);
    if(c->vao)G(DeleteVertexArrays)(1,&c->vao);
    if(c->combined)G(DeleteFramebuffers)(1,&c->combined);
    if(c->scan_fbo)G(DeleteFramebuffers)(1,&c->scan_fbo);
    G(DeleteSamplers)(4,c->samplers);if(c->fog)G(DeleteTextures)(1,&c->fog);if(c->light)G(DeleteTextures)(1,&c->light);
    dvr_stream_interpreter_destroy(c->interpreter);free(c->res);free(c->textures);free(c->targets);free(c);
}
