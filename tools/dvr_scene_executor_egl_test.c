/* Production executor + production GL backend on software-only EGL.
 * The packet provider is a fixture; the two actual GL contexts share an
 * immutable texture but have distinct programs, FBOs, VAOs and threads.
 * No headset, game, driver change or physical GPU is required. */
#define _POSIX_C_SOURCE 200809L
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include "../native/render/dvr_scene_gl.h"
#include "../native/platform/gl.h"

#define CHECK(x) do{if(!(x)){fprintf(stderr,"fixture line %d: %s\n",__LINE__,#x);abort();}}while(0)
enum { RW=64,RH=96,W=96,H=64,NODES=6,SURF=4 };
struct DvrScenePacket {
    DvrScenePacketInfo m;
    DvrScenePacketView v;
    DvrSceneNode nodes[NODES];
    DvrSceneSurface surfaces[SURF];
    DvrSceneResource resources[2];
    DvrSceneDrawResources draw[NODES];
    unsigned char arena[4096];
    float vertices[9];
    size_t used;
};
static DvrCaptureSlots slots=DVR_CAPTURE_SLOTS_INIT;
static DvrScenePacket packet[DVR_CAPTURE_SLOT_COUNT];
static uint64_t epoch=1;
static int allow_acquire=1,started,finished,proceed;
static unsigned read_count;
static const char vs[]="#version 330 core\nlayout(location=0) in vec3 v;uniform vec4 c[96];void main(){vec4 a=vec4(v,1);vec4 w=vec4(dot(c[25],a),dot(c[26],a),dot(c[27],a),1);vec4 e=vec4(dot(c[90],w),dot(c[91],w),dot(c[92],w),1);vec4 p=vec4(dot(c[86],e),dot(c[87],e),dot(c[88],e),dot(c[89],e));gl_Position=vec4(p.xy,-(2*p.z+p.w),p.w);}";
static const char fs[]="#version 330 core\nout vec4 o;uniform sampler2D tex0;void main(){o=texture(tex0,vec2(.5));}";

int dvr_scene_try_acquire(DvrSceneLease *l){
    if(!__atomic_load_n(&allow_acquire,__ATOMIC_ACQUIRE))return 0;
    DvrCaptureLease t=DVR_CAPTURE_LEASE_INIT;
    if(!dvr_capture_acquire(&slots,&t))return 0;
    *l=(DvrSceneLease){t.previous>=0?&packet[t.previous]:NULL,&packet[t.current],t};
    return 1;
}
void dvr_scene_release(DvrSceneLease *l){dvr_capture_release(&slots,&l->token);memset(l,0,sizeof *l);}
const DvrScenePacketInfo *dvr_scene_packet_info(const DvrScenePacket *p){return p?&p->m:NULL;}
int dvr_scene_packet_view(const DvrScenePacket *p,DvrScenePacketView *v){if(!p||!v)return 0;*v=p->v;return 1;}
int dvr_scene_draw_resources(const DvrScenePacket *p,uint32_t n,DvrSceneDrawResources *r){if(!p||n>=NODES)return 0;*r=p->draw[n];return 1;}
int dvr_scene_packet_ready(const DvrScenePacket *p){return p!=NULL;}
int dvr_scene_packet_admissible(const DvrScenePacket *p){return p&&p->m.world_epoch==__atomic_load_n(&epoch,__ATOMIC_ACQUIRE);}
int dvr_scene_sample(const DvrSceneLease *l,uint64_t q,DvrSceneSample *s){
    if(!l->current)return 0;
    const DvrScenePacket *a=l->previous,*b=l->current;
    if(a&&q>a->m.tick_complete_qpc&&q<b->m.tick_complete_qpc){
        *s=(DvrSceneSample){a,b,b->m.world_epoch,q,a->m.tick,b->m.tick,
          (float)(q-a->m.tick_complete_qpc)/(float)(b->m.tick_complete_qpc-a->m.tick_complete_qpc),DVR_SCENE_INTERPOLATED};
    }else *s=(DvrSceneSample){NULL,b,b->m.world_epoch,b->m.tick_complete_qpc,b->m.tick,b->m.tick,1,DVR_SCENE_ENDPOINT};
    return 1;
}
int dvr_scene_sample_draw(const DvrSceneSample *s,uint32_t n,float a[12],uint32_t *f){
    if(n!=1&&n!=4)return 0;
    if(s->mode==DVR_SCENE_INTERPOLATED){
        const float identity[12]={1,0,0,0,0,1,0,0,0,0,1,0};memcpy(a,identity,sizeof identity);
        a[3]=.2f+.2f*s->alpha;*f=DVR_SCENE_DRAW_AFFINE;
    }else *f=DVR_SCENE_DRAW_DISCRETE;
    return 1;
}
static uint32_t put(DvrScenePacket *p,const void *data,size_t n){
    size_t at=(p->used+7)&~(size_t)7;CHECK(at&&at+n<=sizeof p->arena);
    memcpy(p->arena+at,data,n);p->used=at+n;return (uint32_t)at;
}
static int variant_fixture;
static void publish(unsigned tick,GLuint shared,int bad){
    int slot=dvr_capture_reserve(&slots);CHECK(slot>=0);DvrScenePacket *p=&packet[slot];memset(p,0,sizeof *p);p->used=8;
    p->m=(DvrScenePacketInfo){.world_epoch=epoch,.scene_sequence=tick,.tick=tick,.tick_input_qpc=tick*100-10,
        .tick_complete_qpc=tick*100,.qpc_hz=1000000,.area=17,.cfg_gen=1,.inval_gen=1,
        .flags=DVR_SCENE_COMPLETE|DVR_SCENE_ELIGIBLE|DVR_SCENE_CAMERA_VALID,.node_count=NODES,.surface_count=SURF,
        .left_output=2,.right_output=3,.bottom_output=-1};
    p->m.camera.valid=1;p->m.camera.metres_per_unit=1;
    p->m.camera.world_to_seated[0]=p->m.camera.world_to_seated[5]=p->m.camera.world_to_seated[10]=1;
    for(unsigned i=0;i<SURF;i++){
        p->surfaces[i]=(DvrSceneSurface){.d={.key=i+1,.w=RW,.h=RH,.ph=RH,.fmt=RFMT_RGBA8,.scale=1,.display=i>=2},
          .seed_resource=DVR_SCENE_NO_RESOURCE,.final_version=i<2?2:1,.used=1,.eye_mask=(uint8_t)(1u<<(i&1))};
    }
    p->resources[0]=(DvrSceneResource){.type=DVR_SCENE_RESOURCE_PROGRAM,.producer_id=1,.lifetime=1,.version=1,
        .program={vs,fs,sizeof vs-1,sizeof fs-1,variant_fixture?RPROG_COUNT+7:RPROG_H3D_DEFAULT,0}};
    p->resources[1]=(DvrSceneResource){.type=DVR_SCENE_RESOURCE_TEXTURE,.producer_id=2,.lifetime=1,.version=1,
        .texture={.target=GL_TEXTURE_2D,.internal_format=GL_RGBA8,.width=1,.height=1,.levels=1,.gl_name=shared}};
    const float vertices[9]={-.3f,-.3f,.5f,.05f,-.3f,.5f,-.3f,.05f,.5f};memcpy(p->vertices,vertices,sizeof vertices);
    DvrSceneState st={.vp={0,0,RW,RH},.tex_enable=1,.prog_id=RPROG_H3D_DEFAULT,.prog_variant=variant_fixture?7:0,.frag={.color_mask=15,.depth_far=1}};
    DvrSceneVsf v={0};v.vsf[25*4]=v.vsf[26*4+1]=v.vsf[27*4+2]=1;v.vsf[25*4+3]=tick==1?.2f:.4f;
    v.vsf[86*4]=v.vsf[87*4+1]=v.vsf[88*4+2]=v.vsf[89*4+3]=1;
    v.vsf[90*4]=v.vsf[91*4+1]=v.vsf[92*4+2]=1;
    uint32_t so=put(p,&st,sizeof st),vo=put(p,&v,sizeof v);
    for(unsigned i=0;i<2;i++){
        unsigned k=i*3;uint8_t eye=1u<<i;
        InterpFill fill={(int32_t)i,0x000000ff,32};
        p->nodes[k]=(DvrSceneNode){.type=DVR_SCENE_REC_FILL,.nw=1,.keep=1,.eye_mask=eye,.rec=put(p,&fill,sizeof fill),.w={{i,1,0}}};
        InterpDraw d={.kind=INTERP_DRAW_ARRAYS,.surf_c=(int32_t)i,.surf_d=-1,.blk={so,vo,0},.prog=(uintptr_t)0xdeadbeef,
            .prog_name=999999,.rw=INTERP_RW_C_WRITE,.count=3};
        d.attr[0]=(InterpAttr){.enabled=1,.count=3,.type=RATTR_FLOAT,.stride=12,.offset=0};
        d.unit[0]=(InterpUnit){.mode=INTERP_UNIT_TEX2D,.tex=999999,.eff=1,.u={.wrap_s=2,.wrap_t=2,.min=3,.mag=1}};
        p->nodes[k+1]=(DvrSceneNode){.type=DVR_SCENE_REC_DRAW,.nw=1,.keep=1,.eye_mask=3,.rec=put(p,&d,sizeof d),.w={{i,2,1}}};
        p->draw[k+1]=(DvrSceneDrawResources){.program=0,.texture={1,UINT32_MAX,UINT32_MAX},.paired_texture={UINT32_MAX,UINT32_MAX,UINT32_MAX},.flags=DVR_SCENE_DRAW_OPTICAL,.optical_eye=eye};
        InterpBlit b={.src=(int32_t)i,.dst=(int32_t)i+2,.kind=INTERP_BLIT_TRANSFER,.full_dst=1,.s={0,0,RW,RH},.d={0,0,RW,RH}};
        p->nodes[k+2]=(DvrSceneNode){.type=DVR_SCENE_REC_BLIT,.nw=1,.nr=1,.keep=1,.eye_mask=eye,.rec=put(p,&b,sizeof b),.w={{i+2,1,0}},.r={{i,2}}};
    }
    if(bad==1)p->nodes[2].r[0].ver=77;
    if(bad==2)p->resources[0].program.base_id=RPROG_COUNT+8;
    p->v=(DvrScenePacketView){p->arena,(const uint8_t *)p->vertices,NULL,p->used,sizeof p->vertices,0,p->nodes,p->surfaces,p->resources,NODES,SURF,2};
    CHECK(dvr_capture_publish(&slots,slot,tick==2));
}

static void *proc(const char *n){return (void *)eglGetProcAddress(n);}
typedef struct{
#define DECL(r,n,a) r(*p_##n)a;
    GL_FUNCS(DECL)
#undef DECL
    void (*finish)(void);
    void (*get_tex_param)(GLenum,GLenum,GLint *);
    void (*get_uniform)(GLuint,GLint,GLfloat *);
    void (*delete_program)(GLuint);
} TestGL;
static TestGL gl;
static void load(void){
#define LOAD(r,n,a) gl.p_##n=(r(*)a)proc(#n);CHECK(gl.p_##n);
    GL_FUNCS(LOAD)
#undef LOAD
    gl.finish=(void(*)(void))proc("glFinish");CHECK(gl.finish);
    gl.get_tex_param=(void(*)(GLenum,GLenum,GLint *))proc("glGetTexParameteriv");CHECK(gl.get_tex_param);
    gl.get_uniform=(void(*)(GLuint,GLint,GLfloat *))proc("glGetUniformfv");CHECK(gl.get_uniform);
    gl.delete_program=(void(*)(GLuint))proc("glDeleteProgram");CHECK(gl.delete_program);
}
#define T(n) gl.p_gl##n
static GLuint texture(unsigned w,unsigned h,const void *data){
    GLuint t=0;T(GenTextures)(1,&t);T(BindTexture)(GL_TEXTURE_2D,t);
    T(TexImage2D)(GL_TEXTURE_2D,0,GL_RGBA8,w,h,0,GL_RGBA,GL_UNSIGNED_BYTE,data);
    T(TexParameteri)(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    T(TexParameteri)(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    T(TexParameteri)(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
    T(TexParameteri)(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    return t;
}
static GLuint make_shader(GLenum type,const char *src){
    GLuint s=T(CreateShader)(type);GLint ok=0;T(ShaderSource)(s,1,&src,NULL);T(CompileShader)(s);T(GetShaderiv)(s,GL_COMPILE_STATUS,&ok);CHECK(ok);return s;
}
static GLuint canonical_program(void){
    GLuint v=make_shader(GL_VERTEX_SHADER,vs),f=make_shader(GL_FRAGMENT_SHADER,fs),p=T(CreateProgram)();GLint ok=0;
    T(AttachShader)(p,v);T(AttachShader)(p,f);T(LinkProgram)(p);T(GetProgramiv)(p,GL_LINK_STATUS,&ok);CHECK(ok);
    T(DeleteShader)(v);T(DeleteShader)(f);return p;
}
typedef struct{EGLDisplay d;EGLContext ctx;EGLSurface s;} Worker;
static void identity(float m[16]){memset(m,0,16*sizeof(float));m[0]=m[5]=m[10]=m[15]=1;}
static void centroid(GLuint f,GLuint t,double xy[2]){
    T(BindFramebuffer)(GL_FRAMEBUFFER,f);T(FramebufferTexture2D)(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,t,0);
    CHECK(T(CheckFramebufferStatus)(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE);
    unsigned char data[W*H*4];T(ReadPixels)(0,0,W,H,GL_RGBA,GL_UNSIGNED_BYTE,data);
    unsigned n=0;double x=0,y=0;
    for(unsigned j=0;j<H;j++)for(unsigned i=0;i<W;i++){const unsigned char *p=&data[4*(j*W+i)];
        if(p[0]>200&&p[1]<20&&p[2]<20){x+=i+.5;y+=j+.5;n++;}}
    CHECK(n>50&&n<2000);xy[0]=x/n;xy[1]=y/n;read_count++;
}
static void *worker(void *arg){
    Worker *w=arg;CHECK(eglMakeCurrent(w->d,w->s,w->s,w->ctx));
    DvrSceneGlOptions opts={.polyofs_unit_scale=1,.polyofs_user_scale=1};
    DvrSceneGl *c=dvr_scene_gl_create(proc,&opts);CHECK(c);
    DvrSceneExecutor *e=dvr_scene_executor_create(dvr_scene_gl_ops(),c);CHECK(e);
    DvrSceneRenderRequest q={.target_world_qpc=150,.qpc_hz=1000000};
    for(unsigned i=0;i<2;i++){q.texture[i]=texture(W,H,NULL);q.width[i]=W;q.height[i]=H;identity(q.view[i]);identity(q.projection[i]);}
    GLuint f=0;T(GenFramebuffers)(1,&f);double base[2][2],now[2][2];
    for(unsigned frame=0;frame<4;frame++){
        q.view[0][12]=-.1f+.1f*frame;q.view[1][12]=.1f+.1f*frame;
        q.view[0][13]=q.view[1][13]=.05f*frame;
        DvrSceneRenderResult r;
        CHECK(dvr_scene_executor_render(e,&q,&r));CHECK(r.draws==2&&r.optical_draws==2&&r.previous_tick==1&&r.current_tick==2&&r.sample_qpc==150&&r.alpha==.5f);
        CHECK(r.mode==(frame?DVR_SCENE_HELD_WORLD:DVR_SCENE_INTERPOLATED));
        CHECK(dvr_scene_executor_busy(e));CHECK(!dvr_scene_executor_destroy(e));
        gl.finish();CHECK(dvr_scene_executor_pending_admissible(e));dvr_scene_executor_retire(e,1);
        for(unsigned i=0;i<2;i++){centroid(f,q.texture[i],now[i]);if(!frame){memcpy(base[i],now[i],sizeof now[i]);}
            else{CHECK(fabs(now[i][0]-base[i][0]-(double)frame*.1*W/2)<1.1);CHECK(fabs(now[i][1]-base[i][1]+(double)frame*.05*H/2)<1.1);}}
        CHECK(fabs(now[1][0]-now[0][0]-.2*W/2)<1.1);
        if(!frame){__atomic_store_n(&allow_acquire,0,__ATOMIC_RELEASE);__atomic_store_n(&started,1,__ATOMIC_RELEASE);}
    }
    __atomic_store_n(&finished,1,__ATOMIC_RELEASE);
    struct timespec brief={0,1000000};
    while(!__atomic_load_n(&proceed,__ATOMIC_ACQUIRE))nanosleep(&brief,NULL);
    /* A malformed newer closure is rejected before rendering it; held
     * fractional world still renders at the new optical prediction. */
    q.target_world_qpc=300;DvrSceneRenderResult r;
    CHECK(dvr_scene_executor_render(e,&q,&r)&&r.mode==DVR_SCENE_HELD_WORLD&&r.sample_qpc==150);
    gl.finish();CHECK(dvr_scene_executor_pending_admissible(e));
    __atomic_store_n(&epoch,2,__ATOMIC_RELEASE);
    CHECK(!dvr_scene_executor_pending_admissible(e));dvr_scene_executor_retire(e,0);
    CHECK(!dvr_scene_executor_render(e,&q,&r));CHECK(!dvr_scene_executor_busy(e));
    CHECK(dvr_scene_executor_destroy(e));dvr_scene_gl_destroy(c);
    T(DeleteFramebuffers)(1,&f);T(DeleteTextures)(2,q.texture);
    CHECK(!T(GetError)());CHECK(eglMakeCurrent(w->d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT));
    return NULL;
}
int main(void){
    variant_fixture=getenv("DVR_TEST_H3D_VARIANT")!=NULL;
    EGLDisplay d=eglGetDisplay(EGL_DEFAULT_DISPLAY);EGLint ma,mi;CHECK(d!=EGL_NO_DISPLAY&&eglInitialize(d,&ma,&mi)&&eglBindAPI(EGL_OPENGL_API));
    EGLConfig cfg;EGLint n=0,attrs[]={EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_BIT,EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,8,EGL_NONE};
    CHECK(eglChooseConfig(d,attrs,&cfg,1,&n)&&n);
    const EGLint ca[]={EGL_CONTEXT_MAJOR_VERSION,3,EGL_CONTEXT_MINOR_VERSION,3,EGL_CONTEXT_OPENGL_PROFILE_MASK,EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,EGL_NONE};
    const EGLint sa[]={EGL_WIDTH,1,EGL_HEIGHT,1,EGL_NONE};
    EGLSurface a=eglCreatePbufferSurface(d,cfg,sa),b=eglCreatePbufferSurface(d,cfg,sa);
    EGLContext x=eglCreateContext(d,cfg,EGL_NO_CONTEXT,ca),y=eglCreateContext(d,cfg,x,ca);
    CHECK(x!=EGL_NO_CONTEXT&&y!=EGL_NO_CONTEXT&&a!=EGL_NO_SURFACE&&b!=EGL_NO_SURFACE&&eglMakeCurrent(d,a,a,x));load();
    const char *renderer=(const char *)T(GetString)(GL_RENDERER);CHECK(renderer&&(strstr(renderer,"llvmpipe")||strstr(renderer,"softpipe")));
    unsigned char red[4]={255,0,0,255};GLuint shared=texture(1,1,red),canonical=canonical_program();T(UseProgram)(canonical);
    GLint u=T(GetUniformLocation)(canonical,"c[25]");CHECK(u>=0);float value[4]={.1f,.2f,.3f,.4f};T(Uniform4fv)(u,1,value);
    gl.finish();publish(1,shared,0);publish(2,shared,0);
    Worker w={d,y,b};pthread_t t;CHECK(!pthread_create(&t,NULL,worker,&w));
    struct timespec brief={0,1000000};
    for(int i=0;i<3000&&!__atomic_load_n(&started,__ATOMIC_ACQUIRE);i++)nanosleep(&brief,NULL);
    CHECK(__atomic_load_n(&started,__ATOMIC_ACQUIRE));
    /* No producer tick, GL call or lock for 250ms. Consumer draws three
     * more complete stereo pairs from exactly the same fractional world. */
    struct timespec stalled={0,250000000};nanosleep(&stalled,NULL);
    CHECK(__atomic_load_n(&finished,__ATOMIC_ACQUIRE));
    GLint current=0,wrap_s=0;T(GetIntegerv)(0x8B8D,&current);CHECK((GLuint)current==canonical);
    T(GetIntegerv)(0x8069,&current);CHECK((GLuint)current==shared);
    gl.get_tex_param(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,&wrap_s);CHECK(wrap_s==GL_CLAMP_TO_EDGE);
    float actual[4];gl.get_uniform(canonical,u,actual);CHECK(!memcmp(actual,value,sizeof value));
    publish(3,shared,variant_fixture?2:1);__atomic_store_n(&allow_acquire,1,__ATOMIC_RELEASE);__atomic_store_n(&proceed,1,__ATOMIC_RELEASE);
    CHECK(!pthread_join(t,NULL));CHECK(slots.leases==0);for(unsigned i=0;i<DVR_CAPTURE_SLOT_COUNT;i++)CHECK(slots.slots[i].readers==0);
    CHECK(read_count==8);T(DeleteTextures)(1,&shared);gl.delete_program(canonical);
    CHECK(!T(GetError)());eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
    eglDestroyContext(d,y);eglDestroyContext(d,x);eglDestroySurface(d,b);eglDestroySurface(d,a);eglTerminate(d);
    printf("DVR scene executor (%s): software GL, 8 eye rasters, fresh optical movement over held fractional world, canonical GL isolation, malformed closure/cut rejection, lease retirement PASS\n",variant_fixture?"H3D variant and wrong-variant rejection":"base program and graph rejection");
    return 0;
}
