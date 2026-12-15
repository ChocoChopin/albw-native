/* Complete source publication -> real private GL -> desktop composition.
 * Explicitly constructed complete roots, not a claim about live gameplay.
 * No native window, game launch, swap, consumer wait or diagnostic inspector. */
#include "../dvr_desktop_endpoint.h"
#include "../../render/dvr_command_source.h"
#include "../gl.h"
#include <EGL/egl.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void (*finish_gl)(void);
static void (*genfb)(GLsizei,GLuint*),(*bindfb)(GLenum,GLuint),(*delfb)(GLsizei,const GLuint*);
static void (*gentex)(GLsizei,GLuint*),(*bindtex)(GLenum,GLuint),(*deltex)(GLsizei,const GLuint*);
static void (*attach)(GLenum,GLenum,GLenum,GLuint,GLint);
static GLenum (*fbstatus)(GLenum);
static void (*image)(GLenum,GLint,GLint,GLsizei,GLsizei,GLint,GLenum,GLenum,const void*);
static void (*readpixel)(GLint,GLint,GLsizei,GLsizei,GLenum,GLenum,void*);
static void (*clearcolor)(GLfloat,GLfloat,GLfloat,GLfloat);
static void (*clear)(GLbitfield);
static GLenum (GLPCS *real_wait)(void*,GLbitfield,uint64_t);
static int force_pending;
static unsigned polls;
static unsigned inventory_calls;
static int no_inventory(void *ctx,const DvrCmdJournal *j,const DvrCmdFrame *f,DvrDesktopInventory *out){
    (void)ctx;(void)out;assert(j&&f&&f->tick.tick);++inventory_calls;return 0;
}
static uint64_t test_clock(void *ctx){return *(const uint64_t*)ctx;}
static GLenum GLPCS check_wait(void *f,GLbitfield flags,uint64_t timeout){
    assert(flags==0&&timeout==0);++polls;
    return force_pending?0x911B:real_wait(f,flags,timeout);
}
static void *proc(const char *name){
    if(!strcmp(name,"glClientWaitSync")){
        real_wait=(__typeof__(real_wait))eglGetProcAddress(name);assert(real_wait);
        return (void*)check_wait;
    }
    return (void*)eglGetProcAddress(name);
}
static void pixel(unsigned fbo,int x,int y,unsigned r,unsigned g,unsigned b){
    unsigned char q[4]={0};bindfb(GL_FRAMEBUFFER,fbo);
    readpixel(x,y,1,1,GL_RGBA,GL_UNSIGNED_BYTE,q);
    if(q[0]!=r||q[1]!=g||q[2]!=b){fprintf(stderr,"pixel %d,%d got %u,%u,%u expected %u,%u,%u\n",x,y,q[0],q[1],q[2],r,g,b);assert(0);}
}
static DvrDesktopEndpointTicket ticket(uint64_t tick,uint64_t cut,uint64_t base){
    return (DvrDesktopEndpointTicket){.tick={tick,1,cut,tick*100,base},.seal_ns=tick*100+1};
}
static void observation(DvrCmdSource *s,DvrCmdObservation o,uint64_t key){
    dvr_cmd_source_observation(s,&o,key);
}
static void request_end(DvrCmdSource *s,uint64_t req,unsigned kind){
    observation(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_REQUEST_END,.request=req,.u.surface.value=kind},0);
}
static DvrCmdSurfaceDesc surface(uint64_t key,uint64_t gen,unsigned kind,unsigned h,int valid){
    return (DvrCmdSurfaceDesc){.key=key,.generation=gen,.bytes=240*h*4,.w=240,.h=h,.physical_h=h,
        .fmt=RFMT_RGBA8,.scale=1,.kind=kind,
        .flags=(kind==DVR_CMD_SURF_DISPLAY_REG?0:DVR_CMD_SURF_READY)|(valid?DVR_CMD_SURF_VALID:0)};
}
/* Explicitly constructed strict OBS roots and covered normal deltas.
 * Registry metadata does not initialize pixels. The actual operations in
 * this fixture establish the content of both LCDs independently. */
static void publication(DvrCmdSource *s,DvrDesktopEndpointTicket t,uint32_t top,int candidate,int omit){
    assert(dvr_cmd_source_begin(s,t.tick));
    const uint64_t src[]={0x100000,0x200000},dst[]={0x300000,0x400000};
    const unsigned height[]={400,320};
    DvrCmdSurfaceDesc a[2],reg[2],img[2];
    if(t.tick.base_tick){
        DvrDesktopEndpointTicket prev=ticket(t.tick.tick-1,t.tick.cut,t.tick.tick==2?0:t.tick.tick-2);
        observation(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_CONTINUITY,.flags=DVR_CMD_OBS_CONTINUITY_COVERED,
            .u.continuity={.previous=prev.tick,.current=t.tick,.previous_seal_ns=prev.seal_ns,.mutation_epoch=19}},0);
    }
    if(omit!=2){
        observation(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_REGISTRY_BEGIN,.u.surface={.count=2,.value=2}},0);
        for(unsigned i=0;i<2;i++){
            a[i]=surface(src[i],i*3+1,DVR_CMD_SURF_COLOR,height[i],0);
            reg[i]=surface(dst[i],i*3+2,DVR_CMD_SURF_DISPLAY_REG,height[i],!!t.tick.base_tick);
            img[i]=surface(dst[i],i*3+3,DVR_CMD_SURF_DISPLAY_IMAGE,height[i],!!t.tick.base_tick);
            observation(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_SURFACE,.u.surface.dst=a[i]},src[i]);
            observation(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_SURFACE,.u.surface={.src=img[i],.dst=reg[i]}},dst[i]);
        }
        observation(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_TARGET,.flags=DVR_CMD_OBS_EXECUTED,.u.surface.src=a[0]},src[0]);
        observation(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_REGISTRY_END},0);
    }
    for(unsigned i=0;i<2;i++){
        unsigned bytes=240*height[i]*4;
        if(omit==2){ /* renderable legacy root, deliberately lacking observations */
            DvrCmdGraphicsRequest q={.kind=DVR_CMD_REQ_DISPLAY_REGISTER,.u.display={.addr=dst[i],.bytes=bytes,.w=240,.h=height[i],.fmt=RFMT_RGBA8}};
            assert(dvr_cmd_source_request(s,&q));
        }
        DvrCmdGraphicsRequest q={.kind=DVR_CMD_REQ_FILL,.u.fill={.start={src[i],0},.size={bytes,0},.value={i?0x0000ffff:top,0},.bits={32,0}}};
        uint64_t req=dvr_cmd_source_request(s,&q);assert(req);
        if(omit!=2){
            DvrCmdObservation o={.kind=DVR_CMD_OBS_CLEAR,.flags=DVR_CMD_OBS_EXECUTED|DVR_CMD_OBS_CLEAR_RANGE,.request=req,
                .u.surface={.dst=a[i],.start=src[i],.end=src[i]+bytes,.value=q.u.fill.value[0],.bits=32,.count=1}};
            observation(s,o,src[i]);o.kind=DVR_CMD_OBS_FILL_END;o.flags=0;o.u.surface.dst=(DvrCmdSurfaceDesc){0};
            observation(s,o,src[i]);request_end(s,req,q.kind);
        }
        if(omit!=1||i){
            q=(DvrCmdGraphicsRequest){.kind=DVR_CMD_REQ_TRANSFER,.u.transfer={.src=src[i],.dst=dst[i],.sw=240,.sh=height[i],.dw=240,.dh=height[i],.sfmt=RFMT_RGBA8,.dfmt=RFMT_RGBA8}};
            req=dvr_cmd_source_request(s,&q);assert(req);
            if(omit!=2){
                img[i].flags|=DVR_CMD_SURF_VALID;
                observation(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_TRANSFER,.flags=DVR_CMD_OBS_EXECUTED|DVR_CMD_OBS_POST_CLEAR|DVR_CMD_OBS_FULL_DST,.request=req,
                    .u.surface={.src=a[i],.dst=img[i],.start=src[i],.end=dst[i],.src_rect={0,0,240,height[i]},.dst_rect={0,0,240,height[i]},.post_clear_rect={0,0,240,height[i]}}},src[i]);
                request_end(s,req,q.kind);
            }
        }
    }
    if(omit!=2)for(unsigned i=0;i<2;i++){
        reg[i].flags|=DVR_CMD_SURF_VALID;img[i].flags|=DVR_CMD_SURF_VALID;
        observation(s,(DvrCmdObservation){.kind=DVR_CMD_OBS_SCANOUT,.flags=DVR_CMD_OBS_EXECUTED,
            .u.surface={.src=img[i],.dst=reg[i],.start=dst[i],.slot=i,.count=2,.value=1}},dst[i]);
    }
    DvrCmdPresent p={.display={dst[0],dst[1]},.valid_mask=3};
    assert(candidate?dvr_cmd_source_finish_candidate(s,&p,t.seal_ns):dvr_cmd_source_finish(s,&p,t.seal_ns,1));
}
static void ready(DvrDesktopEndpoint *p,DvrDesktopEndpointTicket t){
    DvrDesktopEndpointResult r=dvr_desktop_endpoint_prepare(p,&t,100);
    if(r!=DVR_DESKTOP_READY&&r!=DVR_DESKTOP_PENDING)fprintf(stderr,"prepare %d: %s\n",r,dvr_desktop_endpoint_error(p));
    assert(r==DVR_DESKTOP_READY||r==DVR_DESKTOP_PENDING);
    finish_gl(); /* fixture only: the bridge itself never waits */
    assert(dvr_desktop_endpoint_current(p,&t)==DVR_DESKTOP_READY);
}
int main(void){
    EGLDisplay d=eglGetDisplay(EGL_DEFAULT_DISPLAY);assert(d!=EGL_NO_DISPLAY&&eglInitialize(d,NULL,NULL)&&eglBindAPI(EGL_OPENGL_API));
    EGLint ca[]={EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_BIT,EGL_NONE};EGLConfig cfg;EGLint n;
    assert(eglChooseConfig(d,ca,&cfg,1,&n)&&n==1);
    EGLint pa[]={EGL_WIDTH,8,EGL_HEIGHT,8,EGL_NONE},ctxa[]={EGL_CONTEXT_MAJOR_VERSION,3,EGL_CONTEXT_MINOR_VERSION,3,EGL_CONTEXT_OPENGL_PROFILE_MASK,EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,EGL_NONE};
    EGLSurface surf=eglCreatePbufferSurface(d,cfg,pa);EGLContext ctx=eglCreateContext(d,cfg,EGL_NO_CONTEXT,ctxa);
    assert(surf!=EGL_NO_SURFACE&&ctx!=EGL_NO_CONTEXT&&eglMakeCurrent(d,surf,surf,ctx));
#define LOAD(v,name) v=(__typeof__(v))proc("gl" #name);assert(v)
    LOAD(finish_gl,Finish);LOAD(genfb,GenFramebuffers);LOAD(bindfb,BindFramebuffer);LOAD(delfb,DeleteFramebuffers);
    LOAD(gentex,GenTextures);LOAD(bindtex,BindTexture);LOAD(deltex,DeleteTextures);LOAD(attach,FramebufferTexture2D);LOAD(fbstatus,CheckFramebufferStatus);
    LOAD(image,TexImage2D);LOAD(readpixel,ReadPixels);LOAD(clearcolor,ClearColor);LOAD(clear,Clear);
#undef LOAD
    GLuint fbo,tex,empty;genfb(1,&fbo);genfb(1,&empty);gentex(1,&tex);
    bindtex(GL_TEXTURE_2D,tex);image(GL_TEXTURE_2D,0,GL_RGBA8,8,8,0,GL_RGBA,GL_UNSIGNED_BYTE,NULL);
    bindfb(GL_FRAMEBUFFER,fbo);attach(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,tex,0);assert(fbstatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE);
    bindfb(GL_FRAMEBUFFER,empty); /* real name, incomplete attachment set */
    bindfb(GL_FRAMEBUFFER,0);clearcolor(1,0,1,1);clear(GL_COLOR_BUFFER_BIT);
    bindfb(GL_FRAMEBUFFER,fbo);clearcolor(1,1,0,1);clear(GL_COLOR_BUFFER_BIT);
    DvrCmdSource *s=dvr_cmd_source_create((DvrCmdLimits){128,65536,256,1<<20},64);assert(s);
    DvrCmdJournal *j=dvr_cmd_source_journal(s);
    DvrDesktopEndpoint *p=dvr_desktop_endpoint_create(j,proc,&(DvrStreamGlOptions){.scale=1,.wide_rows=400,.max_resources=64,.max_surfaces=16,.max_resource_bytes=32<<20,.polyofs_scale=1,.keep_scanout=1});assert(p);
    LayoutConfig lc;layout_defaults(&lc);lc.linear_filter=0;lc.brightness=100;lc.contrast=100;lc.cvd=0;
    Layout l={.ww=8,.wh=8,.r={{0,0,4,4},{0,4,4,4}},.visible={1,1},.order={0,1}};
    DvrDesktopEndpointTicket a=ticket(1,1,0);publication(s,a,0xff0000ff,0,0);
    force_pending=1;assert(dvr_desktop_endpoint_prepare(p,&a,100)==DVR_DESKTOP_PENDING);
    assert(dvr_desktop_endpoint_compose(p,&a,fbo,&l,&lc)==DVR_DESKTOP_PENDING);pixel(fbo,1,5,255,255,0);
    force_pending=0;finish_gl();assert(dvr_desktop_endpoint_prepare(p,&a,100)==DVR_DESKTOP_READY);
    assert(dvr_desktop_endpoint_compose(p,&a,0,&l,&lc)==DVR_DESKTOP_REJECTED);pixel(0,1,1,255,0,255);
    assert(dvr_desktop_endpoint_compose(p,&a,empty,&l,&lc)==DVR_DESKTOP_REJECTED);pixel(0,1,1,255,0,255);
    assert(dvr_desktop_endpoint_compose(p,&a,fbo,&l,&lc)==DVR_DESKTOP_READY);
    pixel(fbo,1,5,255,0,0);pixel(fbo,1,1,0,0,255);pixel(fbo,7,7,0,0,0);
    DvrDesktopEndpointTicket b=ticket(2,1,1);publication(s,b,0x00ff00ff,0,0);
    assert(dvr_desktop_endpoint_compose(p,&a,fbo,&l,&lc)==DVR_DESKTOP_STALE);pixel(fbo,1,5,255,0,0);
    ready(p,b);assert(dvr_desktop_endpoint_compose(p,&b,fbo,&l,&lc)==DVR_DESKTOP_READY);pixel(fbo,1,5,0,255,0);
    assert(dvr_desktop_endpoint_prepare(p,&b,100)==DVR_DESKTOP_READY); /* no delta reapply */
    DvrDesktopEndpointTicket c=ticket(3,1,2);publication(s,c,0xff0000ff,0,0);
    DvrDesktopEndpointTicket e=ticket(4,1,3);publication(s,e,0x00ff00ff,0,0);
    ready(p,e);assert(dvr_desktop_endpoint_recovered(p)==1);
    assert(dvr_desktop_endpoint_prepare(p,&c,100)==DVR_DESKTOP_STALE);
    assert(dvr_desktop_endpoint_compose(p,&c,fbo,&l,&lc)==DVR_DESKTOP_STALE);
    assert(dvr_desktop_endpoint_compose(p,&e,fbo,&l,&lc)==DVR_DESKTOP_READY);pixel(fbo,1,5,0,255,0);
    assert(dvr_desktop_endpoint_prepare(p,&e,100)==DVR_DESKTOP_READY&&dvr_desktop_endpoint_recovered(p)==1);
    DvrDesktopEndpointTicket g=ticket(5,1,0);publication(s,g,0xff0000ff,1,0);
    assert(dvr_desktop_endpoint_prepare(p,&g,100)==DVR_DESKTOP_UNAVAILABLE);pixel(fbo,1,5,0,255,0);
    DvrDesktopEndpointTicket h=ticket(6,1,0);publication(s,h,0xff0000ff,0,1);
    assert(dvr_desktop_endpoint_prepare(p,&h,100)==DVR_DESKTOP_REJECTED);pixel(fbo,1,5,0,255,0);
    DvrDesktopEndpointTicket legacy=ticket(7,1,0);publication(s,legacy,0xff0000ff,0,2);
    assert(dvr_desktop_endpoint_prepare(p,&legacy,100)==DVR_DESKTOP_REJECTED);pixel(fbo,1,5,0,255,0);
    dvr_cmd_source_cut(s);DvrDesktopEndpointTicket k=ticket(8,2,0);publication(s,k,0xff0000ff,0,0);
    ready(p,k);assert(dvr_desktop_endpoint_compose(p,&k,fbo,&l,&lc)==DVR_DESKTOP_READY);pixel(fbo,1,5,255,0,0);
    DvrDesktopEndpointTicket wrong=k;wrong.seal_ns++;
    assert(dvr_desktop_endpoint_prepare(p,&wrong,100)==DVR_DESKTOP_STALE);
    assert(dvr_cmd_source_begin(s,ticket(9,2,8).tick));dvr_cmd_source_reject(s);
    assert(!dvr_cmd_source_finish(s,&(DvrCmdPresent){0},901,1));
    assert(dvr_desktop_endpoint_current(p,&k)==DVR_DESKTOP_NEEDS_ROOT);
    assert(polls>0);pixel(fbo,1,5,255,0,0);pixel(0,1,1,255,0,255);
    dvr_desktop_endpoint_destroy(p);assert(dvr_cmd_source_destroy(s));
    /* Optional inventory rejection must not suppress an exact normal LCD
     * endpoint or allow a fractional sample into the native framebuffer. */
    s=dvr_cmd_source_create((DvrCmdLimits){128,65536,256,1<<20},64);assert(s);
    j=dvr_cmd_source_journal(s);
    p=dvr_desktop_endpoint_create_observed(j,proc,&(DvrStreamGlOptions){.scale=1,.wide_rows=400,.max_resources=64,.max_surfaces=16,.max_resource_bytes=32<<20,.polyofs_scale=1,.keep_scanout=1},8);assert(p);
    uint64_t now=1;
    DvrDesktopSampleOffer offer={.clock=test_clock,.clock_context=&now,.deadline_ns=10,.alpha=.5f,.max_turn_rad=1,.max_translation=2,.op_budget=100};
    publication(s,a,0xff0000ff,0,0);
    DvrDesktopEndpointResult r=dvr_desktop_endpoint_prepare_observed(p,&a,100,no_inventory,NULL,&offer);
    assert(r==DVR_DESKTOP_READY||r==DVR_DESKTOP_PENDING);finish_gl();
    assert(dvr_desktop_endpoint_current(p,&a)==DVR_DESKTOP_READY);
    publication(s,b,0x00ff00ff,0,0);
    r=dvr_desktop_endpoint_prepare_observed(p,&b,100,no_inventory,NULL,&offer);
    assert(r==DVR_DESKTOP_READY||r==DVR_DESKTOP_PENDING);finish_gl();
    assert(inventory_calls==2&&dvr_desktop_sample_current(p,&b,test_clock,&now)==DVR_DESKTOP_UNAVAILABLE);
    assert(dvr_desktop_sample_compose(p,&b,test_clock,&now,fbo,&l,&lc)==DVR_DESKTOP_UNAVAILABLE);
    assert(dvr_desktop_endpoint_compose(p,&b,fbo,&l,&lc)==DVR_DESKTOP_READY);
    pixel(fbo,1,5,0,255,0);pixel(fbo,1,1,0,0,255);pixel(0,1,1,255,0,255);
    dvr_desktop_endpoint_destroy(p);assert(dvr_cmd_source_destroy(s));
    /* The existing lease may also recover an initial complete root, then
     * its exact delta; two missing deltas must still fail closed. */
    s=dvr_cmd_source_create((DvrCmdLimits){128,65536,256,1<<20},64);assert(s);j=dvr_cmd_source_journal(s);
    p=dvr_desktop_endpoint_create(j,proc,&(DvrStreamGlOptions){.scale=1,.wide_rows=400,.max_resources=64,.max_surfaces=16,.max_resource_bytes=32<<20,.polyofs_scale=1,.keep_scanout=1});assert(p);
    publication(s,a,0xff0000ff,0,0);publication(s,b,0x00ff00ff,0,0);
    ready(p,b);assert(dvr_desktop_endpoint_recovered(p)==1);
    assert(dvr_desktop_endpoint_compose(p,&b,fbo,&l,&lc)==DVR_DESKTOP_READY);pixel(fbo,1,5,0,255,0);
    publication(s,c,0xff0000ff,0,0);publication(s,e,0xff0000ff,0,0);
    DvrDesktopEndpointTicket skipped=ticket(5,1,4);publication(s,skipped,0xff0000ff,0,0);
    assert(dvr_desktop_endpoint_prepare(p,&skipped,100)==DVR_DESKTOP_NEEDS_ROOT);
    assert(dvr_desktop_endpoint_recovered(p)==1);pixel(fbo,1,5,0,255,0);
    dvr_desktop_endpoint_destroy(p);assert(dvr_cmd_source_destroy(s));
    delfb(1,&fbo);delfb(1,&empty);deltex(1,&tex);
    eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);eglDestroySurface(d,surf);eglDestroyContext(d,ctx);eglTerminate(d);
    puts("desktop endpoint bridge: real two-LCD source raster, nonblocking fence, exact leased predecessor recovery, stale/gap/candidate/missing/cut/loss, private FBO and native framebuffer untouched PASS");
    return 0;
}
