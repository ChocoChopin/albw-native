/* Retained native command journal -> independent actual GL -> LCD compositor.
 * Software EGL only; no game, headset, native window or native GL context. */
#include "../dvr_stream_gl.h"
#include "../dvr_stream_semantics.h"
#include "../dvr_stream_inventory.h"
#include "../dvr_command_payloads.h"
#include "../dvr_command_source.h"
#include "../../platform/dvr_desktop_composite.h"
#include "../../platform/dvr_desktop_endpoint.h"
#include "../../platform/gl.h"
#include <EGL/egl.h>
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void *proc(const char *n){return (void*)eglGetProcAddress(n);}
static void (*finish)(void);
static void (*genfbo)(GLsizei,GLuint*);
static void (*bindfbo)(GLenum,GLuint);
static void (*attach)(GLenum,GLenum,GLenum,GLuint,GLint);
static GLenum (*status)(GLenum);
static void (*readpixel)(GLint,GLint,GLsizei,GLsizei,GLenum,GLenum,void*);
static void (*gen)(GLsizei,GLuint*);
static void (*bind)(GLenum,GLuint);
static void (*image)(GLenum,GLint,GLint,GLsizei,GLsizei,GLint,GLenum,GLenum,const void*);
static void (*deltex)(GLsizei,const GLuint*);
static void (*delfbo)(GLsizei,const GLuint*);
static GLuint fbo;

static void check(GLuint tex,int x,int y,unsigned r,unsigned g,unsigned b){
    unsigned char p[4]={0};bindfbo(GL_FRAMEBUFFER,fbo);
    attach(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,tex,0);
    assert(status(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE);
    readpixel(x,y,1,1,GL_RGBA,GL_UNSIGNED_BYTE,p);
    if(p[0]!=r||p[1]!=g||p[2]!=b||p[3]!=255){
        fprintf(stderr,"pixel (%d,%d) got %u %u %u %u expected %u %u %u 255\n",x,y,p[0],p[1],p[2],p[3],r,g,b);
        assert(0);
    }
}
static void event(DvrCmdJournal *j,unsigned kind,unsigned occ,const void *data,size_t n){
    assert(dvr_cmd_append(j,(DvrCmdLocation){.kind=kind,.occurrence=occ},data,n,DVR_CMD_NO_REF));
}
/* This fixture explicitly owns immutable resource identity across ticks.
 * A new version, even with the same source address, is not interchangeable. */
static int retain_versions;
static struct {unsigned kind;uint64_t source;DvrCmdRef ref;size_t n;unsigned char data[sizeof(DvrCmdH3dLayout)];} retained[8];
static void release_versions(DvrCmdJournal *j){
    for(unsigned k=0;k<8;k++)if(retained[k].ref.generation)assert(dvr_cmd_version_release(j,retained[k].ref));
    memset(retained,0,sizeof retained);retain_versions=0;
}
static void resource(DvrCmdJournal *j,unsigned occ,unsigned offset,DvrCmdResourceBinding b,const void *data,size_t n){
    b.bytes=n;DvrCmdRef ref=DVR_CMD_NO_REF;
    if(retain_versions){
        unsigned k=0;while(k<8&&retained[k].ref.generation&&(retained[k].kind!=b.kind||retained[k].source!=b.source))++k;
        assert(k<8&&n<=sizeof retained[k].data);
        if(retained[k].ref.generation){assert(retained[k].n==n&&!memcmp(retained[k].data,data,n));ref=retained[k].ref;}
        else{ref=dvr_cmd_version_copy(j,DVR_CMD_V_RESOURCE,b.source,data,n);retained[k].kind=b.kind;retained[k].source=b.source;retained[k].ref=ref;retained[k].n=n;memcpy(retained[k].data,data,n);}
    }else ref=dvr_cmd_version_copy(j,DVR_CMD_V_RESOURCE,b.source,data,n);
    assert(ref.generation);
    assert(dvr_cmd_append(j,(DvrCmdLocation){.kind=DVR_CMD_RESOURCE,.occurrence=occ,.source=b.source,.at={DVR_CMD_CURSOR_RAW,0,offset}},&b,sizeof b,ref));
    if(!retain_versions)assert(dvr_cmd_version_release(j,ref));
}
static void rows(ROp *o,unsigned start,unsigned count,const float *v){
    *o=(ROp){.type=ROP_VS_FLOAT,.unit=count,.u.vsf.reg=start};memcpy(o->u.vsf.v,v,count*4*sizeof(float));
}
static void h3d_regs(float vs[96*4],float tx,int mode){
    memset(vs,0,96*4*sizeof(float));vs[7*4]=1;vs[21*4+1]=vs[21*4+3]=1;
    vs[25*4]=vs[26*4+1]=vs[27*4+2]=1;vs[25*4+3]=tx;
    vs[90*4]=vs[91*4+1]=vs[92*4+2]=1;
    vs[86*4]=vs[87*4+1]=vs[88*4+2]=vs[89*4+3]=1;
    if(mode==2){
        vs[25*4+3]=tx*.5f;
        vs[28*4]=vs[29*4+1]=vs[30*4+2]=1;vs[28*4+3]=tx*1.5f;
        vs[8*4]=vs[8*4+3]=1;
        vs[11*4+3]=tx<0?.125f:.625f;vs[12*4+3]=.5f;
    }
}
static void frame(DvrCmdJournal *j,unsigned tick,int h3d,int independent,float tx,int missing){
    assert(dvr_cmd_begin(j,(DvrCmdTick){.tick=tick,.base_tick=independent?0:tick-1,.scene=1,.cut=1,.time_ns=tick*100}));
    if(independent){
        DvrCmdGraphicsRequest q={.kind=DVR_CMD_REQ_DISPLAY_REGISTER,.u.display={.addr=0x300000,.bytes=240*400*4,.w=240,.h=400,.fmt=RFMT_RGBA8}};
        event(j,DVR_CMD_REQUEST,1,&q,sizeof q);
    }
    DvrCmdGraphicsRequest q={.kind=DVR_CMD_REQ_FILL,.u.fill={.start={0x100000,0x200000},.size={240*400*4,240*400*4},.value={0x000000ff,0x00ffffff},.bits={32,32}}};
    event(j,DVR_CMD_REQUEST,2,&q,sizeof q);
    ROp ops[16];unsigned n=0;
    ops[n++]=(ROp){.type=ROP_TARGET,.u.target={.color=0x100000,.depth=0x200000,.w=240,.h=400,.cfmt=RFMT_RGBA8,.dfmt=RDEPTH_D24S8,.has_color=1,.has_depth=1}};
    ops[n++]=(ROp){.type=ROP_VIEWPORT,.u.rect={.w=240,.h=400}};
    ops[n++]=(ROp){.type=ROP_FRAG,.u.frag={.depth_test=1,.depth_write=1,.depth_func=4,.color_mask=15,.depth_far=1}};
    static const float xyz[]={-.5f,-.5f,-.5f, .5f,-.5f,-.5f, 0,.5f,-.5f};
    static const float skinned[]={-.5f,-.5f,-.5f,0,1,.5f,.5f, .5f,-.5f,-.5f,0,1,.5f,.5f, 0,.5f,-.5f,0,1,.5f,.5f};
    if(h3d){
        unsigned variant=h3d==2?H3D_VARIANT(H3D_SKIN_S2,H3D_LIGHT_NL,2):H3D_VARIANT(H3D_SKIN_RS,H3D_LIGHT_NL,3);
        ops[n++]=(ROp){.type=ROP_EXT,.u.ext={.kind=H3D_PROGRAM,.a=variant}};
        float vs[96*4];h3d_regs(vs,tx,h3d);
        rows(&ops[n++],6,3,vs+6*4);rows(&ops[n++],21,1,vs+21*4);
        rows(&ops[n++],25,h3d==2?6:3,vs+25*4);rows(&ops[n++],86,7,vs+86*4);
        if(h3d==2){
            rows(&ops[n++],10,3,vs+10*4);
            ops[n++]=(ROp){.type=ROP_VS_BOOL,.u.vsb.mask=1u<<9};
            /* A nearest non-mip sampler reads only level zero even if the
             * native texture cache has been requested with three levels. */
            ops[n++]=(ROp){.type=ROP_TEXUNIT,.u.tex={.addr=0x800000,.w=4,.h=1,.fmt=TEXFMT_RGBA8,.max_level=2}};
            ops[n++]=(ROp){.type=ROP_TEXCONFIG,.u.texcfg.enable_mask=1};
            ROp tev={.type=ROP_TEV};for(unsigned k=0;k<6;k++)tev.u.tev.stage[k].src_rgb[0]=tev.u.tev.stage[k].src_a[0]=k?15:3;
            ops[n++]=tev;
        }
        ops[n++]=(ROp){.type=ROP_EXT,.u.ext={.kind=H3D_VTX,.ptr=0x600000}};
        ops[n++]=(ROp){.type=ROP_EXT,.flags=1,.u.ext={.kind=H3D_DRAW,.a=0x700000,.b=3,.c=RPRIM_TRIANGLES}};
    }else{
        ops[n++]=(ROp){.type=ROP_PROGRAM,.u.program.id=RPROG_CLIP};
        ops[n++]=(ROp){.type=ROP_ATTRIB,.unit=0,.u.attrib={.ptr=0x500000,.stride=12,.type=RATTR_FLOAT,.count=3}};
        ops[n++]=(ROp){.type=ROP_ATTRIB,.unit=1,.u.attrib.konst={1,0,0,1}};
        ops[n++]=(ROp){.type=ROP_DRAW,.u.draw={.count=3,.prim=RPRIM_TRIANGLES}};
    }
    uint32_t raw[32];for(unsigned i=0;i<n;i++){raw[2*i]=tick*32+i+1;raw[2*i+1]=RENDER_MARK;}
    assert(dvr_cmd_append(j,(DvrCmdLocation){.kind=DVR_CMD_RANGE,.source=0x400000,.occurrence=3,.at={DVR_CMD_CURSOR_RAW,0,0}},raw,n*8,DVR_CMD_NO_REF));
    for(unsigned i=0;i<n;i++){
        DvrCmdRef ref=dvr_cmd_version_copy(j,DVR_CMD_V_TOKEN,raw[i*2],&ops[i],dvr_cmd_token_size(&ops[i]));assert(ref.generation);
        assert(dvr_cmd_append(j,(DvrCmdLocation){.kind=DVR_CMD_TOKEN,.source=raw[i*2],.occurrence=3,.at={DVR_CMD_CURSOR_RAW,0,i*8}},NULL,0,ref));
        assert(dvr_cmd_version_release(j,ref));
        if(h3d&&ops[i].type==ROP_EXT&&ops[i].u.ext.kind==H3D_VTX){
            DvrCmdH3dLayout layout={.addr=0x500000,.stride=12,.nattr=1,.nbuffers=1,.attr={{.reg=0,.type=RATTR_FLOAT,.comps=3}}};
            if(h3d==2){
                layout.nattr=4;layout.stride=28;
                layout.attr[1]=(H3dAttr){.reg=4,.fixed=1,.comps=2};
                layout.attr[2]=(H3dAttr){.reg=7,.type=RATTR_FLOAT,.comps=2,.offset=12};
                layout.attr[3]=(H3dAttr){.reg=8,.type=RATTR_FLOAT,.comps=2,.offset=20};
            }
            resource(j,3,i*8,(DvrCmdResourceBinding){.kind=DVR_CMD_RES_H3D_LAYOUT,.source=0x600000},&layout,sizeof layout);
        }
        if(i==n-1&&!missing){
            if(h3d){
                static const unsigned char ix[]={0,1,2};
                resource(j,3,i*8,(DvrCmdResourceBinding){.kind=DVR_CMD_RES_VERTEX,.source=0x500000,.u.buffer={.layout=0x600000,.element_count=3,.stride=h3d==2?28:12}},h3d==2?skinned:xyz,h3d==2?sizeof skinned:sizeof xyz);
                resource(j,3,i*8,(DvrCmdResourceBinding){.kind=DVR_CMD_RES_INDEX,.source=0x700000,.u.buffer={.layout=0x600000,.element_count=3,.stride=1}},ix,sizeof ix);
                if(h3d==2){
                    const unsigned char rgba[]={255,0,0,255,0,255,0,255,0,0,255,255,255,255,0,255};
                    resource(j,3,i*8,(DvrCmdResourceBinding){.kind=DVR_CMD_RES_TEXTURE_LEVEL,.source=0x800000,
                        .u.texture={.base=0x800000,.w=4,.h=1,.level_w=4,.level_h=1,.fmt=TEXFMT_RGBA8,.levels=3,.encoding=DVR_CMD_TEX_RGBA8}},rgba,sizeof rgba);
                }
            }else resource(j,3,i*8,(DvrCmdResourceBinding){.kind=DVR_CMD_RES_STREAM,.source=0x500000},xyz,sizeof xyz);
        }
        if(i==n-1&&missing&&h3d){
            DvrCmdResourceBinding b={.kind=DVR_CMD_RES_INDEX,.source=0x700000,.bytes=3,.u.buffer={.layout=0x600000,.element_count=3,.stride=1}};
            assert(dvr_cmd_append(j,(DvrCmdLocation){.kind=DVR_CMD_UNBIND,.occurrence=3,.source=b.source,.at={DVR_CMD_CURSOR_RAW,0,i*8}},&b,sizeof b,DVR_CMD_NO_REF));
        }
    }
    q=(DvrCmdGraphicsRequest){.kind=DVR_CMD_REQ_TRANSFER,.u.transfer={.src=0x100000,.dst=0x300000,.sw=240,.sh=400,.dw=240,.dh=400,.sfmt=RFMT_RGBA8,.dfmt=RFMT_RGBA8}};
    event(j,DVR_CMD_REQUEST,4,&q,sizeof q);
    DvrCmdPresent p={.display={0x300000,0},.valid_mask=1,.clear={{0,0,0,1},{0,0,1,1}}};
    event(j,DVR_CMD_PRESENT,5,&p,sizeof p);assert(dvr_cmd_commit(j,tick*100+1));
}
static int scope(void *ctx,const DvrCmdLocation *loc,DvrStreamSemanticScope *out){
    (void)ctx;
    if(loc->occurrence!=3||loc->source!=0x400000||loc->at.kind!=DVR_CMD_CURSOR_RAW)return 0;
    *out=(DvrStreamSemanticScope){.id={.lifetime=1,.pass=1,.submesh=1,.owner=1,.mesh=1,.kind=1},.palette_layout=1,.world_eligible=1};
    return 1;
}
static DvrStreamGlOutput output_collect(DvrStreamGl *c,DvrCmdJournal *j,DvrStreamSemanticSet *set){
    DvrCmdLease lease=DVR_CMD_LEASE_INIT;assert(dvr_cmd_acquire(j,&lease));
    DvrStreamGlOutput o={0};DvrStreamWalkStats st={0};
    DvrStreamFrameResult r=set?dvr_stream_gl_endpoint_collect(c,j,lease.current,&o,100,&st,set):dvr_stream_gl_endpoint(c,j,lease.current,&o,100,&st);
    if(r!=DVR_STREAM_FRAME_OK)fprintf(stderr,"stream result=%d: %s ops=%zu\n",r,dvr_stream_gl_error(c),st.ops);
    assert(r==DVR_STREAM_FRAME_OK);dvr_cmd_release(j,&lease);
    finish(); /* fixture readback only; production readiness is nonblocking */
    assert(dvr_stream_gl_output_ready(c,&o)==1&&o.alpha==1.f);
    assert(o.width[0]==400&&o.height[0]==240&&o.width[1]==320&&o.height[1]==240);
    return o;
}
static DvrStreamGlOutput output(DvrStreamGl *c,DvrCmdJournal *j){return output_collect(c,j,NULL);}
enum { C_COMPLETE,C_PROGRAM,C_CLEAR,C_GEOMETRY,C_DISPLAY,C_TOKEN,C_SCISSOR,C_BONE,C_PRETARGET_FILL };
/* All state needed by this small shader is explicitly established. Removing
 * one source dependency must report its first read at the original cursor. */
static unsigned candidate(DvrCmdJournal *j,unsigned tick,unsigned omit){
    assert(dvr_cmd_begin(j,(DvrCmdTick){.tick=tick,.scene=1,.cut=1,.time_ns=tick*100}));
    if(omit!=C_DISPLAY){DvrCmdGraphicsRequest q={.kind=DVR_CMD_REQ_DISPLAY_REGISTER,.u.display={.addr=0x300000,.bytes=240*400*4,.w=240,.h=400,.fmt=RFMT_RGBA8}};
        event(j,DVR_CMD_REQUEST,1,&q,sizeof q);}
    DvrCmdGraphicsRequest fill={.kind=DVR_CMD_REQ_FILL,.u.fill={.start={0x100000},.size={240*400*4},.value={0x000000ff},.bits={32}}};
    if(omit==C_PRETARGET_FILL)event(j,DVR_CMD_REQUEST,2,&fill,sizeof fill);
    ROp target={.type=ROP_TARGET,.u.target={.color=0x100000,.w=240,.h=400,.cfmt=RFMT_RGBA8,.has_color=1}};
    uint32_t initial[]={tick*32,RENDER_MARK};
    assert(dvr_cmd_append(j,(DvrCmdLocation){.kind=DVR_CMD_RANGE,.source=0x410000,.occurrence=6,.at={DVR_CMD_CURSOR_RAW,0,0}},initial,sizeof initial,DVR_CMD_NO_REF));
    DvrCmdRef first=dvr_cmd_version_copy(j,DVR_CMD_V_TOKEN,initial[0],&target,dvr_cmd_token_size(&target));assert(first.generation);
    assert(dvr_cmd_append(j,(DvrCmdLocation){.kind=DVR_CMD_TOKEN,.source=initial[0],.occurrence=6,.at={DVR_CMD_CURSOR_RAW,0,0}},NULL,0,first));
    assert(dvr_cmd_version_release(j,first));
    if(omit!=C_CLEAR&&omit!=C_PRETARGET_FILL)event(j,DVR_CMD_REQUEST,2,&fill,sizeof fill);
    ROp ops[24];unsigned n=0;
    ops[n++]=(ROp){.type=ROP_VIEWPORT,.u.rect={.w=240,.h=400}};
    if(omit!=C_SCISSOR)ops[n++]=(ROp){.type=ROP_SCISSOR};
    ops[n++]=(ROp){.type=ROP_FRAG,.u.frag={.color_mask=15,.depth_far=1}};
    ops[n++]=(ROp){.type=ROP_TEXCONFIG};
    ROp tev={.type=ROP_TEV};for(unsigned k=0;k<6;k++)tev.u.tev.stage[k].src_rgb[0]=tev.u.tev.stage[k].src_a[0]=k?15:0;
    ops[n++]=tev;
    if(omit==C_BONE){
        ops[n++]=(ROp){.type=ROP_EXT,.u.ext={.kind=H3D_PROGRAM,.a=H3D_VARIANT(H3D_SKIN_RS,H3D_LIGHT_NL,3)}};
        ops[n++]=(ROp){.type=ROP_VS_BOOL};ops[n++]=(ROp){.type=ROP_FOG,.flags=RFOG_MODE};
        ops[n++]=(ROp){.type=ROP_EXT,.u.ext={.kind=H3D_DVR_BATCH}};
        float vs[96*4];h3d_regs(vs,0,1);
        rows(&ops[n++],6,3,vs+6*4);rows(&ops[n++],21,1,vs+21*4);rows(&ops[n++],86,7,vs+86*4);
        FLEnv env={0};ops[n]=(ROp){.type=ROP_FL,.u.fl.kind=FL_ENV};memcpy(ops[n++].u.fl.data,&env,sizeof env);
        ops[n++]=(ROp){.type=ROP_EXT,.u.ext={.kind=H3D_VTX,.ptr=0x600000}};
        ops[n++]=(ROp){.type=ROP_EXT,.flags=1,.u.ext={.kind=H3D_DRAW,.a=0x700000,.b=3,.c=RPRIM_TRIANGLES}};
    }else{
        if(omit!=C_PROGRAM)ops[n++]=(ROp){.type=ROP_PROGRAM,.u.program.id=RPROG_CLIP};
        ops[n++]=(ROp){.type=ROP_ATTRIB,.unit=0,.u.attrib={.ptr=0x500000,.stride=12,.type=RATTR_FLOAT,.count=3}};
        ops[n++]=(ROp){.type=ROP_ATTRIB,.unit=1,.u.attrib.konst={1,0,0,1}};
        ops[n++]=(ROp){.type=ROP_ATTRIB,.unit=2,.u.attrib.konst={0,0,0,1}};
        ops[n++]=(ROp){.type=ROP_DRAW,.u.draw={.count=3,.prim=RPRIM_TRIANGLES}};
    }
    uint32_t raw[48];for(unsigned i=0;i<n;i++){raw[2*i]=tick*32+i+1;raw[2*i+1]=RENDER_MARK;}
    assert(dvr_cmd_append(j,(DvrCmdLocation){.kind=DVR_CMD_RANGE,.source=0x400000,.occurrence=3,.at={DVR_CMD_CURSOR_RAW,0,0}},raw,n*8,DVR_CMD_NO_REF));
    static const float xyz[]={-.5f,-.5f,-.5f,.5f,-.5f,-.5f,0,.5f,-.5f};
    for(unsigned i=0;i<n;i++){
        if(omit==C_TOKEN&&i==n-1)continue;
        DvrCmdRef ref=dvr_cmd_version_copy(j,DVR_CMD_V_TOKEN,raw[2*i],&ops[i],dvr_cmd_token_size(&ops[i]));assert(ref.generation);
        assert(dvr_cmd_append(j,(DvrCmdLocation){.kind=DVR_CMD_TOKEN,.source=raw[2*i],.occurrence=3,.at={DVR_CMD_CURSOR_RAW,0,i*8}},NULL,0,ref));
        assert(dvr_cmd_version_release(j,ref));
        if(omit==C_BONE&&ops[i].type==ROP_EXT&&ops[i].u.ext.kind==H3D_VTX){
            DvrCmdH3dLayout layout={.addr=0x500000,.stride=12,.nattr=1,.nbuffers=1,.attr={{.reg=0,.type=RATTR_FLOAT,.comps=3}}};
            resource(j,3,i*8,(DvrCmdResourceBinding){.kind=DVR_CMD_RES_H3D_LAYOUT,.source=0x600000},&layout,sizeof layout);}
        if(i==n-1&&omit!=C_GEOMETRY){
            if(omit==C_BONE){static const unsigned char ix[]={0,1,2};
                resource(j,3,i*8,(DvrCmdResourceBinding){.kind=DVR_CMD_RES_VERTEX,.source=0x500000,.u.buffer={.layout=0x600000,.element_count=3,.stride=12}},xyz,sizeof xyz);
                resource(j,3,i*8,(DvrCmdResourceBinding){.kind=DVR_CMD_RES_INDEX,.source=0x700000,.u.buffer={.layout=0x600000,.element_count=3,.stride=1}},ix,sizeof ix);
            }else resource(j,3,i*8,(DvrCmdResourceBinding){.kind=DVR_CMD_RES_STREAM,.source=0x500000},xyz,sizeof xyz);
        }
    }
    DvrCmdGraphicsRequest q={.kind=DVR_CMD_REQ_TRANSFER,.u.transfer={.src=0x100000,.dst=0x300000,.sw=240,.sh=400,.dw=240,.dh=400,.sfmt=RFMT_RGBA8,.dfmt=RFMT_RGBA8}};
    event(j,DVR_CMD_REQUEST,4,&q,sizeof q);
    DvrCmdPresent p={.display={0x300000,0},.valid_mask=1,.clear={{0,0,0,1},{0,0,1,1}}};
    event(j,DVR_CMD_PRESENT,5,&p,sizeof p);assert(dvr_cmd_commit_candidate(j,tick*100+1));
    return (n-1)*8;
}
static void candidate_test(void){
    DvrCmdJournal *j=dvr_cmd_create((DvrCmdLimits){128,65536,256,1<<20});assert(j);
    DvrStreamGl *c=dvr_stream_gl_create(proc,&(DvrStreamGlOptions){.scale=1,.wide_rows=400,.max_resources=128,.max_surfaces=16,.max_resource_bytes=64<<20,.polyofs_scale=1});assert(c);
    const char *why[]={NULL,"unknown vertex program","unknown color attachment contents","missing generic vertex span","unknown transfer destination classification","unproved command walk","unknown viewport/scissor","unknown vertex uniform row","unknown color attachment contents"};
    for(unsigned k=0;k<=C_PRETARGET_FILL;k++){
        unsigned off=candidate(j,k+1,k);DvrCmdLease l=DVR_CMD_LEASE_INIT;
        assert(!dvr_cmd_acquire(j,&l)&&dvr_cmd_acquire_candidate(j,&l));
        DvrStreamCandidateReport r={0};DvrStreamWalkStats st={0};DvrStreamGlOutput o={0};
        assert(dvr_stream_gl_endpoint(c,j,l.current,&o,100,&st)==DVR_STREAM_FRAME_BASE&&!o.fence&&!o.texture[0]);
        DvrStreamFrameResult result=dvr_stream_gl_inspect_candidate(c,j,&l,100,&st,&r);
        if(k==C_COMPLETE){assert(result==DVR_STREAM_FRAME_OK&&!r.reason&&r.draws_checked==1&&r.presents_checked==1);}
        else{
            if(result==DVR_STREAM_FRAME_OK||!r.reason||strcmp(r.reason,why[k]))fprintf(stderr,"candidate %u: result=%d reason=%s dep=%llx detail=%u occurrence=%llu offset=%u\n",k,result,r.reason?r.reason:"none",(unsigned long long)r.dependency,r.detail,(unsigned long long)r.cursor.location.occurrence,r.cursor.location.at.offset);
            assert(result!=DVR_STREAM_FRAME_OK&&r.reason&&!strcmp(r.reason,why[k]));
            if(k==C_DISPLAY){assert(r.cursor.location.occurrence==4&&r.dependency==0x300000&&r.draws_checked==1);}
            else{assert(r.cursor.location.occurrence==3&&r.cursor.location.at.kind==DVR_CMD_CURSOR_RAW&&r.cursor.location.at.offset==off&&r.draws_checked==0);}
            if(k==C_CLEAR||k==C_PRETARGET_FILL)assert(r.dependency==0x100000);
            if(k==C_GEOMETRY)assert(r.dependency==0x500000);
            if(k==C_BONE)assert(r.detail==25);
            if(k==C_TOKEN)assert(r.cursor.walk==DVR_STREAM_WALK_MISSING_MARKER&&r.dependency==(k+1)*32+off/8+1);
        }
        assert(dvr_stream_gl_endpoint(c,j,l.current,&o,100,&st)==DVR_STREAM_FRAME_BASE&&!o.fence&&!o.texture[0]);
        dvr_cmd_release(j,&l);
    }
    dvr_stream_gl_destroy(c);assert(dvr_cmd_destroy(j));
    puts("candidate-only diagnostic: explicit complete fixture and eight first-read failures PASS");
}

/* Exercise the actual native source bridge (range ownership, marker
 * definitions, original resource cursor, request ordering and sealing),
 * rather than assembling a second consumer-side journal representation. */
static unsigned source_token;
static void source_ops(DvrCmdSource *s,const ROp *ops,unsigned n){
    uint32_t raw[64];assert(n&&n<=32);
    for(unsigned i=0;i<n;i++){raw[2*i]=++source_token;raw[2*i+1]=RENDER_MARK;}
    dvr_cmd_source_raw(s,0x410000,raw,n*8);
    for(unsigned i=0;i<n;i++){
        dvr_cmd_source_raw_word(s,i*8,1,raw[2*i]);
        dvr_cmd_source_marker(s,i*8,raw[2*i],raw[2*i],ops+i);
        if(ops[i].type==ROP_DRAW){
            static const float xyz[]={-.5f,-.5f,-.5f,.5f,-.5f,-.5f,0,.5f,-.5f};
            DvrCmdResourceBinding b={.kind=DVR_CMD_RES_STREAM,.source=0x500000,.bytes=sizeof xyz};
            DvrCmdJournal *j=dvr_cmd_source_journal(s);
            DvrCmdRef ref=dvr_cmd_version_copy(j,DVR_CMD_V_RESOURCE,b.source,xyz,sizeof xyz);assert(ref.generation);
            dvr_cmd_source_resource(s,&b,b.source,ref);assert(dvr_cmd_version_release(j,ref));
        }
    }
    dvr_cmd_source_leave(s);
}
static void source_select(DvrCmdSource *s,uint64_t addr,unsigned w,unsigned h){
    ROp op={.type=ROP_TARGET,.u.target={.color=addr,.w=w,.h=h,.cfmt=RFMT_RGBA8,.has_color=1}};
    source_ops(s,&op,1);
}
static void source_fill(DvrCmdSource *s,uint64_t addr,uint32_t bytes,uint32_t value){
    DvrCmdGraphicsRequest q={.kind=DVR_CMD_REQ_FILL,.u.fill={.start={addr},.size={bytes},.value={value},.bits={32}}};
    dvr_cmd_source_request(s,&q);
}
static void source_display(DvrCmdSource *s,uint64_t addr){
    DvrCmdGraphicsRequest q={.kind=DVR_CMD_REQ_DISPLAY_REGISTER,.u.display={.addr=addr,.bytes=240*400*4,.w=240,.h=400,.fmt=RFMT_RGBA8}};
    dvr_cmd_source_request(s,&q);
}
static void source_transfer(DvrCmdSource *s,unsigned sw){
    DvrCmdGraphicsRequest q={.kind=DVR_CMD_REQ_TRANSFER,.u.transfer={.src=0x100000,.dst=0x300000,.sw=sw,.sh=400,.dw=240,.dh=400,.sfmt=RFMT_RGBA8,.dfmt=RFMT_RGBA8}};
    dvr_cmd_source_request(s,&q);
}
static void source_textured(DvrCmdSource *s,uint64_t addr,unsigned type){
    ROp ops[]={
        {.type=ROP_VIEWPORT,.u.rect={.w=240,.h=400}},
        {.type=ROP_SCISSOR},
        {.type=ROP_FRAG,.u.frag={.color_mask=15,.depth_far=1}},
        {.type=ROP_TEXUNIT,.u.tex={.addr=addr,.w=8,.h=8,.fmt=TEXFMT_RGBA8,.type=type}},
        {.type=ROP_TEXCONFIG,.u.texcfg.enable_mask=1},
        {.type=ROP_TEV},
        {.type=ROP_PROGRAM,.u.program.id=RPROG_CLIP},
        {.type=ROP_ATTRIB,.unit=0,.u.attrib={.ptr=0x500000,.stride=12,.type=RATTR_FLOAT,.count=3}},
        {.type=ROP_ATTRIB,.unit=1,.u.attrib.konst={1,1,1,1}},
        {.type=ROP_ATTRIB,.unit=2,.u.attrib.konst={.5f,.5f,0,1}},
        {.type=ROP_DRAW,.u.draw={.count=3,.prim=RPRIM_TRIANGLES}}
    };
    for(unsigned k=0;k<6;k++)ops[5].u.tev.stage[k].src_rgb[0]=ops[5].u.tev.stage[k].src_a[0]=k?15:3;
    source_ops(s,ops,sizeof ops/sizeof *ops);
}
static void surface_dependency_test(void){
    DvrCmdSource *s=dvr_cmd_source_create((DvrCmdLimits){128,65536,256,1<<20},1024);assert(s);
    DvrCmdJournal *j=dvr_cmd_source_journal(s);
    DvrStreamGlOptions opt={.scale=1,.wide_rows=400,.max_resources=128,.max_surfaces=16,.max_resource_bytes=64<<20,.polyofs_scale=1};
    DvrStreamGl *c=dvr_stream_gl_create(proc,&opt),*diagnostic=dvr_stream_gl_create(proc,&opt);assert(c&&diagnostic);
    DvrCmdPresent p={.display={0x300000,0},.valid_mask=1,.clear={{0,0,0,1},{0,0,0,1}}};
    assert(dvr_cmd_source_begin(s,(DvrCmdTick){.tick=1,.scene=1,.cut=1,.time_ns=100}));
    source_display(s,0x300000);source_select(s,0x100000,240,400);
    source_fill(s,0x100000,240*400*4,0xff0000ff);source_transfer(s,240);
    source_display(s,0x300000); /* invalidates scanout, not the old image */
    source_fill(s,0x100000,240*400*4,0x00ff00ff);source_transfer(s,120);
    assert(dvr_cmd_source_finish(s,&p,101,1));
    DvrStreamGlOutput first=output(c,j);
    check(first.texture[0],200,60,0,255,0);check(first.texture[0],200,180,255,0,0);
    /* A producer's structural completeness claim cannot restore a discarded
     * surface allocation. Native reshape does not perform a startup clear. */
    assert(dvr_cmd_source_begin(s,(DvrCmdTick){.tick=2,.scene=1,.cut=1,.time_ns=200}));
    source_display(s,0x300000);source_select(s,0x100000,240,400);
    source_fill(s,0x100000,240*400*4,0xff0000ff);
    source_select(s,0x100000,120,400);source_select(s,0x100000,240,400);
    source_transfer(s,240);assert(dvr_cmd_source_finish(s,&p,201,1));
    DvrCmdLease l=DVR_CMD_LEASE_INIT;DvrStreamGlOutput rejected={0};DvrStreamWalkStats st={0};
    assert(dvr_cmd_acquire(j,&l));
    assert(dvr_stream_gl_endpoint(c,j,l.current,&rejected,100,&st)!=DVR_STREAM_FRAME_OK&&!rejected.fence&&!rejected.texture[0]);
    assert(!strcmp(dvr_stream_gl_error(c),"unknown transfer source contents"));dvr_cmd_release(j,&l);
    check(first.texture[0],200,60,0,255,0);check(first.texture[0],200,180,255,0,0);
    /* Exact native render-to-texture selection ignores the texture-unit
     * dimensions. The source is red, with no uploaded memory texture. */
    assert(dvr_cmd_source_begin(s,(DvrCmdTick){.tick=3,.scene=1,.cut=1,.time_ns=300}));
    source_display(s,0x300000);source_select(s,0x200000,4,4);
    source_fill(s,0x200000,4*4*4,0xff0000ff);source_select(s,0x100000,240,400);
    source_fill(s,0x100000,240*400*4,0x000000ff);source_textured(s,0x200000,0);
    source_transfer(s,240);assert(dvr_cmd_source_finish(s,&p,301,1));
    DvrStreamGlOutput sampled=output(c,j);
    check(sampled.texture[0],200,120,255,0,0);check(sampled.texture[0],10,10,0,0,0);
    /* A too-small block copy of an observed surface never reads its pixels.
     * The diagnostic may complete, but its candidate is still inadmissible. */
    p.valid_mask=0;
    assert(dvr_cmd_source_begin(s,(DvrCmdTick){.tick=4,.scene=1,.cut=1,.time_ns=400}));
    source_select(s,0x100000,240,400);
    DvrCmdGraphicsRequest q={.kind=DVR_CMD_REQ_COPY,.u.copy={.src=0x100000,.dst=0x300000,.size=32}};
    dvr_cmd_source_request(s,&q);assert(dvr_cmd_source_finish_candidate(s,&p,401));
    DvrStreamCandidateReport r={0};assert(dvr_cmd_acquire_candidate(j,&l));
    assert(dvr_stream_gl_inspect_candidate(diagnostic,j,&l,100,&st,&r)==DVR_STREAM_FRAME_OK&&!r.reason&&r.presents_checked==1);
    assert(dvr_stream_gl_endpoint(diagnostic,j,l.current,&rejected,100,&st)==DVR_STREAM_FRAME_BASE);dvr_cmd_release(j,&l);
    /* Ambiguous feedback and a cube sampler with no new binding are reads of
     * unproved native state. Report the actual draw cursor, never admit. */
    for(unsigned i=0;i<2;i++){
        unsigned tick=5+i;
        assert(dvr_cmd_source_begin(s,(DvrCmdTick){.tick=tick,.scene=1,.cut=1,.time_ns=tick*100}));
        source_select(s,0x100000,240,400);source_fill(s,0x100000,240*400*4,0x000000ff);
        source_textured(s,i?0:0x100000,i?1:0);assert(dvr_cmd_source_finish_candidate(s,&p,tick*100+1));
        assert(dvr_cmd_acquire_candidate(j,&l));
        assert(dvr_stream_gl_inspect_candidate(diagnostic,j,&l,100,&st,&r)!=DVR_STREAM_FRAME_OK);
        assert(r.reason&&!strcmp(r.reason,i?"unproved retained cube binding":"unproved render-target feedback"));
        assert(r.cursor.location.at.kind==DVR_CMD_CURSOR_RAW&&r.cursor.location.at.offset==80&&r.draws_checked==0);
        dvr_cmd_release(j,&l);
    }
    dvr_stream_gl_output_release(c,&sampled);dvr_stream_gl_output_release(c,&first);
    dvr_stream_gl_destroy(diagnostic);dvr_stream_gl_destroy(c);assert(dvr_cmd_source_destroy(s));
    puts("actual source bridge -> GL: preserved display pixels, reshape rejection, exact RTT selection, no-op copy and unknown binding cursor PASS");
}

/* The actual shader's dynamic row selector is derived from retained input
 * bytes, not from a guessed pool size. Index 1 must not poison index 2. */
static void dynamic_uniform_test(void){
    DvrCmdJournal *j=dvr_cmd_create((DvrCmdLimits){128,65536,256,1<<20});assert(j);
    DvrStreamGlOptions opt={.scale=1,.wide_rows=400,.max_resources=64,.max_surfaces=8,.max_resource_bytes=64<<20,.polyofs_scale=1};
    DvrStreamGl *c=dvr_stream_gl_create(proc,&opt);assert(c);
    for(unsigned mode=0;mode<6;mode++){
        unsigned tick=mode+1,font=mode<4,omit=mode==1||mode==5;
        assert(dvr_cmd_begin(j,(DvrCmdTick){.tick=tick,.scene=1,.cut=1,.time_ns=tick*100}));
        DvrCmdGraphicsRequest f={.kind=DVR_CMD_REQ_FILL,.u.fill={.start={0x100000},.size={240*400*4},.value={0x000000ff},.bits={32}}};
        ROp t={.type=ROP_TARGET,.u.target={.color=0x100000,.w=240,.h=400,.cfmt=RFMT_RGBA8,.has_color=1}};
        uint32_t raw0[]={1,RENDER_MARK};
        assert(dvr_cmd_append(j,(DvrCmdLocation){.kind=DVR_CMD_RANGE,.source=0x400000,.occurrence=1,.at={DVR_CMD_CURSOR_RAW,0,0}},raw0,sizeof raw0,DVR_CMD_NO_REF));
        DvrCmdRef ref=dvr_cmd_version_copy(j,DVR_CMD_V_TOKEN,1,&t,dvr_cmd_token_size(&t));assert(ref.generation);
        assert(dvr_cmd_append(j,(DvrCmdLocation){.kind=DVR_CMD_TOKEN,.source=1,.occurrence=1,.at={DVR_CMD_CURSOR_RAW,0,0}},NULL,0,ref));assert(dvr_cmd_version_release(j,ref));
        event(j,DVR_CMD_REQUEST,2,&f,sizeof f);
        ROp ops[32];unsigned n=0;
        ops[n++]=(ROp){.type=ROP_VIEWPORT,.u.rect={.w=240,.h=400}};
        ops[n++]=(ROp){.type=ROP_SCISSOR};
        ops[n++]=(ROp){.type=ROP_FRAG,.u.frag={.color_mask=15,.depth_far=1}};
        ops[n++]=(ROp){.type=ROP_TEXCONFIG,.u.texcfg={.enable_mask=font&&mode?4:0,.tex2_from_tc1=font&&mode==2}};
        if(font&&mode)ops[n++]=(ROp){.type=ROP_TEXUNIT,.unit=2};
        ROp tev={.type=ROP_TEV};for(unsigned i=1;i<6;i++)tev.u.tev.stage[i].src_rgb[0]=tev.u.tev.stage[i].src_a[0]=15;
        ops[n++]=tev;
        ops[n++]=(ROp){.type=ROP_PROGRAM,.u.program.id=font?RPROG_FONT_RECT:RPROG_EFT};
        ops[n++]=(ROp){.type=ROP_VS_BOOL,.u.vsb.mask=font?0:16};
        if(!font)ops[n++]=(ROp){.type=ROP_FOG,.flags=RFOG_MODE};
        ops[n++]=(ROp){.type=ROP_ATTRIB,.unit=0,.u.attrib={.ptr=0x500000,.stride=16,.type=RATTR_FLOAT,.count=4}};
        ops[n++]=(ROp){.type=ROP_ATTRIB,.unit=1,.u.attrib.konst={0,0,0,1}};
        ops[n++]=(ROp){.type=ROP_ATTRIB,.unit=2,.u.attrib.konst={1,1,1,1}};
        float vs[96*4]={0};
        if(font){
            /* Slot 2 selects pool modelview0, geometry3, texcoords4..6.
             * c10 and unrelated pool rows deliberately not written. */
            vs[0*4+3]=vs[1*4+2]=vs[2*4+1]=vs[3*4]=1;
            vs[11*4]=1;vs[11*4+1]=4;vs[11*4+2]=3;
            vs[32*4+3]=vs[33*4+2]=vs[34*4+1]=1;
            vs[35*4+3]=vs[35*4+2]=1;
            rows(&ops[n++],0,5,vs);rows(&ops[n++],11,1,vs+44);
            rows(&ops[n++],32,mode==3?7:6,vs+128);
        }else{
            /* Effect instance offset 20: only its particle block and
             * emitter/camera rows are known, never instance zero. */
            vs[21*4]=vs[21*4+1]=vs[21*4+2]=vs[21*4+3]=1;
            vs[22*4]=vs[22*4+1]=1;
            vs[82*4]=vs[82*4+1]=vs[82*4+2]=vs[82*4+3]=1;
            vs[86*4]=vs[87*4+1]=vs[88*4+2]=vs[89*4+3]=1;
            vs[90*4]=vs[91*4+1]=vs[92*4+2]=1;
            rows(&ops[n++],21,omit?9:10,vs+84);rows(&ops[n++],82,11,vs+328);
        }
        ops[n++]=(ROp){.type=ROP_DRAW,.u.draw={.first=1,.count=3,.prim=RPRIM_TRIANGLES}};
        uint32_t raw[64];for(unsigned i=0;i<n;i++){raw[2*i]=2+i;raw[2*i+1]=RENDER_MARK;}
        assert(dvr_cmd_append(j,(DvrCmdLocation){.kind=DVR_CMD_RANGE,.source=0x410000,.occurrence=3,.at={DVR_CMD_CURSOR_RAW,0,0}},raw,n*8,DVR_CMD_NO_REF));
        for(unsigned i=0;i<n;i++){
            ref=dvr_cmd_version_copy(j,DVR_CMD_V_TOKEN,raw[2*i],&ops[i],dvr_cmd_token_size(&ops[i]));assert(ref.generation);
            assert(dvr_cmd_append(j,(DvrCmdLocation){.kind=DVR_CMD_TOKEN,.source=raw[2*i],.occurrence=3,.at={DVR_CMD_CURSOR_RAW,0,i*8}},NULL,0,ref));assert(dvr_cmd_version_release(j,ref));
        }
        const float fv[]={1,0,0,0, 2,0,0,0, 2,0,1,0, 2,0,1,-1};
        const float ev[]={0,0,10,1, -.5f,-.5f,20,1, .5f,-.5f,20,1, 0,.5f,20,1};
        resource(j,3,(n-1)*8,(DvrCmdResourceBinding){.kind=DVR_CMD_RES_STREAM,.source=0x500000},font?fv:ev,sizeof fv);
        DvrCmdPresent p={0};event(j,DVR_CMD_PRESENT,4,&p,sizeof p);assert(dvr_cmd_commit_candidate(j,tick*100+1));
        DvrCmdLease l=DVR_CMD_LEASE_INIT;assert(dvr_cmd_acquire_candidate(j,&l));
        DvrStreamWalkStats st={0};DvrStreamCandidateReport r={0};
        DvrStreamFrameResult result=dvr_stream_gl_inspect_candidate(c,j,&l,100,&st,&r);
        if(!omit){if(result!=DVR_STREAM_FRAME_OK)fprintf(stderr,"dynamic shader %u: %s row=%u\n",mode,r.reason,r.detail);assert(result==DVR_STREAM_FRAME_OK&&r.draws_checked==1);}
        else{assert(result!=DVR_STREAM_FRAME_OK&&r.reason&&!strcmp(r.reason,"unknown vertex uniform row"));assert(r.detail==(font?38:30)&&r.cursor.location.at.offset==(n-1)*8&&!r.draws_checked);}
        dvr_cmd_release(j,&l);
    }
    dvr_stream_gl_destroy(c);assert(dvr_cmd_destroy(j));
    puts("actual font and instanced effect dynamic register read sets PASS");
}
static DvrCmdSurfaceDesc observed_desc(uint64_t key,uint64_t gen,unsigned kind){
    return (DvrCmdSurfaceDesc){.key=key,.generation=gen,.bytes=240*400*4,.w=240,.h=400,.physical_h=400,.fmt=RFMT_RGBA8,.scale=1,.kind=kind,
        .flags=kind==DVR_CMD_SURF_DISPLAY_REG?0:DVR_CMD_SURF_READY};
}
static void obs(DvrCmdSource *s,DvrCmdObservation o,uint64_t key){dvr_cmd_source_observation(s,&o,key);}
static void obs_end(DvrCmdSource *s,uint64_t req,unsigned kind){
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_REQUEST_END,.request=req,.u.surface.value=kind},0);
}
static DvrCmdObservation issued_draw_observation(uint64_t req,const ROp *op){
    return (DvrCmdObservation){.kind=DVR_CMD_OBS_DRAW_ISSUED,.flags=DVR_CMD_OBS_EXECUTED,.request=req,
        .u.draw=dvr_cmd_draw_shape(op)};
}
static void observed_registry(DvrCmdSource *s,DvrCmdSurfaceDesc a,DvrCmdSurfaceDesc d,DvrCmdSurfaceDesc img){
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_REGISTRY_BEGIN,.u.surface={.count=1,.value=1}},0);
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_SURFACE,.u.surface.dst=a},a.key);
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_SURFACE,.u.surface={.src=img,.dst=d}},d.key);
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_TARGET,.flags=DVR_CMD_OBS_EXECUTED,.u.surface.src=a},a.key);
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_REGISTRY_END},0);
}
static void observed_fill_value(DvrCmdSource *s,DvrCmdSurfaceDesc a,uint32_t value){
    DvrCmdGraphicsRequest q={.kind=DVR_CMD_REQ_FILL,.u.fill={.start={a.key},.size={(uint32_t)a.bytes},.value={value},.bits={32}}};
    uint64_t req=dvr_cmd_source_request(s,&q);assert(req);
    DvrCmdObservation o={.kind=DVR_CMD_OBS_CLEAR,.flags=DVR_CMD_OBS_EXECUTED|DVR_CMD_OBS_CLEAR_RANGE,.request=req,
        .u.surface={.dst=a,.start=a.key,.end=a.key+a.bytes,.value=q.u.fill.value[0],.bits=32,.count=1}};
    obs(s,o,a.key);o.kind=DVR_CMD_OBS_FILL_END;o.flags=0;o.u.surface.dst=(DvrCmdSurfaceDesc){0};obs(s,o,a.key);obs_end(s,req,q.kind);
}
static void observed_fill(DvrCmdSource *s,DvrCmdSurfaceDesc a){observed_fill_value(s,a,0xff0000ff);}
static void observed_transfer(DvrCmdSource *s,DvrCmdSurfaceDesc a,DvrCmdSurfaceDesc img,unsigned w,int end){
    DvrCmdGraphicsRequest q={.kind=DVR_CMD_REQ_TRANSFER,.u.transfer={.src=a.key,.dst=img.key,.sw=w,.sh=a.h,.dw=img.w,.dh=img.h,.sfmt=RFMT_RGBA8,.dfmt=RFMT_RGBA8}};
    uint64_t req=dvr_cmd_source_request(s,&q);assert(req);img.flags|=DVR_CMD_SURF_VALID;
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_TRANSFER,.flags=DVR_CMD_OBS_EXECUTED|DVR_CMD_OBS_POST_CLEAR|(w==img.w?DVR_CMD_OBS_FULL_DST:0),.request=req,
        .u.surface={.src=a,.dst=img,.start=a.key,.end=img.key,.src_rect={0,0,w,a.h},.dst_rect={0,0,w,img.h},.post_clear_rect={0,0,w,a.h}}},a.key);
    if(end)obs_end(s,req,q.kind);
}
static void (*real_scissor)(GLint,GLint,GLsizei,GLsizei);
static int32_t issued_scissor[4];static unsigned scissor_calls;
static void record_scissor(GLint x,GLint y,GLsizei w,GLsizei h){
    issued_scissor[0]=x;issued_scissor[1]=y;issued_scissor[2]=w;issued_scissor[3]=h;++scissor_calls;
    real_scissor(x,y,w,h);
}
static void *scissor_proc(const char *n){
    if(strcmp(n,"glScissor"))return proc(n);
    real_scissor=(__typeof__(real_scissor))proc(n);assert(real_scissor);return (void*)record_scissor;
}
/* Native fractional-wide receipt: independently rounded blit height=2,
 * issued post-clear height=1. Exercise the actual private GL dispatch. */
static void observed_fractional_clear_test(void){
    DvrCmdSource *s=dvr_cmd_source_create((DvrCmdLimits){128,65536,256,1<<20},1024);assert(s);
    DvrCmdJournal *j=dvr_cmd_source_journal(s);
    DvrStreamGl *c=dvr_stream_gl_create(scissor_proc,&(DvrStreamGlOptions){.scale=1,.wide_rows=427,.max_resources=64,.max_surfaces=16,.max_resource_bytes=64<<20,.polyofs_scale=1});assert(c);
    DvrCmdSurfaceDesc a=observed_desc(0x100000,1,DVR_CMD_SURF_COLOR),d=observed_desc(0x300000,2,DVR_CMD_SURF_DISPLAY_REG),img=observed_desc(d.key,3,DVR_CMD_SURF_DISPLAY_IMAGE);
    a.physical_h=427;d.h=d.physical_h=img.h=img.physical_h=1;d.bytes=img.bytes=240*4;
    for(unsigned k=0;k<2;k++){
        assert(dvr_cmd_source_begin(s,(DvrCmdTick){.tick=k+1,.scene=1,.cut=1,.time_ns=(k+1)*100}));
        observed_registry(s,a,d,img);observed_fill(s,a);
        DvrCmdGraphicsRequest q={.kind=DVR_CMD_REQ_TRANSFER,.u.transfer={.src=a.key,.dst=img.key,.sw=240,.sh=1,.dw=240,.dh=1,.sfmt=RFMT_RGBA8,.dfmt=RFMT_RGBA8}};
        uint64_t req=dvr_cmd_source_request(s,&q);assert(req);DvrCmdSurfaceDesc shown=img;shown.flags|=DVR_CMD_SURF_VALID;
        obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_TRANSFER,.flags=DVR_CMD_OBS_EXECUTED|DVR_CMD_OBS_POST_CLEAR|DVR_CMD_OBS_FULL_DST,.request=req,
            .u.surface={.src=a,.dst=shown,.start=a.key,.end=img.key,.src_rect={0,425,240,427},.dst_rect={0,0,240,1},.post_clear_rect={0,425,240,k?3:1}}},a.key);
        obs_end(s,req,q.kind);DvrCmdPresent p={0};assert(dvr_cmd_source_finish_candidate(s,&p,(k+1)*100+1));
        DvrCmdLease l=DVR_CMD_LEASE_INIT;assert(dvr_cmd_acquire_candidate(j,&l));DvrStreamCandidateReport r={0};DvrStreamWalkStats st={0};
        scissor_calls=0;DvrStreamFrameResult res=dvr_stream_gl_inspect_candidate(c,j,&l,100,&st,&r);
        if(!k){if(res!=DVR_STREAM_FRAME_OK)fprintf(stderr,"fractional scissor: %s\n",r.reason);assert(res==DVR_STREAM_FRAME_OK&&scissor_calls==1&&!memcmp(issued_scissor,(int32_t[]){0,425,240,1},sizeof issued_scissor));}
        else assert(res!=DVR_STREAM_FRAME_OK&&r.reason&&!strcmp(r.reason,"observed post-clear rectangle mismatch")&&!scissor_calls);
        dvr_cmd_release(j,&l);
    }
    dvr_stream_gl_destroy(c);assert(dvr_cmd_source_destroy(s));puts("actual fractional wide post-clear GL scissor receipt PASS");
}
/* Real producer source bridge, not synthetic consumer state. Registry
 * metadata alone never establishes any pixel; only issued operations do. */
static void observation_test(void){
    DvrCmdSource *s=dvr_cmd_source_create((DvrCmdLimits){128,65536,256,1<<20},1024);assert(s);
    DvrCmdJournal *j=dvr_cmd_source_journal(s);DvrStreamGl *c=dvr_stream_gl_create(proc,&(DvrStreamGlOptions){.scale=1,.wide_rows=400,.max_resources=64,.max_surfaces=16,.max_resource_bytes=64<<20,.polyofs_scale=1});assert(c);
    DvrCmdSurfaceDesc a=observed_desc(0x100000,1,DVR_CMD_SURF_COLOR),d=observed_desc(0x300000,2,DVR_CMD_SURF_DISPLAY_REG),img=observed_desc(d.key,3,DVR_CMD_SURF_DISPLAY_IMAGE);
    const char *expected[]={NULL,"unknown observed blit source contents","unknown observed scanout contents","observed request association","unknown blit allocation generation","native selected resource generation unknown",NULL};
    for(unsigned mode=0;mode<7;mode++){
        unsigned tick=mode+1;assert(dvr_cmd_source_begin(s,(DvrCmdTick){.tick=tick,.scene=1,.cut=1,.time_ns=tick*100}));
        observed_registry(s,a,d,img);
        if(mode!=1)observed_fill(s,a);
        if(mode==5){
            ROp op={.type=ROP_VIEWPORT,.u.rect={.w=240,.h=400}};uint32_t raw[]={++source_token,RENDER_MARK};
            DvrCmdGraphicsRequest q={.kind=DVR_CMD_REQ_COMMAND,.u.command={.addr=0x410000,.size=sizeof raw}};
            uint64_t req=dvr_cmd_source_request(s,&q);assert(req);dvr_cmd_source_raw(s,q.u.command.addr,raw,sizeof raw);
            dvr_cmd_source_raw_word(s,0,1,raw[0]);dvr_cmd_source_marker(s,0,raw[0],raw[0],&op);
            obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_MISSING,.request=req,.u.missing={.reason=DVR_CMD_MISSING_SELECTED_RESOURCE,.binding={.kind=DVR_CMD_RES_VERTEX,.source=0x800000}}},0x800000);
            dvr_cmd_source_leave(s);obs_end(s,req,q.kind);
        }
        if(mode==6)observed_transfer(s,a,img,120,1);
        DvrCmdSurfaceDesc src=a;if(mode==4)src.generation=99;
        observed_transfer(s,src,img,mode==2?120:240,mode!=3);
        DvrCmdSurfaceDesc shown=d;shown.flags=DVR_CMD_SURF_VALID;
        obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_SCANOUT,.flags=DVR_CMD_OBS_EXECUTED,.u.surface={.src=img,.dst=shown,.start=d.key,.slot=0,.count=2,.value=1}},d.key);
        DvrCmdPresent p={.display={d.key},.valid_mask=1};assert(dvr_cmd_source_finish_candidate(s,&p,tick*100+1));
        DvrCmdLease l=DVR_CMD_LEASE_INIT;assert(dvr_cmd_acquire_candidate(j,&l));DvrStreamCandidateReport r={0};DvrStreamWalkStats st={0};
        DvrStreamFrameResult result=dvr_stream_gl_inspect_candidate(c,j,&l,100,&st,&r);
        if(!expected[mode]){if(result!=DVR_STREAM_FRAME_OK)fprintf(stderr,"observation %u: %s key=%llx detail=%u\n",mode,r.reason,(unsigned long long)r.dependency,r.detail);assert(result==DVR_STREAM_FRAME_OK&&r.presents_checked==1);}
        else{if(!r.reason||strcmp(r.reason,expected[mode]))fprintf(stderr,"observation %u: %s expected %s\n",mode,r.reason,expected[mode]);assert(result!=DVR_STREAM_FRAME_OK&&r.reason&&!strcmp(r.reason,expected[mode])&&!r.presents_checked);}
        if(mode==5)assert(r.cursor.location.at.kind==DVR_CMD_CURSOR_RAW&&r.cursor.location.at.offset==0&&r.dependency==0x800000&&r.detail==DVR_CMD_RES_VERTEX);
        DvrStreamGlOutput o={0};assert(dvr_stream_gl_endpoint(c,j,l.current,&o,100,&st)==DVR_STREAM_FRAME_BASE&&!o.fence&&!o.texture[0]);dvr_cmd_release(j,&l);
    }
    dvr_stream_gl_destroy(c);assert(dvr_cmd_source_destroy(s));puts("actual observed registry, request closure, partial surface coverage, generation and missing-resource cursor PASS");
}
static void observed_draw_test(void){
    DvrCmdSource *s=dvr_cmd_source_create((DvrCmdLimits){128,65536,256,1<<20},1024);assert(s);
    DvrCmdJournal *j=dvr_cmd_source_journal(s);DvrStreamGl *c=dvr_stream_gl_create(proc,&(DvrStreamGlOptions){.scale=1,.wide_rows=400,.max_resources=64,.max_surfaces=16,.max_resource_bytes=64<<20,.polyofs_scale=1});assert(c);
    DvrCmdSurfaceDesc a=observed_desc(0x100000,1,DVR_CMD_SURF_COLOR),d=observed_desc(0x300000,2,DVR_CMD_SURF_DISPLAY_REG),img=observed_desc(d.key,3,DVR_CMD_SURF_DISPLAY_IMAGE);
    DvrCmdSurfaceDesc tex=observed_desc(0x600000,4,DVR_CMD_SURF_COLOR);tex.w=tex.h=tex.physical_h=8;tex.bytes=256;
    const char *expected[]={NULL,"missing observed RTT selection",NULL,"unknown uploaded texture levels","observed pending selection mismatch"};
    for(unsigned mode=0;mode<5;mode++){
        unsigned tick=mode+1,memory=mode==2||mode==3;
        assert(dvr_cmd_source_begin(s,(DvrCmdTick){.tick=tick,.scene=1,.cut=1,.time_ns=tick*100}));
        observed_registry(s,a,d,img);observed_fill(s,a);
        if(!memory){
            DvrCmdGraphicsRequest f={.kind=DVR_CMD_REQ_FILL,.u.fill={.start={tex.key},.size={256},.value={0x00ff00ff},.bits={32}}};
            uint64_t req=dvr_cmd_source_request(s,&f);assert(req);
            DvrCmdObservation o={.kind=DVR_CMD_OBS_FILL_PENDING,.request=req,.u.surface={.start=tex.key,.end=tex.key+256,.value=f.u.fill.value[0],.bits=32}};
            obs(s,o,tex.key);o.kind=DVR_CMD_OBS_FILL_END;obs(s,o,tex.key);obs_end(s,req,f.kind);
        }
        ROp ops[]={
            {.type=ROP_TARGET,.u.target={.color=0x600000,.w=8,.h=8,.cfmt=RFMT_RGBA8,.has_color=1}},
            {.type=ROP_TARGET,.u.target={.color=0x100000,.w=240,.h=400,.cfmt=RFMT_RGBA8,.has_color=1}},
            {.type=ROP_VIEWPORT,.u.rect={.w=240,.h=400}},
            {.type=ROP_SCISSOR},
            {.type=ROP_FRAG,.u.frag={.color_mask=15,.depth_far=1}},
            {.type=ROP_TEXUNIT,.u.tex={.addr=0x600000,.w=8,.h=8,.fmt=TEXFMT_RGBA8,.max_level=2,.min=5}},
            {.type=ROP_TEXCONFIG,.u.texcfg.enable_mask=1},
            {.type=ROP_TEV},
            {.type=ROP_PROGRAM,.u.program.id=RPROG_CLIP},
            {.type=ROP_ATTRIB,.unit=0,.u.attrib={.ptr=0x500000,.stride=12,.type=RATTR_FLOAT,.count=3}},
            {.type=ROP_ATTRIB,.unit=1,.u.attrib.konst={1,1,1,1}},
            {.type=ROP_ATTRIB,.unit=2,.u.attrib.konst={.5f,.5f,0,1}},
            {.type=ROP_DRAW,.u.draw={.count=3,.prim=RPRIM_TRIANGLES}}
        };
        for(unsigned k=0;k<6;k++)ops[7].u.tev.stage[k].src_rgb[0]=ops[7].u.tev.stage[k].src_a[0]=k?15:3;
        unsigned first=memory?1:0,n=sizeof ops/sizeof *ops-first;uint32_t raw[32];
        for(unsigned i=0;i<n;i++){raw[2*i]=++source_token;raw[2*i+1]=RENDER_MARK;}
        DvrCmdGraphicsRequest q={.kind=DVR_CMD_REQ_COMMAND,.u.command={.addr=0x410000,.size=n*8}};
        uint64_t req=dvr_cmd_source_request(s,&q);assert(req);dvr_cmd_source_raw(s,q.u.command.addr,raw,n*8);
        for(unsigned i=0;i<n;i++){
            ROp *op=&ops[first+i];dvr_cmd_source_raw_word(s,i*8,1,raw[2*i]);dvr_cmd_source_marker(s,i*8,raw[2*i],raw[2*i],op);
            if(op->type==ROP_TARGET){
                DvrCmdSurfaceDesc target=op->u.target.color==tex.key?tex:a;
                if(target.key==tex.key){
                    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_ALLOC,.request=req,.u.surface.dst=tex},tex.key);
                    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_CLEAR,.request=req,.flags=DVR_CMD_OBS_EXECUTED|DVR_CMD_OBS_CLEAR_PENDING,
                        .u.surface={.dst=tex,.start=tex.key,.end=tex.key+256,.value=0x00ff00ff,.bits=32,.slot=mode==4?1:0}},tex.key);
                }
                obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_TARGET,.request=req,.flags=DVR_CMD_OBS_EXECUTED,.u.surface.src=target},target.key);
            }else if(op->type==ROP_DRAW){
                static const float xyz[]={-.5f,-.5f,-.5f,.5f,-.5f,-.5f,0,.5f,-.5f};
                DvrCmdResourceBinding b={.kind=DVR_CMD_RES_STREAM,.source=0x500000,.bytes=sizeof xyz};
                DvrCmdRef r=dvr_cmd_version_copy(j,DVR_CMD_V_RESOURCE,b.source,xyz,sizeof xyz);assert(r.generation);dvr_cmd_source_resource(s,&b,b.source,r);assert(dvr_cmd_version_release(j,r));
                if(!memory&&mode!=1)obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_RTT,.request=req,.flags=DVR_CMD_OBS_EXECUTED,.u.surface={.src=tex,.start=tex.key,.slot=0}},tex.key);
                if(memory){
                    unsigned char pixels[256];memset(pixels,255,sizeof pixels);
                    b=(DvrCmdResourceBinding){.kind=DVR_CMD_RES_TEXTURE_LEVEL,.source=tex.key,.bytes=sizeof pixels,
                        .u.texture={.base=tex.key,.w=8,.h=8,.level_w=8,.level_h=8,.fmt=TEXFMT_RGBA8,.levels=3,.encoding=DVR_CMD_TEX_RGBA8,
                        .uploaded_levels=mode==2?1:0,.selected_levels=mode==2?1:0}};
                    r=dvr_cmd_version_copy(j,DVR_CMD_V_RESOURCE,b.source,pixels,sizeof pixels);assert(r.generation);dvr_cmd_source_resource(s,&b,b.source,r);assert(dvr_cmd_version_release(j,r));
                }
            }
        }
        dvr_cmd_source_leave(s);obs_end(s,req,q.kind);
        observed_transfer(s,a,img,240,1);DvrCmdSurfaceDesc shown=d;shown.flags=DVR_CMD_SURF_VALID;
        obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_SCANOUT,.flags=DVR_CMD_OBS_EXECUTED,.u.surface={.src=img,.dst=shown,.start=d.key,.slot=0,.count=2,.value=1}},d.key);
        DvrCmdPresent p={.display={d.key},.valid_mask=1};assert(dvr_cmd_source_finish_candidate(s,&p,tick*100+1));
        DvrCmdLease l=DVR_CMD_LEASE_INIT;assert(dvr_cmd_acquire_candidate(j,&l));DvrStreamWalkStats st={0};DvrStreamCandidateReport r={0};
        DvrStreamFrameResult result=dvr_stream_gl_inspect_candidate(c,j,&l,100,&st,&r);
        if(!expected[mode]){if(result!=DVR_STREAM_FRAME_OK)fprintf(stderr,"observed draw %u: %s detail=%u event=%u\n",mode,r.reason,r.detail,r.cursor.next_event);assert(result==DVR_STREAM_FRAME_OK&&r.draws_checked==1&&r.presents_checked==1);}
        else{if(!r.reason||strcmp(r.reason,expected[mode]))fprintf(stderr,"observed draw %u: %s expected %s\n",mode,r.reason,expected[mode]);assert(result!=DVR_STREAM_FRAME_OK&&r.reason&&!strcmp(r.reason,expected[mode])&&!r.draws_checked);}
        if(mode==1||mode==3)assert(r.cursor.location.at.kind==DVR_CMD_CURSOR_RAW&&r.cursor.location.at.offset==(n-1)*8);
        dvr_cmd_release(j,&l);
    }
    dvr_stream_gl_destroy(c);assert(dvr_cmd_source_destroy(s));puts("actual observed raw target/pending clear, selected RTT and uploaded mip closure PASS");
}
/* Native GL texture parameters are shared by two units referencing the
 * same allocation. The later repeat sampler must affect tex0, even though
 * tex0 originally asked for clamp. Verify an actual output texel. */
static void source_resource(DvrCmdSource *s,DvrCmdResourceBinding b,const void *p,size_t n){
    DvrCmdJournal *j=dvr_cmd_source_journal(s);b.bytes=n;
    DvrCmdRef r=dvr_cmd_version_copy(j,DVR_CMD_V_RESOURCE,b.source,p,n);assert(r.generation);
    dvr_cmd_source_resource(s,&b,b.source,r);assert(dvr_cmd_version_release(j,r));
}
/* The fixture authors the complete mutation-free boundary between these
 * command ticks. It uses the real source ABI, not a caller Boolean or a
 * manufactured applied endpoint. No production native emitter is assumed. */
static DvrCmdTick lineage_tick(unsigned n){return (DvrCmdTick){.tick=n,.scene=11,.cut=7,.time_ns=n*100};}
static void lineage_link(DvrCmdSource *s,unsigned n){
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_CONTINUITY,.flags=DVR_CMD_OBS_CONTINUITY_COVERED,
        .u.continuity={.previous=lineage_tick(n-1),.current=lineage_tick(n),.previous_seal_ns=(n-1)*100+1,.mutation_epoch=19}},0);
}
static void lineage_registry(DvrCmdSource *s,DvrCmdSurfaceDesc a,DvrCmdSurfaceDesc d,DvrCmdSurfaceDesc img,unsigned mode){
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_REGISTRY_BEGIN,.u.surface={.count=1,.value=1,.slot=1}},0);
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_SURFACE,.u.surface.dst=a},a.key);
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_SURFACE,.u.surface={.src=img,.dst=d}},d.key);
    if(mode!=2)obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_PENDING_SLOT,.u.surface={.start=0x900000,.end=0x900100,.value=mode==1?0x000000ff:0xff0000ff,.bits=32,.slot=0}},0x900000);
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_TARGET,.flags=mode==3?0:DVR_CMD_OBS_EXECUTED,.u.surface.src=a},a.key);
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_REGISTRY_END},0);
}
static void lineage_draw_scoped(DvrCmdSource *s,int initial,int with_resource,unsigned index_mode,uint64_t scope){
    ROp ops[]={
        {.type=ROP_VIEWPORT,.u.rect={.w=240,.h=400}},
        {.type=ROP_SCISSOR},
        {.type=ROP_FRAG,.u.frag={.color_mask=15,.depth_far=1}},
        {.type=ROP_TEXCONFIG},
        {.type=ROP_TEV},
        {.type=ROP_PROGRAM,.u.program.id=RPROG_CLIP},
        {.type=ROP_ATTRIB,.unit=0,.u.attrib={.ptr=0x500000,.stride=12,.type=RATTR_FLOAT,.count=3}},
        {.type=ROP_ATTRIB,.unit=2,.u.attrib.konst={0,0,0,1}},
        {.type=ROP_ATTRIB,.unit=1,.u.attrib.konst={0,1,0,1}},
        {.type=ROP_DRAW,.u.draw={.count=3,.prim=RPRIM_TRIANGLES}},
        {.type=ROP_DRAW,.u.draw={.count=3,.prim=RPRIM_TRIANGLES}}
    };
    if(initial)ops[8].u.attrib.konst[0]=1,ops[8].u.attrib.konst[1]=0;
    for(unsigned k=0;k<6;k++)ops[4].u.tev.stage[k].src_rgb[0]=ops[4].u.tev.stage[k].src_a[0]=k?15:0;
    if(index_mode)for(unsigned i=9;i<11;i++){ops[i].u.draw.indexed=1;ops[i].u.draw.indices=0x510000;ops[i].u.draw.index_u16=index_mode==3;}
    unsigned first=initial?0:8,n=sizeof ops/sizeof *ops-first-(index_mode?0:1);uint32_t raw[24];
    for(unsigned i=0;i<n;i++){raw[2*i]=++source_token;raw[2*i+1]=RENDER_MARK;}
    DvrCmdGraphicsRequest q={.kind=DVR_CMD_REQ_COMMAND,.u.command={.addr=0x410000,.size=n*8}};
    uint64_t req=dvr_cmd_source_request(s,&q);assert(req);dvr_cmd_source_raw(s,q.u.command.addr,raw,n*8);
    DvrCmdJournal *j=dvr_cmd_source_journal(s);DvrCmdRef index=DVR_CMD_NO_REF;
    DvrCmdResourceBinding ib={.kind=DVR_CMD_RES_INDEX,.source=0x510000,.bytes=index_mode==3?6:3,
        .u.buffer={.element_count=3,.stride=index_mode==3?2:1,.index_u16=index_mode==3}};
    if(index_mode){const unsigned char ix8[]={0,1,2},ix16[]={0,0,1,0,2,0};index=dvr_cmd_version_copy(j,DVR_CMD_V_RESOURCE,ib.source,index_mode==3?ix16:ix8,ib.bytes);assert(index.generation);}
    for(unsigned i=0;i<n;i++){
        dvr_cmd_source_raw_word(s,i*8,1,raw[2*i]);dvr_cmd_source_marker(s,i*8,raw[2*i],raw[2*i],&ops[first+i]);
        if(ops[first+i].type==ROP_DRAW&&with_resource){const float xyz[]={-.5f,-.5f,-.5f,.5f,-.5f,-.5f,0,.5f,-.5f};
            source_resource(s,(DvrCmdResourceBinding){.kind=DVR_CMD_RES_STREAM,.source=0x500000,.u.buffer={.stride=12,.element_count=3}},xyz,sizeof xyz);}
        if(index_mode&&(first+i==9||(first+i==10&&index_mode>=2)))dvr_cmd_source_resource(s,&ib,ib.source,index);
        if(ops[first+i].type==ROP_DRAW){
            DvrCmdObservation o=issued_draw_observation(req,&ops[first+i]);
            if(scope)dvr_cmd_source_draw_membership(s,scope,&o.u.draw);
            obs(s,o,q.u.command.addr);
        }
    }
    if(index.generation)assert(dvr_cmd_version_release(j,index));
    dvr_cmd_source_leave(s);obs_end(s,req,q.kind);
}
static void lineage_draw_impl(DvrCmdSource *s,int initial,int with_resource,unsigned index_mode){lineage_draw_scoped(s,initial,with_resource,index_mode,0);}
static void lineage_draw(DvrCmdSource *s,int initial,int with_resource){lineage_draw_impl(s,initial,with_resource,0);}
static void lineage_scan(DvrCmdSource *s,DvrCmdSurfaceDesc d,DvrCmdSurfaceDesc img,unsigned tick,int show){
    if(show){d.flags=DVR_CMD_SURF_VALID;
        obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_SCANOUT,.flags=DVR_CMD_OBS_EXECUTED,.u.surface={.src=img,.dst=d,.start=d.key,.slot=0,.count=2,.value=1}},d.key);}
    DvrCmdPresent p={.display={d.key},.valid_mask=show?1:0};assert(dvr_cmd_source_finish_candidate(s,&p,tick*100+1));
}
static void normal_scan(DvrCmdSource *s,DvrCmdSurfaceDesc d,DvrCmdSurfaceDesc img,unsigned slot,unsigned rotation){
    d.flags|=DVR_CMD_SURF_VALID;img.flags|=DVR_CMD_SURF_VALID;
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_SCANOUT,.flags=DVR_CMD_OBS_EXECUTED,
        .u.surface={.src=img,.dst=d,.start=d.key,.slot=slot,.count=2,.value=rotation}},d.key);
}
typedef struct {DvrCmdSurfaceDesc a,d,img,b,e,bottom;} NormalSurfaces;
static NormalSurfaces normal_surfaces(void){
    NormalSurfaces n={
        .a=observed_desc(0x100000,1,DVR_CMD_SURF_COLOR),
        .d=observed_desc(0x300000,2,DVR_CMD_SURF_DISPLAY_REG),
        .img=observed_desc(0x300000,3,DVR_CMD_SURF_DISPLAY_IMAGE),
        .b=observed_desc(0x600000,4,DVR_CMD_SURF_COLOR),
        .e=observed_desc(0x700000,5,DVR_CMD_SURF_DISPLAY_REG),
        .bottom=observed_desc(0x700000,6,DVR_CMD_SURF_DISPLAY_IMAGE)};
    n.b.h=n.b.physical_h=n.e.h=n.e.physical_h=n.bottom.h=n.bottom.physical_h=320;
    n.b.bytes=n.e.bytes=n.bottom.bytes=240*320*4;return n;
}
static void normal_registry(DvrCmdSource *s,const NormalSurfaces *n,int complete){
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_REGISTRY_BEGIN,.u.surface={.count=2,.value=2}},0);
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_SURFACE,.u.surface.dst=n->a},n->a.key);
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_SURFACE,.u.surface.dst=n->b},n->b.key);
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_SURFACE,.u.surface={.src=n->img,.dst=n->d}},n->d.key);
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_SURFACE,.u.surface={.src=n->bottom,.dst=n->e}},n->e.key);
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_TARGET,.flags=DVR_CMD_OBS_EXECUTED,.u.surface.src=n->a},n->a.key);
    if(complete)obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_REGISTRY_END},0);
}
static DvrCmdPresent normal_present(const NormalSurfaces *n){return (DvrCmdPresent){.display={n->d.key,n->e.key},.valid_mask=3};}
static void normal_mark_valid(NormalSurfaces *n){
    n->d.flags|=DVR_CMD_SURF_VALID;n->e.flags|=DVR_CMD_SURF_VALID;
    n->img.flags|=DVR_CMD_SURF_VALID;n->bottom.flags|=DVR_CMD_SURF_VALID;
}
static void normal_root(DvrCmdSource *s,const NormalSurfaces *n){
    assert(dvr_cmd_source_begin(s,lineage_tick(1)));normal_registry(s,n,1);
    observed_fill_value(s,n->a,0x000000ff);lineage_draw(s,1,1);
    observed_fill_value(s,n->b,0x0000ffff);
    observed_transfer(s,n->a,n->img,240,1);observed_transfer(s,n->b,n->bottom,240,1);
    normal_scan(s,n->d,n->img,0,1);normal_scan(s,n->e,n->bottom,1,1);
    DvrCmdPresent p=normal_present(n);assert(dvr_cmd_source_finish(s,&p,101,1));
}
/* A normal source publication must independently establish both LCDs.
 * Intentionally false closure assertions below exercise consumer rejection,
 * never a production producer assertion. */
static void normal_observed_test(void){
    enum { FULL,OMIT_RESOURCE,OMIT_STATE,PARTIAL,OMIT_LCD,DUP_LCD,BAD_ROT,LATE_MUTATION,NO_REGISTRY,NO_OBS,CANDIDATE,UNLINKED_DELTA,
        INDEX_OK,OMIT_INDEX_SELECTION,SOURCE_OMIT_CONTINUITY,INDEX16_OK,GENERIC_MISSING_ISSUED,GENERIC_WRONG_INDEXED,
        GENERIC_WRONG_EXT,GENERIC_DUP_ISSUED,GENERIC_WRONG_U16,GENERIC_WRONG_REQUEST,MODES };
    const char *why[]={NULL,"missing generic vertex span","unknown vertex program","unknown observed scanout contents",
        "incomplete two LCD scanout","invalid complete LCD scanout receipt","unknown observed scanout image","mutation after complete LCD scanout",
        "request before complete initial registry","missing independent observed root",NULL,"missing verified normal continuity",NULL,"missing generic index",NULL,NULL,
        "missing issued draw receipt","issued draw scope mismatch","issued draw scope mismatch","invalid issued draw receipt","issued draw scope mismatch","observed request association"};
    for(unsigned mode=0;mode<MODES;mode++){
        source_token=0;DvrCmdSource *s=dvr_cmd_source_create((DvrCmdLimits){256,131072,512,2<<20},1024);assert(s);
        DvrCmdJournal *j=dvr_cmd_source_journal(s);
        DvrStreamGl *c=dvr_stream_gl_create(proc,&(DvrStreamGlOptions){.scale=1,.wide_rows=400,.max_resources=64,.max_surfaces=16,.max_resource_bytes=64<<20,.polyofs_scale=1,.scanout_mode=1,.require_observed=1});assert(c);
        NormalSurfaces n=normal_surfaces();
        DvrCmdSurfaceDesc a=n.a,d=n.d,img=n.img,b=n.b,e=n.e,bottom=n.bottom;
        assert(dvr_cmd_source_begin(s,lineage_tick(1)));
        DvrCmdPresent p={.display={d.key,e.key},.valid_mask=3};
        if(mode!=NO_OBS){
            normal_registry(s,&n,mode!=NO_REGISTRY);
            observed_fill_value(s,a,0x000000ff);
            lineage_draw_impl(s,mode!=OMIT_STATE,mode!=OMIT_RESOURCE,mode==INDEX16_OK||mode==GENERIC_WRONG_U16?3:
                mode==INDEX_OK||mode==GENERIC_MISSING_ISSUED?2:mode==OMIT_INDEX_SELECTION?1:0);
            observed_fill_value(s,b,0x0000ffff);
            observed_transfer(s,a,img,mode==PARTIAL?120:240,1);
            observed_transfer(s,b,bottom,240,1);
            normal_scan(s,d,img,0,mode==BAD_ROT?3:1);
            if(mode==DUP_LCD)normal_scan(s,d,img,0,1);
            if(mode==LATE_MUTATION)observed_fill(s,b);
            if(mode!=OMIT_LCD)normal_scan(s,e,bottom,1,1);else p.valid_mask=1;
        }else{
            /* Valid legacy fixture, rejected specifically because this
             * executor requires OBS rather than because it cannot render. */
            source_display(s,d.key);source_select(s,a.key,240,400);
            source_fill(s,a.key,(uint32_t)a.bytes,0xff0000ff);source_transfer(s,240);
            p.valid_mask=1;p.display[1]=0;p.clear[1][2]=p.clear[1][3]=1;
        }
        assert(mode==CANDIDATE?dvr_cmd_source_finish_candidate(s,&p,101):dvr_cmd_source_finish(s,&p,101,1));
        DvrCmdLease l=DVR_CMD_LEASE_INIT;DvrStreamGlOutput o={0};DvrStreamWalkStats st={0};
        if(mode==CANDIDATE){assert(!dvr_cmd_acquire(j,&l)&&dvr_cmd_acquire_candidate(j,&l));}
        else assert(dvr_cmd_acquire(j,&l));
        DvrCmdFrame f=*l.current;DvrCmdEvent *events=NULL;unsigned char *bytes=NULL;
        if(mode>=GENERIC_MISSING_ISSUED){
            events=malloc((f.event_count+1)*sizeof *events);bytes=malloc(f.byte_count);assert(events&&bytes);
            memcpy(events,f.events,f.event_count*sizeof *events);memcpy(bytes,f.bytes,f.byte_count);f.events=events;f.bytes=bytes;
            size_t at=SIZE_MAX;DvrCmdObservation draw={0};
            /* Mutate the LAST receipt, so an earlier successful indexed draw
             * cannot accidentally certify the rest of the command request. */
            for(size_t i=0;i<f.event_count;i++)if(events[i].location.kind==DVR_CMD_OBSERVATION&&events[i].size==sizeof draw){
                DvrCmdObservation q;memcpy(&q,bytes+events[i].offset,sizeof q);if(q.kind==DVR_CMD_OBS_DRAW_ISSUED){at=i;draw=q;}}
            assert(at!=SIZE_MAX);
            if(mode==GENERIC_MISSING_ISSUED){memmove(events+at,events+at+1,(f.event_count-at-1)*sizeof *events);--f.event_count;}
            else if(mode==GENERIC_DUP_ISSUED){memmove(events+at+1,events+at,(f.event_count-at)*sizeof *events);++f.event_count;}
            else{
                if(mode==GENERIC_WRONG_INDEXED)draw.u.draw.indexed=1;
                else if(mode==GENERIC_WRONG_EXT)draw.u.draw.ext=draw.u.draw.indexed=1;
                else if(mode==GENERIC_WRONG_U16)draw.u.draw.index_u16=0;
                else if(mode==GENERIC_WRONG_REQUEST)++draw.request;
                else assert(0);
                memcpy(bytes+events[at].offset,&draw,sizeof draw);
            }
        }
        DvrStreamFrameResult r=dvr_stream_gl_endpoint(c,j,&f,&o,100,&st);
        free(events);free(bytes);
        if(mode==NO_OBS){
            DvrStreamGl *legacy=dvr_stream_gl_create(proc,&(DvrStreamGlOptions){.scale=1,.wide_rows=400,.max_resources=64,.max_surfaces=16,.max_resource_bytes=64<<20,.polyofs_scale=1});assert(legacy);
            DvrStreamGlOutput allowed={0};
            assert(dvr_stream_gl_endpoint(legacy,j,l.current,&allowed,100,&st)==DVR_STREAM_FRAME_OK);
            finish();check(allowed.texture[0],200,120,255,0,0);check(allowed.texture[1],160,120,0,0,255);
            dvr_stream_gl_output_release(legacy,&allowed);dvr_stream_gl_destroy(legacy);
        }
        dvr_cmd_release(j,&l);
        if(mode==FULL||mode==UNLINKED_DELTA||mode==INDEX_OK||mode==INDEX16_OK||mode==SOURCE_OMIT_CONTINUITY){
            if(r!=DVR_STREAM_FRAME_OK)fprintf(stderr,"normal OBS root: %s\n",dvr_stream_gl_error(c));
            assert(r==DVR_STREAM_FRAME_OK&&o.fence&&o.tick==1&&o.alpha==1.f&&o.width[0]==400&&o.width[1]==320&&o.height[0]==240&&o.height[1]==240);
            finish();assert(dvr_stream_gl_output_ready(c,&o)==1);
            check(o.texture[0],200,120,255,0,0);check(o.texture[0],10,10,0,0,0);check(o.texture[1],160,120,0,0,255);
            /* Explicit native rotation=1 must override caller's direct mode. */
            check(o.texture[0],112,120,255,0,0);
            if(mode==UNLINKED_DELTA){
                /* Deliberately forge a normal journal publication bypassing
                 * source validation: the consumer independently rejects it. */
                DvrCmdTick t=lineage_tick(2);t.base_tick=1;assert(dvr_cmd_begin(j,t));
                event(j,DVR_CMD_PRESENT,1,&p,sizeof p);
                assert(dvr_cmd_commit(j,201)&&dvr_cmd_acquire(j,&l));
                DvrStreamGlOutput bad={0};r=dvr_stream_gl_endpoint(c,j,l.current,&bad,100,&st);dvr_cmd_release(j,&l);
                assert(r!=DVR_STREAM_FRAME_OK&&!bad.texture[0]&&!bad.texture[1]&&!bad.fence&&!strcmp(dvr_stream_gl_error(c),why[mode]));
                check(o.texture[0],200,120,255,0,0);check(o.texture[1],160,120,0,0,255);
            }else if(mode==SOURCE_OMIT_CONTINUITY){
                DvrCmdTick t=lineage_tick(2);t.base_tick=1;assert(dvr_cmd_source_begin(s,t));
                assert(!dvr_cmd_source_finish(s,&p,201,1));
                assert(dvr_cmd_acquire(j,&l)&&l.held_after_loss&&l.current->tick.tick==1);
                dvr_cmd_release(j,&l);dvr_stream_gl_endpoint_invalidate(c);
                check(o.texture[0],200,120,255,0,0);check(o.texture[1],160,120,0,0,255);
            }
            dvr_stream_gl_output_release(c,&o);
        }else{
            if(r==DVR_STREAM_FRAME_OK||(why[mode]&&strcmp(dvr_stream_gl_error(c),why[mode])))fprintf(stderr,"normal OBS %u: result=%d error=%s expected=%s\n",mode,r,dvr_stream_gl_error(c),why[mode]?why[mode]:"candidate reject");
            assert(r!=DVR_STREAM_FRAME_OK&&!o.texture[0]&&!o.texture[1]&&!o.fence);
            if(why[mode])assert(!strcmp(dvr_stream_gl_error(c),why[mode]));
            if(mode==CANDIDATE)assert(r==DVR_STREAM_FRAME_BASE);
        }
        dvr_stream_gl_destroy(c);assert(dvr_cmd_source_destroy(s));
    }
    puts("normal OBS full independent root: both LCD pixels, strict missing state/resource/registry/scanout and candidate/delta rejection PASS");
}
/* Exact native upload groups, including overlapping spans of different
 * draws and overlapping interleaved attribute spans with grouping disabled. */
static void generic_group_test(void){
    for(unsigned mode=0;mode<5;mode++){
        source_token=0;DvrCmdSource *s=dvr_cmd_source_create((DvrCmdLimits){256,131072,512,2<<20},1024);assert(s);
        DvrCmdJournal *j=dvr_cmd_source_journal(s);NormalSurfaces n=normal_surfaces();
        DvrStreamGl *c=dvr_stream_gl_create(proc,&(DvrStreamGlOptions){.scale=1,.wide_rows=400,.max_resources=64,.max_surfaces=16,.max_resource_bytes=64<<20,.polyofs_scale=1,.require_observed=1});assert(c);
        assert(dvr_cmd_source_begin(s,lineage_tick(1)));normal_registry(s,&n,1);observed_fill_value(s,n.a,0x000000ff);
        ROp ops[]={
            {.type=ROP_VIEWPORT,.u.rect={.w=240,.h=400}}, {.type=ROP_SCISSOR},
            {.type=ROP_FRAG,.u.frag={.color_mask=15,.depth_far=1}}, {.type=ROP_TEXCONFIG}, {.type=ROP_TEV},
            {.type=ROP_PROGRAM,.u.program.id=RPROG_CLIP},
            {.type=ROP_ATTRIB,.unit=0,.u.attrib={.ptr=0x500000,.stride=28,.type=RATTR_FLOAT,.count=3}},
            {.type=ROP_ATTRIB,.unit=1,.u.attrib={.ptr=0x50000c,.stride=28,.type=RATTR_FLOAT,.count=4}},
            {.type=ROP_ATTRIB,.unit=2,.u.attrib.konst={0,0,0,1}},
            {.type=ROP_DRAW,.u.draw={.count=6,.prim=RPRIM_TRIANGLES}},
            {.type=ROP_DRAW,.u.draw={.count=3,.prim=RPRIM_TRIANGLES}}
        };
        for(unsigned k=0;k<6;k++)ops[4].u.tev.stage[k].src_rgb[0]=ops[4].u.tev.stage[k].src_a[0]=k?15:0;
        uint32_t raw[22];for(unsigned i=0;i<11;i++){raw[2*i]=++source_token;raw[2*i+1]=RENDER_MARK;}
        DvrCmdGraphicsRequest q={.kind=DVR_CMD_REQ_COMMAND,.u.command={.addr=0x410000,.size=sizeof raw}};
        uint64_t req=dvr_cmd_source_request(s,&q);assert(req);dvr_cmd_source_raw(s,q.u.command.addr,raw,sizeof raw);
        for(unsigned i=0;i<11;i++){
            dvr_cmd_source_raw_word(s,i*8,1,raw[2*i]);dvr_cmd_source_marker(s,i*8,raw[2*i],raw[2*i],ops+i);
            if(i<9)continue;
            unsigned nv=ops[i].u.draw.count;float v[42]={0};
            for(unsigned k=0;k<nv;k++){v[k*7]=i==9?2.f:k==0?-.5f:k==1?.5f:0;v[k*7+1]=k%3==2?.5f:-.5f;v[k*7+2]=-.5f;v[k*7+(i==9?3:4)]=1;v[k*7+6]=1;}
            if(i==9||mode!=2){
                unsigned groups=mode==1?2:1;
                for(unsigned g=0;g<groups;g++){
                    size_t bytes=mode==1?(nv-1)*28+(g?16:12):nv*28;
                    DvrCmdResourceBinding b={.kind=DVR_CMD_RES_STREAM,.source=0x500000+g*12,.u.buffer={.stride=i==10&&mode==3?24:28,.element_count=nv,.buffer=g}};
                    source_resource(s,b,v+g*3,bytes);
                    if(i==10&&mode==4)source_resource(s,b,v+g*3,bytes);
                }
            }
            obs(s,issued_draw_observation(req,ops+i),q.u.command.addr);
        }
        dvr_cmd_source_leave(s);obs_end(s,req,q.kind);observed_fill_value(s,n.b,0x0000ffff);
        observed_transfer(s,n.a,n.img,240,1);observed_transfer(s,n.b,n.bottom,240,1);normal_scan(s,n.d,n.img,0,1);normal_scan(s,n.e,n.bottom,1,1);
        DvrCmdPresent p={.display={n.d.key,n.e.key},.valid_mask=3};assert(dvr_cmd_source_finish(s,&p,101,1));
        DvrCmdLease l=DVR_CMD_LEASE_INIT;assert(dvr_cmd_acquire(j,&l));DvrStreamGlOutput o={0};DvrStreamWalkStats st={0};
        DvrStreamFrameResult r=dvr_stream_gl_endpoint(c,j,l.current,&o,100,&st);dvr_cmd_release(j,&l);
        if(mode<2){if(r!=DVR_STREAM_FRAME_OK)fprintf(stderr,"generic group %u: %s\n",mode,dvr_stream_gl_error(c));assert(r==DVR_STREAM_FRAME_OK);finish();check(o.texture[0],200,120,0,255,0);dvr_stream_gl_output_release(c,&o);}
        else{assert(r!=DVR_STREAM_FRAME_OK&&!o.fence&&!o.texture[0]);assert(!strcmp(dvr_stream_gl_error(c),mode==4?"duplicate generic upload group":"missing generic vertex span"));}
        dvr_stream_gl_destroy(c);assert(dvr_cmd_source_destroy(s));
    }
    puts("exact draw-local generic upload groups: overlap, native grouping options, fresh bytes and missing/mismatch/duplicate negatives PASS");
}
static DvrCmdTick normal_tick(unsigned tick){DvrCmdTick t=lineage_tick(tick);t.base_tick=tick-1;return t;}
static void normal_delta(DvrCmdSource *s,const NormalSurfaces *n,unsigned tick,int with_resource,uint64_t epoch){
    assert(tick>1&&dvr_cmd_source_begin(s,normal_tick(tick)));
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_CONTINUITY,.flags=DVR_CMD_OBS_CONTINUITY_COVERED,
        .u.continuity={.previous=normal_tick(tick-1),.current=normal_tick(tick),.previous_seal_ns=(tick-1)*100+1,.mutation_epoch=epoch}},0);
    normal_registry(s,n,1);lineage_draw(s,0,with_resource);observed_transfer(s,n->a,n->img,120,1);
    normal_scan(s,n->d,n->img,0,1);normal_scan(s,n->e,n->bottom,1,1);
    DvrCmdPresent p=normal_present(n);assert(dvr_cmd_source_finish(s,&p,tick*100+1,1));
}
static void retained_seed(DvrCmdSource *s,DvrCmdSurfaceDesc d,unsigned writer,uint32_t value){
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_RETAINED_CLEAR,.flags=DVR_CMD_OBS_EXECUTED,
        .u.retained_clear={.surface=d,.epoch=7,.writer_generation=d.generation+100,.writer=writer,.value=value,.bits=32}},d.key);
}
static void retained_registry(DvrCmdSource *s,const NormalSurfaces *n,DvrCmdSurfaceDesc depth,int root,int high,unsigned bottom_writer){
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_REGISTRY_BEGIN,.u.surface={.count=3,.value=2}},0);
    if(root)obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_RETAINED_RANGE,.flags=DVR_CMD_OBS_EXECUTED,
        .u.range={.generation=89,.writer=DVR_CMD_RANGE_DEPTHMAP,.near_value=high?.7f:.1f,.far_value=high?.9f:.3f}},0);
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_SURFACE,.u.surface.dst=n->a},n->a.key);
    if(root)retained_seed(s,n->a,DVR_CMD_CLEAR_FILL,0xff0000ff);
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_SURFACE,.u.surface.dst=n->b},n->b.key);
    if(root)retained_seed(s,n->b,bottom_writer,bottom_writer==DVR_CMD_CLEAR_FILL?0x0000ffff:0);
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_SURFACE,.u.surface.dst=depth},depth.key);
    if(root==1)retained_seed(s,depth,DVR_CMD_CLEAR_FILL,0x00800000);
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_SURFACE,.u.surface={.src=n->img,.dst=n->d}},n->d.key);
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_SURFACE,.u.surface={.src=n->bottom,.dst=n->e}},n->e.key);
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_TARGET,.flags=DVR_CMD_OBS_EXECUTED|DVR_CMD_OBS_DEPTH_ATTACHED,
        .u.surface={.src=n->a,.dst=depth}},n->a.key);
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_REGISTRY_END},0);
}
/* Real split fragment writes establish all fields EXCEPT depth range. The
 * retained writer alone must supply it; an actual depth test distinguishes
 * two nondefault ranges rather than merely checking a knowledge flag. */
static void retained_draw(DvrCmdSource *s,int root,float z,int blue,int overwrite){
    ROp ops[]={
        {.type=ROP_VIEWPORT,.u.rect={.w=240,.h=400}},
        {.type=ROP_SCISSOR},
        {.type=ROP_BLEND},
        {.type=ROP_ALPHATEST},
        {.type=ROP_STENCIL},
        {.type=ROP_DEPTH,.u.frag={.color_mask=15,.depth_test=1,.depth_write=1,.depth_func=4}},
        {.type=ROP_CULL},
        {.type=ROP_FL,.u.fl.kind=FL_POLYOFFSET},
        {.type=ROP_TEXCONFIG},
        {.type=ROP_TEV},
        {.type=ROP_PROGRAM,.u.program.id=RPROG_CLIP},
        {.type=ROP_ATTRIB,.unit=0,.u.attrib={.ptr=0x500000,.stride=12,.type=RATTR_FLOAT,.count=3}},
        {.type=ROP_ATTRIB,.unit=2,.u.attrib.konst={0,0,0,1}},
        {.type=ROP_ATTRIB,.unit=1,.u.attrib.konst={0,1,0,1}},
        {.type=ROP_DRAW,.u.draw={.count=3,.prim=RPRIM_TRIANGLES}}
    };
    if(overwrite){
        ops[4].u.frag.stencil_test=ops[4].u.frag.stencil_func=1;
        ops[4].u.frag.stencil_mask=ops[4].u.frag.stencil_write=255;
        ops[4].u.frag.stencil_fail=ops[4].u.frag.stencil_zfail=ops[4].u.frag.stencil_zpass=1;
        ops[5].u.frag.depth_func=1;
    }
    if(blue){ops[13].u.attrib.konst[1]=0;ops[13].u.attrib.konst[2]=1;}
    for(unsigned k=0;k<6;k++)ops[9].u.tev.stage[k].src_rgb[0]=ops[9].u.tev.stage[k].src_a[0]=k?15:0;
    unsigned first=root?0:13,n=sizeof ops/sizeof *ops-first;uint32_t raw[30];
    for(unsigned i=0;i<n;i++){raw[2*i]=++source_token;raw[2*i+1]=RENDER_MARK;}
    DvrCmdGraphicsRequest q={.kind=DVR_CMD_REQ_COMMAND,.u.command={.addr=0x410000,.size=n*8}};
    uint64_t req=dvr_cmd_source_request(s,&q);assert(req);dvr_cmd_source_raw(s,q.u.command.addr,raw,n*8);
    for(unsigned i=0;i<n;i++){
        const ROp *op=&ops[first+i];
        dvr_cmd_source_raw_word(s,i*8,1,raw[2*i]);dvr_cmd_source_marker(s,i*8,raw[2*i],raw[2*i],op);
        if(op->type==ROP_DRAW){
            const float small[]={-.5f,-.5f,z,.5f,-.5f,z,0,.5f,z};
            const float full[]={-1.f,-1.f,z,3.f,-1.f,z,-1.f,3.f,z};
            const float *xyz=overwrite==1?full:small;
            source_resource(s,(DvrCmdResourceBinding){.kind=DVR_CMD_RES_STREAM,.source=0x500000,.u.buffer={.stride=12,.element_count=3}},xyz,sizeof small);
            obs(s,issued_draw_observation(req,op),q.u.command.addr);
        }
    }
    dvr_cmd_source_leave(s);obs_end(s,req,q.kind);
}
/* LCD scanout deliberately forces alpha=1. Observe the actual private
 * RGBA attachment immediately after the second initial color clear, before
 * any draw, blit, or scanout can obscure a nonzero seed channel. */
static void (*retained_real_clear)(GLenum,GLint,const GLfloat *);
static unsigned retained_color_clears,retained_zero_checked;
static void retained_check_clear(GLenum buffer,GLint drawbuffer,const GLfloat *v){
    retained_real_clear(buffer,drawbuffer,v);
    if(buffer==0x1800&&++retained_color_clears==2){ /* GL_COLOR */
        unsigned char a[4]={255,255,255,255},b[4]={255,255,255,255};
        assert(drawbuffer==0&&!v[0]&&!v[1]&&!v[2]&&!v[3]);
        readpixel(0,0,1,1,GL_RGBA,GL_UNSIGNED_BYTE,a);
        readpixel(239,319,1,1,GL_RGBA,GL_UNSIGNED_BYTE,b);
        for(unsigned i=0;i<4;i++)assert(!a[i]&&!b[i]);
        ++retained_zero_checked;
    }
}
static void *retained_clear_proc(const char *n){
    if(strcmp(n,"glClearBufferfv"))return proc(n);
    retained_real_clear=(__typeof__(retained_real_clear))proc(n);assert(retained_real_clear);
    return (void*)retained_check_clear;
}
static void retained_writer_test(void){
    enum { LOW,HIGH,COMPOSED,NO_RANGE,NO_COLOR,NO_DEPTH,DUP_RANGE,BAD_RANGE,WRONG_RANGE_KEY,
        WRONG_EPOCH,WRONG_SHAPE,WRONG_WRITER,WRONG_CLEAR_KEY,NONADJACENT,DUP_CLEAR,
        COMPOSED_DEPTH,COMPOSED_VALUE,COMPOSED_BITS,COMPOSED_RESERVED,COMPOSED_GENERATION,COMPOSED_EPOCH,MODES };
    for(unsigned mode=0;mode<MODES;mode++){
        source_token=0;
        DvrCmdSource *s=dvr_cmd_source_create((DvrCmdLimits){256,131072,512,2<<20},1024);assert(s);
        DvrCmdJournal *j=dvr_cmd_source_journal(s);NormalSurfaces n=normal_surfaces();
        DvrCmdSurfaceDesc depth=observed_desc(0x900000,7,DVR_CMD_SURF_DEPTH);depth.fmt=RDEPTH_D24S8;
        DvrStreamGlOptions opt={.scale=1,.wide_rows=400,.max_resources=64,.max_surfaces=16,.max_resource_bytes=64<<20,.polyofs_scale=1,.require_observed=1};
        int zero=mode==HIGH||mode==COMPOSED;
        retained_color_clears=retained_zero_checked=0;
        DvrStreamGl *c=dvr_stream_gl_create(zero?retained_clear_proc:proc,&opt);assert(c);
        unsigned writer=mode==HIGH?DVR_CMD_CLEAR_POST_TRANSFER:
            mode==COMPOSED||mode>=COMPOSED_DEPTH?DVR_CMD_CLEAR_POST_TRANSFER_COMPOSED:DVR_CMD_CLEAR_FILL;
        assert(dvr_cmd_source_begin(s,lineage_tick(1)));retained_registry(s,&n,depth,1,zero,writer);
        retained_draw(s,1,0.f,0,0);
        observed_transfer(s,n.a,n.img,240,1);observed_transfer(s,n.b,n.bottom,240,1);
        normal_scan(s,n.d,n.img,0,1);normal_scan(s,n.e,n.bottom,1,1);
        DvrCmdPresent p=normal_present(&n);assert(dvr_cmd_source_finish(s,&p,101,1));
        DvrCmdLease l=DVR_CMD_LEASE_INIT;assert(dvr_cmd_acquire(j,&l));
        DvrCmdFrame f=*l.current;DvrCmdEvent *events=NULL;unsigned char *bytes=NULL;
        if(mode>=NO_RANGE){
            events=malloc((f.event_count+1)*sizeof *events);bytes=malloc(f.byte_count);assert(events&&bytes);
            memcpy(events,f.events,f.event_count*sizeof *events);memcpy(bytes,f.bytes,f.byte_count);f.events=events;f.bytes=bytes;
            size_t at=SIZE_MAX;DvrCmdObservation q={0};
            for(size_t i=0;i<f.event_count;i++)if(events[i].location.kind==DVR_CMD_OBSERVATION&&events[i].size==sizeof q){
                memcpy(&q,bytes+events[i].offset,sizeof q);
                if((mode==NO_RANGE||mode==DUP_RANGE||mode==BAD_RANGE||mode==WRONG_RANGE_KEY)?q.kind==DVR_CMD_OBS_RETAINED_RANGE:
                   q.kind==DVR_CMD_OBS_RETAINED_CLEAR&&q.u.retained_clear.surface.key==
                     ((mode==NO_DEPTH||mode==WRONG_WRITER||mode==COMPOSED_DEPTH)?depth.key:mode>=COMPOSED_VALUE?n.b.key:n.a.key)){at=i;break;}
            }
            assert(at!=SIZE_MAX);
            if(mode==NO_RANGE||mode==NO_COLOR||mode==NO_DEPTH){memmove(events+at,events+at+1,(f.event_count-at-1)*sizeof *events);--f.event_count;}
            else if(mode==DUP_RANGE||mode==DUP_CLEAR){memmove(events+at+1,events+at,(f.event_count-at)*sizeof *events);++f.event_count;}
            else if(mode==NONADJACENT){DvrCmdEvent x=events[at];events[at]=events[at+1];events[at+1]=x;}
            else{
                if(mode==BAD_RANGE)q.u.range.wbuffer=2;
                else if(mode==WRONG_RANGE_KEY)events[at].location.source=1;
                else if(mode==WRONG_EPOCH)++q.u.retained_clear.epoch;
                else if(mode==WRONG_SHAPE)++q.u.retained_clear.surface.physical_h;
                else if(mode==WRONG_WRITER){q.u.retained_clear.writer=DVR_CMD_CLEAR_POST_TRANSFER;q.u.retained_clear.value=0;}
                else if(mode==WRONG_CLEAR_KEY)++events[at].location.source;
                else if(mode==COMPOSED_DEPTH){q.u.retained_clear.writer=DVR_CMD_CLEAR_POST_TRANSFER_COMPOSED;q.u.retained_clear.value=0;}
                else if(mode==COMPOSED_VALUE)q.u.retained_clear.value=1;
                else if(mode==COMPOSED_BITS)q.u.retained_clear.bits=24;
                else if(mode==COMPOSED_RESERVED)q.u.retained_clear.reserved=1;
                else if(mode==COMPOSED_GENERATION)q.u.retained_clear.writer_generation=0;
                else if(mode==COMPOSED_EPOCH)++q.u.retained_clear.epoch;
                else assert(0);
                memcpy(bytes+events[at].offset,&q,sizeof q);
            }
        }
        DvrStreamGlOutput o={0};DvrStreamFrameResult r=dvr_stream_gl_endpoint(c,j,&f,&o,100,NULL);
        free(events);free(bytes);dvr_cmd_release(j,&l);
        if(mode>=NO_RANGE){assert(r!=DVR_STREAM_FRAME_OK&&!o.fence&&!o.texture[0]&&!o.texture[1]);}
        else{
            if(r!=DVR_STREAM_FRAME_OK)fprintf(stderr,"retained writer mode %u: %s\n",mode,dvr_stream_gl_error(c));
            assert(r==DVR_STREAM_FRAME_OK);finish();
            if(zero)assert(retained_zero_checked==1);
            check(o.texture[0],200,120,zero?255:0,zero?0:255,0);
            check(o.texture[0],10,10,255,0,0);check(o.texture[1],160,120,0,0,zero?0:255);
            /* No new range or depth writer in the linked tick. The previous
             * successful green triangle wrote nearer depth; a farther blue
             * triangle must fail against the retained private depth. */
            if(mode==LOW){
                normal_mark_valid(&n);assert(dvr_cmd_source_begin(s,normal_tick(2)));
                obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_CONTINUITY,.flags=DVR_CMD_OBS_CONTINUITY_COVERED,
                    .u.continuity={.previous=normal_tick(1),.current=normal_tick(2),.previous_seal_ns=101,.mutation_epoch=19}},0);
                retained_registry(s,&n,depth,0,0,DVR_CMD_CLEAR_FILL);retained_draw(s,0,.8f,1,0);
                observed_transfer(s,n.a,n.img,240,1);normal_scan(s,n.d,n.img,0,1);normal_scan(s,n.e,n.bottom,1,1);
                assert(dvr_cmd_source_finish(s,&p,201,1)&&dvr_cmd_acquire(j,&l));
                DvrStreamGlOutput delta={0};r=dvr_stream_gl_endpoint(c,j,l.current,&delta,100,NULL);dvr_cmd_release(j,&l);
                if(r!=DVR_STREAM_FRAME_OK)fprintf(stderr,"retained writer delta: %s\n",dvr_stream_gl_error(c));
                assert(r==DVR_STREAM_FRAME_OK);finish();check(delta.texture[0],200,120,0,0,0);
                check(delta.texture[1],160,120,0,0,255);check(o.texture[0],200,120,0,255,0);
                dvr_stream_gl_output_release(c,&delta);
            }
            dvr_stream_gl_output_release(c,&o);
        }
        dvr_stream_gl_destroy(c);assert(dvr_cmd_source_destroy(s));
    }
    puts("retained root range and exact color/depth clear writers: composed/direct literal RGBA zero, real depth-tested LCD raster, linked depth persistence and malformed seed rejection PASS");
}
static void depth_overwrite_test(void){
    for(int full=1;full<=2;full++){
        source_token=0;
        DvrCmdSource *s=dvr_cmd_source_create((DvrCmdLimits){256,131072,512,2<<20},1024);assert(s);
        DvrCmdJournal *j=dvr_cmd_source_journal(s);NormalSurfaces n=normal_surfaces();
        DvrCmdSurfaceDesc depth=observed_desc(0x900000,7,DVR_CMD_SURF_DEPTH);depth.fmt=RDEPTH_D24S8;
        DvrStreamGlOptions opt={.scale=1,.wide_rows=400,.max_resources=64,.max_surfaces=16,.max_resource_bytes=64<<20,.polyofs_scale=1,.require_observed=1};
        DvrStreamGl *c=dvr_stream_gl_create(proc,&opt);assert(c);
        assert(dvr_cmd_source_begin(s,lineage_tick(1)));retained_registry(s,&n,depth,2,0,DVR_CMD_CLEAR_FILL);
        retained_draw(s,1,0.f,0,full);
        observed_transfer(s,n.a,n.img,240,1);observed_transfer(s,n.b,n.bottom,240,1);
        normal_scan(s,n.d,n.img,0,1);normal_scan(s,n.e,n.bottom,1,1);
        DvrCmdPresent p=normal_present(&n);assert(dvr_cmd_source_finish(s,&p,101,1));
        DvrCmdLease l=DVR_CMD_LEASE_INIT;assert(dvr_cmd_acquire(j,&l));
        DvrStreamGlOutput o={0};DvrStreamFrameResult r=dvr_stream_gl_endpoint(c,j,l.current,&o,100,NULL);dvr_cmd_release(j,&l);
        if(full==1){if(r!=DVR_STREAM_FRAME_OK)fprintf(stderr,"depth overwrite: %s\n",dvr_stream_gl_error(c));assert(r==DVR_STREAM_FRAME_OK);finish();check(o.texture[0],200,120,0,255,0);dvr_stream_gl_output_release(c,&o);}
        else assert(r!=DVR_STREAM_FRAME_OK&&!o.fence&&!o.texture[0]&&!o.texture[1]&&strstr(dvr_stream_gl_error(c),"incomplete depth overwrite"));
        dvr_stream_gl_destroy(c);assert(dvr_cmd_source_destroy(s));
    }
    puts("independent real stencil query: complete depth overwrite accepted, partial rejected PASS");
}
/* Fixture authors stable object/pass identities independently of command
 * cursor and holds exact immutable mesh definitions across both ticks.
 * Actual source/GL execution supplies geometry and pixel evidence. */
typedef struct { DvrCmdResourceBinding b[3]; DvrCmdRef ref[3]; } LinkedMesh;
static LinkedMesh linked_mesh(DvrCmdJournal *j){
    const DvrCmdH3dLayout layout={.addr=0x500000,.stride=12,.nattr=1,.nbuffers=1,.attr={{.reg=0,.type=RATTR_FLOAT,.comps=3}}};
    const float xyz[]={-.1f,-.3f,-.5f,.1f,-.3f,-.5f,0,.3f,-.5f};const unsigned char ix[]={0,1,2};
    LinkedMesh m={.b={{.kind=DVR_CMD_RES_H3D_LAYOUT,.source=0x610000,.bytes=sizeof layout},
        {.kind=DVR_CMD_RES_VERTEX,.source=0x500000,.bytes=sizeof xyz,.u.buffer={.layout=0x610000,.element_count=3,.stride=12}},
        {.kind=DVR_CMD_RES_INDEX,.source=0x700000,.bytes=sizeof ix,.u.buffer={.layout=0x610000,.element_count=3,.stride=1}}}};
    const void *data[]={&layout,xyz,ix};
    for(unsigned i=0;i<3;i++){m.ref[i]=dvr_cmd_version_copy(j,DVR_CMD_V_RESOURCE,m.b[i].source,data[i],m.b[i].bytes);assert(m.ref[i].generation);}
    return m;
}
typedef struct {DvrCmdResourceBinding b;DvrCmdRef ref;} LinkedInstances;
static LinkedInstances linked_instances(DvrCmdJournal *j,float offset){
    const float xyz[]={0,0,0,offset,0,0};
    LinkedInstances m={.b={.kind=DVR_CMD_RES_INSTANCE,.source=0x810000,.bytes=sizeof xyz,
        .u.buffer={.element_count=2,.stride=3*sizeof(float)}}};
    m.ref=dvr_cmd_version_copy(j,DVR_CMD_V_RESOURCE,m.b.source,xyz,sizeof xyz);assert(m.ref.generation);return m;
}
/* batch_writer: -1 unknown at the observer root, 0 explicitly ordinary,
 * 1 explicitly instanced. A selected INSTANCE is always from this draw. */
static unsigned linked_h3d(DvrCmdSource *s,const LinkedMesh *m,float x,int root,int batch_writer,const LinkedInstances *instances,unsigned pass){
    ROp ops[24];unsigned n=0;float vs[96*4];h3d_regs(vs,x,1);
    if(root){
        ops[n++]=(ROp){.type=ROP_VIEWPORT,.u.rect={.w=240,.h=400}};
        ops[n++]=(ROp){.type=ROP_SCISSOR};ops[n++]=(ROp){.type=ROP_FRAG,.u.frag={.color_mask=15,.depth_far=1}};
        ops[n++]=(ROp){.type=ROP_TEXCONFIG};ROp tev={.type=ROP_TEV};for(unsigned i=0;i<6;i++)tev.u.tev.stage[i].src_rgb[0]=tev.u.tev.stage[i].src_a[0]=i?15:0;ops[n++]=tev;
        ops[n++]=(ROp){.type=ROP_EXT,.u.ext={.kind=H3D_PROGRAM,.a=H3D_VARIANT(H3D_SKIN_RS,H3D_LIGHT_NL,3)}};
        ops[n++]=(ROp){.type=ROP_VS_BOOL};ops[n++]=(ROp){.type=ROP_FOG,.flags=RFOG_MODE};
        FLEnv env={0};ops[n]=(ROp){.type=ROP_FL,.u.fl.kind=FL_ENV};memcpy(ops[n++].u.fl.data,&env,sizeof env);
        rows(&ops[n++],6,3,vs+6*4);rows(&ops[n++],21,1,vs+21*4);rows(&ops[n++],86,7,vs+86*4);
    }
    if(batch_writer>=0)ops[n++]=(ROp){.type=ROP_EXT,.u.ext={.kind=H3D_DVR_BATCH,.ptr=batch_writer?0x810000:0,.a=batch_writer?2:0}};
    rows(&ops[n++],25,3,vs+25*4);
    ops[n++]=(ROp){.type=ROP_EXT,.u.ext={.kind=H3D_VTX,.ptr=0x610000}};
    unsigned draw=n;ops[n++]=(ROp){.type=ROP_EXT,.flags=1,.u.ext={.kind=H3D_DRAW,.a=0x700000,.b=3,.c=RPRIM_TRIANGLES}};
    uint32_t raw[48];for(unsigned i=0;i<n;i++){raw[2*i]=++source_token;raw[2*i+1]=RENDER_MARK;}
    dvr_cmd_source_scope(s,101,202,pass);
    DvrCmdGraphicsRequest q={.kind=DVR_CMD_REQ_COMMAND,.u.command={.addr=0x410000,.size=n*8}};
    uint64_t req=dvr_cmd_source_request(s,&q);assert(req);dvr_cmd_source_raw(s,q.u.command.addr,raw,n*8);
    for(unsigned i=0;i<n;i++){
        dvr_cmd_source_raw_word(s,i*8,1,raw[i*2]);dvr_cmd_source_marker(s,i*8,raw[i*2],raw[i*2],&ops[i]);
        if(i==draw-1)dvr_cmd_source_resource(s,m->b,m->b[0].source,m->ref[0]);
        if(i==draw){
            for(unsigned k=1;k<3;k++)dvr_cmd_source_resource(s,m->b+k,m->b[k].source,m->ref[k]);
            DvrCmdObservation o=issued_draw_observation(req,&ops[i]);
            if(instances){
                dvr_cmd_source_resource(s,&instances->b,instances->b.source,instances->ref);
                o.u.draw.instance_key=instances->b.source;o.u.draw.instance_generation=instances->ref.generation;
                o.u.draw.instances=instances->b.u.buffer.element_count;
            }
            obs(s,o,q.u.command.addr);
        }
    }
    dvr_cmd_source_leave(s);obs_end(s,req,q.kind);dvr_cmd_source_scope(s,0,0,0);return draw*8;
}
static unsigned linked_mesh_frame_passes(DvrCmdSource *s,const NormalSurfaces *n,const LinkedMesh *mesh,unsigned tick,float x,
        int batch_writer,const LinkedInstances *instances,unsigned *second_draw){
    assert(dvr_cmd_source_begin(s,normal_tick(tick)));
    if(tick>1)obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_CONTINUITY,.flags=DVR_CMD_OBS_CONTINUITY_COVERED,
        .u.continuity={.previous=normal_tick(tick-1),.current=normal_tick(tick),.previous_seal_ns=(tick-1)*100+1,.mutation_epoch=19}},0);
    normal_registry(s,n,1);
    if(tick==1)observed_fill_value(s,n->a,0xff0000ff);
    unsigned draw=linked_h3d(s,mesh,x,tick==1,batch_writer,instances,303);
    if(second_draw)*second_draw=linked_h3d(s,mesh,.25f,0,-1,NULL,304);
    if(tick==1)observed_fill_value(s,n->b,0x0000ffff);
    observed_transfer(s,n->a,n->img,tick==1?240:120,1);
    if(tick==1)observed_transfer(s,n->b,n->bottom,240,1);
    normal_scan(s,n->d,n->img,0,1);normal_scan(s,n->e,n->bottom,1,1);
    DvrCmdPresent p=normal_present(n);assert(dvr_cmd_source_finish(s,&p,tick*100+1,1));return draw;
}
static unsigned linked_mesh_frame_impl(DvrCmdSource *s,const NormalSurfaces *n,const LinkedMesh *mesh,unsigned tick,float x,
        int batch_writer,const LinkedInstances *instances){
    return linked_mesh_frame_passes(s,n,mesh,tick,x,batch_writer,instances,NULL);
}
static unsigned linked_mesh_frame(DvrCmdSource *s,const NormalSurfaces *n,const LinkedMesh *mesh,unsigned tick,float x){
    return linked_mesh_frame_impl(s,n,mesh,tick,x,tick==1?0:-1,NULL);
}
static DvrStreamSemanticDrawReceipt linked_pass_receipt(const DvrCmdFrame *f,unsigned offset,unsigned pass){
    DvrStreamSemanticDrawReceipt r={.scope={.id={.lifetime=501,.pass=pass,.submesh=601,.owner=701,.mesh=801,.material=901,.kind=1},.world_eligible=1},
        .branch=DVR_SEM_OPAQUE,.flags=DVR_SEM_SINGLE_WORLD};
    for(unsigned i=0;i<f->event_count;i++)if(f->events[i].location.kind==DVR_CMD_RANGE&&f->events[i].location.pass==pass){
        assert(!r.at.occurrence);r.at=f->events[i].location;r.at.at.offset=offset;
    }
    assert(r.at.occurrence&&r.at.world==101&&r.at.camera==202&&r.at.pass==pass);return r;
}
static DvrStreamSemanticDrawReceipt linked_receipt(const DvrCmdFrame *f,unsigned offset){return linked_pass_receipt(f,offset,303);}
static DvrStreamSemanticDrawReceipt unproved_receipt(DvrStreamSemanticDrawReceipt r){
    return (DvrStreamSemanticDrawReceipt){.at=r.at,.pass_index=UINT_MAX,.branch=DVR_SEM_UNPROVED};
}
static void check_semantic_ready(const DvrStreamSemanticSet *s,const DvrCmdJournal *j,const DvrCmdFrame *f,int expected){
    assert(dvr_stream_semantic_ready(s,j,&f->tick,f->seal_ns)==expected);
    assert(!dvr_stream_semantic_ready(s,NULL,&f->tick,f->seal_ns));
    assert(!dvr_stream_semantic_ready(s,j,NULL,f->seal_ns));
    assert(!dvr_stream_semantic_ready(s,j,&f->tick,f->seal_ns+1));
    if(expected){
        DvrCmdJournal *other=dvr_cmd_create((DvrCmdLimits){128,65536,256,1<<20});assert(other&&other!=j);
        assert(!dvr_stream_semantic_ready(s,other,&f->tick,f->seal_ns));assert(dvr_cmd_destroy(other));
    }
    DvrCmdTick t=f->tick;++t.tick;assert(!dvr_stream_semantic_ready(s,j,&t,f->seal_ns));
    t=f->tick;++t.scene;assert(!dvr_stream_semantic_ready(s,j,&t,f->seal_ns));
    t=f->tick;++t.cut;assert(!dvr_stream_semantic_ready(s,j,&t,f->seal_ns));
    t=f->tick;++t.time_ns;assert(!dvr_stream_semantic_ready(s,j,&t,f->seal_ns));
    t=f->tick;++t.base_tick;assert(!dvr_stream_semantic_ready(s,j,&t,f->seal_ns));
}
static void linked_sample_test(void){
    enum { GOOD,NO_RECEIPT,WRONG_CURSOR,CHANGED_CAMERA,CHANGED_GEOMETRY,NO_CAMERA_CLOSURE,MODES };
    for(unsigned mode=0;mode<MODES;mode++){
        source_token=0;DvrCmdSource *s=dvr_cmd_source_create((DvrCmdLimits){256,131072,512,2<<20},1024);assert(s);
        DvrCmdJournal *j=dvr_cmd_source_journal(s);LinkedMesh mesh=linked_mesh(j),replacement={0};
        DvrStreamGlOptions opt={.scale=1,.wide_rows=400,.max_resources=64,.max_surfaces=16,.max_resource_bytes=64<<20,.polyofs_scale=1,.require_observed=1};
        DvrStreamGl *normal=dvr_stream_gl_create(proc,&opt),*scratch=dvr_stream_gl_create(proc,&opt);assert(normal&&scratch);
        DvrStreamSemanticSet *p=dvr_stream_semantic_create_observed(8),*q=dvr_stream_semantic_create_observed(8);assert(p&&q);
        NormalSurfaces n=normal_surfaces();DvrCmdLease lease=DVR_CMD_LEASE_INIT;DvrStreamWalkStats st={0};
        DvrStreamSemanticPassReceipt pass={.world=101,.pass=303,.camera=202,.projection_space=404,.draw_count=1,.camera_coverage=DVR_SEM_DIRECT_CAMERA_CLOSED};
        DvrStreamGlOutput a={0},b={0},middle={0};
        unsigned offset=linked_mesh_frame(s,&n,&mesh,1,-.75f);assert(dvr_cmd_acquire(j,&lease));
        DvrStreamSemanticDrawReceipt draw=linked_receipt(lease.current,offset);
        DvrStreamFrameResult r=dvr_stream_gl_endpoint_collect_observed(normal,j,lease.current,&a,100,&st,p,&pass,1,&draw,1);
        if(r!=DVR_STREAM_FRAME_OK)fprintf(stderr,"linked sample root %u: %s\n",mode,dvr_stream_gl_error(normal));
        assert(r==DVR_STREAM_FRAME_OK);dvr_cmd_release(j,&lease);normal_mark_valid(&n);
        if(mode==CHANGED_GEOMETRY)replacement=linked_mesh(j);
        offset=linked_mesh_frame(s,&n,mode==CHANGED_GEOMETRY?&replacement:&mesh,2,-.25f);
        assert(dvr_cmd_acquire(j,&lease)&&lease.previous&&lease.current);
        assert(dvr_stream_gl_prepare_linked_scratch(scratch,normal,j,&lease));
        /* A prepared clone is not an ordinary endpoint executor. */
        assert(dvr_stream_gl_endpoint(scratch,j,lease.current,&middle,100,&st)==DVR_STREAM_FRAME_BASE&&!middle.fence);
        draw=linked_receipt(lease.current,offset);
        if(mode==WRONG_CURSOR)draw.at.at.offset-=8;
        if(mode==CHANGED_CAMERA){pass.projection_space++;}
        if(mode==NO_CAMERA_CLOSURE)pass.camera_coverage=0;
        r=dvr_stream_gl_endpoint_collect_observed(normal,j,lease.current,&b,100,&st,q,&pass,1,&draw,mode==NO_RECEIPT?0:1);
        if(r!=DVR_STREAM_FRAME_OK)fprintf(stderr,"linked sample current %u: %s\n",mode,dvr_stream_gl_error(normal));
        assert(r==DVR_STREAM_FRAME_OK);finish();
        check(a.texture[0],200,30,0,255,0);check(a.texture[0],200,60,255,0,0);
        check(b.texture[0],200,90,0,255,0);check(b.texture[0],200,60,0,0,0);
        check(b.texture[0],200,140,255,0,0);check(b.texture[1],160,120,0,0,255);
        DvrStreamCameraPair camera;
        int camera_ok=dvr_stream_semantic_camera_pair(p,q,j,&lease,303,1,2,&camera);
        assert(camera_ok==(mode==GOOD||mode==CHANGED_GEOMETRY));
        r=dvr_stream_gl_sample_observed(scratch,normal,j,&lease,p,q,1,2,.5f,&middle,100,&st);
        if(mode==GOOD||mode==NO_CAMERA_CLOSURE){
            if(r!=DVR_STREAM_FRAME_OK)fprintf(stderr,"linked scratch %u: %s\n",mode,dvr_stream_gl_error(scratch));
            assert(r==DVR_STREAM_FRAME_OK&&middle.tick==2&&middle.previous_tick==1&&middle.alpha==.5f);finish();
            check(middle.texture[0],200,60,0,255,0);check(middle.texture[0],200,30,0,0,0);check(middle.texture[0],200,90,0,0,0);
            check(middle.texture[0],200,140,255,0,0);check(middle.texture[1],160,120,0,0,255);
            check(a.texture[0],200,30,0,255,0);check(b.texture[0],200,90,0,255,0);
            dvr_stream_gl_output_release(scratch,&middle);
        }else assert(r!=DVR_STREAM_FRAME_OK&&!middle.fence&&!middle.texture[0]&&!middle.texture[1]);
        assert(dvr_stream_gl_sample_observed(scratch,normal,j,&lease,p,q,1,2,.5f,&middle,100,&st)==DVR_STREAM_FRAME_BASE&&!middle.fence);
        assert(!dvr_stream_gl_prepare_linked_scratch(scratch,normal,j,&lease)); /* already advanced */
        dvr_cmd_release(j,&lease);
        dvr_stream_gl_output_release(normal,&a);dvr_stream_gl_output_release(normal,&b);
        dvr_stream_semantic_destroy(p);dvr_stream_semantic_destroy(q);dvr_stream_gl_destroy(scratch);dvr_stream_gl_destroy(normal);
        for(unsigned i=0;i<3;i++){assert(dvr_cmd_version_release(j,mesh.ref[i]));if(replacement.ref[i].generation)assert(dvr_cmd_version_release(j,replacement.ref[i]));}
        assert(dvr_cmd_source_destroy(s));
    }
    puts("strict linked OBS fractional H3D scratch, retained partial top/bottom pixels, immutable endpoints, semantic and geometry negatives PASS");
}
/* The fixture supplies explicit author-side identities for TWO actual
 * issued world passes. The consumer cannot infer single-use authority from
 * the first draw, nor silently omit a known related draw. */
static void linked_pass_inventory_test(void){
    enum { UNRELATED,RELATED,OMITTED,SWAPPED,BAD_COUNT,ALL_UNPROVED,PRIOR_UNPROVED,CURRENT_UNPROVED,MODES };
    for(unsigned mode=0;mode<MODES;mode++){
        source_token=0;DvrCmdSource *s=dvr_cmd_source_create((DvrCmdLimits){256,131072,512,2<<20},1024);assert(s);
        DvrCmdJournal *j=dvr_cmd_source_journal(s);LinkedMesh mesh=linked_mesh(j);NormalSurfaces n=normal_surfaces();
        DvrStreamGlOptions opt={.scale=1,.wide_rows=400,.max_resources=64,.max_surfaces=16,.max_resource_bytes=64<<20,.polyofs_scale=1,.require_observed=1};
        DvrStreamGl *normal=dvr_stream_gl_create(proc,&opt),*scratch=dvr_stream_gl_create(proc,&opt);assert(normal&&scratch);
        DvrStreamSemanticSet *p=dvr_stream_semantic_create_observed(8),*q=dvr_stream_semantic_create_observed(8);assert(p&&q);
        DvrStreamSemanticPassReceipt pass[2]={{.world=101,.pass=303,.camera=202,.projection_space=404,.draw_count=1,.camera_coverage=DVR_SEM_DIRECT_CAMERA_CLOSED},
            {.world=101,.pass=304,.camera=202,.projection_space=404,.draw_count=1}};
        DvrCmdLease l=DVR_CMD_LEASE_INIT;DvrStreamWalkStats st={0};DvrStreamGlOutput a={0},b={0},middle={0};
        for(unsigned tick=1;tick<=2;tick++){
            unsigned second=0,first=linked_mesh_frame_passes(s,&n,&mesh,tick,tick==1?-.75f:-.25f,-1,NULL,&second);
            assert(dvr_cmd_acquire(j,&l));if(tick==2)assert(dvr_stream_gl_prepare_linked_scratch(scratch,normal,j,&l));
            DvrStreamSemanticDrawReceipt draw[2]={linked_pass_receipt(l.current,first,303),linked_pass_receipt(l.current,second,304)};
            draw[1].pass_index=1;draw[1].branch=DVR_SEM_OTHER_WORLD;draw[1].scope.world_eligible=0;draw[1].flags=0;
            if(mode!=RELATED){++draw[1].scope.id.owner;++draw[1].scope.id.lifetime;}
            unsigned np=2,nd=2;
            if(tick==2){
                if(mode==OMITTED)np=nd=1;
                if(mode==SWAPPED){DvrStreamSemanticDrawReceipt tmp=draw[0];draw[0]=draw[1];draw[1]=tmp;}
                if(mode==BAD_COUNT)pass[0].draw_count=2;
            }
            int unproved=mode==ALL_UNPROVED||(mode==PRIOR_UNPROVED&&tick==1)||(mode==CURRENT_UNPROVED&&tick==2);
            if(unproved){
                draw[1]=unproved_receipt(draw[1]);np=1;
                if(mode==ALL_UNPROVED){draw[0]=unproved_receipt(draw[0]);np=0;}
            }
            DvrStreamSemanticSet *set=tick==1?p:q;
            const DvrStreamSemanticPassReceipt *passes=np?pass:NULL;
            if(unproved){
                /* The complete explicit inventory is structurally valid,
                 * even with no proven pass. Every omitted, misordered or
                 * authority-bearing UNPROVED occurrence is invalid. */
                DvrStreamSemanticDrawReceipt bad[2]={draw[0],draw[1]};
                assert(dvr_stream_semantic_begin_observed(set,j,l.current,passes,np,draw,nd));
                assert(!dvr_stream_semantic_ready(set,j,&l.current->tick,l.current->seal_ns));
                assert(!dvr_stream_semantic_begin_observed(set,j,l.current,passes,np,draw,nd-1));
                bad[0]=draw[1];bad[1]=draw[0];
                assert(!dvr_stream_semantic_begin_observed(set,j,l.current,passes,np,bad,nd));
                bad[0]=draw[0];bad[1]=draw[1];bad[1].at.at.offset-=8;
                assert(!dvr_stream_semantic_begin_observed(set,j,l.current,passes,np,bad,nd));
                bad[1]=draw[1];bad[1].scope.id.lifetime=1;
                assert(!dvr_stream_semantic_begin_observed(set,j,l.current,passes,np,bad,nd));
                bad[1]=draw[1];bad[1].scope.palette_layout=1;
                assert(!dvr_stream_semantic_begin_observed(set,j,l.current,passes,np,bad,nd));
                bad[1]=draw[1];bad[1].scope.world_eligible=1;
                assert(!dvr_stream_semantic_begin_observed(set,j,l.current,passes,np,bad,nd));
                bad[1]=draw[1];bad[1].flags=DVR_SEM_SINGLE_WORLD;
                assert(!dvr_stream_semantic_begin_observed(set,j,l.current,passes,np,bad,nd));
                bad[1]=draw[1];bad[1].pass_index=0;
                assert(!dvr_stream_semantic_begin_observed(set,j,l.current,passes,np,bad,nd));
            }
            DvrStreamFrameResult r=dvr_stream_gl_endpoint_collect_observed(normal,j,l.current,tick==1?&a:&b,100,&st,set,passes,np,draw,nd);
            if(r!=DVR_STREAM_FRAME_OK)fprintf(stderr,"linked pass inventory %u tick%u: %s\n",mode,tick,dvr_stream_gl_error(normal));
            assert(r==DVR_STREAM_FRAME_OK);finish();
            check_semantic_ready(set,j,l.current,!unproved&&(tick==1||(mode!=OMITTED&&mode!=SWAPPED&&mode!=BAD_COUNT)));
            if(tick==1){check(a.texture[0],200,30,0,255,0);check(a.texture[0],200,150,0,255,0);dvr_cmd_release(j,&l);normal_mark_valid(&n);}
        }
        check(b.texture[0],200,90,0,255,0);check(b.texture[0],200,150,0,255,0);check(b.texture[1],160,120,0,0,255);
        if(mode>=ALL_UNPROVED){DvrStreamCameraPair camera;assert(!dvr_stream_semantic_camera_pair(p,q,j,&l,303,1,2,&camera));}
        DvrStreamFrameResult r=dvr_stream_gl_sample_observed(scratch,normal,j,&l,p,q,1,2,.5f,&middle,100,&st);
        if(mode==UNRELATED){
            if(r!=DVR_STREAM_FRAME_OK)fprintf(stderr,"linked independent pass scratch: %s\n",dvr_stream_gl_error(scratch));
            assert(r==DVR_STREAM_FRAME_OK&&middle.alpha==.5f);finish();check(middle.texture[0],200,60,0,255,0);
            check(middle.texture[0],200,150,0,255,0);check(middle.texture[1],160,120,0,0,255);
            dvr_stream_gl_output_release(scratch,&middle);
        }else assert(r!=DVR_STREAM_FRAME_OK&&!middle.fence&&!middle.texture[0]&&!middle.texture[1]);
        check(a.texture[0],200,30,0,255,0);check(b.texture[0],200,90,0,255,0);dvr_cmd_release(j,&l);
        dvr_stream_gl_output_release(normal,&a);dvr_stream_gl_output_release(normal,&b);
        dvr_stream_semantic_destroy(p);dvr_stream_semantic_destroy(q);dvr_stream_gl_destroy(scratch);dvr_stream_gl_destroy(normal);
        for(unsigned i=0;i<3;i++)assert(dvr_cmd_version_release(j,mesh.ref[i]));
        assert(dvr_cmd_source_destroy(s));
    }
    puts("strict two issued world passes: unrelated substitution, related/omitted/reordered/miscounted rejection, explicit all/mixed unproved inventory and exact readiness PASS");
}
/* Exercise Main's real bridge with the SAME linked native-source fixture.
 * The callback owns explicit fixture author evidence, not inferred live
 * identities. Production must supply its actual in-band author inventory. */
typedef struct {
    DvrStreamSemanticPassReceipt pass;
    DvrStreamSemanticDrawReceipt draw;
    unsigned offset,reads,missing,wrong,unproved;
} BridgeFixtureInventory;
static int bridge_fixture_inventory(void *ctx,const DvrCmdJournal *j,const DvrCmdFrame *f,DvrDesktopInventory *out){
    (void)j;BridgeFixtureInventory *a=ctx;++a->reads;
    if(a->missing)return 0;
    a->draw=linked_receipt(f,a->offset);
    if(a->wrong)a->draw.at.at.offset-=8;
    if(a->unproved){a->draw=unproved_receipt(a->draw);*out=(DvrDesktopInventory){.draws=&a->draw,.draw_count=1};return 1;}
    *out=(DvrDesktopInventory){.passes=&a->pass,.draws=&a->draw,.pass_count=1,.draw_count=1};return 1;
}
typedef struct {uint64_t now,deadline;unsigned calls,expire_on;} BridgeFixtureClock;
static uint64_t bridge_fixture_clock(void *ctx){
    BridgeFixtureClock *c=ctx;++c->calls;
    return c->expire_on&&c->calls>=c->expire_on?c->deadline:c->now;
}
static GLenum (GLPCS *bridge_real_wait)(void *,GLbitfield,uint64_t);
static void (GLPCS *bridge_real_blit)(GLint,GLint,GLint,GLint,GLint,GLint,GLint,GLint,GLbitfield,GLenum);
static unsigned bridge_waits,bridge_force_pending,bridge_blits;
static void GLPCS bridge_blit(GLint a,GLint b,GLint c,GLint d,GLint e,GLint f,GLint g,GLint h,GLbitfield m,GLenum filter){
    ++bridge_blits;bridge_real_blit(a,b,c,d,e,f,g,h,m,filter);
}
static GLenum GLPCS bridge_wait(void *f,GLbitfield flags,uint64_t timeout){
    assert(!flags&&!timeout);++bridge_waits;
    return bridge_force_pending?0x911B:bridge_real_wait(f,flags,timeout);
}
static void *bridge_proc(const char *name){
    if(!strcmp(name,"glClientWaitSync")){
        bridge_real_wait=(__typeof__(bridge_real_wait))proc(name);assert(bridge_real_wait);return (void*)bridge_wait;
    }
    if(!strcmp(name,"glBlitFramebuffer")){
        bridge_real_blit=(__typeof__(bridge_real_blit))proc(name);assert(bridge_real_blit);return (void*)bridge_blit;
    }
    return proc(name);
}
static DvrDesktopEndpointTicket bridge_ticket(unsigned tick){return (DvrDesktopEndpointTicket){.tick=normal_tick(tick),.seal_ns=tick*100+1};}
static void bridge_no_retained_lease(DvrCmdJournal *j){
    DvrCmdLease a=DVR_CMD_LEASE_INIT,b=DVR_CMD_LEASE_INIT;
    assert(dvr_cmd_acquire(j,&a)&&dvr_cmd_acquire(j,&b));dvr_cmd_release(j,&b);dvr_cmd_release(j,&a);
}
static void inventory_camera_pair(DvrCmdSource *s){
    ROp ops[2]={ {.type=ROP_VS_FLOAT,.unit=4,.u.vsf={.reg=86}},
                  {.type=ROP_VS_FLOAT,.unit=3,.u.vsf={.reg=90}} };
    uint32_t raw[4];for(unsigned i=0;i<2;i++){raw[i*2]=++source_token;raw[i*2+1]=RENDER_MARK;}
    DvrCmdGraphicsRequest q={.kind=DVR_CMD_REQ_COMMAND,.u.command={.addr=0x420000,.size=sizeof raw}};
    uint64_t req=dvr_cmd_source_request(s,&q);assert(req);dvr_cmd_source_raw(s,q.u.command.addr,raw,sizeof raw);
    for(unsigned i=0;i<2;i++){
        dvr_cmd_source_raw_word(s,i*8,1,raw[i*2]);dvr_cmd_source_marker(s,i*8,raw[i*2],raw[i*2],ops+i);
        obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_CAMERA_WRITER,.flags=DVR_CMD_OBS_EXECUTED,.request=req,
            .u.camera_writer={.generation=1,.renderer=0x11,.camera=0x22,.view_object=0x33,.projection_object=0x44,
                .role=0,.eye=0,.part=i?DVR_CMD_CAMERA_VIEW:DVR_CMD_CAMERA_PROJECTION,.reg=i?90:86,.count=i?3:4}},q.u.command.addr+i*8);
    }
    dvr_cmd_source_leave(s);obs_end(s,req,q.kind);
}
static void production_inventory_test(void){
    source_token=0;
    DvrCmdSource *s=dvr_cmd_source_create((DvrCmdLimits){256,131072,512,2<<20},1024);assert(s);
    DvrCmdJournal *j=dvr_cmd_source_journal(s);NormalSurfaces n=normal_surfaces();
    DvrStreamInventory *a=dvr_stream_inventory_create(8),*small=dvr_stream_inventory_create(1);assert(a&&small);
    DvrStreamInventory *production=dvr_stream_inventory_create(DVR_RIGID_MATCH_MAX);
    assert(production&&!dvr_stream_inventory_create(DVR_RIGID_MATCH_MAX+1));
    dvr_stream_inventory_destroy(production);
    DvrDesktopEndpointTicket t={0};assert(!dvr_stream_inventory_latest_ticket(j,&t));
    assert(dvr_cmd_source_begin(s,lineage_tick(1)));normal_registry(s,&n,1);
    observed_fill_value(s,n.a,0x000000ff);inventory_camera_pair(s);lineage_draw_scoped(s,1,1,3,1);
    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_PASS_END,.flags=DVR_CMD_OBS_EXECUTED,
        .u.pass_end={.generation=1,.renderer=0x11,.draws=2}},0);
    observed_fill_value(s,n.b,0x0000ffff);
    observed_transfer(s,n.a,n.img,240,1);observed_transfer(s,n.b,n.bottom,240,1);
    normal_scan(s,n.d,n.img,0,1);normal_scan(s,n.e,n.bottom,1,1);
    DvrCmdPresent p=normal_present(&n);assert(dvr_cmd_source_finish(s,&p,101,1));
    assert(dvr_stream_inventory_latest_ticket(j,&t)&&t.tick.tick==1&&t.tick.scene==11&&t.tick.cut==7&&
        !t.tick.base_tick&&t.tick.time_ns==100&&t.seal_ns==101);bridge_no_retained_lease(j);
    DvrCmdLease l=DVR_CMD_LEASE_INIT;assert(dvr_cmd_acquire(j,&l));
    DvrDesktopInventory inv={0};
    assert(dvr_stream_inventory_read(a,j,l.current,&inv)&&inv.draw_count==2&&!inv.pass_count&&!inv.passes);
    DvrStreamInventoryAudit audit={0};assert(dvr_stream_inventory_audit(a,&audit)&&audit.issued==2&&
        audit.paired_cameras==1&&audit.closed_passes==1&&audit.closed_draws==2&&!audit.authored_draws&&audit.branch[0]==2);
    for(unsigned i=0;i<2;i++){
        const DvrStreamSemanticDrawReceipt *r=inv.draws+i;const DvrRigidId zero={0};
        assert(r->at.kind==DVR_CMD_RANGE&&r->at.at.kind==DVR_CMD_CURSOR_RAW&&r->at.at.offset==(9+i)*8&&
            r->at.source==0x410000&&r->branch==DVR_SEM_UNPROVED&&r->pass_index==UINT_MAX&&!r->flags&&
            !r->scope.world_eligible&&!r->scope.palette_layout&&!dvr_rigid_id_compare(&r->scope.id,&zero));
    }
    assert(!dvr_stream_inventory_read(small,j,l.current,&inv)&&!inv.draws&&!inv.draw_count);
    DvrCmdFrame f=*l.current;f.flags=DVR_CMD_FRAME_CANDIDATE;
    assert(!dvr_stream_inventory_read(a,j,&f,&inv)&&!inv.draws);
    f=*l.current;DvrCmdEvent *events=malloc(f.event_count*sizeof *events);assert(events);
    memcpy(events,f.events,f.event_count*sizeof *events);f.events=events;
    size_t one=SIZE_MAX,two=SIZE_MAX;
    for(size_t i=0;i<f.event_count;i++)if(events[i].location.kind==DVR_CMD_OBSERVATION){
        DvrCmdObservation o;assert(events[i].size==sizeof o);memcpy(&o,f.bytes+events[i].offset,sizeof o);
        if(o.kind==DVR_CMD_OBS_DRAW_ISSUED){if(one==SIZE_MAX)one=i;else two=i;}
    }
    assert(one!=SIZE_MAX&&two!=SIZE_MAX);events[two].location=events[one].location;
    assert(!dvr_stream_inventory_read(a,j,&f,&inv)&&!inv.draw_count);free(events);
    assert(!dvr_stream_inventory_audit(a,&audit)&&!audit.issued);
    assert(dvr_stream_inventory_read(a,j,l.current,&inv)&&inv.draw_count==2);
    DvrStreamGlOptions opt={.scale=1,.wide_rows=400,.max_resources=64,.max_surfaces=16,.max_resource_bytes=64<<20,.polyofs_scale=1,.require_observed=1};
    DvrDesktopEndpoint *production_endpoint=dvr_desktop_endpoint_create_observed(j,proc,&opt,DVR_RIGID_MATCH_MAX);
    assert(production_endpoint);dvr_desktop_endpoint_destroy(production_endpoint);
    assert(!dvr_desktop_endpoint_create_observed(j,proc,&opt,DVR_RIGID_MATCH_MAX+1));
    DvrStreamGl *c=dvr_stream_gl_create(proc,&opt);DvrStreamSemanticSet *set=dvr_stream_semantic_create_observed(8);assert(c&&set);
    DvrStreamGlOutput o={0};assert(dvr_stream_gl_endpoint_collect_observed(c,j,l.current,&o,100,NULL,set,
        inv.passes,inv.pass_count,inv.draws,inv.draw_count)==DVR_STREAM_FRAME_OK);
    assert(!dvr_stream_semantic_ready(set,j,&t.tick,t.seal_ns));finish();check(o.texture[0],200,120,255,0,0);check(o.texture[1],160,120,0,0,255);
    dvr_stream_gl_output_release(c,&o);dvr_stream_semantic_destroy(set);dvr_stream_gl_destroy(c);
    dvr_cmd_release(j,&l);dvr_cmd_cut(j);
    assert(!dvr_stream_inventory_latest_ticket(j,&t)&&!t.tick.tick);
    dvr_stream_inventory_destroy(a);dvr_stream_inventory_destroy(small);assert(dvr_cmd_source_destroy(s));
    puts("production in-band issued inventory: exact ordered generic draws, capacity/duplicate/candidate negatives, exact ticket, two LCD pixels and zero authority PASS");
}
static void bridge_sample_test(void){
    enum { GOOD,MISSING_INVENTORY,BAD_INVENTORY,EXPIRED_BEFORE,EXPIRED_AFTER,BUDGET,PENDING,EXPIRED_COMPOSE,INVALID_ALPHA,
        PRIOR_BAD,PRIOR_UNPROVED,CURRENT_UNPROVED,PRODUCTION_UNPROVED,MODES };
    unsigned normal_blits=0,good_blits=0;
    GLuint target,cfbo;gen(1,&target);bind(GL_TEXTURE_2D,target);image(GL_TEXTURE_2D,0,GL_RGBA8,800,480,0,GL_RGBA,GL_UNSIGNED_BYTE,NULL);
    genfbo(1,&cfbo);bindfbo(GL_FRAMEBUFFER,cfbo);attach(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,target,0);
    assert(status(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE);
    LayoutConfig lc;layout_defaults(&lc);lc.linear_filter=0;lc.brightness=100;lc.contrast=100;lc.cvd=0;
    Layout layout={.ww=800,.wh=480,.r={{0,0,400,240},{0,240,320,240}},.visible={1,1},.order={0,1}};
    for(unsigned mode=0;mode<MODES;mode++){
        source_token=0;bridge_waits=bridge_force_pending=bridge_blits=0;
        DvrCmdSource *s=dvr_cmd_source_create((DvrCmdLimits){256,131072,512,2<<20},1024);assert(s);
        DvrCmdJournal *j=dvr_cmd_source_journal(s);LinkedMesh mesh=linked_mesh(j);NormalSurfaces n=normal_surfaces();
        DvrStreamGlOptions opt={.scale=1,.wide_rows=400,.max_resources=64,.max_surfaces=16,.max_resource_bytes=64<<20,.polyofs_scale=1,.require_observed=1};
        DvrDesktopEndpoint *b=dvr_desktop_endpoint_create_observed(j,bridge_proc,&opt,8);assert(b);
        BridgeFixtureInventory inv={.pass={.world=101,.pass=303,.camera=202,.projection_space=404,.draw_count=1,.camera_coverage=DVR_SEM_DIRECT_CAMERA_CLOSED}};
        DvrStreamInventory *adapter=mode==PRODUCTION_UNPROVED?dvr_stream_inventory_create(8):NULL;
        if(mode==PRODUCTION_UNPROVED)assert(adapter);
        DvrDesktopInventoryRead read=adapter?dvr_stream_inventory_read:bridge_fixture_inventory;
        void *read_ctx=adapter?(void*)adapter:(void*)&inv;
        BridgeFixtureClock clock={.now=100,.deadline=1000};
        DvrDesktopSampleOffer offer={.clock=bridge_fixture_clock,.clock_context=&clock,.deadline_ns=clock.deadline,
            .alpha=.5f,.max_turn_rad=1,.max_translation=2,.op_budget=100};
        DvrDesktopEndpointTicket a=bridge_ticket(1),cur=bridge_ticket(2),next=bridge_ticket(3);
        inv.offset=linked_mesh_frame(s,&n,&mesh,1,-.75f);
        inv.wrong=mode==PRIOR_BAD;inv.unproved=mode==PRIOR_UNPROVED;
        DvrDesktopEndpointResult r=dvr_desktop_endpoint_prepare_observed(b,&a,100,read,read_ctx,NULL);
        assert(r==DVR_DESKTOP_READY||r==DVR_DESKTOP_PENDING);finish();bridge_no_retained_lease(j);
        assert(dvr_desktop_endpoint_compose(b,&a,cfbo,&layout,&lc)==DVR_DESKTOP_READY);
        check(target,200,270,0,255,0);check(target,160,120,0,0,255);
        assert(dvr_desktop_sample_current(b,&a,bridge_fixture_clock,&clock)==DVR_DESKTOP_UNAVAILABLE);
        normal_mark_valid(&n);inv.offset=linked_mesh_frame(s,&n,&mesh,2,-.25f);
        inv.missing=mode==MISSING_INVENTORY;inv.wrong=mode==BAD_INVENTORY;inv.unproved=mode==CURRENT_UNPROVED;
        if(mode==EXPIRED_BEFORE)clock.now=clock.deadline;
        if(mode==EXPIRED_AFTER)clock.expire_on=3;
        if(mode==BUDGET)offer.op_budget=1;
        if(mode==INVALID_ALPHA)offer.alpha=1;
        if(mode==PENDING)bridge_force_pending=1;
        bridge_blits=0;r=dvr_desktop_endpoint_prepare_observed(b,&cur,100,read,read_ctx,&offer);
        if(mode==GOOD)good_blits=bridge_blits;
        if(mode==MISSING_INVENTORY){normal_blits=bridge_blits;assert(normal_blits&&good_blits>normal_blits);}
        if(mode==PRIOR_BAD||mode==PRIOR_UNPROVED||mode==CURRENT_UNPROVED||mode==PRODUCTION_UNPROVED)assert(bridge_blits==normal_blits);
        if(r!=DVR_DESKTOP_READY&&r!=DVR_DESKTOP_PENDING)fprintf(stderr,"bridge sample normal mode%u: %s\n",mode,dvr_desktop_endpoint_error(b));
        assert(r==DVR_DESKTOP_READY||r==DVR_DESKTOP_PENDING);finish();bridge_no_retained_lease(j);
        if(mode==PENDING){assert(r==DVR_DESKTOP_PENDING&&dvr_desktop_sample_current(b,&cur,bridge_fixture_clock,&clock)==DVR_DESKTOP_PENDING);bridge_force_pending=0;}
        assert(dvr_desktop_endpoint_current(b,&cur)==DVR_DESKTOP_READY);
        unsigned reads=inv.reads,calls=clock.calls;
        assert(dvr_desktop_endpoint_prepare_observed(b,&cur,100,read,read_ctx,&offer)==DVR_DESKTOP_READY);
        assert(inv.reads==reads&&clock.calls==calls); /* no delta replay */
        if(mode==GOOD||mode==PENDING||mode==EXPIRED_COMPOSE){
            if(mode==EXPIRED_COMPOSE)clock.expire_on=clock.calls+3;
            r=dvr_desktop_sample_compose(b,&cur,bridge_fixture_clock,&clock,cfbo,&layout,&lc);
            if(mode==EXPIRED_COMPOSE){assert(r==DVR_DESKTOP_EXPIRED);assert(dvr_desktop_sample_current(b,&cur,bridge_fixture_clock,&clock)==DVR_DESKTOP_UNAVAILABLE);}
            else{if(r!=DVR_DESKTOP_READY)fprintf(stderr,"bridge fractional mode%u: %s\n",mode,dvr_desktop_endpoint_error(b));
                assert(r==DVR_DESKTOP_READY);check(target,200,300,0,255,0);check(target,200,270,0,0,0);check(target,200,330,0,0,0);check(target,160,120,0,0,255);}
        }else assert(dvr_desktop_sample_current(b,&cur,bridge_fixture_clock,&clock)==DVR_DESKTOP_UNAVAILABLE);
        assert(dvr_desktop_endpoint_compose(b,&cur,cfbo,&layout,&lc)==DVR_DESKTOP_READY);
        check(target,200,330,0,255,0);check(target,200,300,0,0,0);check(target,200,380,255,0,0);check(target,160,120,0,0,255);
        inv.missing=inv.wrong=inv.unproved=0;clock.now=100;clock.expire_on=0;
        inv.offset=linked_mesh_frame(s,&n,&mesh,3,-.5f);
        if(mode==GOOD||mode==PENDING)assert(dvr_desktop_sample_current(b,&cur,bridge_fixture_clock,&clock)==DVR_DESKTOP_STALE);
        int recovery=mode==PRIOR_BAD||mode==PRIOR_UNPROVED;
        bridge_blits=0;r=dvr_desktop_endpoint_prepare_observed(b,&next,100,read,read_ctx,recovery?&offer:NULL);
        assert(r==DVR_DESKTOP_READY||r==DVR_DESKTOP_PENDING);finish();bridge_no_retained_lease(j);
        if(recovery){assert(bridge_blits>normal_blits);assert(dvr_desktop_sample_current(b,&next,bridge_fixture_clock,&clock)==DVR_DESKTOP_READY);}
        assert(dvr_desktop_endpoint_compose(b,&next,cfbo,&layout,&lc)==DVR_DESKTOP_READY);
        check(target,200,300,0,255,0);check(target,200,330,0,0,0);check(target,160,120,0,0,255);
        assert(bridge_waits);dvr_desktop_endpoint_destroy(b);dvr_stream_inventory_destroy(adapter);
        for(unsigned i=0;i<3;i++)assert(dvr_cmd_version_release(j,mesh.ref[i]));
        assert(dvr_cmd_source_destroy(s));
    }
    delfbo(1,&cfbo);deltex(1,&target);
    puts("real desktop linked sample bridge: midpoint/normal pixels, deadline/budget/inventory/stale negatives, no clone for unproved/invalid prior, recovery, zero wait and no retained lease PASS");
}
/* Both issued paths work even when the observer starts after the last
 * batch marker. An absent receipt is never an implicit ordinary draw.
 * Corrupt private copies to test independent rejection. */
static void selected_batch_test(void){
    enum { SELECTED_ONLY,SELECTED_AND_WRITER,ORDINARY_RECEIPT,ORDINARY_TO_BATCH,BATCH_TO_ORDINARY,CONTRADICTORY_WRITER,MISSING_CURRENT,
        WRONG_PARENT,WRONG_CAMERA,STALE,DUPE,WRONG_INDEX_SCOPE,BAD_BINDING,
        MISSING_ISSUED,DUP_ISSUED,WRONG_ISSUED_SOURCE,WRONG_ISSUED_PARENT,WRONG_ISSUED_COUNT,
        WRONG_ISSUED_GENERATION,WRONG_ISSUED_KEY,ORDINARY_EXTRA,ORPHAN_ISSUED,
        WRONG_ISSUED_PRIM,WRONG_ISSUED_INDEX,WRONG_ISSUED_FLAGS,MISSING_ORDINARY_RECEIPT,LATE_INSTANCE,MODES };
    const char *why[]={NULL,NULL,NULL,NULL,NULL,"selected instance contradicts batch writer",
        "missing current selected instance resource","selected instance draw scope mismatch","selected instance draw scope mismatch",
        "selected instance outside H3D draw","duplicate selected instance resource","missing H3D index","invalid selected instance resource",
        "missing issued draw receipt","invalid issued draw receipt","issued draw scope mismatch","issued draw scope mismatch","issued draw scope mismatch",
        "issued instance selection mismatch","issued instance selection mismatch","issued ordinary draw has instance selection","issued receipt outside draw",
        "issued draw scope mismatch","issued draw scope mismatch","invalid issued draw receipt","missing issued draw receipt",
        "instance selection after issued receipt"};
    for(unsigned mode=0;mode<MODES;mode++){
        source_token=0;DvrCmdSource *s=dvr_cmd_source_create((DvrCmdLimits){256,131072,512,2<<20},1024);assert(s);
        DvrCmdJournal *j=dvr_cmd_source_journal(s);LinkedMesh mesh=linked_mesh(j);LinkedInstances instance=linked_instances(j,.5f);
        DvrStreamGlOptions opt={.scale=1,.wide_rows=400,.max_resources=64,.max_surfaces=16,.max_resource_bytes=64<<20,.polyofs_scale=1,.require_observed=1};
        DvrStreamGl *c=dvr_stream_gl_create(proc,&opt);assert(c);NormalSurfaces n=normal_surfaces();
        int writer=mode==SELECTED_AND_WRITER||mode==MISSING_CURRENT?1:mode==CONTRADICTORY_WRITER?0:-1;
        int ordinary=mode==ORDINARY_RECEIPT||mode==ORDINARY_TO_BATCH||mode==MISSING_ORDINARY_RECEIPT;
        linked_mesh_frame_impl(s,&n,&mesh,1,-.75f,writer,ordinary||mode==MISSING_CURRENT?NULL:&instance);
        DvrCmdLease l=DVR_CMD_LEASE_INIT;assert(dvr_cmd_acquire(j,&l));DvrCmdFrame f=*l.current;
        DvrCmdEvent *events=NULL;unsigned char *bytes=NULL;
        if(mode>=WRONG_PARENT){
            events=malloc((f.event_count+1)*sizeof *events);bytes=malloc(f.byte_count);assert(events&&bytes);
            memcpy(events,f.events,f.event_count*sizeof *events);memcpy(bytes,f.bytes,f.byte_count);f.events=events;f.bytes=bytes;
            size_t selection=SIZE_MAX,index=SIZE_MAX,first=SIZE_MAX,issued=SIZE_MAX;
            DvrCmdResourceBinding b={0};
            DvrCmdObservation receipt={0};
            for(size_t i=0;i<f.event_count;i++){
                if(events[i].location.kind==DVR_CMD_RESOURCE&&events[i].size==sizeof b){
                    DvrCmdResourceBinding q;memcpy(&q,bytes+events[i].offset,sizeof q);
                    if(q.kind==DVR_CMD_RES_INSTANCE){assert(selection==SIZE_MAX);selection=i;b=q;}
                    if(q.kind==DVR_CMD_RES_INDEX){assert(index==SIZE_MAX);index=i;}
                }else if(events[i].location.kind==DVR_CMD_OBSERVATION&&events[i].size==sizeof receipt){
                    DvrCmdObservation q;memcpy(&q,bytes+events[i].offset,sizeof q);
                    if(q.kind==DVR_CMD_OBS_DRAW_ISSUED){assert(issued==SIZE_MAX);issued=i;receipt=q;}
                }
            }
            assert((ordinary||selection!=SIZE_MAX)&&index!=SIZE_MAX&&issued!=SIZE_MAX);
            for(size_t i=0;i<issued;i++)if(events[i].location.occurrence==events[issued].location.occurrence&&
                events[i].location.at.offset==events[issued].location.at.offset){first=i;break;}
            assert(first!=SIZE_MAX);
            if(mode==WRONG_PARENT)events[selection].location.parent++;
            else if(mode==WRONG_CAMERA)events[selection].location.camera++;
            else if(mode==WRONG_INDEX_SCOPE)events[index].location.caller.offset++;
            else if(mode==DUPE){memmove(events+selection+1,events+selection,(f.event_count-selection)*sizeof *events);++f.event_count;}
            else if(mode==STALE){DvrCmdEvent moved=events[selection];assert(moved.location.at.offset>=8);moved.location.at.offset-=8;
                memmove(events+first+1,events+first,(selection-first)*sizeof *events);events[first]=moved;}
            else if(mode==BAD_BINDING){b.u.buffer.layout=0xdead;memcpy(bytes+events[selection].offset,&b,sizeof b);}
            else if(mode==MISSING_ISSUED||mode==MISSING_ORDINARY_RECEIPT){memmove(events+issued,events+issued+1,(f.event_count-issued-1)*sizeof *events);--f.event_count;}
            else if(mode==DUP_ISSUED){memmove(events+issued+1,events+issued,(f.event_count-issued)*sizeof *events);++f.event_count;}
            else if(mode==WRONG_ISSUED_SOURCE)events[issued].location.source+=8;
            else if(mode==WRONG_ISSUED_PARENT)events[issued].location.parent++;
            else if(mode==LATE_INSTANCE){DvrCmdEvent moved=events[selection];assert(selection<issued);
                memmove(events+selection,events+selection+1,(issued-selection)*sizeof *events);events[issued]=moved;}
            else if(mode==ORPHAN_ISSUED){DvrCmdEvent moved=events[issued];assert(moved.location.at.offset>=8);moved.location.at.offset-=8;
                memmove(events+first+1,events+first,(issued-first)*sizeof *events);events[first]=moved;}
            else{
                if(mode==WRONG_ISSUED_COUNT)receipt.u.draw.count+=3;
                else if(mode==WRONG_ISSUED_GENERATION)++receipt.u.draw.instance_generation;
                else if(mode==WRONG_ISSUED_KEY)receipt.u.draw.instance_key+=8;
                else if(mode==ORDINARY_EXTRA){receipt.u.draw.instances=0;receipt.u.draw.instance_key=receipt.u.draw.instance_generation=0;}
                else if(mode==WRONG_ISSUED_PRIM)receipt.u.draw.primitive=(receipt.u.draw.primitive+1)%3;
                else if(mode==WRONG_ISSUED_INDEX)receipt.u.draw.index_u16^=1;
                else if(mode==WRONG_ISSUED_FLAGS)receipt.flags=0;
                else assert(0);
                memcpy(bytes+events[issued].offset,&receipt,sizeof receipt);
            }
        }
        DvrStreamGlOutput a={0},b={0};DvrStreamWalkStats st={0};
        DvrStreamFrameResult r=dvr_stream_gl_endpoint(c,j,&f,&a,100,&st);
        if(why[mode]){
            if(r==DVR_STREAM_FRAME_OK||strcmp(dvr_stream_gl_error(c),why[mode]))fprintf(stderr,"selected batch %u: %s expected %s\n",mode,dvr_stream_gl_error(c),why[mode]);
            assert(r!=DVR_STREAM_FRAME_OK&&!a.fence&&!a.texture[0]&&!a.texture[1]&&!strcmp(dvr_stream_gl_error(c),why[mode]));
        }else{
            if(r!=DVR_STREAM_FRAME_OK)fprintf(stderr,"selected batch %u: %s\n",mode,dvr_stream_gl_error(c));
            assert(r==DVR_STREAM_FRAME_OK&&a.fence);finish();check(a.texture[0],200,30,0,255,0);
            if(ordinary)check(a.texture[0],200,90,255,0,0);else check(a.texture[0],200,90,0,255,0);
            check(a.texture[0],200,60,255,0,0);check(a.texture[1],160,120,0,0,255);
        }
        free(events);free(bytes);dvr_cmd_release(j,&l);
        if(!why[mode]){
            normal_mark_valid(&n);LinkedInstances current=linked_instances(j,.25f);assert(current.ref.generation!=instance.ref.generation);
            int next_ordinary=mode==ORDINARY_RECEIPT||mode==BATCH_TO_ORDINARY;
            linked_mesh_frame_impl(s,&n,&mesh,2,next_ordinary?-.25f:-.75f,-1,next_ordinary?NULL:&current);assert(dvr_cmd_acquire(j,&l));
            r=dvr_stream_gl_endpoint(c,j,l.current,&b,100,&st);
            if(r!=DVR_STREAM_FRAME_OK)fprintf(stderr,"selected linked batch %u: %s\n",mode,dvr_stream_gl_error(c));
            assert(r==DVR_STREAM_FRAME_OK&&b.tick==2&&b.fence);finish();
            if(next_ordinary){check(b.texture[0],200,30,0,0,0);check(b.texture[0],200,90,0,255,0);}
            else{check(b.texture[0],200,30,0,255,0);check(b.texture[0],200,60,0,255,0);check(b.texture[0],200,90,0,0,0);}
            if(ordinary)check(a.texture[0],200,90,255,0,0);else check(a.texture[0],200,90,0,255,0);
            check(b.texture[0],200,140,255,0,0);check(b.texture[1],160,120,0,0,255);
            dvr_cmd_release(j,&l);assert(dvr_cmd_version_release(j,current.ref));dvr_stream_gl_output_release(c,&b);
        }
        dvr_stream_gl_output_release(c,&a);dvr_stream_gl_destroy(c);assert(dvr_cmd_version_release(j,instance.ref));
        for(unsigned i=0;i<3;i++)assert(dvr_cmd_version_release(j,mesh.ref[i]));
        assert(dvr_cmd_source_destroy(s));
    }
    puts("mandatory issued H3D ordinary/batch receipts, immutable linked raster, exact scope/selection and orphan/mismatch negatives PASS");
}
static DvrStreamFrameResult normal_consume(DvrStreamGl *c,DvrCmdJournal *j,DvrStreamGlOutput *o){
    DvrCmdLease l=DVR_CMD_LEASE_INIT;assert(dvr_cmd_acquire(j,&l)&&!l.held_after_loss);DvrStreamWalkStats st={0};
    DvrStreamFrameResult r=dvr_stream_gl_endpoint(c,j,l.current,o,100,&st);dvr_cmd_release(j,&l);return r;
}
static unsigned linked_texture_uploads;
static void linked_texture_image(GLenum target,GLint level,GLint internal,GLsizei w,GLsizei h,GLint border,GLenum fmt,GLenum type,const void *data){
    if(data&&w==8&&h==8)++linked_texture_uploads;
    image(target,level,internal,w,h,border,fmt,type,data);
}
static void *linked_texture_proc(const char *name){return !strcmp(name,"glTexImage2D")?(void*)linked_texture_image:proc(name);}
static void linked_texture_frame(DvrCmdSource *s,const NormalSurfaces *n,unsigned tick,DvrCmdRef ref,unsigned select){
    assert(dvr_cmd_source_begin(s,normal_tick(tick)));
    if(tick>1)obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_CONTINUITY,.flags=DVR_CMD_OBS_CONTINUITY_COVERED,
        .u.continuity={.previous=normal_tick(tick-1),.current=normal_tick(tick),.previous_seal_ns=(tick-1)*100+1,.mutation_epoch=19}},0);
    normal_registry(s,n,1);observed_fill_value(s,n->a,0x000000ff);
    ROp ops[]={
        {.type=ROP_VIEWPORT,.u.rect={.w=240,.h=400}}, {.type=ROP_SCISSOR},
        {.type=ROP_FRAG,.u.frag={.color_mask=15,.depth_far=1}},
        {.type=ROP_TEXUNIT,.u.tex={.addr=0x800000,.w=8,.h=8,.fmt=TEXFMT_RGBA8}},
        {.type=ROP_TEXCONFIG,.u.texcfg.enable_mask=1}, {.type=ROP_TEV},
        {.type=ROP_PROGRAM,.u.program.id=RPROG_CLIP},
        {.type=ROP_ATTRIB,.unit=0,.u.attrib={.ptr=0x500000,.stride=12,.type=RATTR_FLOAT,.count=3}},
        {.type=ROP_ATTRIB,.unit=1,.u.attrib.konst={1,1,1,1}},
        {.type=ROP_ATTRIB,.unit=2,.u.attrib.konst={.5f,.5f,0,1}},
        {.type=ROP_DRAW,.u.draw={.count=3,.prim=RPRIM_TRIANGLES}}
    };
    for(unsigned k=0;k<6;k++)ops[5].u.tev.stage[k].src_rgb[0]=ops[5].u.tev.stage[k].src_a[0]=k?15:3;
    uint32_t raw[sizeof ops/sizeof *ops*2];
    for(unsigned i=0;i<sizeof ops/sizeof *ops;i++){raw[2*i]=++source_token;raw[2*i+1]=RENDER_MARK;}
    DvrCmdGraphicsRequest q={.kind=DVR_CMD_REQ_COMMAND,.u.command={.addr=0x410000,.size=sizeof raw}};
    uint64_t req=dvr_cmd_source_request(s,&q);assert(req);dvr_cmd_source_raw(s,q.u.command.addr,raw,sizeof raw);
    for(unsigned i=0;i<sizeof ops/sizeof *ops;i++){
        dvr_cmd_source_raw_word(s,i*8,1,raw[2*i]);dvr_cmd_source_marker(s,i*8,raw[2*i],raw[2*i],ops+i);
        if(ops[i].type==ROP_DRAW){
            static const float xyz[]={-.5f,-.5f,-.5f,.5f,-.5f,-.5f,0,.5f,-.5f};
            source_resource(s,(DvrCmdResourceBinding){.kind=DVR_CMD_RES_STREAM,.source=0x500000,.u.buffer={.stride=12,.element_count=3}},xyz,sizeof xyz);
            if(select){DvrCmdResourceBinding b={.kind=DVR_CMD_RES_TEXTURE_LEVEL,.source=0x800000,.bytes=256,
                .u.texture={.base=0x800000,.w=8,.h=8,.level_w=8,.level_h=8,.fmt=TEXFMT_RGBA8,.levels=1,.encoding=DVR_CMD_TEX_RGBA8,
                    .uploaded_levels=1,.selected_levels=1}};dvr_cmd_source_resource(s,&b,b.source,ref);}
            obs(s,issued_draw_observation(req,ops+i),q.u.command.addr);
        }
    }
    dvr_cmd_source_leave(s);obs_end(s,req,q.kind);
    if(tick==1){observed_fill_value(s,n->b,0x0000ffff);observed_transfer(s,n->b,n->bottom,240,1);}
    observed_transfer(s,n->a,n->img,240,1);normal_scan(s,n->d,n->img,0,1);normal_scan(s,n->e,n->bottom,1,1);
    DvrCmdPresent p=normal_present(n);assert(dvr_cmd_source_finish(s,&p,tick*100+1,1));
}
static void linked_texture_residency_test(void){
    source_token=0;DvrCmdSource *s=dvr_cmd_source_create((DvrCmdLimits){256,131072,512,2<<20},1024);assert(s);
    DvrCmdJournal *j=dvr_cmd_source_journal(s);
    DvrStreamGl *c=dvr_stream_gl_create(linked_texture_proc,&(DvrStreamGlOptions){.scale=1,.wide_rows=400,.max_resources=64,.max_surfaces=16,.max_resource_bytes=64<<20,.polyofs_scale=1,.require_observed=1});assert(c);
    NormalSurfaces n=normal_surfaces();unsigned char pixels[256];
    for(unsigned i=0;i<64;i++){pixels[i*4]=255;pixels[i*4+1]=pixels[i*4+2]=0;pixels[i*4+3]=255;}
    DvrCmdRef red=dvr_cmd_version_copy(j,DVR_CMD_V_RESOURCE,0x800000,pixels,sizeof pixels);assert(red.generation);
    for(unsigned i=0;i<64;i++){pixels[i*4]=0;pixels[i*4+1]=255;}
    DvrCmdRef green=dvr_cmd_version_copy(j,DVR_CMD_V_RESOURCE,0x800000,pixels,sizeof pixels);assert(green.generation);
    DvrStreamGlOutput out={0};linked_texture_uploads=0;
    for(unsigned tick=1;tick<=3;tick++){
        linked_texture_frame(s,&n,tick,tick<3?red:green,1);
        DvrStreamFrameResult r=normal_consume(c,j,&out);if(r!=DVR_STREAM_FRAME_OK)fprintf(stderr,"linked texture: %s\n",dvr_stream_gl_error(c));assert(r==DVR_STREAM_FRAME_OK);
        finish();check(out.texture[0],200,100,tick<3?255:0,tick<3?0:255,0);
        assert(linked_texture_uploads==(tick<3?1u:2u));dvr_stream_gl_output_release(c,&out);normal_mark_valid(&n);
    }
    linked_texture_frame(s,&n,4,green,0);assert(normal_consume(c,j,&out)!=DVR_STREAM_FRAME_OK&&!out.fence);
    assert(!strcmp(dvr_stream_gl_error(c),"missing texture version"));
    assert(dvr_cmd_version_release(j,red)&&dvr_cmd_version_release(j,green));dvr_stream_gl_destroy(c);assert(dvr_cmd_source_destroy(s));
    puts("linked texture residency: exact generation reuse without GL upload, replacement pixels and missing current selection rejection PASS");
}
static void normal_delta_test(void){
    enum { LINK_OK,MISSING_RESOURCE,GENERATION,DISPLAY_VALIDITY,CROSS_JOURNAL,SKIP,INVALIDATE,EPOCH_CHANGE,MODES };
    const char *why[]={NULL,"missing generic vertex span","predecessor surface identity mismatch","predecessor surface identity mismatch",
        "unverified continuity predecessor",NULL,NULL,"unverified continuity predecessor"};
    for(unsigned mode=0;mode<MODES;mode++){
        source_token=0;DvrCmdLimits lim={256,131072,512,2<<20};DvrCmdSource *s=dvr_cmd_source_create(lim,1024);assert(s);
        DvrCmdJournal *j=dvr_cmd_source_journal(s);
        DvrStreamGl *c=dvr_stream_gl_create(proc,&(DvrStreamGlOptions){.scale=1,.wide_rows=400,.max_resources=64,.max_surfaces=16,.max_resource_bytes=64<<20,.polyofs_scale=1,.require_observed=1});assert(c);
        NormalSurfaces n=normal_surfaces();normal_root(s,&n);
        DvrStreamGlOutput first={0},second={0};
        DvrStreamFrameResult r=normal_consume(c,j,&first);
        if(r!=DVR_STREAM_FRAME_OK)fprintf(stderr,"normal linked root: %s\n",dvr_stream_gl_error(c));
        assert(r==DVR_STREAM_FRAME_OK&&first.tick==1&&first.fence);
        finish();check(first.texture[0],200,100,255,0,0);check(first.texture[0],200,140,255,0,0);
        check(first.texture[1],160,120,0,0,255);
        DvrCmdSource *next=s;DvrCmdJournal *nj=j;
        if(mode==CROSS_JOURNAL){next=dvr_cmd_source_create(lim,1024);assert(next);nj=dvr_cmd_source_journal(next);normal_root(next,&n);}
        normal_mark_valid(&n);
        if(mode==INVALIDATE)dvr_stream_gl_endpoint_invalidate(c);
        if(mode==GENERATION)n.a.generation=7;
        if(mode==DISPLAY_VALIDITY)n.d.flags&=~DVR_CMD_SURF_VALID;
        normal_delta(next,&n,2,mode!=MISSING_RESOURCE,19);
        if(mode==SKIP)normal_delta(next,&n,3,1,19);
        if(mode==EPOCH_CHANGE){
            DvrStreamGlOutput valid={0};assert(normal_consume(c,nj,&valid)==DVR_STREAM_FRAME_OK);
            dvr_stream_gl_output_release(c,&valid);
            normal_delta(next,&n,3,1,19);
        }
        if(mode==EPOCH_CHANGE){
            /* Source itself refuses changed proof epochs. Corrupt a private
             * copy of a legitimately leased frame to exercise the separate
             * consumer check, preserving the journal and immutable bytes. */
            DvrCmdLease l=DVR_CMD_LEASE_INIT;assert(dvr_cmd_acquire(nj,&l)&&!l.held_after_loss);
            DvrCmdFrame forged=*l.current;unsigned char *bytes=malloc(forged.byte_count);assert(bytes);
            memcpy(bytes,forged.bytes,forged.byte_count);forged.bytes=bytes;
            DvrCmdObservation receipt;const DvrCmdEvent *e=forged.events;
            assert(e->size==sizeof receipt&&e->location.kind==DVR_CMD_OBSERVATION);
            memcpy(&receipt,bytes+e->offset,sizeof receipt);assert(receipt.kind==DVR_CMD_OBS_CONTINUITY);
            receipt.u.continuity.mutation_epoch=20;memcpy(bytes+e->offset,&receipt,sizeof receipt);
            DvrStreamWalkStats st={0};r=dvr_stream_gl_endpoint(c,nj,&forged,&second,100,&st);
            free(bytes);dvr_cmd_release(nj,&l);
        }else r=normal_consume(c,nj,&second);
        if(mode==LINK_OK){
            if(r!=DVR_STREAM_FRAME_OK)fprintf(stderr,"normal linked endpoint: %s\n",dvr_stream_gl_error(c));
            assert(r==DVR_STREAM_FRAME_OK&&second.tick==2&&second.fence&&second.generation>first.generation);
            finish();check(second.texture[0],200,100,0,255,0);check(second.texture[0],200,140,255,0,0);check(second.texture[1],160,120,0,0,255);
            dvr_stream_gl_output_release(c,&second);
            normal_delta(s,&n,3,1,19);assert(normal_consume(c,j,&second)==DVR_STREAM_FRAME_OK&&second.tick==3);
            finish();check(second.texture[0],200,100,0,255,0);check(second.texture[0],200,140,255,0,0);check(second.texture[1],160,120,0,0,255);
            dvr_stream_gl_output_release(c,&second);
        }else{
            if(r==DVR_STREAM_FRAME_OK||(why[mode]&&strcmp(dvr_stream_gl_error(c),why[mode])))fprintf(stderr,"normal linked mode %u: result=%d error=%s expected=%s\n",mode,r,dvr_stream_gl_error(c),why[mode]?why[mode]:"base");
            assert(r!=DVR_STREAM_FRAME_OK&&!second.fence&&!second.texture[0]&&!second.texture[1]);
            if(why[mode])assert(!strcmp(dvr_stream_gl_error(c),why[mode]));
            else assert(r==DVR_STREAM_FRAME_BASE);
            /* A rejection invalidates the applied private predecessor too. */
            unsigned tick=(mode==SKIP||mode==EPOCH_CHANGE)?4:3;
            normal_delta(next,&n,tick,1,19);
            assert(normal_consume(c,nj,&second)==DVR_STREAM_FRAME_BASE&&!second.fence);
        }
        check(first.texture[0],200,100,255,0,0);check(first.texture[0],200,140,255,0,0);check(first.texture[1],160,120,0,0,255);
        dvr_stream_gl_output_release(c,&first);dvr_stream_gl_destroy(c);
        if(next!=s)assert(dvr_cmd_source_destroy(next));
        assert(dvr_cmd_source_destroy(s));
    }
    puts("normal OBS covered deltas: exact adjacent private predecessor, partial transfer and both LCD pixels, immutable first output, generation/resource/epoch/journal/skip/reset rejection PASS");
}
static void (*actual_blit)(GLint,GLint,GLint,GLint,GLint,GLint,GLint,GLint,GLbitfield,GLenum);
static void (*get_integer)(GLenum,GLint*);
static unsigned lineage_blits,lineage_readback;
static unsigned char lineage_left[4],lineage_right[4];
static void lineage_blit(GLint x0,GLint y0,GLint x1,GLint y1,GLint a0,GLint b0,GLint a1,GLint b1,GLbitfield m,GLenum f){
    actual_blit(x0,y0,x1,y1,a0,b0,a1,b1,m,f);++lineage_blits;
    /* Fixture-only GL readback. No production output or native context. */
    if(lineage_readback){GLint read,draw;get_integer(0x8caa,&read);get_integer(0x8ca6,&draw);
        bindfbo(0x8ca8,(GLuint)draw);readpixel(100,200,1,1,GL_RGBA,GL_UNSIGNED_BYTE,lineage_left);readpixel(220,200,1,1,GL_RGBA,GL_UNSIGNED_BYTE,lineage_right);bindfbo(0x8ca8,(GLuint)read);}
}
static void *lineage_proc(const char *n){
    if(strcmp(n,"glBlitFramebuffer"))return proc(n);
    actual_blit=(__typeof__(actual_blit))proc(n);get_integer=(__typeof__(get_integer))proc("glGetIntegerv");assert(actual_blit&&get_integer);return (void*)lineage_blit;
}
static DvrStreamFrameResult inspect_lineage(DvrStreamGl *c,DvrCmdJournal *j,DvrStreamCandidateReport *r){
    DvrCmdLease l=DVR_CMD_LEASE_INIT;assert(!dvr_cmd_acquire(j,&l)&&dvr_cmd_acquire_candidate(j,&l)&&!l.previous);
    DvrStreamWalkStats st={0};DvrStreamFrameResult res=dvr_stream_gl_inspect_candidate_lineage(c,j,&l,100,&st,r);
    DvrStreamGlOutput o={0};assert(dvr_stream_gl_endpoint(c,j,l.current,&o,100,&st)==DVR_STREAM_FRAME_BASE&&!o.fence&&!o.texture[0]);
    dvr_cmd_release(j,&l);return res;
}
static void candidate_lineage_test(void){
    /* Every scenario uses one real journal, no prior lease remains pinned.
     * Successful adjacent ticks preserve actual private pixel regions and
     * state write knowledge, but not last tick's resource selections. */
    enum {LINK_OK,NO_RECEIPT,MISSING_RESOURCE,WRONG_GENERATION,WRONG_PENDING,MISSING_PENDING,WRONG_VALID,WRONG_TARGET,PARTIAL_UNKNOWN,SKIPPED_CONSUMER,RESET_CHAIN,HELD_LOSS,CROSS_JOURNAL};
    const char *why[]={NULL,"unknown vertex program","missing generic vertex span","predecessor surface identity mismatch","predecessor pending fill mismatch","incomplete initial pending fill ring","predecessor surface identity mismatch","predecessor attachment selection mismatch","unknown observed scanout contents","unverified continuity predecessor","unverified continuity predecessor",NULL,"unverified continuity predecessor"};
    for(unsigned mode=0;mode<=CROSS_JOURNAL;mode++){
        source_token=0;DvrCmdLimits lim={128,65536,256,1<<20};DvrCmdSource *s=dvr_cmd_source_create(lim,1024);assert(s);
        DvrCmdJournal *j=dvr_cmd_source_journal(s);DvrStreamGl *c=dvr_stream_gl_create(lineage_proc,&(DvrStreamGlOptions){.scale=1,.wide_rows=400,.max_resources=64,.max_surfaces=16,.max_resource_bytes=64<<20,.polyofs_scale=1});assert(c);
        DvrCmdSurfaceDesc a=observed_desc(0x100000,1,DVR_CMD_SURF_COLOR),d=observed_desc(0x300000,2,DVR_CMD_SURF_DISPLAY_REG),img=observed_desc(d.key,3,DVR_CMD_SURF_DISPLAY_IMAGE);
        assert(dvr_cmd_source_begin(s,lineage_tick(1)));lineage_registry(s,a,d,img,0);observed_fill(s,a);lineage_draw(s,1,1);
        observed_transfer(s,a,img,mode==PARTIAL_UNKNOWN?120:240,1);lineage_scan(s,d,img,1,mode!=PARTIAL_UNKNOWN);
        DvrStreamCandidateReport r={0};lineage_blits=0;lineage_readback=0;
        DvrStreamFrameResult res=inspect_lineage(c,j,&r);if(res!=DVR_STREAM_FRAME_OK)fprintf(stderr,"lineage root %u: %s\n",mode,r.reason);
        assert(res==DVR_STREAM_FRAME_OK&&r.retained_tick==1&&!r.predecessor_tick&&r.draws_checked==1&&lineage_blits==1);
        if(mode==RESET_CHAIN)dvr_stream_gl_candidate_lineage_reset(c);
        if(mode==HELD_LOSS){
            assert(dvr_cmd_source_begin(s,lineage_tick(2)));dvr_cmd_source_reject(s);DvrCmdPresent p={0};assert(!dvr_cmd_source_finish_candidate(s,&p,201));
            assert(inspect_lineage(c,j,&r)==DVR_STREAM_FRAME_BASE&&!r.retained_tick);dvr_stream_gl_destroy(c);assert(dvr_cmd_source_destroy(s));continue;
        }
        /* The other journal has its own valid but unrelated first candidate.
         * It may use identical addresses and tick numbers. */
        DvrCmdSource *other=NULL;
        if(mode==CROSS_JOURNAL){other=dvr_cmd_source_create(lim,1024);assert(other);assert(dvr_cmd_source_begin(other,lineage_tick(1)));DvrCmdPresent p={0};assert(dvr_cmd_source_finish_candidate(other,&p,101));}
        DvrCmdSource *next=other?other:s;DvrCmdJournal *nj=dvr_cmd_source_journal(next);
        d.flags=DVR_CMD_SURF_VALID;
        assert(dvr_cmd_source_begin(next,lineage_tick(2)));if(mode!=NO_RECEIPT)lineage_link(next,2);
        DvrCmdSurfaceDesc a2=a,d2=d;if(mode==WRONG_GENERATION)a2.generation=42;if(mode==WRONG_VALID)d2.flags=0;
        lineage_registry(next,a2,d2,img,mode==WRONG_PENDING?1:mode==MISSING_PENDING?2:mode==WRONG_TARGET?3:0);
        lineage_draw(next,0,mode!=MISSING_RESOURCE);observed_transfer(next,a2,img,120,1);lineage_scan(next,d,img,2,1);
        unsigned tick=2;
        if(mode==SKIPPED_CONSUMER){assert(dvr_cmd_source_begin(next,lineage_tick(3)));lineage_link(next,3);lineage_registry(next,a,d,img,0);lineage_draw(next,0,1);observed_transfer(next,a,img,120,1);lineage_scan(next,d,img,3,1);tick=3;}
        lineage_blits=0;lineage_readback=mode==LINK_OK;
        res=inspect_lineage(c,nj,&r);lineage_readback=0;
        if(mode==LINK_OK){
            if(res!=DVR_STREAM_FRAME_OK)fprintf(stderr,"lineage linked: %s\n",r.reason);
            assert(res==DVR_STREAM_FRAME_OK&&r.predecessor_tick==1&&r.retained_tick==2&&r.draws_checked==1&&r.presents_checked==1&&lineage_blits==1);
            assert(!memcmp(lineage_left,(unsigned char[]){0,255,0,255},4)&&!memcmp(lineage_right,(unsigned char[]){255,0,0,255},4));
            /* A third tick reuses the actual state without keeping old leases. */
            assert(dvr_cmd_source_begin(s,lineage_tick(3)));lineage_link(s,3);lineage_registry(s,a,d,img,0);lineage_draw(s,0,1);observed_transfer(s,a,img,120,1);lineage_scan(s,d,img,3,1);
            assert(inspect_lineage(c,j,&r)==DVR_STREAM_FRAME_OK&&r.predecessor_tick==2&&r.retained_tick==3);
        }else{
            if(res==DVR_STREAM_FRAME_OK||!r.reason||strcmp(r.reason,why[mode]))fprintf(stderr,"lineage mode %u: %s expected %s\n",mode,r.reason,why[mode]);
            assert(res!=DVR_STREAM_FRAME_OK&&r.reason&&!strcmp(r.reason,why[mode])&&!r.retained_tick);
            if(mode==MISSING_RESOURCE)assert(r.predecessor_tick==1&&r.cursor.location.at.kind==DVR_CMD_CURSOR_RAW&&r.cursor.location.at.offset==8&&r.dependency==0x500000);
            /* Even the most recent source tick is not a verified consumer
             * predecessor after rejection. The next exact link must fail. */
            assert(dvr_cmd_source_begin(next,lineage_tick(tick+1)));lineage_link(next,tick+1);lineage_registry(next,a,d,img,0);lineage_draw(next,0,1);observed_transfer(next,a,img,120,1);lineage_scan(next,d,img,tick+1,1);
            assert(inspect_lineage(c,nj,&r)!=DVR_STREAM_FRAME_OK&&r.reason&&!strcmp(r.reason,"unverified continuity predecessor")&&!r.retained_tick);
        }
        dvr_stream_gl_destroy(c);if(other)assert(dvr_cmd_source_destroy(other));assert(dvr_cmd_source_destroy(s));
    }
    puts("candidate-only verified predecessor lineage: actual pixels and read sets, exact receipt/registry, missing resources, skipped ticks, reset/loss/journal negatives PASS");
}
static void authored_call_test(void){
    DvrCmdSource *s=dvr_cmd_source_create((DvrCmdLimits){128,65536,256,1<<20},1024);assert(s);
    DvrCmdJournal *j=dvr_cmd_source_journal(s);DvrStreamGl *c=dvr_stream_gl_create(proc,&(DvrStreamGlOptions){.scale=1,.wide_rows=400,.max_resources=64,.max_surfaces=16,.max_resource_bytes=64<<20,.polyofs_scale=1});assert(c);
    DvrCmdSurfaceDesc a=observed_desc(0x100000,1,DVR_CMD_SURF_COLOR),d=observed_desc(0x300000,2,DVR_CMD_SURF_DISPLAY_REG),img=observed_desc(d.key,3,DVR_CMD_SURF_DISPLAY_IMAGE);
    enum { AUTHORED_OK,WRONG_BLOB,SHORT_PALETTE,OVERWRITTEN_PALETTE,UNAUTHORED,
        WRONG_PAIR,WRONG_PASS_COUNT,WRONG_ANCESTOR,WRONG_DRAW_CAMERA,WRONG_AUTHOR_EVENT,WRONG_CAMERA_EVENT,
        NO_END,NO_VIEW,UNKNOWN_BRANCH,STABLE_NORMAL,STABLE_NO_END,RAW_NORMAL,RAW_WRONG,MODES };
    for(unsigned k=0;k<MODES;k++){
        assert(dvr_cmd_source_begin(s,(DvrCmdTick){.tick=k+1,.scene=1,.cut=1,.time_ns=(k+1)*100}));
        const int raw_range=k==RAW_NORMAL||k==RAW_WRONG;
        const int normal=k==STABLE_NORMAL||k==STABLE_NO_END||k==RAW_NORMAL;
        NormalSurfaces ns=normal_surfaces();
        if(normal){a=ns.a;d=ns.d;img=ns.img;normal_registry(s,&ns,1);dvr_cmd_source_scope(s,1,0,0);}
        else observed_registry(s,a,d,img);
        observed_fill(s,a);
        ROp ops[18];unsigned n=0;float vs[96*4];h3d_regs(vs,0,2);
        ops[n++]=(ROp){.type=ROP_VIEWPORT,.u.rect={.w=240,.h=400}};
        ops[n++]=(ROp){.type=ROP_SCISSOR};ops[n++]=(ROp){.type=ROP_FRAG,.u.frag={.color_mask=15,.depth_far=1}};
        ops[n++]=(ROp){.type=ROP_TEXCONFIG};ROp tev={.type=ROP_TEV};for(unsigned i=0;i<6;i++)tev.u.tev.stage[i].src_rgb[0]=tev.u.tev.stage[i].src_a[0]=i?15:0;ops[n++]=tev;
        ops[n++]=(ROp){.type=ROP_EXT,.u.ext={.kind=H3D_PROGRAM,.a=H3D_VARIANT(H3D_SKIN_S2,H3D_LIGHT_NL,3)}};
        ops[n++]=(ROp){.type=ROP_VS_BOOL,.u.vsb.mask=2};ops[n++]=(ROp){.type=ROP_FOG,.flags=RFOG_MODE};ops[n++]=(ROp){.type=ROP_EXT,.u.ext.kind=H3D_DVR_BATCH};
        FLEnv env={0};ops[n]=(ROp){.type=ROP_FL,.u.fl.kind=FL_ENV};memcpy(ops[n++].u.fl.data,&env,sizeof env);
        rows(&ops[n++],6,3,vs+6*4);rows(&ops[n++],21,1,vs+21*4);rows(&ops[n++],25,6,vs+25*4);
        unsigned projection=n;rows(&ops[n++],86,4,vs+86*4);rows(&ops[n++],90,3,vs+90*4);
        unsigned call=n;
        if(raw_range){
            ops[n++]=(ROp){.type=ROP_EXT,.u.ext={.kind=H3D_VTX,.ptr=0x610000}};
            ops[n++]=(ROp){.type=ROP_EXT,.u.ext={.kind=H3D_DRAW,.a=0x200000,.b=3,.c=RPRIM_TRIANGLES}};
        }else{ops[n++]=(ROp){.type=ROP_CALL,.u.call={.addr=0x600000,.size=64}};ops[n++]=(ROp){.type=ROP_NONE};}
        uint32_t raw[36];for(unsigned i=0;i<n;i++){raw[i*2]=++source_token;raw[i*2+1]=RENDER_MARK;}
        DvrCmdGraphicsRequest q={.kind=DVR_CMD_REQ_COMMAND,.u.command={.addr=0x410000,.size=n*8}};
        uint64_t req=dvr_cmd_source_request(s,&q);assert(req);dvr_cmd_source_raw(s,q.u.command.addr,raw,n*8);
        for(unsigned i=0;i<n;i++){
            dvr_cmd_source_raw_word(s,i*8,1,raw[i*2]);dvr_cmd_source_marker(s,i*8,raw[i*2],raw[i*2],&ops[i]);
            if(i==projection||(i==projection+1&&k!=NO_VIEW)){
                DvrCmdCameraWriter w={.generation=1,.renderer=0x11,.camera=0x12,.view_object=0x13,.projection_object=0x14,
                    .role=0,.eye=0,.part=i==projection?DVR_CMD_CAMERA_PROJECTION:DVR_CMD_CAMERA_VIEW,
                    .reg=i==projection?86:90,.count=i==projection?4:3};
                if(normal){w.renderer_lifetime=101;w.pass_lifetime=102;w.camera_lifetime=103;w.projection_lifetime=104;}
                obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_CAMERA_WRITER,.request=req,.flags=DVR_CMD_OBS_EXECUTED,.u.camera_writer=w},q.u.command.addr+i*8);
            }
            if(raw_range){
                if(i==call){
                    DvrCmdH3dLayout layout={.base=0x500000,.addr=0x500000,.stride=28,.nattr=3,.nbuffers=1,.attr={{.reg=0,.type=RATTR_FLOAT,.comps=3},{.reg=7,.type=RATTR_FLOAT,.comps=2,.offset=12},{.reg=8,.type=RATTR_FLOAT,.comps=2,.offset=20}}};
                    source_resource(s,(DvrCmdResourceBinding){.kind=DVR_CMD_RES_H3D_LAYOUT,.source=0x610000},&layout,sizeof layout);
                }else if(i==call+1){
                    DvrCmdAuthoredRange r={.lifetime=1,.owner=1,.node=2,.mesh=3,.material=4,.resource=5,
                        .index_word=ops[i].u.ext.a,.index_count=3,.first_register=25,.bone=8,.skeleton=6,
                        .flags=DVR_CMD_AUTHOR_SKINNED,.branch=DVR_CMD_BRANCH_OTHER_WORLD};
                    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_AUTHORED_RANGE,.request=req,.u.range_author=r},q.u.command.addr+i*8);
                    const float xyz[]={-.5f,-.5f,-.5f,0,1,.5f,.5f, .5f,-.5f,-.5f,0,1,.5f,.5f, 0,.5f,-.5f,0,1,.5f,.5f};const unsigned char ix[]={0,1,2};
                    source_resource(s,(DvrCmdResourceBinding){.kind=DVR_CMD_RES_VERTEX,.source=0x500000,.u.buffer={.layout=0x610000,.element_count=3,.stride=28}},xyz,sizeof xyz);
                    source_resource(s,(DvrCmdResourceBinding){.kind=DVR_CMD_RES_INDEX,.source=0x700000,.u.buffer={.layout=0x610000,.element_count=3,.stride=1}},ix,sizeof ix);
                    DvrCmdObservation issue=issued_draw_observation(req,&ops[i]);if(normal)issue.u.draw.palette_mask=3;
                    dvr_cmd_source_draw_membership(s,1,&issue.u.draw);obs(s,issue,q.u.command.addr);
                }
                continue;
            }
            if(i!=call)continue;
            DvrCmdAuthoredCall author={.lifetime=1,.owner=1,.node=2,.mesh=3,.material=4,.submesh=1,.submesh_key=5,.kind=1,.flags=DVR_CMD_AUTHOR_SKINNED,.skeleton=6,.blob=0x600000,.bytes=64,.skin_mode=1,.palette_count=k==SHORT_PALETTE?1:2,.first_register=25,.bone={8,9},.branch=k==UNKNOWN_BRANCH?0:DVR_CMD_BRANCH_OPAQUE};
            if(k!=UNAUTHORED)obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_AUTHORED_CALL,.request=req,.u.authored=author},q.u.command.addr+i*8);
            ROp child[3];unsigned nc=0;if(k==OVERWRITTEN_PALETTE)rows(&child[nc++],25,3,vs+25*4);
            child[nc++]=(ROp){.type=ROP_EXT,.u.ext={.kind=H3D_VTX,.ptr=0x610000}};
            child[nc++]=(ROp){.type=ROP_EXT,.flags=1,.u.ext={.kind=H3D_DRAW,.a=0x700000,.b=3,.c=RPRIM_TRIANGLES}};
            DvrCmdRef v=dvr_cmd_version_copy(j,DVR_CMD_V_BLOB,0x600000,child,nc*sizeof *child);assert(v.generation);
            dvr_cmd_source_blob(s,0x600000,v,nc);assert(dvr_cmd_version_release(j,v));
            for(unsigned z=0;z<nc;z++){
                dvr_cmd_source_decoded(s,z);
                if(child[z].type!=ROP_EXT)continue;
                if(child[z].u.ext.kind==H3D_VTX){
                    DvrCmdH3dLayout layout={.addr=0x500000,.stride=28,.nattr=3,.nbuffers=1,.attr={{.reg=0,.type=RATTR_FLOAT,.comps=3},{.reg=7,.type=RATTR_FLOAT,.comps=2,.offset=12},{.reg=8,.type=RATTR_FLOAT,.comps=2,.offset=20}}};
                    source_resource(s,(DvrCmdResourceBinding){.kind=DVR_CMD_RES_H3D_LAYOUT,.source=0x610000},&layout,sizeof layout);
                }else{
                    const float xyz[]={-.5f,-.5f,-.5f,0,1,.5f,.5f, .5f,-.5f,-.5f,0,1,.5f,.5f, 0,.5f,-.5f,0,1,.5f,.5f};const unsigned char ix[]={0,1,2};
                    source_resource(s,(DvrCmdResourceBinding){.kind=DVR_CMD_RES_VERTEX,.source=0x500000,.u.buffer={.layout=0x610000,.element_count=3,.stride=28}},xyz,sizeof xyz);
                    source_resource(s,(DvrCmdResourceBinding){.kind=DVR_CMD_RES_INDEX,.source=0x700000,.u.buffer={.layout=0x610000,.element_count=3,.stride=1}},ix,sizeof ix);
                    DvrCmdObservation issue=issued_draw_observation(req,&child[z]);
                    /* The native proof is exactly these two selected slots;
                     * retain the old independent route in the other fixtures. */
                    if(normal)issue.u.draw.palette_mask=3;
                    dvr_cmd_source_draw_membership(s,k==NO_VIEW?0:1,&issue.u.draw);
                    obs(s,issue,0x600000);
                }
            }
            dvr_cmd_source_leave(s);
        }
        dvr_cmd_source_leave(s);obs_end(s,req,q.kind);
        if(k!=NO_END&&k!=NO_VIEW&&k!=STABLE_NO_END)obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_PASS_END,.flags=DVR_CMD_OBS_EXECUTED,
            .u.pass_end={.generation=1,.renderer=0x11,.role=0,.eye=0,.draws=1,
                .renderer_lifetime=normal?101:0,.pass_lifetime=normal?102:0,.camera_lifetime=normal?103:0,.projection_lifetime=normal?104:0}},0);
        if(normal){
            observed_fill_value(s,ns.b,0x0000ffff);observed_transfer(s,a,img,240,1);observed_transfer(s,ns.b,ns.bottom,240,1);
            normal_scan(s,ns.d,ns.img,0,1);normal_scan(s,ns.e,ns.bottom,1,1);
            DvrCmdPresent p=normal_present(&ns);assert(dvr_cmd_source_finish(s,&p,(k+1)*100+1,1));
            DvrCmdLease l=DVR_CMD_LEASE_INIT;assert(dvr_cmd_acquire(j,&l));
            DvrStreamInventory *inv=dvr_stream_inventory_create(8);assert(inv);DvrDesktopInventory i={0};
            assert(dvr_stream_inventory_read(inv,j,l.current,&i)&&i.draw_count==1);
            DvrStreamInventoryAudit audit={0};assert(dvr_stream_inventory_audit(inv,&audit));
            if(k==STABLE_NORMAL||k==RAW_NORMAL){
                assert(i.pass_count==1&&i.passes[0].pass==102&&i.passes[0].camera==103&&i.passes[0].projection_space==104&&i.passes[0].world==1);
                assert(i.draws[0].scope.id.lifetime==1&&i.draws[0].scope.id.pass==102);
                if(k==RAW_NORMAL)assert(i.draws[0].scope.id.kind==2&&i.draws[0].scope.id.submesh==((uint64_t)0x200000<<32|3)&&i.draws[0].branch==DVR_SEM_OTHER_WORLD);
                else assert(i.draws[0].scope.id.submesh==1&&i.draws[0].branch==DVR_SEM_OPAQUE);
                assert(!i.draws[0].scope.world_eligible&&!i.draws[0].flags&&!i.passes[0].camera_coverage&&audit.stable_draws==1&&!audit.unproved_draws);
            }else assert(!i.pass_count&&i.draws[0].branch==DVR_SEM_UNPROVED&&audit.unproved_draws==1&&!audit.stable_draws);
            DvrStreamGl *normal_gl=dvr_stream_gl_create(proc,&(DvrStreamGlOptions){.scale=1,.wide_rows=400,.max_resources=64,.max_surfaces=16,.max_resource_bytes=64<<20,.polyofs_scale=1,.require_observed=1});assert(normal_gl);
            DvrStreamSemanticSet *set=dvr_stream_semantic_create_observed(8);assert(set);DvrStreamGlOutput out={0};
            DvrStreamFrameResult r=dvr_stream_gl_endpoint_collect_observed(normal_gl,j,l.current,&out,100,NULL,set,i.passes,i.pass_count,i.draws,i.draw_count);
            if(r!=DVR_STREAM_FRAME_OK)fprintf(stderr,"stable author normal %u: %s\n",k,dvr_stream_gl_error(normal_gl));
            assert(r==DVR_STREAM_FRAME_OK);
            assert(!!dvr_stream_semantic_ready(set,j,&l.current->tick,l.current->seal_ns)==(k==STABLE_NORMAL||k==RAW_NORMAL));
            dvr_stream_gl_output_release(normal_gl,&out);dvr_stream_gl_destroy(normal_gl);dvr_stream_semantic_destroy(set);dvr_stream_inventory_destroy(inv);dvr_cmd_release(j,&l);continue;
        }
        observed_transfer(s,a,img,240,1);DvrCmdPresent p={0};assert(dvr_cmd_source_finish_candidate(s,&p,(k+1)*100+1));
        DvrCmdLease l=DVR_CMD_LEASE_INIT;assert(!dvr_cmd_acquire(j,&l)&&dvr_cmd_acquire_candidate(j,&l));DvrStreamCandidateReport r={0};DvrStreamWalkStats st={0};
        DvrCmdFrame f=*l.current;unsigned char *bytes=NULL;DvrCmdLease test=l;
        const char *why=NULL;
        if(k==RAW_WRONG||k==WRONG_BLOB||(k>=WRONG_PAIR&&k<=WRONG_CAMERA_EVENT)){
            bytes=malloc(f.byte_count);assert(bytes);memcpy(bytes,f.bytes,f.byte_count);f.bytes=bytes;test.current=&f;
            for(size_t i=0;i<f.event_count;i++)if(f.events[i].location.kind==DVR_CMD_OBSERVATION){
                DvrCmdObservation o;memcpy(&o,bytes+f.events[i].offset,sizeof o);
                if(k==RAW_WRONG&&o.kind==DVR_CMD_OBS_AUTHORED_RANGE){o.u.range_author.index_word+=4;why="authored raw range mismatch";}
                else if(k==WRONG_BLOB&&o.kind==DVR_CMD_OBS_AUTHORED_CALL){o.u.authored.blob+=4;why="authored CALL marker mismatch";}
                else if(k==WRONG_PAIR&&o.kind==DVR_CMD_OBS_CAMERA_WRITER&&o.u.camera_writer.part==DVR_CMD_CAMERA_VIEW){++o.u.camera_writer.camera;why="camera writer pair mismatch";}
                else if(k==WRONG_PASS_COUNT&&o.kind==DVR_CMD_OBS_PASS_END){++o.u.pass_end.draws;why="unproved complete camera pass";}
                else if(k==WRONG_ANCESTOR&&o.kind==DVR_CMD_OBS_DRAW_ISSUED){o.u.draw.author_at.offset+=8;why="issued draw authored ancestry mismatch";}
                else if(k==WRONG_DRAW_CAMERA&&o.kind==DVR_CMD_OBS_DRAW_ISSUED){++o.u.draw.camera_writer;why="issued draw camera writer mismatch";}
                else if(k==WRONG_AUTHOR_EVENT&&o.kind==DVR_CMD_OBS_DRAW_ISSUED){++o.u.draw.author_event;why="issued draw authored ancestry mismatch";}
                else if(k==WRONG_CAMERA_EVENT&&o.kind==DVR_CMD_OBS_DRAW_ISSUED){++o.u.draw.camera_event;why="issued draw camera writer mismatch";}
                else continue;
                memcpy(bytes+f.events[i].offset,&o,sizeof o);break;
            }
            assert(why);
        }
        DvrStreamFrameResult res=dvr_stream_gl_inspect_candidate(c,j,&test,100,&st,&r);
        if(why){if(!r.reason||strcmp(r.reason,why))fprintf(stderr,"authored negative %u: %s expected %s\n",k,r.reason,why);assert(res!=DVR_STREAM_FRAME_OK&&r.reason&&!strcmp(r.reason,why));}
        else{if(res!=DVR_STREAM_FRAME_OK)fprintf(stderr,"authored case %u: %s row=%u\n",k,r.reason,r.detail);
            assert(res==DVR_STREAM_FRAME_OK&&r.draws_checked==1&&r.issued_draws_checked==1&&!r.issued_batches_checked&&
                r.authored_calls_checked==(k!=UNAUTHORED)&&r.authored_draws_checked==(k!=UNAUTHORED)&&
                r.authored_unscoped==(k!=UNAUTHORED)&&r.authored_palette_checked==(k!=SHORT_PALETTE&&k!=OVERWRITTEN_PALETTE&&k!=UNAUTHORED)&&
                r.camera_pairs_checked==(k!=NO_VIEW)&&r.complete_passes_checked==(k!=NO_END&&k!=NO_VIEW)&&
                r.complete_pass_draws==r.complete_passes_checked&&r.authored_memberships_checked==(k!=UNAUTHORED&&k!=UNKNOWN_BRANCH));}
        free(bytes);
        dvr_cmd_release(j,&l);
    }
    dvr_stream_gl_destroy(c);assert(dvr_cmd_source_destroy(s));puts("authored CALL and direct raw range, actual indexed weighted draw, exact paired camera and complete-pass receipts, palette and ancestry negatives PASS");
}
enum { WRITER_GOOD,WRITER_NO_PASS_END,WRITER_OVERWRITE,WRITER_RELATED_MISSING,
    WRITER_RELATED_UNKNOWN,WRITER_CHANGED_GROUP,WRITER_CHANGED_CAMERA,WRITER_CHANGED_GEOMETRY,
    WRITER_MEMBER_NOT_ISSUED,WRITER_REPEATED_TOKEN,WRITER_MODES,
    WRITER_PRIOR_GROUP_ABSENT,WRITER_PRIOR_GROUP_CHANGED,WRITER_NEW_MEMBER,
    WRITER_SHARED_BONE,WRITER_CHANGED_BIND,WRITER_CAMERA_DIRECT };
/* Actual source writer markers and two related original model registrations.
 * The third draw has a distinct author and no temporal counterpart: it must
 * stay at its current authored value, without blocking the closed group. */
typedef void (*WriterSubmissionHook)(DvrCmdSource *,void *);
static void writer_mesh_submissions(DvrCmdSource *s,const NormalSurfaces *n,const LinkedMesh *m,const LinkedMesh *replacement,
        unsigned tick,unsigned mode,WriterSubmissionHook hook,void *context){
    int shared=mode==WRITER_SHARED_BONE||mode==WRITER_CHANGED_BIND;
    assert(dvr_cmd_source_begin(s,normal_tick(tick)));
    if(tick>1)obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_CONTINUITY,.flags=DVR_CMD_OBS_CONTINUITY_COVERED,
        .u.continuity={.previous=normal_tick(tick-1),.current=normal_tick(tick),.previous_seal_ns=(tick-1)*100+1,.mutation_epoch=19}},0);
    normal_registry(s,n,1);observed_fill_value(s,n->a,0xff0000ff);
    if(hook)hook(s,context);
    ROp ops[32];unsigned count=0;float vs[96*4];h3d_regs(vs,0,1);
    ops[count++]=(ROp){.type=ROP_VIEWPORT,.u.rect={.w=240,.h=400}};
    ops[count++]=(ROp){.type=ROP_SCISSOR};ops[count++]=(ROp){.type=ROP_FRAG,.u.frag={.color_mask=15,.depth_far=1}};
    ops[count++]=(ROp){.type=ROP_TEXCONFIG};ROp tev={.type=ROP_TEV};for(unsigned i=0;i<6;i++)tev.u.tev.stage[i].src_rgb[0]=tev.u.tev.stage[i].src_a[0]=i?15:0;ops[count++]=tev;
    ops[count++]=(ROp){.type=ROP_EXT,.u.ext={.kind=H3D_PROGRAM,.a=H3D_VARIANT(H3D_SKIN_RS,H3D_LIGHT_NL,3)}};
    ops[count++]=(ROp){.type=ROP_VS_BOOL};ops[count++]=(ROp){.type=ROP_FOG,.flags=RFOG_MODE};
    ops[count++]=(ROp){.type=ROP_EXT,.u.ext.kind=H3D_DVR_BATCH};FLEnv env={0};ops[count]=(ROp){.type=ROP_FL,.u.fl.kind=FL_ENV};memcpy(ops[count++].u.fl.data,&env,sizeof env);
    rows(&ops[count++],6,3,vs+6*4);rows(&ops[count++],21,1,vs+21*4);
    if(tick==2&&mode==WRITER_CHANGED_CAMERA)vs[90*4+3]=.125f;
    if(tick==2&&mode==WRITER_CAMERA_DIRECT)vs[90*4+3]=.5f;
    unsigned projection=count;rows(&ops[count++],86,4,vs+86*4);rows(&ops[count++],90,3,vs+90*4);
    unsigned writes[3]={UINT_MAX,UINT_MAX,UINT_MAX},layouts[3]={UINT_MAX,UINT_MAX,UINT_MAX},draws[3]={UINT_MAX,UINT_MAX,UINT_MAX},nd=0;
    for(unsigned k=0;k<3;k++){
        if(k==2&&tick==1)continue;
        if(k==1&&((tick==2&&mode==WRITER_RELATED_MISSING)||mode==WRITER_MEMBER_NOT_ISSUED||
           (tick==1&&mode==WRITER_NEW_MEMBER)))continue;
        h3d_regs(vs,k==0?(tick%2?-.75f:-.25f):k==1?(tick%2?.25f:.75f):0,1);
        if(k==1&&tick==2&&mode==WRITER_CHANGED_BIND)vs[25*4+3]+=.125f;
        writes[k]=count;rows(&ops[count++],25,3,vs+25*4);
        if(k==0&&mode==WRITER_REPEATED_TOKEN)rows(&ops[count++],25,3,vs+25*4);
        if(k==1&&tick==2&&mode==WRITER_OVERWRITE)rows(&ops[count++],25,3,vs+25*4);
        if(shared&&k==1){draws[k]=count;ops[count++]=(ROp){.type=ROP_CALL,.u.call={.addr=0x600000,.size=64}};ops[count++]=(ROp){.type=ROP_NONE};}
        else{
            layouts[k]=count;ops[count++]=(ROp){.type=ROP_EXT,.u.ext={.kind=H3D_VTX,.ptr=0x610000}};
            draws[k]=count;ops[count++]=(ROp){.type=ROP_EXT,.u.ext={.kind=H3D_DRAW,.a=0x700000,.b=3,.c=RPRIM_TRIANGLES}};
        }
        ++nd;
    }
    uint32_t raw[64];for(unsigned i=0;i<count;i++){raw[2*i]=++source_token;raw[2*i+1]=RENDER_MARK;}
    if(mode==WRITER_REPEATED_TOKEN)raw[2*(writes[0]+1)]=raw[2*writes[0]];
    DvrCmdGraphicsRequest q={.kind=DVR_CMD_REQ_COMMAND,.u.command={.addr=0x410000,.size=count*8}};
    uint64_t req=dvr_cmd_source_request(s,&q);assert(req);dvr_cmd_source_raw(s,q.u.command.addr,raw,count*8);
    const DvrCmdWriterGroup group={.actor=10,.handle=11,.primary=20,.primary_node=30,.primary_lifetime=40,
        .secondary=21,.secondary_node=31,.secondary_lifetime=41};
    for(unsigned i=0;i<count;i++){
        dvr_cmd_source_raw_word(s,i*8,1,raw[i*2]);dvr_cmd_source_marker(s,i*8,raw[i*2],raw[i*2],ops+i);
        if(i==projection||i==projection+1){
            DvrCmdCameraWriter w={.generation=1,.renderer=0x11,.camera=0x12,.view_object=0x13,.projection_object=0x14,
                .part=i==projection?DVR_CMD_CAMERA_PROJECTION:DVR_CMD_CAMERA_VIEW,.reg=i==projection?86:90,.count=i==projection?4:3,
                .renderer_lifetime=101,.pass_lifetime=102,.camera_lifetime=103,.projection_lifetime=104};
            obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_CAMERA_WRITER,.request=req,.flags=DVR_CMD_OBS_EXECUTED,.u.camera_writer=w},q.u.command.addr+i*8);
        }
        for(unsigned k=0;k<3;k++){
            const LinkedMesh *selected=k==1&&tick==2&&mode==WRITER_CHANGED_GEOMETRY?replacement:m;
            if((i==writes[k]||(k==0&&mode==WRITER_REPEATED_TOKEN&&i==writes[k]+1))&&k<2){
                DvrCmdTransformWriter w={.lifetime=40+k,.owner=20+k,.node=30+k,.resource=50+k,.kind=DVR_CMD_WRITER_MODEL,
                    .base_register=25,.row_count=3,.group=group};
                if(k==1&&tick==2&&mode==WRITER_CHANGED_GROUP)++w.group.handle;
                if(tick==1&&mode==WRITER_PRIOR_GROUP_ABSENT)w.group=(DvrCmdWriterGroup){0};
                if(tick==1&&mode==WRITER_PRIOR_GROUP_CHANGED)++w.group.handle;
                if(tick==1&&mode==WRITER_NEW_MEMBER){w.group.secondary=0;w.group.secondary_node=0;w.group.secondary_lifetime=0;}
                if(shared){w.lifetime=40;w.owner=20;w.node=30;w.resource=50;w.skeleton=80;w.palette_count=1;w.bone[0]=2;
                    w.kind=k?DVR_CMD_WRITER_BONE_BIND:DVR_CMD_WRITER_BONE_WORLD;w.group=(DvrCmdWriterGroup){0};}
                obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_TRANSFORM_WRITER,.flags=DVR_CMD_OBS_EXECUTED,.request=req,.u.transform_writer=w},q.u.command.addr+i*8);
                if(shared&&k==1){
                    DvrCmdBoneOperands b={.lifetime=40,.owner=20,.node=30,.resource=50,.skeleton=80,.bone=2,.bind_source=0x900000};
                    memcpy(b.world,ops[writes[0]].u.vsf.v,sizeof b.world);
                    b.inverse_bind[0]=b.inverse_bind[5]=b.inverse_bind[10]=1;
                    b.inverse_bind[3]=tick==2&&mode==WRITER_CHANGED_BIND?1.125f:1.f;
                    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_BONE_OPERANDS,.flags=DVR_CMD_OBS_EXECUTED,.request=req,.u.bone_operands=b},q.u.command.addr+i*8);
                }
            }
            if(i==layouts[k])dvr_cmd_source_resource(s,selected->b,selected->b[0].source,selected->ref[0]);
            if(i==draws[k]){
                if(shared&&k==1){
                    DvrCmdAuthoredCall a={.lifetime=40,.owner=20,.node=30,.mesh=61,.material=71,.resource=50,.submesh=1,.submesh_key=91,
                        .kind=1,.flags=DVR_CMD_AUTHOR_SKINNED,.skeleton=80,.blob=0x600000,.bytes=64,.skin_mode=1,.palette_count=1,
                        .first_register=25,.bone={2},.branch=DVR_CMD_BRANCH_OPAQUE};
                    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_AUTHORED_CALL,.request=req,.u.authored=a},q.u.command.addr+i*8);
                    ROp child[]={{.type=ROP_EXT,.u.ext={.kind=H3D_VTX,.ptr=0x610000}},
                        {.type=ROP_EXT,.u.ext={.kind=H3D_DRAW,.a=0x700000,.b=3,.c=RPRIM_TRIANGLES}}};
                    DvrCmdJournal *j=dvr_cmd_source_journal(s);DvrCmdRef v=dvr_cmd_version_copy(j,DVR_CMD_V_BLOB,0x600000,child,sizeof child);assert(v.generation);
                    dvr_cmd_source_blob(s,0x600000,v,2);assert(dvr_cmd_version_release(j,v));
                    dvr_cmd_source_decoded(s,0);dvr_cmd_source_resource(s,selected->b,selected->b[0].source,selected->ref[0]);
                    dvr_cmd_source_decoded(s,1);for(unsigned z=1;z<3;z++)dvr_cmd_source_resource(s,selected->b+z,selected->b[z].source,selected->ref[z]);
                    DvrCmdObservation issue=issued_draw_observation(req,child+1);issue.u.draw.palette_mask=1;
                    if(hook)issue.flags=DVR_CMD_OBS_SUBMITTED;
                    dvr_cmd_source_draw_membership(s,1,&issue.u.draw);obs(s,issue,0x600000);
                    if(hook)hook(s,context);
                    dvr_cmd_source_leave(s);continue;
                }
                DvrCmdAuthoredRange a={.lifetime=40+k,.owner=20+k,.node=30+k,.mesh=60+k,.material=70+k,.resource=50+k,
                    .index_word=ops[i].u.ext.a,.index_count=3,.first_register=25,.branch=DVR_CMD_BRANCH_OPAQUE};
                if(shared&&k==0){a.flags=DVR_CMD_AUTHOR_SKINNED;a.skeleton=80;a.bone=2;}
                if(!(k==1&&tick==2&&mode==WRITER_RELATED_UNKNOWN))
                    obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_AUTHORED_RANGE,.request=req,.u.range_author=a},q.u.command.addr+i*8);
                for(unsigned z=1;z<3;z++)dvr_cmd_source_resource(s,selected->b+z,selected->b[z].source,selected->ref[z]);
                DvrCmdObservation issue=issued_draw_observation(req,ops+i);issue.u.draw.palette_mask=1;
                if(hook)issue.flags=DVR_CMD_OBS_SUBMITTED;
                dvr_cmd_source_draw_membership(s,1,&issue.u.draw);obs(s,issue,q.u.command.addr);
                if(hook)hook(s,context);
            }
        }
    }
    dvr_cmd_source_leave(s);obs_end(s,req,q.kind);
    if(hook)hook(s,context);
    if(mode!=WRITER_NO_PASS_END)obs(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_PASS_END,.flags=DVR_CMD_OBS_EXECUTED,
        .u.pass_end={.generation=1,.renderer=0x11,.draws=nd,.renderer_lifetime=101,.pass_lifetime=102,.camera_lifetime=103,.projection_lifetime=104}},0);
    observed_fill_value(s,n->b,0x0000ffff);if(hook)hook(s,context);
    observed_transfer(s,n->a,n->img,240,1);if(hook)hook(s,context);
    observed_transfer(s,n->b,n->bottom,240,1);if(hook)hook(s,context);
    normal_scan(s,n->d,n->img,0,1);normal_scan(s,n->e,n->bottom,1,1);DvrCmdPresent p=normal_present(n);
    assert(dvr_cmd_source_finish(s,&p,tick*100+1,1));
}
static void writer_mesh_frame(DvrCmdSource *s,const NormalSurfaces *n,const LinkedMesh *m,const LinkedMesh *replacement,
        unsigned tick,unsigned mode){
    writer_mesh_submissions(s,n,m,replacement,tick,mode,NULL,NULL);
}
typedef struct {DvrDesktopEndpoint *endpoint;DvrStreamGl *release;unsigned published;} EarlyBridgeFixture;
static int early_bridge_publish(void *opaque,DvrStreamGlOutput *out){
    EarlyBridgeFixture *f=opaque;
    DvrDesktopEndpointTicket prev=bridge_ticket(1),cur=bridge_ticket(2);
    const DvrStreamGlOutput *normal=NULL;
    finish();assert(dvr_desktop_endpoint_prepared_output(f->endpoint,&prev,&normal)==DVR_DESKTOP_READY);
    assert(normal&&normal->tick==1&&normal->alpha==1.f);
    check(normal->texture[0],200,30,0,255,0);
    assert(dvr_desktop_endpoint_prepared_output(f->endpoint,&cur,&normal)==DVR_DESKTOP_STALE);
    assert(out->tick==2&&out->previous_tick==1&&out->alpha==.5f&&dvr_stream_gl_output_ready(f->release,out)==1);
    check(out->texture[0],200,60,0,255,0);check(out->texture[0],200,180,0,255,0);check(out->texture[1],160,120,0,0,255);
    dvr_stream_gl_output_release(f->release,out);++f->published;return 1;
}
static void writer_first_test(void){
    for(unsigned mode=0;mode<WRITER_MODES;mode++){
        source_token=0;DvrCmdSource *s=dvr_cmd_source_create((DvrCmdLimits){512,262144,1024,4<<20},1024);assert(s);
        DvrCmdJournal *j=dvr_cmd_source_journal(s);LinkedMesh mesh=linked_mesh(j),replacement={0};NormalSurfaces n=normal_surfaces();
        DvrStreamGlOptions opt={.scale=1,.wide_rows=400,.max_resources=64,.max_surfaces=16,.max_resource_bytes=64<<20,.polyofs_scale=1,.require_observed=1};
        DvrStreamGl *normal=dvr_stream_gl_create(proc,&opt),*scratch=dvr_stream_gl_create(proc,&opt);assert(normal&&scratch);
        DvrDesktopEndpoint *bridge=mode==WRITER_GOOD?dvr_desktop_endpoint_create_observed(j,proc,&opt,8):NULL;
        if(mode==WRITER_GOOD)assert(bridge);
        EarlyBridgeFixture publication={.endpoint=bridge,.release=normal};
        BridgeFixtureClock clock={.now=100,.deadline=1000};
        DvrDesktopSampleOffer offer={.clock=bridge_fixture_clock,.clock_context=&clock,.deadline_ns=clock.deadline,
            .alpha=.5f,.max_turn_rad=1,.max_translation=2,.op_budget=512,.publish=early_bridge_publish,.publish_context=&publication};
        DvrStreamSemanticSet *p=dvr_stream_semantic_create_observed(8),*q=dvr_stream_semantic_create_observed(8);assert(p&&q);
        DvrStreamInventory *inv=dvr_stream_inventory_create(8);assert(inv);DvrCmdLease l=DVR_CMD_LEASE_INIT;
        DvrStreamGlOutput a={0},b={0},middle={0};
        if(mode==WRITER_CHANGED_GEOMETRY)replacement=linked_mesh(j);
        for(unsigned tick=1;tick<=2;tick++){
            writer_mesh_frame(s,&n,&mesh,&replacement,tick,mode);assert(dvr_cmd_acquire(j,&l));
            if(tick==2)assert(dvr_stream_gl_prepare_linked_scratch(scratch,normal,j,&l));
            DvrDesktopInventory i={0};assert(dvr_stream_inventory_read(inv,j,l.current,&i)&&i.transform_writers==((tick==2&&mode==WRITER_RELATED_MISSING)||mode==WRITER_MEMBER_NOT_ISSUED?1:mode==WRITER_REPEATED_TOKEN?3:2));
            if(tick==2){
                DvrStreamGl *early=dvr_stream_gl_create(proc,&opt);assert(early);
                DvrStreamGlOutput sample={0};DvrStreamWriterAudit audit={0};
                DvrStreamFrameResult er=dvr_stream_gl_sample_before_normal(early,normal,j,&l,p,q,i.passes,i.pass_count,i.draws,i.draw_count,1,2,.5f,&sample,512,&audit);
                int good=mode==WRITER_GOOD||mode==WRITER_NO_PASS_END||mode==WRITER_MEMBER_NOT_ISSUED||mode==WRITER_REPEATED_TOKEN;
                if(good){
                    if(er!=DVR_STREAM_FRAME_OK)fprintf(stderr,"early writer mode %u: %s\n",mode,dvr_stream_gl_error(early));
                    assert(er==DVR_STREAM_FRAME_OK&&sample.tick==2&&sample.previous_tick==1&&sample.alpha==.5f&&audit.sample_rasters==1);
                    finish();check(sample.texture[0],200,60,0,255,0);check(sample.texture[0],200,180,mode==WRITER_MEMBER_NOT_ISSUED?255:0,mode==WRITER_MEMBER_NOT_ISSUED?0:255,0);
                    check(sample.texture[0],200,120,0,255,0);check(sample.texture[1],160,120,0,0,255);
                    check(a.texture[0],200,30,0,255,0);dvr_stream_gl_output_release(early,&sample);
                }else assert(er!=DVR_STREAM_FRAME_OK&&!sample.fence&&!sample.texture[0]&&!sample.texture[1]);
                dvr_stream_gl_destroy(early);
            }
            DvrStreamFrameResult r=dvr_stream_gl_endpoint_collect_observed(normal,j,l.current,tick==1?&a:&b,512,NULL,tick==1?p:q,i.passes,i.pass_count,i.draws,i.draw_count);
            if(r!=DVR_STREAM_FRAME_OK)fprintf(stderr,"writer-first endpoint mode %u tick %u: %s\n",mode,tick,dvr_stream_gl_error(normal));
            assert(r==DVR_STREAM_FRAME_OK);
            if(bridge){
                DvrDesktopEndpointTicket t=bridge_ticket(tick);
                DvrDesktopEndpointResult br=dvr_desktop_endpoint_prepare_observed(bridge,&t,512,dvr_stream_inventory_read,inv,tick==2?&offer:NULL);
                assert(br==DVR_DESKTOP_READY||br==DVR_DESKTOP_PENDING);finish();
                const DvrStreamGlOutput *out=NULL;assert(dvr_desktop_endpoint_prepared_output(bridge,&t,&out)==DVR_DESKTOP_READY);
                check(out->texture[0],200,tick==1?30:90,0,255,0);
                assert(publication.published==tick-1);
            }
            if(tick==1){assert(dvr_stream_semantic_ready(p,j,&l.current->tick,l.current->seal_ns));dvr_cmd_release(j,&l);normal_mark_valid(&n);}
        }
        DvrStreamFrameResult r=dvr_stream_gl_sample_observed(scratch,normal,j,&l,p,q,1,2,.5f,&middle,512,NULL);
        DvrStreamWriterPlanAudit audit={0};dvr_stream_gl_writer_plan_audit(scratch,&audit);
        assert(audit.pairs==1&&!audit.allocation_failed);
        if(mode==WRITER_RELATED_UNKNOWN)assert(audit.pair_rejected==1&&!audit.groups);
        else{
            static const enum DvrWriterGroupReject reason[WRITER_MODES]={DVR_WRITER_ADMITTED,DVR_WRITER_ADMITTED,
                DVR_WRITER_DRAW_PROOF,DVR_WRITER_MEMBER,DVR_WRITER_DRAW_PROOF,DVR_WRITER_MEMBER,
                DVR_WRITER_DRAW_VIEW,DVR_WRITER_DRAW_GEOMETRY,DVR_WRITER_ADMITTED,DVR_WRITER_ADMITTED};
            assert(!audit.pair_rejected&&audit.groups==1&&audit.outcome[reason[mode]]==1);
        }
        if(mode==WRITER_GOOD||mode==WRITER_NO_PASS_END||mode==WRITER_MEMBER_NOT_ISSUED||mode==WRITER_REPEATED_TOKEN){
            if(r!=DVR_STREAM_FRAME_OK)fprintf(stderr,"writer-first sample mode %u: %s\n",mode,dvr_stream_gl_error(scratch));
            assert(r==DVR_STREAM_FRAME_OK&&middle.tick==2&&middle.previous_tick==1&&middle.alpha==.5f);finish();
            check(middle.texture[0],200,60,0,255,0);check(middle.texture[0],200,180,mode==WRITER_MEMBER_NOT_ISSUED?255:0,mode==WRITER_MEMBER_NOT_ISSUED?0:255,0);check(middle.texture[0],200,120,0,255,0);
            check(middle.texture[0],200,30,255,0,0);check(middle.texture[0],200,90,255,0,0);check(middle.texture[0],200,150,255,0,0);check(middle.texture[0],200,210,255,0,0);
            check(middle.texture[1],160,120,0,0,255);dvr_stream_gl_output_release(scratch,&middle);
        }else assert(r!=DVR_STREAM_FRAME_OK&&!middle.fence&&!middle.texture[0]&&!middle.texture[1]);
        finish();check(a.texture[0],200,30,0,255,0);check(a.texture[0],200,150,mode==WRITER_MEMBER_NOT_ISSUED?255:0,mode==WRITER_MEMBER_NOT_ISSUED?0:255,0);
        if(mode!=WRITER_CHANGED_CAMERA){check(b.texture[0],200,90,0,255,0);check(b.texture[0],200,120,0,255,0);}
        check(a.texture[1],160,120,0,0,255);check(b.texture[1],160,120,0,0,255);
        dvr_cmd_release(j,&l);
        if(mode==WRITER_GOOD){
            /* Reuse the same scratch executor after the prior fractional
             * render. Its old selection/pixel claims are gone; the next
             * clone must come from the actual tick-2 normal endpoint. */
            DvrStreamGlOutput third={0};normal_mark_valid(&n);
            writer_mesh_frame(s,&n,&mesh,&replacement,3,mode);assert(dvr_cmd_acquire(j,&l));
            assert(dvr_stream_gl_prepare_linked_scratch(scratch,normal,j,&l));
            dvr_stream_gl_discard_linked_scratch(scratch);
            assert(dvr_stream_gl_prepare_linked_scratch(scratch,normal,j,&l));
            DvrDesktopInventory i={0};assert(dvr_stream_inventory_read(inv,j,l.current,&i));
            assert(dvr_stream_gl_endpoint_collect_observed(normal,j,l.current,&third,512,NULL,p,i.passes,i.pass_count,i.draws,i.draw_count)==DVR_STREAM_FRAME_OK);
            assert(dvr_stream_gl_sample_observed(scratch,normal,j,&l,q,p,1,2,.5f,&middle,512,NULL)==DVR_STREAM_FRAME_OK);
            assert(middle.tick==3&&middle.previous_tick==2&&middle.alpha==.5f);finish();
            check(middle.texture[0],200,60,0,255,0);check(middle.texture[0],200,180,0,255,0);
            check(third.texture[0],200,30,0,255,0);check(third.texture[0],200,150,0,255,0);
            check(b.texture[0],200,90,0,255,0);check(b.texture[1],160,120,0,0,255);
            dvr_stream_gl_output_release(scratch,&middle);dvr_stream_gl_output_release(normal,&third);dvr_cmd_release(j,&l);
        }
        dvr_stream_gl_output_release(normal,&a);dvr_stream_gl_output_release(normal,&b);
        dvr_desktop_endpoint_destroy(bridge);dvr_stream_inventory_destroy(inv);dvr_stream_semantic_destroy(p);dvr_stream_semantic_destroy(q);dvr_stream_gl_destroy(scratch);dvr_stream_gl_destroy(normal);
        for(unsigned i=0;i<3;i++){assert(dvr_cmd_version_release(j,mesh.ref[i]));if(replacement.ref[i].generation)assert(dvr_cmd_version_release(j,replacement.ref[i]));}
        assert(dvr_cmd_source_destroy(s));
    }
    puts("writer-first real linked GL: atomic related model midpoints, unmatched authored draw preserved, missing whole-pass receipt admitted, overwrite/group/camera/geometry/unknown/omitted related-use negatives PASS");
}
typedef struct {DvrStreamGl *release;unsigned published;} ResidentBridgeFixture;
static int resident_bridge_publish(void *opaque,DvrStreamGlOutput *out){
    ResidentBridgeFixture *f=opaque;
    finish();assert(out->tick==2&&out->previous_tick==1&&out->alpha==.5f);
    assert(dvr_stream_gl_output_ready(f->release,out)==1);
    check(out->texture[0],200,60,0,255,0);check(out->texture[0],200,180,0,255,0);
    check(out->texture[1],160,120,0,0,255);
    dvr_stream_gl_output_release(f->release,out);++f->published;return 1;
}
typedef struct {
    DvrDesktopEndpoint *endpoint;
    ResidentBridgeFixture *publication;
    unsigned prefixes;
    uint64_t clock;
} SubmissionFixture;
static uint64_t submission_clock(void *opaque){return ++((SubmissionFixture *)opaque)->clock;}
static void resident_submission_hook(DvrCmdSource *source,void *opaque){
    SubmissionFixture *f=opaque;
    DvrDesktopEndpointTicket prior=bridge_ticket(1);
    assert(dvr_cmd_source_submission_publish(source));
    assert(dvr_desktop_endpoint_poll_submission(f->endpoint,&prior,512,.5f,submission_clock,f)==DVR_DESKTOP_PENDING);
    DvrDesktopSubmissionTiming t=dvr_desktop_endpoint_submission_timing(f->endpoint);
    assert(t.tick==2&&t.prefixes==++f->prefixes&&t.events&&t.last_ns>=t.first_ns&&!f->publication->published);
    DvrStreamResidentAudit a={0};dvr_desktop_endpoint_resident_audit(f->endpoint,&a);
    assert(a.advanced==1&&!a.raster_frames);
    /* First prefix is the fill. Subsequent prefixes expose exactly one
     * original draw, before its enclosing request has finished. */
    assert(a.raster_draws==(f->prefixes<4?f->prefixes-1:3));
    /* No replay on a repeated poll or future publication. */
    assert(dvr_desktop_endpoint_poll_submission(f->endpoint,&prior,512,.5f,submission_clock,f)==DVR_DESKTOP_PENDING);
    DvrDesktopSubmissionTiming same=dvr_desktop_endpoint_submission_timing(f->endpoint);
    assert(same.events==t.events&&same.prefixes==t.prefixes&&same.cpu_ns==t.cpu_ns);
}
static void resident_writer_test(void){
    const unsigned modes[]={WRITER_GOOD,WRITER_RELATED_MISSING,WRITER_RELATED_UNKNOWN,WRITER_CHANGED_GROUP,
        WRITER_OVERWRITE,WRITER_CHANGED_GEOMETRY,WRITER_MEMBER_NOT_ISSUED,WRITER_REPEATED_TOKEN,
        WRITER_PRIOR_GROUP_ABSENT,WRITER_PRIOR_GROUP_CHANGED,WRITER_NEW_MEMBER,WRITER_SHARED_BONE,WRITER_CHANGED_BIND,WRITER_CAMERA_DIRECT};
    for(unsigned test=0;test<sizeof modes/sizeof *modes;test++){
        unsigned mode=modes[test];source_token=0;
        DvrCmdSource *s=dvr_cmd_source_create((DvrCmdLimits){512,262144,1024,4<<20},1024);assert(s);
        DvrCmdJournal *j=dvr_cmd_source_journal(s);LinkedMesh mesh=linked_mesh(j),replacement={0};NormalSurfaces n=normal_surfaces();
        if(mode==WRITER_CHANGED_GEOMETRY)replacement=linked_mesh(j);
        DvrStreamGlOptions opt={.scale=1,.wide_rows=400,.max_resources=64,.max_surfaces=16,.max_resource_bytes=64<<20,.polyofs_scale=1,.require_observed=1};
        DvrStreamGl *c=dvr_stream_gl_create(proc,&opt);assert(c);
        DvrDesktopEndpoint *bridge=(mode==WRITER_GOOD||mode==WRITER_SHARED_BONE)?dvr_desktop_endpoint_create_resident(j,proc,&opt):NULL;
        ResidentBridgeFixture pub={.release=c};BridgeFixtureClock clock={.now=100,.deadline=1000};
        DvrDesktopSampleOffer offer={.clock=bridge_fixture_clock,.clock_context=&clock,.deadline_ns=clock.deadline,
            .alpha=.5f,.max_turn_rad=1,.max_translation=2,.op_budget=512,.publish=resident_bridge_publish,.publish_context=&pub};
        if(mode==WRITER_GOOD||mode==WRITER_SHARED_BONE)assert(bridge);
        int good=mode==WRITER_GOOD||mode==WRITER_RELATED_MISSING||mode==WRITER_RELATED_UNKNOWN||mode==WRITER_OVERWRITE||mode==WRITER_CHANGED_GEOMETRY||mode==WRITER_MEMBER_NOT_ISSUED||mode==WRITER_REPEATED_TOKEN||mode==WRITER_CHANGED_GROUP||
            mode==WRITER_PRIOR_GROUP_ABSENT||mode==WRITER_PRIOR_GROUP_CHANGED||mode==WRITER_NEW_MEMBER||mode==WRITER_SHARED_BONE||mode==WRITER_CHANGED_BIND||mode==WRITER_CAMERA_DIRECT;
        unsigned ticks=mode==WRITER_GOOD?3:2;
        for(unsigned tick=1;tick<=ticks;tick++){
            SubmissionFixture submission={.endpoint=bridge,.publication=&pub,.clock=100};
            if(bridge&&tick==2)writer_mesh_submissions(s,&n,&mesh,&replacement,tick,mode,resident_submission_hook,&submission);
            else writer_mesh_frame(s,&n,&mesh,&replacement,tick,mode);
            DvrCmdLease l=DVR_CMD_LEASE_INIT;assert(dvr_cmd_acquire(j,&l));DvrStreamGlOutput out={0};
            DvrStreamFrameResult r=dvr_stream_gl_resident(c,j,l.current,tick==1?0.f:.5f,&out,512);
            if(r!=DVR_STREAM_FRAME_OK)fprintf(stderr,"resident mode %u tick %u: %s\n",mode,tick,dvr_stream_gl_error(c));
            assert(r==DVR_STREAM_FRAME_OK);
            if(tick>1&&good){
                assert(out.fence&&out.tick==tick&&out.previous_tick==tick-1&&out.alpha==.5f);finish();
                unsigned shift=mode==WRITER_CAMERA_DIRECT?30:0;
                check(out.texture[0],200,60+shift,0,255,0);check(out.texture[0],200,180+shift+(mode==WRITER_CHANGED_BIND?15:0),
                    mode==WRITER_RELATED_MISSING||mode==WRITER_MEMBER_NOT_ISSUED||mode==WRITER_NEW_MEMBER||mode==WRITER_OVERWRITE?255:0,
                    mode==WRITER_RELATED_MISSING||mode==WRITER_MEMBER_NOT_ISSUED||mode==WRITER_NEW_MEMBER||mode==WRITER_OVERWRITE?0:255,0);
                if(mode==WRITER_NEW_MEMBER||mode==WRITER_OVERWRITE)check(out.texture[0],200,210,0,255,0);
                check(out.texture[1],160,120,0,0,255);
            }else assert(!out.fence&&!out.texture[0]&&!out.texture[1]);
            dvr_stream_gl_output_release(c,&out);
            if(bridge){
                DvrDesktopEndpointTicket ticket={l.current->tick,l.current->seal_ns};
                const DvrStreamGlOutput *normal=NULL;
                if(tick==3)clock.now=clock.deadline;
                DvrDesktopEndpointTicket prior=tick>1?bridge_ticket(tick-1):(DvrDesktopEndpointTicket){0};
                assert(dvr_desktop_endpoint_poll_submission(bridge,&prior,512,tick==2?.5f:0.f,
                    tick==2?submission_clock:NULL,&submission)==DVR_DESKTOP_ADVANCED);
                assert(dvr_desktop_endpoint_prepare_resident(bridge,&ticket,512,tick==1?NULL:&offer)==DVR_DESKTOP_ADVANCED);
                if(tick==2){
                    DvrDesktopSubmissionTiming t=dvr_desktop_endpoint_submission_timing(bridge);
                    assert(t.tick==2&&t.prefixes==8&&t.first_ns<ticket.seal_ns&&t.last_ns<ticket.seal_ns);
                    assert(dvr_desktop_endpoint_prepare_resident(bridge,&ticket,512,&offer)==DVR_DESKTOP_ADVANCED);
                }
                assert(dvr_desktop_endpoint_prepared_output(bridge,&ticket,&normal)!=DVR_DESKTOP_READY&&!normal);
                assert(pub.published==(tick>=2));
            }
            dvr_cmd_release(j,&l);normal_mark_valid(&n);
        }
        DvrStreamResidentAudit audit={0};dvr_stream_gl_resident_audit(c,&audit);
        DvrStreamWriterPlanAudit history={0};dvr_stream_gl_writer_plan_audit(c,&history);
        if(mode==WRITER_PRIOR_GROUP_ABSENT||mode==WRITER_PRIOR_GROUP_CHANGED||mode==WRITER_CHANGED_GROUP)assert(history.matched_operations==2);
        if(mode==WRITER_NEW_MEMBER)assert(history.matched_operations==1&&history.unmatched_operations==1);
        if(mode==WRITER_SHARED_BONE)assert(history.matched_operations==2&&history.outcome[DVR_WRITER_ADMITTED]==2);
        if(mode==WRITER_CHANGED_BIND)assert(history.matched_operations==2&&history.outcome[DVR_WRITER_ADMITTED]==2&&audit.raster_frames==1);
        if(mode==WRITER_CAMERA_DIRECT)assert(history.camera_matched==2&&history.camera_admitted==1);
        assert(audit.skipped_draws&&audit.raster_frames==(good?ticks-1:0));
        if(mode==WRITER_GOOD)assert(audit.advanced==3&&audit.raster_draws==6&&audit.skipped_draws==2);
        if(bridge){DvrStreamResidentAudit a={0};DvrStreamWriterAudit w={0};
            dvr_desktop_endpoint_resident_audit(bridge,&a);dvr_desktop_endpoint_writer_audit(bridge,&w);
            assert(a.advanced==ticks&&a.raster_frames==1&&a.raster_draws==3&&a.skipped_draws==(ticks==3?5:2));
            assert(w.sample_rasters==1&&w.sample_timely==1&&!w.clone_attempts&&!w.cloned);
            dvr_desktop_endpoint_destroy(bridge);
        }
        dvr_stream_gl_destroy(c);
        for(unsigned i=0;i<3;i++){assert(dvr_cmd_version_release(j,mesh.ref[i]));if(replacement.ref[i].generation)assert(dvr_cmd_version_release(j,replacement.ref[i]));}
        assert(dvr_cmd_source_destroy(s));
    }
    puts("resident source histories: direct matrix loads, ordinary register overwrite, untagged draw consumes actual loads, group-independent identity, new operations, changed current draw membership/generation, no normal output PASS");
}
static void sampler_alias_test(void){
    DvrCmdSource *s=dvr_cmd_source_create((DvrCmdLimits){128,65536,256,1<<20},1024);assert(s);
    DvrCmdJournal *j=dvr_cmd_source_journal(s);DvrStreamGl *c=dvr_stream_gl_create(proc,&(DvrStreamGlOptions){.scale=1,.wide_rows=400,.max_resources=64,.max_surfaces=16,.max_resource_bytes=64<<20,.polyofs_scale=1});assert(c);
    assert(dvr_cmd_source_begin(s,(DvrCmdTick){.tick=1,.scene=1,.cut=1,.time_ns=100}));
    source_display(s,0x300000);source_select(s,0x100000,240,400);source_fill(s,0x100000,240*400*4,0x000000ff);
    ROp ops[]={
        {.type=ROP_VIEWPORT,.u.rect={.w=240,.h=400}},
        {.type=ROP_SCISSOR},
        {.type=ROP_FRAG,.u.frag={.color_mask=15,.depth_far=1}},
        {.type=ROP_TEXUNIT,.u.tex={.addr=0x600000,.w=4,.h=1,.fmt=TEXFMT_RGBA8}},
        {.type=ROP_TEXUNIT,.unit=1,.u.tex={.addr=0x600000,.w=4,.h=1,.fmt=TEXFMT_RGBA8,.wrap_s=2}},
        {.type=ROP_TEXCONFIG,.u.texcfg.enable_mask=3},
        {.type=ROP_TEV},
        {.type=ROP_PROGRAM,.u.program.id=RPROG_CLIP},
        {.type=ROP_ATTRIB,.unit=0,.u.attrib={.ptr=0x500000,.stride=12,.type=RATTR_FLOAT,.count=3}},
        {.type=ROP_ATTRIB,.unit=1,.u.attrib.konst={1,1,1,1}},
        {.type=ROP_ATTRIB,.unit=2,.u.attrib.konst={1.375f,.5f,0,1}},
        {.type=ROP_DRAW,.u.draw={.count=3,.prim=RPRIM_TRIANGLES}}
    };
    for(unsigned k=0;k<6;k++)ops[6].u.tev.stage[k].src_rgb[0]=ops[6].u.tev.stage[k].src_a[0]=k?15:3;
    unsigned n=sizeof ops/sizeof *ops;uint32_t raw[32];for(unsigned i=0;i<n;i++){raw[2*i]=++source_token;raw[2*i+1]=RENDER_MARK;}
    dvr_cmd_source_raw(s,0x410000,raw,n*8);
    for(unsigned i=0;i<n;i++){
        dvr_cmd_source_raw_word(s,i*8,1,raw[2*i]);dvr_cmd_source_marker(s,i*8,raw[2*i],raw[2*i],ops+i);
        if(ops[i].type==ROP_DRAW){
            static const float xyz[]={-.5f,-.5f,-.5f,.5f,-.5f,-.5f,0,.5f,-.5f};
            DvrCmdResourceBinding b={.kind=DVR_CMD_RES_STREAM,.source=0x500000,.bytes=sizeof xyz};
            DvrCmdRef r=dvr_cmd_version_copy(j,DVR_CMD_V_RESOURCE,b.source,xyz,sizeof xyz);assert(r.generation);dvr_cmd_source_resource(s,&b,b.source,r);assert(dvr_cmd_version_release(j,r));
            static const unsigned char px[]={255,0,0,255,0,255,0,255,255,255,0,255,0,0,255,255};
            b=(DvrCmdResourceBinding){.kind=DVR_CMD_RES_TEXTURE_LEVEL,.source=0x600000,.bytes=sizeof px,.u.texture={.base=0x600000,.w=4,.h=1,.level_w=4,.level_h=1,.fmt=TEXFMT_RGBA8,.levels=1,.encoding=DVR_CMD_TEX_RGBA8}};
            r=dvr_cmd_version_copy(j,DVR_CMD_V_RESOURCE,b.source,px,sizeof px);assert(r.generation);dvr_cmd_source_resource(s,&b,b.source,r);assert(dvr_cmd_version_release(j,r));
        }
    }
    dvr_cmd_source_leave(s);source_transfer(s,240);DvrCmdPresent p={.display={0x300000},.valid_mask=1};assert(dvr_cmd_source_finish(s,&p,101,1));
    DvrStreamGlOutput o=output(c,j);check(o.texture[0],200,120,0,255,0);dvr_stream_gl_output_release(c,&o);dvr_stream_gl_destroy(c);assert(dvr_cmd_source_destroy(s));
    puts("native shared texture sampler last binding actual raster PASS");
}
int main(void){
    EGLDisplay d=eglGetDisplay(EGL_DEFAULT_DISPLAY);assert(d!=EGL_NO_DISPLAY&&eglInitialize(d,NULL,NULL)&&eglBindAPI(EGL_OPENGL_API));
    EGLint ca[]={EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_BIT,EGL_NONE};EGLConfig cfg;EGLint n;
    assert(eglChooseConfig(d,ca,&cfg,1,&n)&&n==1);
    EGLint pa[]={EGL_WIDTH,8,EGL_HEIGHT,8,EGL_NONE},ctxa[]={EGL_CONTEXT_MAJOR_VERSION,3,EGL_CONTEXT_MINOR_VERSION,3,EGL_CONTEXT_OPENGL_PROFILE_MASK,EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,EGL_NONE};
    EGLSurface s=eglCreatePbufferSurface(d,cfg,pa);EGLContext ctx=eglCreateContext(d,cfg,EGL_NO_CONTEXT,ctxa);
    assert(s!=EGL_NO_SURFACE&&ctx!=EGL_NO_CONTEXT&&eglMakeCurrent(d,s,s,ctx));
#define LOAD(v,name) v=(__typeof__(v))proc("gl" #name);assert(v)
    LOAD(finish,Finish);LOAD(genfbo,GenFramebuffers);LOAD(bindfbo,BindFramebuffer);LOAD(attach,FramebufferTexture2D);
    LOAD(status,CheckFramebufferStatus);LOAD(readpixel,ReadPixels);LOAD(gen,GenTextures);LOAD(bind,BindTexture);LOAD(image,TexImage2D);LOAD(deltex,DeleteTextures);LOAD(delfbo,DeleteFramebuffers);
#undef LOAD
    genfbo(1,&fbo);
    candidate_test();
    surface_dependency_test();
    dynamic_uniform_test();
    observation_test();
    observed_fractional_clear_test();
    observed_draw_test();
    normal_observed_test();
    generic_group_test();
    retained_writer_test();
    depth_overwrite_test();
    normal_delta_test();
    linked_texture_residency_test();
    linked_sample_test();
    linked_pass_inventory_test();
    production_inventory_test();
    bridge_sample_test();
    selected_batch_test();
    candidate_lineage_test();
    authored_call_test();
    writer_first_test();
    resident_writer_test();
    sampler_alias_test();
    DvrCmdJournal *j=dvr_cmd_create((DvrCmdLimits){128,65536,256,1<<20});assert(j);
    DvrStreamGl *c=dvr_stream_gl_create(proc,&(DvrStreamGlOptions){.scale=1,.wide_rows=400,.max_resources=128,.max_surfaces=16,.max_resource_bytes=64<<20,.polyofs_scale=1});assert(c);
    frame(j,1,0,1,0,0);DvrStreamGlOutput first=output(c,j);
    check(first.texture[0],200,120,255,0,0);check(first.texture[0],10,10,0,0,0);check(first.texture[1],160,120,0,0,255);
    frame(j,2,1,0,0,0);DvrStreamGlOutput second=output(c,j);
    check(second.texture[0],200,120,0,255,0);check(second.texture[0],10,10,0,0,0);check(first.texture[0],200,120,255,0,0);
    assert(second.tick==2&&first.tick==1&&second.generation>first.generation);
    DvrDesktopComposite *comp=dvr_desktop_composite_create(proc);assert(comp);
    GLuint target;gen(1,&target);bind(GL_TEXTURE_2D,target);image(GL_TEXTURE_2D,0,GL_RGBA8,800,480,0,GL_RGBA,GL_UNSIGNED_BYTE,NULL);
    GLuint cfbo;genfbo(1,&cfbo);bindfbo(GL_FRAMEBUFFER,cfbo);attach(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,target,0);
    LayoutConfig lc;layout_defaults(&lc);lc.linear_filter=0;lc.brightness=100;lc.contrast=100;lc.cvd=0;
    Layout l={.ww=800,.wh=480,.r={{0,0,400,240},{0,240,320,240}},.visible={1,1},.order={0,1}};
    assert(dvr_desktop_composite_draw(comp,cfbo,&l,&lc,second.texture));
    check(target,200,360,0,255,0);check(target,160,120,0,0,255);check(target,799,479,0,0,0);
    /* The fixture owns exact semantic object identity and identical layout,
     * index and vertex bytes. Two independent endpoint recordings make this
     * fractional draw repeatable without applying a delta twice. */
    DvrStreamSemanticSet *p=dvr_stream_semantic_create(8,scope,NULL),*q=dvr_stream_semantic_create(8,scope,NULL);assert(p&&q);
    retain_versions=1;
    frame(j,3,1,1,-.6f,0);DvrStreamGlOutput left=output_collect(c,j,p);
    frame(j,4,1,1,.6f,0);DvrStreamGlOutput right=output_collect(c,j,q);
    check(left.texture[0],200,120,0,0,0);check(right.texture[0],200,120,0,0,0);
    check(left.texture[0],200,48,0,255,0);check(right.texture[0],200,192,0,255,0);
    DvrStreamSemanticMatches matches={0};
    DvrStreamGl *scratch=dvr_stream_gl_create(proc,&(DvrStreamGlOptions){.scale=1,.wide_rows=400,.max_resources=128,.max_surfaces=16,.max_resource_bytes=64<<20,.polyofs_scale=1});assert(scratch);
    DvrCmdLease lease=DVR_CMD_LEASE_INIT;assert(dvr_cmd_acquire(j,&lease)&&lease.previous&&lease.current);
    assert(dvr_stream_semantic_matches(p,q,j,&lease,1,2,&matches));
    assert(matches.view.nc==1&&matches.current[0].geometry&&matches.current[0].palette_mask==1);
    DvrStreamGlOutput middle={0};DvrStreamWalkStats st={0};
    DvrStreamFrameResult sr=dvr_stream_gl_sample(scratch,j,&lease,&matches.view,.5f,&middle,100,&st);
    if(sr!=DVR_STREAM_FRAME_OK)fprintf(stderr,"sample result=%d: %s\n",sr,dvr_stream_gl_error(scratch));
    assert(sr==DVR_STREAM_FRAME_OK&&middle.previous_tick==3&&middle.tick==4&&middle.alpha==.5f);
    dvr_stream_semantic_matches_release(&matches);dvr_cmd_release(j,&lease);release_versions(j);finish();assert(dvr_stream_gl_output_ready(scratch,&middle)==1);
    check(middle.texture[0],200,120,0,255,0);check(middle.texture[0],200,48,0,0,0);check(middle.texture[0],200,192,0,0,0);
    check(left.texture[0],200,48,0,255,0);check(right.texture[0],200,192,0,255,0);
    dvr_stream_gl_output_release(scratch,&middle);
    /* Two actual weighted bone slots plus direct texture-coordinate
     * translation. Neither endpoint covers the midpoint pixel, and the
     * midpoint texture color is a different texel from both endpoints. */
    retain_versions=1;
    frame(j,5,2,1,-.6f,0);DvrStreamGlOutput skin_a=output_collect(c,j,p);
    frame(j,6,2,1,.6f,0);DvrStreamGlOutput skin_b=output_collect(c,j,q);
    check(skin_a.texture[0],200,48,255,0,0);check(skin_b.texture[0],200,192,0,0,255);
    check(skin_a.texture[0],200,120,0,0,0);check(skin_b.texture[0],200,120,0,0,0);
    assert(dvr_cmd_acquire(j,&lease)&&lease.previous&&lease.current);
    assert(dvr_stream_semantic_matches(p,q,j,&lease,1,2,&matches));
    assert(matches.view.nc==1&&matches.current[0].geometry&&matches.current[0].palette_mask==3&&matches.current[0].uv_binding[0]);
    sr=dvr_stream_gl_sample(scratch,j,&lease,&matches.view,.5f,&middle,100,&st);
    if(sr!=DVR_STREAM_FRAME_OK)fprintf(stderr,"skinned sample result=%d: %s\n",sr,dvr_stream_gl_error(scratch));
    assert(sr==DVR_STREAM_FRAME_OK&&middle.previous_tick==5&&middle.tick==6&&middle.alpha==.5f);
    dvr_stream_semantic_matches_release(&matches);dvr_cmd_release(j,&lease);release_versions(j);finish();assert(dvr_stream_gl_output_ready(scratch,&middle)==1);
    check(middle.texture[0],200,120,0,255,0);check(middle.texture[0],200,48,0,0,0);check(middle.texture[0],200,192,0,0,0);
    dvr_stream_gl_output_release(scratch,&middle);dvr_stream_gl_destroy(scratch);
    /* Ordered exact retirement prevents the old index buffer from becoming
     * an accidental substitute for a missing current upload. */
    /* Same bytes/address but a new immutable generation do not prove
     * correspondence. Nor may an old collected endpoint be relabeled. */
    frame(j,7,2,1,-.6f,0);DvrStreamGlOutput replaced=output_collect(c,j,p);
    assert(dvr_cmd_acquire(j,&lease));
    assert(!dvr_stream_semantic_matches(q,p,j,&lease,1,2,&matches));
    assert(!dvr_stream_semantic_matches(p,q,j,&lease,1,2,&matches));
    dvr_cmd_release(j,&lease);dvr_stream_gl_output_release(c,&replaced);
    frame(j,8,2,0,.6f,1);assert(dvr_cmd_acquire(j,&lease));
    DvrStreamGlOutput rejected={0};
    assert(dvr_stream_gl_endpoint(c,j,lease.current,&rejected,100,&st)!=DVR_STREAM_FRAME_OK&&!rejected.fence&&!rejected.texture[0]);
    dvr_cmd_release(j,&lease);
    check(skin_b.texture[0],200,192,0,0,255);
    dvr_stream_gl_output_release(c,&skin_a);dvr_stream_gl_output_release(c,&skin_b);
    dvr_stream_gl_output_release(c,&left);dvr_stream_gl_output_release(c,&right);
    dvr_desktop_composite_destroy(comp);delfbo(1,&cfbo);deltex(1,&target);
    dvr_stream_gl_output_release(c,&second);dvr_stream_gl_output_release(c,&first);
    dvr_stream_semantic_destroy(p);dvr_stream_semantic_destroy(q);dvr_stream_gl_destroy(c);assert(dvr_cmd_destroy(j));delfbo(1,&fbo);
    eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);eglDestroyContext(d,ctx);eglDestroySurface(d,s);eglTerminate(d);
    puts("native journal -> private GL clip/H3D indexed geometry -> immutable LCD/composed desktop -> consumer-proven rigid and weighted bone/UV fractional geometry; exact unbind rejection PASS");
    return 0;
}
