/* Production capture and production independent renderer, two actual
 * shared software GL contexts. Reuse only the sandbox's runtime fixtures;
 * all rendering, resource copying, fences and replay execute on Mesa. */
#define main sandbox_mock_main
#define SDL_GL_GetProcAddress sandbox_mock_proc
#define SDL_GL_GetCurrentContext sandbox_mock_context
#define SDL_GetTicksNS sandbox_mock_ticks
#define gl_program sandbox_mock_program
#define gl_program_binary_supported sandbox_mock_binary_supported
#define gl_shader_start sandbox_mock_shader_start
#define gl_shader_finish sandbox_mock_shader_finish
#define gl_program_start sandbox_mock_program_start
#define gl_program_finish sandbox_mock_program_finish
#define gl_delete_program sandbox_mock_delete_program
#include "../native/render/test/interp_sandbox_test.c"
#undef main
#undef SDL_GL_GetProcAddress
#undef SDL_GL_GetCurrentContext
#undef SDL_GetTicksNS
#undef gl_program
#undef gl_program_binary_supported
#undef gl_shader_start
#undef gl_shader_finish
#undef gl_program_start
#undef gl_program_finish
#undef gl_delete_program
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <time.h>
#include "../native/render/dvr_scene_gl.h"

#define REQUIRE(x) do{if(!(x)){fprintf(stderr,"integration line %d: %s\n",__LINE__,#x);abort();}}while(0)
static void *real_proc(const char *n){return (void *)eglGetProcAddress(n);}
VoidFn SDL_GL_GetProcAddress(const char *n){return (VoidFn)real_proc(n);}
void *SDL_GL_GetCurrentContext(void){return eglGetCurrentContext();}
uint64_t SDL_GetTicksNS(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (uint64_t)t.tv_sec*1000000000+t.tv_nsec;}
int gl_program_binary_supported(void){return 0;}
GLuint gl_shader_start(GLenum type,const char *src){GLuint s=glCreateShader(type);glShaderSource(s,1,&src,NULL);glCompileShader(s);return s;}
int gl_shader_finish(GLuint s,const char *src,int fatal){(void)src;GLint ok=0;glGetShaderiv(s,GL_COMPILE_STATUS,&ok);if(!ok){char log[4096];glGetShaderInfoLog(s,sizeof log,NULL,log);fprintf(stderr,"shader: %s\n",log);if(fatal)abort();}return ok;}
GLuint gl_program_start(GLuint v,GLuint f,int retrievable){(void)retrievable;GLuint p=glCreateProgram();if(v)glAttachShader(p,v);if(f)glAttachShader(p,f);glLinkProgram(p);return p;}
void gl_delete_program(GLuint p){((void(*)(GLuint))real_proc("glDeleteProgram"))(p);}
int gl_program_finish(GLuint p,GLuint v,GLuint f,int fatal){GLint ok=0;glGetProgramiv(p,GL_LINK_STATUS,&ok);if(!ok){char log[4096];glGetProgramInfoLog(p,sizeof log,NULL,log);fprintf(stderr,"link: %s\n",log);if(fatal)abort();}void(*detach)(GLuint,GLuint)=(void(*)(GLuint,GLuint))real_proc("glDetachShader");if(v)detach(p,v);if(f){detach(p,f);glDeleteShader(f);}if(!ok)gl_delete_program(p);return ok;}
GLuint gl_program(const char *v,const char *f){GLuint vs=gl_shader_start(GL_VERTEX_SHADER,v),fs=gl_shader_start(GL_FRAGMENT_SHADER,f);gl_shader_finish(vs,v,1);gl_shader_finish(fs,f,1);GLuint p=gl_program_start(vs,fs,0);gl_program_finish(p,vs,fs,1);glDeleteShader(vs);return p;}

static void init_real_gl(void){
#define LOAD(ret,name,args) name=(ret(GLPCS *)args)real_proc(#name);REQUIRE(name);
    GL_FUNCS(LOAD)
#undef LOAD
}
static void finish_gl(void){((void(*)(void))real_proc("glFinish"))();}
static void id16(float m[16]){memset(m,0,16*sizeof(float));m[0]=m[5]=m[10]=m[15]=1.f;}
static uint8_t right_display[TOP_W*TOP_H*4];
static uint8_t *world_color;
static void capture_native(unsigned tick){
    DvrScenePacketInfo info={.tick=tick,.tick_input_qpc=100*tick-5,.tick_complete_qpc=100*tick,.qpc_hz=6000,.area=1,
        .panel_enabled=1,.panel_bottom=1,.panel_cursor_x=.95f,.panel_cursor_y=.95f};
    DvrSceneCamera *c=&info.camera;
    c->valid=1;c->metres_per_unit=1.f;c->near_native=.025f;c->far_native=50.f;c->convergence=1.f;
    c->world_to_seated[0]=c->world_to_seated[5]=c->world_to_seated[10]=1.f;
    REQUIRE(dvr_scene_capture_begin(tick,tick,1));
    /* Capture an actual bottom material and transfer, not a synthetic
       consumer texture. Subsequent head requests must preserve its pixels. */
    render_fill(g_bot,sizeof g_bot,0x203040FFu,32);
    render_set_target((uintptr_t)g_bot,RFMT_RGBA8,0,0,TOP_W,320);
    render_set_viewport(0,0,TOP_W,320);
    RFragState *bf=render_frag_state();bf->depth_test=bf->depth_write=bf->stencil_test=bf->blend_enable=0;render_frag_dirty();
    render_set_program(RPROG_GR_DEFAULT);RTexUnit u=tex_unit(g_tex1,16,16);
    render_set_texunit(0,&u);render_set_texconfig(1,0);geometry();render_draw(RPRIM_STRIP,0,4);
    render_transfer(g_bot,TOP_W,320,RFMT_RGBA8,g_disp_bot,TOP_W,320,RFMT_RGBA8,0,0);
    uint32_t *cmd=(uint32_t *)(void *)(g_low+0x900);
    ROp call={0};call.type=ROP_CALL;call.u.call.addr=g_h3d_blob;call.u.call.size=64;
    float tx=tick==1?-.1f:.1f;
    DvrTemporalTag tag={.owner=123,.mesh=456,.material=789,.kind=1,.frame=tick,
        .xyz={tx,0,.25f},.lifetime=1,.proof=7};
    interp_temporal_record_begin(&tag);render_rec(cmd,&call);interp_temporal_record_end();
    for(unsigned eye=0;eye<2;eye++){
        float vs[RENDER_VS_FLOATS*4]={0};
        vs[7*4]=1.f;vs[7*4+3]=1.f;vs[20*4+3]=1.f;vs[21*4+3]=1.f;
        vs[25*4]=vs[26*4+1]=vs[27*4+2]=1.f;vs[25*4+3]=tx;vs[27*4+3]=.25f;
        vs[86*4]=vs[87*4+1]=vs[89*4+3]=1.f;vs[88*4+2]=-1.f;
        vs[90*4]=vs[91*4+1]=vs[92*4+2]=1.f;
        memcpy(c->authored_view[eye],vs+90*4,12*sizeof(float));memcpy(c->authored_projection[eye],vs+86*4,16*sizeof(float));
        render_fill(world_color,sizeof g_main,0x101020FFu,32);
        render_set_target((uintptr_t)world_color,RFMT_RGBA8,0,0,TOP_W,TOP_H);
        render_set_viewport(0,0,TOP_W,TOP_H);
        RFragState *f=render_frag_state();f->depth_test=f->depth_write=f->stencil_test=f->blend_enable=0;render_frag_dirty();
        render_set_program_variant(RPROG_H3D_DEFAULT,0);render_set_texconfig(0,0);
        ROp fog={0};fog.type=ROP_FOG;fog.u.fog.mode=5;fog.u.fog.rgb[0]=255;fog.u.fog.key=0x51515151u;
        render_exec_op(&fog);
        render_set_vs_float(0,vs,RENDER_VS_FLOATS);render_set_vs_bool(0);
        REQUIRE(render_exec_cmds(cmd,8)==1);
        render_transfer(world_color,TOP_W,TOP_H,RFMT_RGBA8,eye?right_display:g_disp_top,TOP_W,TOP_H,RFMT_RGBA8,0,0);
    }
    ROp fog_off={0};fog_off.type=ROP_FOG;render_exec_op(&fog_off);
    REQUIRE(dvr_scene_capture_seal((uintptr_t)g_disp_top,(uintptr_t)right_display,(uintptr_t)g_disp_bot,&info));
    finish_gl();
    DvrSceneLease l={0};REQUIRE(dvr_scene_try_acquire(&l));const DvrScenePacketInfo *m=dvr_scene_packet_info(l.current);
    REQUIRE(m&&m->tick==tick&&(m->flags&DVR_SCENE_CAMERA_VALID)&&(m->flags&DVR_SCENE_BOTTOM_VALID)&&dvr_scene_packet_ready(l.current));
    DvrScenePacketView pv={0};REQUIRE(dvr_scene_packet_view(l.current,&pv));unsigned fog_eyes=0,texture_draws=0;
    for(uint32_t i=0;i<pv.node_count;i++){
        DvrSceneDrawResources dr={0};if(!pv.nodes[i].keep||!dvr_scene_draw_resources(l.current,i,&dr))continue;
        if(dr.flags&DVR_SCENE_DRAW_FOG)fog_eyes|=dr.optical_eye;
        if(dr.texture[0]<pv.resource_count&&pv.resources[dr.texture[0]].type==DVR_SCENE_RESOURCE_TEXTURE)texture_draws++;
    }
    REQUIRE(fog_eyes==3&&texture_draws>0);
    if(tick==2){
        DvrSceneSample sample={0};REQUIRE(dvr_scene_sample(&l,150,&sample));
        REQUIRE(sample.mode==DVR_SCENE_INTERPOLATED&&sample.previous_tick==1&&sample.current_tick==2&&sample.alpha==.5f);
        unsigned affines=0;
        for(uint32_t i=0;i<pv.node_count;i++){
            DvrSceneDrawResources dr={0};if(!pv.nodes[i].keep||!dvr_scene_draw_resources(l.current,i,&dr)||!dr.optical_eye)continue;
            float affine[12];uint32_t flags=0;REQUIRE(dvr_scene_sample_draw(&sample,i,affine,&flags));
            REQUIRE(flags==DVR_SCENE_DRAW_AFFINE&&fabsf(affine[3])<1e-6f&&fabsf(affine[11]-.25f)<1e-6f);affines|=dr.optical_eye;
        }
        REQUIRE(affines==3);
    }
    dvr_scene_release(&l);
}
enum { OW=128,OH=96 };
static unsigned pixel_reads;
static void red_centroid(GLuint fbo,GLuint texture,double xy[2]){
    glBindFramebuffer(GL_FRAMEBUFFER,fbo);glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,texture,0);
    REQUIRE(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE);
    uint8_t data[OW*OH*4];((void(*)(GLint,GLint,GLsizei,GLsizei,GLenum,GLenum,void*))real_proc("glReadPixels"))(0,0,OW,OH,GL_RGBA,GL_UNSIGNED_BYTE,data);
    unsigned n=0;double x=0,y=0;
    for(unsigned j=0;j<OH;j++)for(unsigned i=0;i<OW;i++){
        const uint8_t *p=&data[4*(j*OW+i)];if(p[0]>180&&p[1]<80&&p[2]<80){n++;x+=i+.5;y+=j+.5;}}
    REQUIRE(n>20&&n<OW*OH/2);xy[0]=x/n;xy[1]=y/n;pixel_reads++;
}
typedef struct {EGLDisplay d;EGLSurface s;EGLContext c;} SceneWorker;
static void *consume_scene(void *opaque){
    SceneWorker *w=opaque;REQUIRE(eglMakeCurrent(w->d,w->s,w->s,w->c));
    DvrSceneGlOptions opts={.polyofs_unit_scale=1,.polyofs_user_scale=1};
    DvrSceneGl *gl=dvr_scene_gl_create(real_proc,&opts);REQUIRE(gl);
    DvrSceneExecutor *e=dvr_scene_executor_create(dvr_scene_gl_ops(),gl);REQUIRE(e);
    DvrSceneRenderRequest q={.target_world_qpc=200,.qpc_hz=6000};
    glGenTextures(3,q.texture);
    for(unsigned eye=0;eye<3;eye++){
        q.width[eye]=OW;q.height[eye]=OH;if(eye<2){id16(q.view[eye]);id16(q.projection[eye]);}
        glBindTexture(GL_TEXTURE_2D,q.texture[eye]);glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,OW,OH,0,GL_RGBA,GL_UNSIGNED_BYTE,NULL);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    }
    GLuint fbo=0;glGenFramebuffers(1,&fbo);double first[2][2];uint8_t panel[OW*OH*4];
    for(unsigned i=0;i<4;i++){
        q.target_world_qpc=150+50*i;
        q.view[0][12]=-.1f+.1f*i;q.view[1][12]=.1f+.1f*i;
        DvrSceneRenderResult r={0};REQUIRE(dvr_scene_executor_render(e,&q,&r));
        REQUIRE(r.optical_draws==2&&r.current_tick==2&&r.sample_qpc==(i?200:150)&&
            r.mode==(!i?DVR_SCENE_INTERPOLATED:i==1?DVR_SCENE_ENDPOINT:DVR_SCENE_HELD_WORLD));
        REQUIRE((r.flags&(DVR_SCENE_RENDER_PANEL|DVR_SCENE_RENDER_BOTTOM))==(DVR_SCENE_RENDER_PANEL|DVR_SCENE_RENDER_BOTTOM));
        finish_gl();REQUIRE(dvr_scene_executor_pending_admissible(e));dvr_scene_executor_retire(e,1);
        for(unsigned eye=0;eye<2;eye++){
            double xy[2];red_centroid(fbo,q.texture[eye],xy);
            if(!i)memcpy(first[eye],xy,sizeof xy);else REQUIRE(fabs(xy[0]-first[eye][0]-.1*(i+1)*OW/2)<2.0);
        }
        glBindFramebuffer(GL_FRAMEBUFFER,fbo);glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,q.texture[2],0);
        uint8_t pixels[OW*OH*4];((void(*)(GLint,GLint,GLsizei,GLsizei,GLenum,GLenum,void*))real_proc("glReadPixels"))(0,0,OW,OH,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
        if(!i){memcpy(panel,pixels,sizeof panel);unsigned varied=0;for(unsigned j=4;j<sizeof panel;j+=4)if(memcmp(panel,panel+j,3))varied++;REQUIRE(varied>100);}
        else REQUIRE(!memcmp(panel,pixels,sizeof panel));
    }
    REQUIRE(dvr_scene_executor_destroy(e));dvr_scene_gl_destroy(gl);
    REQUIRE(eglMakeCurrent(w->d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT));return NULL;
}
int main(void){
    setenv("ALBW_DVR_SCENE_PRODUCER","1",1);setenv("ALBW_NO_PREWARM","1",1);setenv("ALBW_NO_PROGRAM_CACHE","1",1);
    EGLDisplay d=eglGetDisplay(EGL_DEFAULT_DISPLAY);EGLint ma,mi;REQUIRE(d!=EGL_NO_DISPLAY&&eglInitialize(d,&ma,&mi)&&eglBindAPI(EGL_OPENGL_API));
    EGLConfig cfg;EGLint count,attrs[]={EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_BIT,EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,8,EGL_NONE};
    REQUIRE(eglChooseConfig(d,attrs,&cfg,1,&count)&&count);
    EGLint ca[]={EGL_CONTEXT_MAJOR_VERSION,4,EGL_CONTEXT_MINOR_VERSION,3,EGL_CONTEXT_OPENGL_PROFILE_MASK,EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,EGL_NONE};
    EGLint sa[]={EGL_WIDTH,1,EGL_HEIGHT,1,EGL_NONE};
    EGLSurface a=eglCreatePbufferSurface(d,cfg,sa),b=eglCreatePbufferSurface(d,cfg,sa);
    EGLContext x=eglCreateContext(d,cfg,EGL_NO_CONTEXT,ca),y=eglCreateContext(d,cfg,x,ca);
    REQUIRE(a!=EGL_NO_SURFACE&&b!=EGL_NO_SURFACE&&x!=EGL_NO_CONTEXT&&y!=EGL_NO_CONTEXT&&eglMakeCurrent(d,a,a,x));
    init_real_gl();const char *renderer=(const char *)glGetString(GL_RENDERER);REQUIRE(renderer&&(strstr(renderer,"llvmpipe")||strstr(renderer,"softpipe")));
    REQUIRE(render_ready());h3d_fixture_init();REQUIRE(g_h3d_on);
    world_color=mmap((void *)0x42000000u,sizeof g_main,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    REQUIRE(world_color!=MAP_FAILED&&(uintptr_t)world_color+sizeof g_main<=UINT32_MAX);
    static const float red[4][7]={{-.2f,-.2f,0,1,0,0,1},{.2f,-.2f,0,1,0,0,1},{-.2f,.2f,0,1,0,0,1},{.2f,.2f,0,1,0,0,1}};
    memcpy(g_h3d_pos,red,sizeof red);
    render_display_register(g_disp_top,sizeof g_disp_top,TOP_W,TOP_H,RFMT_RGBA8);
    render_display_register(right_display,sizeof right_display,TOP_W,TOP_H,RFMT_RGBA8);
    render_display_register(g_disp_bot,sizeof g_disp_bot,TOP_W,320,RFMT_RGBA8);
    memset(g_fog_lut,0,sizeof g_fog_lut);render_fog_lut_set(0x51515151u,g_fog_lut);
    for(size_t i=0;i<sizeof g_tex1;i++)g_tex1[i]=(uint8_t)(i*7);
    capture_native(1);capture_native(2);
    SceneWorker worker={d,b,y};pthread_t thread;REQUIRE(!pthread_create(&thread,NULL,consume_scene,&worker));
    /* Actual canonical owner remains stalled and makes no GL calls. */
    REQUIRE(!pthread_join(thread,NULL));REQUIRE(pixel_reads==8);
    printf("retained scene integration: real native capture -> two shared software GL contexts -> 8 eye rasters, material+fog capture, 4 stable bottom-panel rasters PASS\n");
    return 0;
}
