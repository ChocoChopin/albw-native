#include "dvr_scene_worker.h"
#ifdef ALBW_WINDOWS
#include "dvr_scene_gl.h"
#include "../../windows/diorama/win32_gl_context.h"
#include <SDL3/SDL.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if DVR_WIRE_VERSION >= 5u
typedef struct {
    SDL_SharedObject *module;
    DvrGlContextSeed *seed;
    DvrSceneGlOptions options;
    pthread_t thread;
    uint32_t pid,mapping,stall_at;
    int created;
    DvrGlContext *(*open_context)(const DvrGlContextSeed *);
    int (*close_context)(DvrGlContext *);
    void (*free_seed)(DvrGlContextSeed *);
    DvrGlRing *(*attach)(uint32_t,uint32_t);
    int (*set_retire)(DvrGlRing *,DvrGlRingRetire,void *);
    int (*begin)(DvrGlRing *,DvrGlRingFrame *);
    int (*finish)(DvrGlRing *,uint32_t,uint32_t,uint32_t,const DvrWireSample *);
    int (*poll)(DvrGlRing *);
    int (*controls)(DvrGlRing *,uint32_t,uint32_t);
    int (*qpc)(uint64_t *,uint64_t *);
    void (*close)(DvrGlRing *);
} Worker;
static Worker w;
static _Atomic int stopping,status;
static _Atomic uint32_t panel_control,reset_serial;
static int enabled(const char *key){
    const char *v=getenv(key);
    return v&&!strcmp(v,"1");
}
static void sleep_ns(long ns){
    struct timespec t={ns/1000000000L,ns%1000000000L};
    nanosleep(&t,NULL);
}
static void *get_proc(const char *name){return (void*)SDL_GL_GetProcAddress(name);}
static uint64_t counter(void){
    uint64_t q=0,f=0;
    return w.qpc(&q,&f)?q:0;
}
/* PE calls this C ABI on the same thread. i386 ELF callers may assume
 * 16-byte stack alignment, whereas the DLL caller may use 4-byte alignment. */
#if defined(__i386__) && defined(__GNUC__)
__attribute__((force_align_arg_pointer))
#endif
static int retire(void *opaque,int success){
    DvrSceneExecutor *e=opaque;
    int valid=success&&dvr_scene_executor_pending_admissible(e);
    dvr_scene_executor_retire(e,valid);
    return valid;
}
static void split(uint64_t q,uint32_t *lo,uint32_t *hi){
    *lo=(uint32_t)q;*hi=(uint32_t)(q>>32);
}
static int sample_from(const DvrGlRingFrame *f,const DvrSceneRenderResult *r,
        uint64_t begin,uint64_t end,DvrWireSample *s){
    if(!r->epoch||!r->sample_qpc||r->previous_tick>UINT32_MAX||r->current_tick>UINT32_MAX||
       !r->current_tick||!(r->alpha>=0&&r->alpha<=1)||!begin||end<begin)return 0;
    memset(s,0,sizeof *s);
    s->prev_tick=(uint32_t)r->previous_tick;s->curr_tick=(uint32_t)r->current_tick;
    s->alpha_q16=(uint32_t)(r->alpha*65536.f+.5f);
    if(s->prev_tick!=s->curr_tick){
        if(!s->alpha_q16)s->alpha_q16=1;
        if(s->alpha_q16>=65536u)s->alpha_q16=65535u;
    }
    if(r->mode==DVR_SCENE_ENDPOINT)s->mode=DVR_SAMPLE_NATIVE;
    else if(r->mode==DVR_SCENE_INTERPOLATED)s->mode=DVR_SAMPLE_INTERPOLATED;
    else if(r->mode==DVR_SCENE_HELD_WORLD)s->mode=DVR_SAMPLE_HELD_WORLD;
    else return 0;
    s->area=r->area;s->pose=f->request.ticket;
    split(r->epoch,&s->world_epoch_lo,&s->world_epoch_hi);
    split(r->sample_qpc,&s->sample_qpc_lo,&s->sample_qpc_hi);
    split(begin,&s->render_begin_qpc_lo,&s->render_begin_qpc_hi);
    split(end,&s->render_end_qpc_lo,&s->render_end_qpc_hi);
    s->draws=r->draws;s->optical_draws=r->optical_draws;
    return dvr_sample_valid(s,&f->request.ticket);
}
static void *run(void *unused){
    (void)unused;
    DvrGlContext *ctx=w.open_context(w.seed);
    DvrSceneGl *gl=ctx?dvr_scene_gl_create(get_proc,&w.options):NULL;
    DvrSceneExecutor *e=gl?dvr_scene_executor_create(dvr_scene_gl_ops(),gl):NULL;
    DvrGlRing *ring=e?w.attach(w.pid,w.mapping):NULL;
    if(!ring||!w.set_retire(ring,retire,e)){
        fprintf(stderr,"DVR_XR_CONSUMER: initialization failed\n");
        goto done;
    }
    fprintf(stderr,"DVR_XR_CONSUMER: independent context and wire v5 active\n");
    uint32_t panel=UINT32_MAX,reset=UINT32_MAX,rejected=0;
    while(!atomic_load_explicit(&stopping,memory_order_acquire)){
        uint32_t p=atomic_load_explicit(&panel_control,memory_order_relaxed);
        uint32_t r=atomic_load_explicit(&reset_serial,memory_order_relaxed);
        if(p!=panel||r!=reset){if(w.controls(ring,p,r)<0)break;panel=p;reset=r;}
        if(w.poll(ring)<0)break;
        DvrGlRingFrame f;
        int got=w.begin(ring,&f);
        if(got<0)break;
        if(!got){sleep_ns(200000);continue;}
        uint64_t begin=counter();
        if(w.stall_at&&f.request.ticket.serial==w.stall_at){
            sleep_ns(250000000);
            fprintf(stderr,"DVR_XR_CONSUMER_STALL serial=%u begin_qpc=%llu end_qpc=%llu\n",
                f.request.ticket.serial,(unsigned long long)begin,(unsigned long long)counter());
        }
        DvrSceneRenderRequest q={0};
        memcpy(q.view,f.request.view,sizeof q.view);memcpy(q.projection,f.request.projection,sizeof q.projection);
        memcpy(q.fov,f.request.fov,sizeof q.fov);
        memcpy(q.texture,f.texture,sizeof q.texture);memcpy(q.width,f.width,sizeof q.width);memcpy(q.height,f.height,sizeof q.height);
        q.target_world_qpc=dvr_wire_u64(f.request.world_qpc_lo,f.request.world_qpc_hi);
        q.qpc_hz=dvr_wire_u64(f.request.qpc_hz_lo,f.request.qpc_hz_hi);
        DvrSceneRenderResult out={0};DvrWireSample s={0};
        int rendered=begin&&q.target_world_qpc&&q.qpc_hz&&dvr_scene_executor_render(e,&q,&out);
        uint64_t end=counter();
        int ok=rendered&&sample_from(&f,&out,begin,end,&s);
        if(!ok){
            if(rejected<UINT32_MAX)++rejected;
            if(rejected<=4||!(rejected&(rejected-1)))
                fprintf(stderr,"DVR_XR_CONSUMER_REJECT serial=%u count=%u reason=%s scene=%llu target_world_qpc=%llu qpc_hz=%llu\n",
                    f.request.ticket.serial,rejected,!begin||!q.target_world_qpc||!q.qpc_hz?"request_clock":rendered?"wire_sample":"scene",
                    (unsigned long long)out.scene_sequence,(unsigned long long)q.target_world_qpc,(unsigned long long)q.qpc_hz);
        }
        /* Even a partial attempt gets a release semaphore and retirement
         * fence; no captured lease is released at submission time. */
        if(w.finish(ring,(uint32_t)out.scene_sequence,(uint32_t)(out.scene_sequence>>32),
                ok?out.flags:0,ok?&s:NULL)<0)break;
    }
done:
    if(ring)w.close(ring); /* shutdown GPU drain, then retire callback */
    if(e&&!dvr_scene_executor_destroy(e))fprintf(stderr,"DVR_XR_CONSUMER: unretired executor at shutdown\n");
    if(gl)dvr_scene_gl_destroy(gl);
    if(ctx)w.close_context(ctx);
    atomic_store_explicit(&status,-1,memory_order_release);
    return NULL;
}
static void cleanup(void){
    if(w.seed&&w.free_seed)w.free_seed(w.seed);
    if(w.module)SDL_UnloadObject(w.module);
    memset(&w,0,sizeof w);
}
int dvr_scene_worker_start(const char *dll,uint32_t pid,uint32_t mapping){
    if(w.created)return dvr_scene_worker_status()>0;
    if(!dll||!*dll||!pid||!mapping||!enabled("ALBW_DVR_INDEPENDENT_XR"))return 0;
    if(!render_dvr_independent_options(&w.options))return 0;
    w.module=SDL_LoadObject(dll);
    if(!w.module)goto fail;
    DvrGlContextSeed *(*capture)(void)=(void*)SDL_LoadFunction(w.module,"dvr_gl_context_capture");
#define LOAD(field,name) do{w.field=(void*)SDL_LoadFunction(w.module,name);if(!w.field)goto fail;}while(0)
    LOAD(open_context,"dvr_gl_context_open");LOAD(close_context,"dvr_gl_context_close");
    LOAD(free_seed,"dvr_gl_context_seed_free");LOAD(attach,"dvr_gl_ring_attach_independent");
    LOAD(set_retire,"dvr_gl_ring_set_retire_callback");LOAD(begin,"dvr_gl_ring_try_begin");
    LOAD(finish,"dvr_gl_ring_finish_sample");LOAD(poll,"dvr_gl_ring_poll");
    LOAD(controls,"dvr_gl_ring_controls");LOAD(qpc,"dvr_gl_ring_qpc");LOAD(close,"dvr_gl_ring_close");
#undef LOAD
    if(!capture||!(w.seed=capture()))goto fail;
    w.pid=pid;w.mapping=mapping;
    if(enabled("ALBW_DVR_XR_TEST_FIXTURE")){
        const char *serial=getenv("ALBW_DVR_XR_TEST_STALL_AT");
        if(serial)w.stall_at=(uint32_t)strtoul(serial,NULL,10);
    }
    atomic_store(&stopping,0);atomic_store(&status,1);
    if(pthread_create(&w.thread,NULL,run,NULL))goto fail;
    w.created=1;
    return 1;
fail:
    cleanup();atomic_store(&status,-1);
    return 0;
}
void dvr_scene_worker_controls(uint32_t panel,uint32_t reset){
    atomic_store_explicit(&panel_control,panel,memory_order_relaxed);
    atomic_store_explicit(&reset_serial,reset,memory_order_relaxed);
}
int dvr_scene_worker_status(void){return atomic_load_explicit(&status,memory_order_acquire);}
void dvr_scene_worker_stop(void){
    if(!w.created)return;
    atomic_store_explicit(&stopping,1,memory_order_release);
    pthread_join(w.thread,NULL);cleanup();atomic_store(&status,0);
}
#else
#define DVR_WORKER_STUB 1
#endif
#else
#define DVR_WORKER_STUB 1
#endif
#ifdef DVR_WORKER_STUB
int dvr_scene_worker_start(const char *dll,uint32_t pid,uint32_t mapping){(void)dll;(void)pid;(void)mapping;return 0;}
void dvr_scene_worker_controls(uint32_t p,uint32_t r){(void)p;(void)r;}
int dvr_scene_worker_status(void){return 0;}
void dvr_scene_worker_stop(void){}
#endif
