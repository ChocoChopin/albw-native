/* Frame interpolation, Phase 0: capture arena, versioned RTT dependency graph, retained-frame ring,
 * lock-free invalidation generations, deferred GL retirement and ALBW_INTERP_PERF telemetry.
 * See interp.h for the model; the GL side of capture and replay lives in render.c (it owns the
 * renderer state), this file never touches canonical renderer state.
 *
 * Threading: everything except interp_notify_* / interp_*_gen / interp_retire_* runs on the GL thread
 * under the render lock (render.c calls the capture hooks from its locked execution paths;
 * interp_submission_* and interp_replay_frame are GL-thread entry points). The generation counters are
 * touched by other threads through __atomic builtins; the retirement queue and the fence timeline's
 * serial through g_ret_mx (a short append, no GL call, no wait).
 *
 * Every function ss_convert.c's never_blocks[] names is noinline (one symbol at -O2). */
#define _GNU_SOURCE
#include "interp.h"
#include "dvr_replay_range.h"
#include "dvr_temporal_index.h"
#include "dvr_replay_compare.h"
#include "dvr_model_lifetime.h"
#include "dvr_scene_packet.h"
#include "dvr_scene_capture_private.h"
#include "dvr_rigid_rt64.h"

#include <SDL3/SDL.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "../platform/gl.h"

/* ================================================================== GL entry points beyond gl.h
 * static (internal linkage, never in .dynsym: GitHub #82) with the GLPCS convention of platform/gl.h */

typedef struct InterpGLsync *InterpSync;
#define IGL_SYNC_GPU_COMMANDS_COMPLETE 0x9117
#define IGL_ALREADY_SIGNALED 0x911A
#define IGL_CONDITION_SATISFIED 0x911C
#define IGL_TIME_ELAPSED 0x88BF
#define IGL_QUERY_RESULT 0x8866
#define IGL_QUERY_RESULT_AVAILABLE 0x8867

static InterpSync (GLPCS *igl_fence_sync)(GLenum, GLbitfield);
static GLenum (GLPCS *igl_client_wait_sync)(InterpSync, GLbitfield, uint64_t);
static void (GLPCS *igl_delete_sync)(InterpSync);
static void (GLPCS *igl_delete_vertex_arrays)(GLsizei, const GLuint *);
static void (GLPCS *igl_gen_queries)(GLsizei, GLuint *);
static void (GLPCS *igl_begin_query)(GLenum, GLuint);
static void (GLPCS *igl_end_query)(GLenum);
static void (GLPCS *igl_get_query_objectuiv)(GLuint, GLenum, GLuint *);
static void (GLPCS *igl_get_query_objectui64v)(GLuint, GLenum, uint64_t *);
static void (GLPCS *igl_get_queryiv)(GLenum, GLenum, GLint *);
static int g_igl_loaded;

static void ip_gl_load(void) {
    if (g_igl_loaded) return;
    g_igl_loaded = 1;
    igl_fence_sync = (InterpSync (GLPCS *)(GLenum, GLbitfield))SDL_GL_GetProcAddress("glFenceSync");
    igl_client_wait_sync = (GLenum (GLPCS *)(InterpSync, GLbitfield, uint64_t))SDL_GL_GetProcAddress("glClientWaitSync");
    igl_delete_sync = (void (GLPCS *)(InterpSync))SDL_GL_GetProcAddress("glDeleteSync");
    if (!igl_fence_sync || !igl_client_wait_sync || !igl_delete_sync) igl_fence_sync = NULL;
    igl_delete_vertex_arrays = (void (GLPCS *)(GLsizei, const GLuint *))SDL_GL_GetProcAddress("glDeleteVertexArrays");
    /* GL_TIME_ELAPSED: desktop GL 3.3 (ARB_timer_query in core); OpenGL ES has it only as an extension */
    if (!g_gl_es) {
        igl_gen_queries = (void (GLPCS *)(GLsizei, GLuint *))SDL_GL_GetProcAddress("glGenQueries");
        igl_begin_query = (void (GLPCS *)(GLenum, GLuint))SDL_GL_GetProcAddress("glBeginQuery");
        igl_end_query = (void (GLPCS *)(GLenum))SDL_GL_GetProcAddress("glEndQuery");
        igl_get_query_objectuiv = (void (GLPCS *)(GLuint, GLenum, GLuint *))SDL_GL_GetProcAddress("glGetQueryObjectuiv");
        igl_get_query_objectui64v = (void (GLPCS *)(GLuint, GLenum, uint64_t *))SDL_GL_GetProcAddress("glGetQueryObjectui64v");
        igl_get_queryiv = (void (GLPCS *)(GLenum, GLenum, GLint *))SDL_GL_GetProcAddress("glGetQueryiv");
        if (!igl_gen_queries || !igl_begin_query || !igl_end_query || !igl_get_query_objectuiv || !igl_get_query_objectui64v ||
            !igl_get_queryiv)
            igl_gen_queries = NULL;
    }
}


/* ================================================================== configuration */

static int g_enabled = -1;     /* -1: ALBW_INTERP not read yet */
static int g_perf_on = -1;
static int g_seed_on = 1;
static int g_raw_on,g_range_on=1;
static size_t g_arena_max, g_stage_max;

static void ip_cfg_load(void) {
    if (g_enabled >= 0) return;
    const char *e = getenv("ALBW_INTERP");
    g_enabled = e && *e && strcmp(e, "0") != 0;
    e = getenv("ALBW_INTERP_PERF");
    g_perf_on = e && *e && strcmp(e, "0") != 0;
    e = getenv("ALBW_INTERP_SEED");
    if (e && !strcmp(e, "0")) g_seed_on = 0;
    e=getenv("ALBW_INTERP_RAW");g_raw_on=e&&strcmp(e,"0");
    e=getenv("ALBW_INTERP_RANGE");if(e&&!strcmp(e,"0"))g_range_on=0;
    e = getenv("ALBW_INTERP_ARENA_MB");
    long mb = e ? atol(e) : 0;
    if (mb < 4 || mb > 1024) mb = 64;
    g_arena_max = (size_t)mb << 20;
    g_stage_max = (size_t)mb << 20;
}

void interp_set_enabled(int on) { ip_cfg_load(); g_enabled = on != 0; }
int interp_enabled(void) { ip_cfg_load(); return g_enabled; }
int interp_perf_enabled(void) { ip_cfg_load(); return g_perf_on; }
void interp_debug_set_seeding(int on) { ip_cfg_load(); g_seed_on = on != 0; }

static void *xrealloc(void *p, size_t n) {
    void *q = realloc(p, n ? n : 1);
    if (!q) { fprintf(stderr, "interp: out of memory\n"); abort(); }
    return q;
}

static const char *const FB_NAME[INTERP_FB_COUNT] = {
    "none", "disabled", "no-frame", "alpha", "cfg-gen", "inval-gen", "no-output", "uncaptured-dep",
    "uncaptured-draw", "overflow", "missing-resource", "reentrant", "no-gl", "gl-error", "tex-mutated",
};
const char *interp_fallback_name(InterpFallback why) {
    return (unsigned)why < INTERP_FB_COUNT ? FB_NAME[why] : "?";
}

/* ================================================================== generations (lock-free) */

static uint32_t g_interp_inval_gen = 1;
static uint32_t g_interp_cfg_gen = 1;

/* producers call these INSIDE the mutex that guards the mutated data, before unlocking it */
/* sequentially consistent: the bump is ordered before the producer's following mutation as well as after its
   preceding ones (a release-only add would let the mutation become visible first to a lock-free reader) */
__attribute__((noinline)) void interp_notify_inval(void) { __atomic_fetch_add(&g_interp_inval_gen, 1, __ATOMIC_SEQ_CST); }
#ifdef ALBW_TEST_HOOKS
static void (*volatile g_cfg_hook)(void);   /* tests: runs right after a configuration bump, on the bumping thread */
void interp_debug_set_cfg_hook(void (*fn)(void)) { g_cfg_hook = fn; }
#endif
__attribute__((noinline)) void interp_notify_cfg_change(void) {
    __atomic_fetch_add(&g_interp_cfg_gen, 1, __ATOMIC_SEQ_CST);
    dvr_scene_capture_discontinuity();
#ifdef ALBW_TEST_HOOKS
    void (*hook)(void) = g_cfg_hook;
    if (hook) hook();
#endif
}
uint32_t interp_inval_gen(void) { return __atomic_load_n(&g_interp_inval_gen, __ATOMIC_ACQUIRE); }
uint32_t interp_cfg_gen(void) { return __atomic_load_n(&g_interp_cfg_gen, __ATOMIC_ACQUIRE); }

/* ================================================================== frames */

enum { REC_ENTRY = 1, REC_CHUNK, REC_OP, REC_BLOCK, REC_KEYED, REC_DRAW, REC_FILL, REC_BLIT, REC_CLEAR };
typedef struct { uint16_t type, kind; uint32_t len; } RecHdr;   /* payload follows, 8-aligned */

typedef DvrSceneNodeWrite NodeW;
typedef DvrSceneNodeRead NodeR;
typedef DvrSceneNode Node;
_Static_assert((int)REC_DRAW==DVR_SCENE_REC_DRAW && (int)REC_FILL==DVR_SCENE_REC_FILL &&
    (int)REC_BLIT==DVR_SCENE_REC_BLIT && (int)REC_CLEAR==DVR_SCENE_REC_CLEAR, "scene node kinds");

typedef struct {
    InterpSurfDesc d;
    uint32_t ver;           /* current version while capturing (0 = from before the capture) */
    uint8_t touched, need0, used, pad;
    uintptr_t seed;         /* render.c snapshot of version 0 (0 none) */
    uint32_t need_base;     /* closure scratch */
} Surf;

enum { FR_EMPTY = 0, FR_BUILDING, FR_SEALED };

struct DvrScenePacket {
    int state;
    uint32_t submission_id, cfg_gen, inval_gen;
    long temporal_frame;
    int32_t temporal_area;
    int eligible, failed;
    InterpFallback why;
    uint8_t *arena; size_t alen, acap;
    uint8_t *vst; size_t vlen, vcap;
    uint8_t *ist; size_t ilen, icap;
    unsigned vbo, ibo; size_t vbo_cap, ibo_cap;
    Node *node; uint32_t nnode, capnode;
    Surf *surf; uint32_t nsurf, capsurf;
    uint32_t *tref; uint32_t ntref, captref;   /* open-addressing set of GL texture names */
    uint64_t *kkey; uint32_t *koff; uint32_t nkey, capkey;   /* interp_cap_keyed: key -> arena offset */
    uint32_t last_blk[INTERP_BLK_COUNT];
    int32_t out_node, out_surf, right_out_node, right_out_surf;
    uint32_t draws, kept, kept_draws, seeds_needed, ops;
    uint32_t ext_draws, kept_ext_draws, replayed_ext_draws;   /* extension (H3D) draws; replayed: by the last replay */
    uint64_t t_begin;
    uint64_t capture_ns,closure_ns,upload_ns,raw_bytes_omitted;
    uint64_t range_requests,range_hits,range_reused,range_copied;
    uint64_t capture_epoch;
    uint32_t observers;
    uint64_t last_replay_fence;   /* fence point after the last replay of this frame (0 none) */
    /* Producer-owned state. Once published through g_scene_slots, none of
       this storage (including legacy fields) is changed before retirement. */
    int scene;
    int32_t bottom_out_node,bottom_out_surf;
    DvrScenePacketInfo scene_info;
    DvrSceneSurface *scene_surfaces;
    uint32_t scene_surface_cap;
    DvrSceneDrawResources *scene_draws;
    uint32_t scene_draw_cap;
    DvrSceneResource *scene_resources;
    uint32_t *scene_registry;
    uint32_t scene_resource_count,scene_resource_cap;
    size_t scene_seed_bytes;
    DvrRt64RigidPair *scene_pairs;
    uint32_t scene_pair_cap;
    uint64_t scene_pair_previous;
    uint32_t scene_moving_eyes;
    InterpSync scene_fence;
    int scene_profile;
    uint64_t scene_resource_ns,scene_stage_ns;
};
typedef struct DvrScenePacket Frame;

static Frame g_fr[DVR_CAPTURE_SLOT_COUNT];
static DvrCaptureSlots g_scene_slots=DVR_CAPTURE_SLOTS_INIT;
static uint32_t g_scene_enabled;
static uint64_t g_scene_epoch=1;
static uint64_t g_scene_sequence;
static int32_t g_scene_last_area=-1;
static uint64_t g_scene_published,g_scene_skipped;
enum { SCENE_CACHE_SLOTS=8192, SCENE_CACHE_PROBES=48,
       SCENE_RESOURCE_LIMIT=4096, SCENE_NODE_LIMIT=16384,
       SCENE_SURFACE_LIMIT=512, SCENE_TEXTURE_VARIANTS=16 };
#define SCENE_RESOURCE_BUDGET ((size_t)160<<20)
#define SCENE_PACKET_BUDGET ((size_t)48<<20)
#define SCENE_SEED_BUDGET ((size_t)64<<20)
typedef struct {
    DvrSceneResource resource;
    uint32_t source,variant,active,refs;
    uint64_t frame_stamp,last_use,producer_fence;
    uint32_t frame_index;
    size_t bytes;
} SceneCacheEntry;
static SceneCacheEntry g_scene_cache[SCENE_CACHE_SLOTS];
static size_t g_scene_cache_bytes;
static uint64_t g_scene_resource_serial,g_scene_cache_hits,g_scene_cache_misses;
static int g_scene_created_resources;
/* Independent capture is explicitly negotiated by the host. Keep legacy
 * replay diagnostics entirely outside the retained producer's rotation. */
int dvr_scene_producer_enabled(void) {
    uint32_t v=__atomic_load_n(&g_scene_enabled,__ATOMIC_ACQUIRE);
    if(!v){
        const char *e=getenv("ALBW_DVR_SCENE_PRODUCER");
        if(!e)e=getenv("ALBW_DVR_INDEPENDENT_XR");
        v=e && !strcmp(e,"1") ? 2u : 1u;
        __atomic_store_n(&g_scene_enabled,v,__ATOMIC_RELEASE);
    }
    return v==2u;
}
void dvr_scene_capture_discontinuity(void) {
    /* May be called by a loader thread. Do not touch the publication
       indices, GL objects or capture storage here. Old leases remain
       readable, but admission fails immediately across the epoch. */
    __atomic_add_fetch(&g_scene_epoch,1,__ATOMIC_SEQ_CST);
}
static uint64_t scene_epoch(void) {
    return __atomic_load_n(&g_scene_epoch,__ATOMIC_ACQUIRE);
}
/* One table belongs only to the currently building capture. Retained
   frames reference their own byte arenas; nothing here survives rotation. */
static DvrReplayRangeCache g_capture_ranges;
static uint64_t g_capture_epoch;
static DvrTemporalIndex g_temporal_index;
static int g_curr = -1, g_prev = -1, g_build = -1;
static int g_cap_on;        /* a submission is open (g_build) */
static int g_replaying;
static unsigned g_out_tex;  /* replay_screen[0] after the last successful replay */
int dvr_scene_capturing(void) {
    return g_cap_on && g_build>=0 && g_fr[g_build].scene;
}
int dvr_scene_temporal_recording(void) {
    return dvr_scene_producer_enabled() ||
        __atomic_load_n(&interp_temporal_probe_frame,__ATOMIC_RELAXED)>1;
}
/* Sparse proof only. The sidecar never changes the native marker or pool
 * layout. Recording and lookup occur under the renderer mutex. A missed
 * marker is deliberately untagged, not guessed by draw order. */
int interp_temporal_probe_frame;
/* Do not add a TLS variable: saved guest thread stacks/TLS addresses must
 * retain their existing layout on both native Linux and the Windows loader. */
typedef struct { pthread_t thread; int used; DvrTemporalTag tag; } TemporalScope;
static TemporalScope g_temporal_scopes[64];
static pthread_mutex_t g_temporal_scope_mx=PTHREAD_MUTEX_INITIALIZER;
static DvrTemporalTag g_temporal_exec;
typedef struct { uintptr_t address; uint32_t token; DvrTemporalTag tag; } TemporalMark;
enum { TEMPORAL_MARKS = 131072 };
static TemporalMark *g_temporal_marks;
static unsigned g_temporal_mark_count;
static int g_temporal_overflow,g_temporal_armed;
static float (*g_temporal_offsets)[3];
typedef struct { float matrix[12]; uint8_t use; } TemporalAffine;
static TemporalAffine *g_temporal_affines;
static DvrModelLifetime g_model_lifetime;
static pthread_mutex_t g_model_lifetime_mx=PTHREAD_MUTEX_INITIALIZER;

void interp_model_register(uint32_t node,uint32_t owner) {
    pthread_mutex_lock(&g_model_lifetime_mx);
    dvr_model_lifetime_register(&g_model_lifetime,node,owner);
    pthread_mutex_unlock(&g_model_lifetime_mx);
}
void interp_model_retire(uint32_t node) {
    pthread_mutex_lock(&g_model_lifetime_mx);
    dvr_model_lifetime_retire(&g_model_lifetime,node);
    pthread_mutex_unlock(&g_model_lifetime_mx);
}
uint64_t interp_model_lifetime(uint32_t node,uint32_t owner) {
    pthread_mutex_lock(&g_model_lifetime_mx);
    uint64_t gen=dvr_model_lifetime_lookup(&g_model_lifetime,node,owner);
    pthread_mutex_unlock(&g_model_lifetime_mx);
    return gen;
}
void interp_model_reset(void) {
    pthread_mutex_lock(&g_model_lifetime_mx);
    dvr_model_lifetime_reset(&g_model_lifetime);
    pthread_mutex_unlock(&g_model_lifetime_mx);
}

void interp_temporal_set_probe(int pair) {
    /* A single opt-in diagnostic per process; storage is never freed
       while another command producer might be using it. */
    __atomic_store_n(&interp_temporal_probe_frame,pair>1?pair:0,__ATOMIC_RELEASE);
}
void interp_temporal_record_begin(const DvrTemporalTag *tag) {
    int at=__atomic_load_n(&interp_temporal_probe_frame,__ATOMIC_ACQUIRE);
    if(!tag||(!dvr_scene_producer_enabled()&&(at<=1||tag->frame<at-3L||tag->frame>at)))return;
    __atomic_store_n(&g_temporal_armed,1,__ATOMIC_RELAXED);
    pthread_t thread=pthread_self();
    pthread_mutex_lock(&g_temporal_scope_mx);
    TemporalScope *slot=NULL;
    for(unsigned i=0;i<64;i++){
        TemporalScope *s=&g_temporal_scopes[i];
        if(s->used&&s->thread==thread){slot=s;break;}
        if(!s->used&&!slot)slot=s;
    }
    if(slot)*slot=(TemporalScope){thread,1,*tag};
    else __atomic_store_n(&g_temporal_overflow,1,__ATOMIC_RELAXED);
    pthread_mutex_unlock(&g_temporal_scope_mx);
}
void interp_temporal_record_end(void) {
    pthread_t thread=pthread_self();
    pthread_mutex_lock(&g_temporal_scope_mx);
    for(unsigned i=0;i<64;i++)if(g_temporal_scopes[i].used&&g_temporal_scopes[i].thread==thread){
        g_temporal_scopes[i].used=0;break;
    }
    pthread_mutex_unlock(&g_temporal_scope_mx);
}
/* Command-pool identity is exact, never a hash-only correspondence. The
 * producer scopes a native draw command before it is recorded. */
int dvr_scene_command_identity(DvrSceneCommandIdentity *out) {
    if(!out||!dvr_scene_producer_enabled())return 0;
    memset(out,0,sizeof *out);
    pthread_t thread=pthread_self();
    pthread_mutex_lock(&g_temporal_scope_mx);
    for(unsigned i=0;i<64;i++)if(g_temporal_scopes[i].used&&g_temporal_scopes[i].thread==thread){
        const DvrTemporalTag *t=&g_temporal_scopes[i].tag;
        if(t->lifetime&&t->proof==DVR_RIGID_REQUIRED)
            *out=(DvrSceneCommandIdentity){t->lifetime,t->owner,t->mesh,t->material,t->kind};
        break;
    }
    pthread_mutex_unlock(&g_temporal_scope_mx);
    return out->lifetime!=0;
}
static TemporalMark *temporal_marker(uintptr_t address,int create) {
    if(!g_temporal_marks){
        if(!create)return NULL;
        g_temporal_marks=calloc(TEMPORAL_MARKS,sizeof *g_temporal_marks);
        if(!g_temporal_marks){__atomic_store_n(&g_temporal_overflow,1,__ATOMIC_RELAXED);return NULL;}
    }
    uint32_t h=(uint32_t)(address>>2)*2654435761u;
    for(unsigned i=0;i<TEMPORAL_MARKS;i++) {
        TemporalMark *m=&g_temporal_marks[(h+i)&(TEMPORAL_MARKS-1)];
        if(m->address==address) return m;
        if(!m->address) {
            if(!create) return NULL;
            if(g_temporal_mark_count>=TEMPORAL_MARKS/2){__atomic_store_n(&g_temporal_overflow,1,__ATOMIC_RELAXED);return NULL;}
            g_temporal_mark_count++;m->address=address; return m;
        }
    }
    if(create)__atomic_store_n(&g_temporal_overflow,1,__ATOMIC_RELAXED);
    return NULL;
}
static void temporal_record_marker(uintptr_t address,uint32_t token,int proven) {
    if(!__atomic_load_n(&g_temporal_armed,__ATOMIC_RELAXED)||__atomic_load_n(&g_temporal_overflow,__ATOMIC_RELAXED))return;
    DvrTemporalTag tag={0};pthread_t thread=pthread_self();
    pthread_mutex_lock(&g_temporal_scope_mx);
    for(unsigned i=0;i<64;i++)if(g_temporal_scopes[i].used&&g_temporal_scopes[i].thread==thread){
        tag=g_temporal_scopes[i].tag;break;
    }
    pthread_mutex_unlock(&g_temporal_scope_mx);
    TemporalMark *m=NULL;
    if(dvr_scene_producer_enabled()){
        /* Continuous capture must not accumulate an address table for
         * every command buffer ever allocated. Current-frame entries
         * cannot be displaced; prior-frame entries are reusable. */
        if(!tag.owner)return;
        if(!g_temporal_marks){
            g_temporal_marks=calloc(TEMPORAL_MARKS,sizeof *g_temporal_marks);
            if(!g_temporal_marks)return;
        }
        uint32_t h=(uint32_t)(address>>2)*2654435761u;
        for(unsigned i=0;i<64;i++){
            TemporalMark *e=&g_temporal_marks[(h+i)&(TEMPORAL_MARKS-1)];
            if(e->address==address&&e->tag.frame==tag.frame){m=e;break;}
            if(!e->address||e->tag.frame!=tag.frame){if(!m)m=e;}
        }
        if(m){m->address=address;tag.command_proven=proven!=0;}
    }else m=temporal_marker(address,tag.owner!=0 && token!=0);
    if(m) {m->token=token;m->tag=tag;}
}
void interp_temporal_record_marker(uintptr_t address,uint32_t token) {
    temporal_record_marker(address,token,0);
}
void dvr_scene_record_command(uintptr_t address,uint32_t token,int proven) {
    temporal_record_marker(address,token,proven);
}
void interp_temporal_capture_begin(long platform_frame,int32_t area) {
    if(g_build<0||!g_cap_on)return;
    g_fr[g_build].temporal_frame=platform_frame;
    g_fr[g_build].temporal_area=area;
    g_temporal_exec=(DvrTemporalTag){0};
}
int interp_temporal_capturing(void) {
    return g_cap_on && g_build>=0 && g_fr[g_build].temporal_frame>=0;
}
DvrTemporalTag interp_temporal_marker_enter(uintptr_t address,uint32_t token) {
    DvrTemporalTag saved=g_temporal_exec;
    TemporalMark *m=NULL;
    if(dvr_scene_producer_enabled()){
        if(g_temporal_marks){
            uint32_t h=(uint32_t)(address>>2)*2654435761u;
            for(unsigned i=0;i<64;i++){
                TemporalMark *e=&g_temporal_marks[(h+i)&(TEMPORAL_MARKS-1)];
                if(e->address==address&&e->tag.frame==g_fr[g_build].temporal_frame){m=e;break;}
            }
        }
    }else m=temporal_marker(address,0);
    g_temporal_exec=(DvrTemporalTag){0};
    if(m) {
        if(m->token==token && m->tag.frame==g_fr[g_build].temporal_frame)
            g_temporal_exec=m->tag;
    }
    return saved;
}
void interp_temporal_marker_leave(DvrTemporalTag saved) {g_temporal_exec=saved;}
#ifdef ALBW_TEST_HOOKS
static void (*g_node_hook)(int node);
static void (*g_post_hook)(void);
void interp_debug_set_node_hook(void (*fn)(int node)) { g_node_hook = fn; }
void interp_debug_set_post_hook(void (*fn)(void)) { g_post_hook = fn; }
#define IP_TEST_HOOK(h, ...) do { if (h) h(__VA_ARGS__); } while (0)
#else
#define IP_TEST_HOOK(h, ...) do { } while (0)   /* production: no hooks, no dispatch */
#endif

static InterpPerf g_perf;
static uint64_t ip_now_ns(void) { return SDL_GetTicksNS(); }

/* percentile rings (ALBW_INTERP_PERF) */
typedef struct { uint64_t v[INTERP_PERF_RING]; uint32_t n, at; } PerfRing;
static PerfRing g_ring[INTERP_PCT_COUNT];
static void ip_ring_put(int which, uint64_t ns) {
    PerfRing *r = &g_ring[which];
    r->v[r->at] = ns;
    r->at = (r->at + 1) % INTERP_PERF_RING;
    if (r->n < INTERP_PERF_RING) r->n++;
}

static void ip_tref_add(Frame *f, uint32_t tex) {
    if (!tex) return;
    if ((f->ntref + 1) * 2 > f->captref) {
        uint32_t ncap = f->captref ? f->captref * 2 : 256, *old = f->tref, ocap = f->captref;
        f->tref = calloc(ncap, sizeof *f->tref);
        if (!f->tref) abort();
        f->captref = ncap;
        f->ntref = 0;
        for (uint32_t i = 0; i < ocap; i++) if (old[i]) ip_tref_add(f, old[i]);
        free(old);
    }
    uint32_t m = f->captref - 1;
    for (uint32_t i = (tex * 2654435761u) & m;; i = (i + 1) & m) {
        if (f->tref[i] == tex) return;
        if (!f->tref[i]) { f->tref[i] = tex; f->ntref++; return; }
    }
}
static bool ip_tref_has(const Frame *f, uint32_t tex) {
    if (!f->captref || !tex) return false;
    uint32_t m = f->captref - 1;
    for (uint32_t i = (tex * 2654435761u) & m;; i = (i + 1) & m) {
        if (f->tref[i] == tex) return true;
        if (!f->tref[i]) return false;
    }
}

static Frame *ip_building(void) { return g_cap_on && g_build >= 0 ? &g_fr[g_build] : NULL; }
int dvr_scene_seed_budget(size_t width,size_t height) {
    Frame *f=ip_building();
    if(!f||!f->scene)return 1;
    if(!height||width>(SCENE_SEED_BUDGET-f->scene_seed_bytes)/4/height)return 0;
    f->scene_seed_bytes+=width*height*4;
    return 1;
}
uint64_t interp_cap_arena_stamp(size_t *bytes) {
    Frame *f=ip_building();
    if(bytes)*bytes=f&&!f->failed?f->alen:0;
    return f&&!f->failed?f->capture_epoch:0;
}
void interp_temporal_observer(unsigned kind,uintptr_t src,uintptr_t dst,size_t bytes) {
    Frame *f=ip_building();
    if(!f||f->temporal_frame<0)return;
    if(f->observers<256)fprintf(stderr,"DVR_TEMPORAL_OBSERVER: pair=%u node=%u kind=%u src=%llx dst=%llx bytes=%llu\n",
        f->submission_id,f->nnode,kind,(unsigned long long)src,(unsigned long long)dst,(unsigned long long)bytes);
    if(f->observers<UINT32_MAX)f->observers++;
}

/* ================================================================== fence timeline + retirement queue
 *
 * Fence points have increasing serials; GL signals fences in submission order, so g_fence_done (every
 * point <= it has completed) only ever advances from the front of g_fq. A retired object records the
 * serial it waits for (`need`): the next point at retirement, raised to the point after every replay
 * while a retained frame still names it. g_ret_mx guards g_ret and g_fence_issued (other threads append
 * with the serial the GL thread will make next); fences themselves are made / polled on the GL thread. */

static pthread_mutex_t g_ret_mx = PTHREAD_MUTEX_INITIALIZER;
enum { RET_TEX = 1, RET_BUF, RET_VAO, RET_FBO };
typedef struct { uint8_t kind; unsigned name; uint64_t need; } Retired;
static Retired *g_ret; static size_t g_nret, g_capret;
typedef struct { uint64_t serial; InterpSync s; uint32_t tick; } FencePt;
static FencePt *g_fq; static size_t g_nfq, g_capfq;
static uint64_t g_fence_issued, g_fence_done;
static uint32_t g_maint_tick;          /* interp_frame_maintenance calls (no-sync grace) */
#ifdef ALBW_TEST_HOOKS
static int g_fences_on = 1;
void interp_debug_set_fences(int on) { g_fences_on = on != 0; }
#else
enum { g_fences_on = 1 };
#endif

/* GL thread: a fence point after every command issued so far */
static __attribute__((noinline)) uint64_t ip_fence_mark(void) {
    ip_gl_load();
    bool want = g_fences_on && igl_fence_sync && SDL_GL_GetCurrentContext();
    InterpSync s = want ? igl_fence_sync(IGL_SYNC_GPU_COMMANDS_COMPLETE, 0) : NULL;
    /* no sync object: its error is taken here (interpolation-only work), never left pending for the next capture
       window to blame its submission for. A null point is handled by ip_fence_poll (grace) */
    if (want && !s) (void)gl_err_drain();
    pthread_mutex_lock(&g_ret_mx);
    if (g_nfq == g_capfq) { g_capfq = g_capfq ? g_capfq * 2 : 16; g_fq = xrealloc(g_fq, g_capfq * sizeof *g_fq); }
    uint64_t serial = ++g_fence_issued;
    g_fq[g_nfq++] = (FencePt){serial, s, g_maint_tick};
    g_perf.fences++;
    pthread_mutex_unlock(&g_ret_mx);
    return serial;
}

/* GL thread: advance g_fence_done over the completed points (never waits) */
static __attribute__((noinline)) void ip_fence_poll(void) {
    bool no_ctx = SDL_GL_GetCurrentContext() == NULL;   /* shutdown: nothing left to wait for */
    size_t k = 0;
    for (; k < g_nfq; k++) {
        FencePt *p = &g_fq[k];
        bool done;
        if (no_ctx) done = true;
        else if (p->s) {
            GLenum r = igl_client_wait_sync(p->s, 0, 0);
            done = r == IGL_ALREADY_SIGNALED || r == IGL_CONDITION_SATISFIED;
        } else {
            /* no sync object on a live context: queued work may still read the object - a bounded grace
               of maintenance calls (host frames), never "already signalled" */
            done = (uint32_t)(g_maint_tick - p->tick) >= INTERP_NULL_FENCE_GRACE;
            if (done) g_perf.null_fence_grace++;
        }
        if (!done) break;
        if (p->s && !no_ctx && igl_delete_sync) igl_delete_sync(p->s);
        g_fence_done = p->serial;
    }
    if (k) {
        pthread_mutex_lock(&g_ret_mx);
        memmove(g_fq, g_fq + k, (g_nfq - k) * sizeof *g_fq);
        g_nfq -= k;
        pthread_mutex_unlock(&g_ret_mx);
    }
}

static __attribute__((noinline)) void ip_retire(int kind, unsigned name) {
    if (!name) return;
    pthread_mutex_lock(&g_ret_mx);
    if (g_nret == g_capret) { g_capret = g_capret ? g_capret * 2 : 64; g_ret = xrealloc(g_ret, g_capret * sizeof *g_ret); }
    /* the GPU may still read it from commands issued so far: the next fence point covers them */
    g_ret[g_nret++] = (Retired){(uint8_t)kind, name, g_fence_issued + 1};
    if (kind == RET_TEX) g_perf.tex_retired++;
    pthread_mutex_unlock(&g_ret_mx);
}
__attribute__((noinline)) void interp_retire_texture(unsigned tex) { ip_retire(RET_TEX, tex); }
void interp_retire_buffer(unsigned buf) { ip_retire(RET_BUF, buf); }
void interp_retire_vao(unsigned vao) { ip_retire(RET_VAO, vao); }
__attribute__((noinline)) void interp_retire_fbo(unsigned fbo) { ip_retire(RET_FBO, fbo); }
size_t interp_retire_pending(void) {
    pthread_mutex_lock(&g_ret_mx);
    size_t n = g_nret;
    pthread_mutex_unlock(&g_ret_mx);
    return n;
}

__attribute__((noinline)) int interp_active_texture_referenced(unsigned tex) {
    if (!tex) return 0;
    for (int i = 0; i < 3; i++)
        if (g_fr[i].state != FR_EMPTY && ip_tref_has(&g_fr[i], tex)) return 1;
    return 0;
}

/* GL thread (render lock): the renderer is about to change the storage of canonical texture `tex` IN PLACE (an upload,
   a texture-pack replacement, generated mip levels). Its object is never replaced: every frame naming it - retained or
   still being captured - is made ineligible instead, so a replay never samples content other than the canonical
   frame's. No replay can be running (replays hold the render lock and never upload: rrp_guard). */
__attribute__((noinline)) void interp_texture_mutated(unsigned tex) {
    if (!tex) return;
    dvr_scene_resource_texture_changed(tex);
    for (int i = 0; i < 3; i++) {
        Frame *f = &g_fr[i];
        if (f->scene || f->state == FR_EMPTY || !ip_tref_has(f, tex)) continue;
        if (f->state == FR_BUILDING) {
            if (g_cap_on && i == g_build) interp_cap_fail(INTERP_FB_TEX_MUTATED);
        } else if (f->eligible) {
            f->eligible = 0;
            f->why = INTERP_FB_TEX_MUTATED;
        }
    }
}

/* raise the wait point of every queued texture frame `only` (NULL: any retained frame) still names */
static void ip_retire_stamp(const Frame *only, uint64_t serial) {
    if (!serial) return;
    pthread_mutex_lock(&g_ret_mx);
    for (size_t i = 0; i < g_nret; i++) {
        Retired *r = &g_ret[i];
        if (r->kind != RET_TEX || r->need >= serial) continue;
        if (only ? ip_tref_has(only, r->name) : interp_active_texture_referenced(r->name)) r->need = serial;
    }
    pthread_mutex_unlock(&g_ret_mx);
}

/* GL thread: delete what is unreferenced and past its fence point */
static __attribute__((noinline)) void ip_retire_process(void) {
    ip_fence_poll();
    bool no_ctx = SDL_GL_GetCurrentContext() == NULL;
    bool need_mark = false;
    pthread_mutex_lock(&g_ret_mx);
    size_t k = 0;
    for (size_t i = 0; i < g_nret; i++) {
        Retired *r = &g_ret[i];
        if ((r->kind == RET_TEX && interp_active_texture_referenced(r->name)) || r->need > g_fence_done) {
            if (r->need > g_fence_issued) need_mark = true;   /* no point made yet that covers it */
            g_ret[k++] = *r;
            g_perf.retire_deferred++;
            continue;
        }
        GLuint n = r->name;
        if (no_ctx) continue;   /* the context (and its objects) are gone */
        switch (r->kind) {
        case RET_TEX: glDeleteTextures(1, &n); g_perf.tex_deleted++; break;
        case RET_BUF: glDeleteBuffers(1, &n); break;
        case RET_VAO: if (igl_delete_vertex_arrays) igl_delete_vertex_arrays(1, &n); break;
        case RET_FBO: glDeleteFramebuffers(1, &n); break;
        default: break;
        }
    }
    g_nret = k;
    pthread_mutex_unlock(&g_ret_mx);
    if (need_mark && !no_ctx) ip_fence_mark();
}

/* Immutable resources live independently of the canonical texture/program
 * lifetime. All cache bookkeeping belongs to the GL producer. A packet
 * references an entry until its slot is no longer published or leased.
 * Producer fences also protect abandoned/unpublished copy work. */
static uint32_t scene_cache_bucket(uint32_t type,uint32_t source,uint32_t variant) {
    (void)variant; /* keep all variants of one source in the same probe set */
    uint32_t h=source*2654435761u ^ type*0x85ebca6bu;
    h^=h>>16;h*=0x7feb352du;h^=h>>15;
    return h&(SCENE_CACHE_SLOTS-1u);
}
static void scene_resource_destroy(DvrSceneResource *r) {
    if(r->type==DVR_SCENE_RESOURCE_PROGRAM){
        free((void *)r->program.vertex_source);
        free((void *)r->program.fragment_source);
    }else if(r->type==DVR_SCENE_RESOURCE_TEXTURE && r->texture.gl_name){
        GLuint n=r->texture.gl_name;
        if(SDL_GL_GetCurrentContext())glDeleteTextures(1,&n);
    }
    memset(r,0,sizeof *r);
}
static int scene_cache_evictable(const SceneCacheEntry *e) {
    return e->resource.type && !e->refs && e->producer_fence<=g_fence_done;
}
static void scene_cache_evict(SceneCacheEntry *e) {
    g_scene_cache_bytes-=e->bytes;
    scene_resource_destroy(&e->resource);
    memset(e,0,sizeof *e);
}
int dvr_scene_resource_budget(size_t bytes) {
    if(bytes>SCENE_RESOURCE_BUDGET)return 0;
    if(bytes<=SCENE_RESOURCE_BUDGET-g_scene_cache_bytes)return 1;
    /* Rare budget pressure only. Never evict a retained or GPU-pending
       resource; preserve the complete old scene if capacity is unavailable. */
    for(unsigned pass=0;pass<2;pass++)
        for(unsigned i=0;i<SCENE_CACHE_SLOTS;i++){
            SceneCacheEntry *e=&g_scene_cache[i];
            if(scene_cache_evictable(e)&&(!e->active||pass)){
                scene_cache_evict(e);
                if(bytes<=SCENE_RESOURCE_BUDGET-g_scene_cache_bytes)return 1;
            }
        }
    return 0;
}
static uint32_t scene_frame_resource(Frame *f,const DvrSceneResource *r,uint32_t registry) {
    if(f->scene_resource_count>=SCENE_RESOURCE_LIMIT)return DVR_SCENE_NO_RESOURCE;
    if(f->scene_resource_count==f->scene_resource_cap){
        uint32_t cap=f->scene_resource_cap?f->scene_resource_cap*2:128;
        f->scene_resources=xrealloc(f->scene_resources,cap*sizeof *f->scene_resources);
        f->scene_registry=xrealloc(f->scene_registry,cap*sizeof *f->scene_registry);
        f->scene_resource_cap=cap;
    }
    uint32_t i=f->scene_resource_count++;
    f->scene_resources[i]=*r;f->scene_registry[i]=registry;
    return i;
}
static uint32_t scene_cache_attach(Frame *f,uint32_t index) {
    SceneCacheEntry *e=&g_scene_cache[index];
    e->last_use=f->capture_epoch;
    if(e->frame_stamp==f->capture_epoch)return e->frame_index;
    uint32_t id=scene_frame_resource(f,&e->resource,index);
    if(id!=DVR_SCENE_NO_RESOURCE){
        e->refs++;e->frame_stamp=f->capture_epoch;e->frame_index=id;
    }
    return id;
}
uint32_t dvr_scene_resource_find(uint32_t type,uint32_t source,uint32_t variant) {
    Frame *f=ip_building();
    if(!f||!f->scene||!source)return DVR_SCENE_NO_RESOURCE;
    uint32_t b=scene_cache_bucket(type,source,variant);
    for(unsigned p=0;p<SCENE_CACHE_PROBES;p++){
        uint32_t i=(b+p)&(SCENE_CACHE_SLOTS-1u);
        SceneCacheEntry *e=&g_scene_cache[i];
        if(e->active&&e->resource.type==type&&e->source==source&&e->variant==variant){
            g_scene_cache_hits++;
            return scene_cache_attach(f,i);
        }
    }
    g_scene_cache_misses++;
    return DVR_SCENE_NO_RESOURCE;
}
uint32_t dvr_scene_resource_store(uint32_t type,uint32_t source,uint32_t variant,
                                  DvrSceneResource *r,size_t bytes) {
    Frame *f=ip_building();
    uint32_t result=DVR_SCENE_NO_RESOURCE;
    if(f&&f->scene&&source&&r&&r->type==type&&g_scene_resource_serial!=UINT64_MAX&&
       dvr_scene_resource_budget(bytes)){
        uint32_t b=scene_cache_bucket(type,source,variant),slot=UINT32_MAX;
        for(unsigned p=0;p<SCENE_CACHE_PROBES;p++){
            uint32_t i=(b+p)&(SCENE_CACHE_SLOTS-1u);
            SceneCacheEntry *e=&g_scene_cache[i];
            if(!e->resource.type){slot=i;break;}
            if(scene_cache_evictable(e) && (slot==UINT32_MAX ||
               e->last_use<g_scene_cache[slot].last_use))slot=i;
        }
        if(slot!=UINT32_MAX){
            SceneCacheEntry *e=&g_scene_cache[slot];
            if(e->resource.type)scene_cache_evict(e);
            r->producer_id=source;
            r->lifetime=r->version=++g_scene_resource_serial;
            *e=(SceneCacheEntry){.resource=*r,.source=source,.variant=variant,
                 .active=1,.bytes=bytes,.producer_fence=g_fence_issued+1};
            g_scene_cache_bytes+=bytes;
            g_scene_created_resources=1;
            memset(r,0,sizeof *r);
            result=scene_cache_attach(f,slot);
        }
    }
    if(r)scene_resource_destroy(r);
    return result;
}
void dvr_scene_resource_texture_changed(uint32_t source) {
    if(!source||!dvr_scene_producer_enabled())return;
    /* Every variant of the former canonical GL name becomes unavailable
       for future captures. Existing packet resources are untouched. */
    uint32_t b=scene_cache_bucket(DVR_SCENE_RESOURCE_TEXTURE,source,0);
    for(unsigned p=0;p<SCENE_CACHE_PROBES;p++){
        SceneCacheEntry *e=&g_scene_cache[(b+p)&(SCENE_CACHE_SLOTS-1u)];
        if(e->resource.type==DVR_SCENE_RESOURCE_TEXTURE&&e->source==source)e->active=0;
    }
}
static void scene_resource_mark_created(void) {
    if(g_scene_created_resources){ip_fence_mark();g_scene_created_resources=0;}
}
static void scene_frame_resources_clear(Frame *f) {
    for(uint32_t i=0;i<f->scene_resource_count;i++){
        uint32_t id=f->scene_registry[i];
        if(id<SCENE_CACHE_SLOTS)g_scene_cache[id].refs--;
    }
    f->scene_resource_count=0;
    f->scene_seed_bytes=0;
    if(f->scene_fence && SDL_GL_GetCurrentContext() && igl_delete_sync)
        igl_delete_sync(f->scene_fence);
    f->scene_fence=NULL;
    f->scene_pair_previous=0;f->scene_moving_eyes=0;
    memset(&f->scene_info,0,sizeof f->scene_info);
    f->scene=0;
}

/* forget a frame's contents (keeps its allocations and GL buffers for reuse). Its texture references
   end here: the queued ones it names wait for the fence after its last replay. */
static void ip_frame_clear(Frame *f) {
    scene_frame_resources_clear(f);
    if (f->ntref && f->last_replay_fence) ip_retire_stamp(f, f->last_replay_fence);
    for (uint32_t i = 0; i < f->nsurf; i++)
        if (f->surf[i].seed) { render_replay_seed_free(f->surf[i].seed); f->surf[i].seed = 0; }
    f->state = FR_EMPTY;
    f->temporal_frame=-1; f->temporal_area=-1;
    f->alen = 8;   /* offset 0 is never a record ("none") */
    f->vlen = f->ilen = 0;
    f->nnode = f->nsurf = 0;
    if (f->tref) memset(f->tref, 0, f->captref * sizeof *f->tref);
    f->ntref = 0;
    if (f->kkey) memset(f->kkey, 0, f->capkey * sizeof *f->kkey);
    f->nkey = 0;
    memset(f->last_blk, 0, sizeof f->last_blk);
    f->eligible = f->failed = 0;
    f->why = INTERP_FB_NONE;
    f->out_node = f->out_surf = -1;
    f->right_out_node = f->right_out_surf = -1;
    f->bottom_out_node = f->bottom_out_surf = -1;
    f->draws = f->kept = f->kept_draws = f->seeds_needed = f->ops = 0;
    f->ext_draws = f->kept_ext_draws = f->replayed_ext_draws = 0;
    f->last_replay_fence = 0;
    f->capture_ns=f->closure_ns=f->upload_ns=f->raw_bytes_omitted=0;
    f->range_requests=f->range_hits=f->range_reused=f->range_copied=0;
}

/* ================================================================== capture */

__attribute__((noinline)) int interp_capturing(void) {
    Frame *f = ip_building();
    return f && !f->failed;
}

__attribute__((noinline)) void interp_cap_fail(InterpFallback why) {
    Frame *f = ip_building();
    if (!f || f->failed) return;
    f->failed = 1;
    f->why = why;
}

static size_t ip_align8(size_t n) { return (n + 7) & ~(size_t)7; }
int interp_cap_raw_enabled(void){ip_cfg_load();return g_raw_on;}

/* Reserve the exact existing record layout. Both callers synchronously fill
 * the returned payload before publishing its offset to any capture consumer. */
static inline uint32_t ip_arena_reserve(Frame *f, uint16_t type, uint16_t kind, size_t n) {
    size_t at = ip_align8(f->alen), need = at + sizeof(RecHdr) + ip_align8(n);
    if (need > g_arena_max || need > 0xFFFFFFF0u ||
        (f->scene && ((type>=REC_DRAW&&f->nnode>=SCENE_NODE_LIMIT)||need > SCENE_PACKET_BUDGET ||
         f->vlen+f->ilen>SCENE_PACKET_BUDGET-need))) {
        interp_cap_fail(INTERP_FB_OVERFLOW); return 0;
    }
    if (need > f->acap) {
        size_t c = f->acap ? f->acap : 65536;
        while (c < need) c *= 2;
        f->arena = xrealloc(f->arena, c);
        f->acap = c;
    }
    RecHdr h = {type, kind, (uint32_t)n};
    memcpy(f->arena + at, &h, sizeof h);
    if (ip_align8(n) > n) memset(f->arena + at + sizeof h + n, 0, ip_align8(n) - n);
    f->alen = need;
    return (uint32_t)(at + sizeof h);
}
/* append a record; returns its payload offset (0: overflow, the frame is failed) */
static __attribute__((noinline)) uint32_t ip_arena_put(Frame *f, uint16_t type, uint16_t kind, const void *p, size_t n) {
    uint32_t off = ip_arena_reserve(f, type, kind, n);
    if (off && n) memcpy(f->arena + off, p, n);
    return off;
}
static const RecHdr *ip_rec_hdr(const Frame *f, uint32_t off) { return (const RecHdr *)(const void *)(f->arena + off - sizeof(RecHdr)); }

__attribute__((noinline)) void interp_cap_chunk(uintptr_t addr, uint32_t size) {
    Frame *f = ip_building();
    if (!f || f->failed) return;
    struct { uint64_t addr; uint32_t size, pad; } c = {(uint64_t)addr, size, 0};
    if(!g_raw_on){f->raw_bytes_omitted+=sizeof(RecHdr)+ip_align8(sizeof c);return;}
    ip_arena_put(f, REC_CHUNK, 0, &c, sizeof c);
}

__attribute__((noinline)) void interp_cap_op(const ROp *op, size_t len) {
    Frame *f = ip_building();
    if (!f || f->failed || !op) return;
    if (len > sizeof *op) len = sizeof *op;
    if(!g_raw_on){f->ops++;f->raw_bytes_omitted+=sizeof(RecHdr)+ip_align8(len);return;}
    if (ip_arena_put(f, REC_OP, op->type, op, len)) f->ops++;
}

__attribute__((noinline)) void interp_cap_entry(const void *state, size_t n, int32_t surf_c, int32_t surf_d) {
    Frame *f = ip_building();
    if (!f || f->failed) return;
    if(!g_raw_on){f->raw_bytes_omitted+=sizeof(RecHdr)+ip_align8(n+8);return;}
    uint8_t *tmp = xrealloc(NULL, n + 8);
    memcpy(tmp, &surf_c, 4);
    memcpy(tmp + 4, &surf_d, 4);
    memcpy(tmp + 8, state, n);
    ip_arena_put(f, REC_ENTRY, 0, tmp, n + 8);
    free(tmp);
}

__attribute__((noinline)) uint32_t interp_cap_block(int kind, const void *p, size_t n) {
    Frame *f = ip_building();
    if (!f || f->failed || kind < 0 || kind >= INTERP_BLK_COUNT) return 0;
    uint32_t last = f->last_blk[kind];
    if (last && ip_rec_hdr(f, last)->len == n && !memcmp(f->arena + last, p, n)) return last;
    uint32_t off = ip_arena_put(f, REC_BLOCK, (uint16_t)kind, p, n);
    if (off) f->last_blk[kind] = off;
    return off;
}

/* Capture the same contiguous bytes as {prefix, uint32_t tail}, without
 * constructing a scratch copy of the prefix. Source is caller-owned and
 * outside the arena (whose allocation may move); no borrowed pointer is
 * retained. Compare the small tail first, then the exact prefix bytes. */
__attribute__((noinline)) uint32_t interp_cap_block_tail32(int kind, const void *p, size_t n, uint32_t tail) {
    Frame *f = ip_building();
    if (!f || f->failed || kind < 0 || kind >= INTERP_BLK_COUNT) return 0;
    if (n > g_arena_max || sizeof tail > g_arena_max - n) {
        interp_cap_fail(INTERP_FB_OVERFLOW);
        return 0;
    }
    if (n && !p) { interp_cap_fail(INTERP_FB_UNCAPTURED_DRAW); return 0; }
    size_t total = n + sizeof tail;
    uint32_t last = f->last_blk[kind];
    if (last && ip_rec_hdr(f, last)->len == total &&
        !memcmp(f->arena + last + n, &tail, sizeof tail) &&
        (!n || !memcmp(f->arena + last, p, n))) return last;
    uint32_t off = ip_arena_reserve(f, REC_BLOCK, (uint16_t)kind, total);
    if (!off) return 0;
    if (n) memcpy(f->arena + off, p, n);
    memcpy(f->arena + off + n, &tail, sizeof tail);
    f->last_blk[kind] = off;
    return off;
}

__attribute__((noinline)) uint32_t interp_cap_keyed(uint64_t key, const void *p, size_t n) {
    Frame *f = ip_building();
    if (!f || f->failed || !key) return 0;
    if ((f->nkey + 1) * 2 > f->capkey) {
        uint32_t ocap = f->capkey, ncap = ocap ? ocap * 2 : 64;
        uint64_t *ok = f->kkey;
        uint32_t *oo = f->koff;
        f->kkey = calloc(ncap, sizeof *f->kkey);
        f->koff = calloc(ncap, sizeof *f->koff);
        if (!f->kkey || !f->koff) abort();
        f->capkey = ncap;
        for (uint32_t i = 0; i < ocap; i++) {
            if (!ok[i]) continue;
            uint32_t j = (uint32_t)(ok[i] * 0x9E3779B97F4A7C15ull >> 32) & (ncap - 1);
            while (f->kkey[j]) j = (j + 1) & (ncap - 1);
            f->kkey[j] = ok[i];
            f->koff[j] = oo[i];
        }
        free(ok);
        free(oo);
    }
    uint32_t m = f->capkey - 1, j = (uint32_t)(key * 0x9E3779B97F4A7C15ull >> 32) & m;
    for (; f->kkey[j]; j = (j + 1) & m)
        if (f->kkey[j] == key) return f->koff[j];
    uint32_t off = ip_arena_put(f, REC_KEYED, 0, p, n);
    if (!off) return 0;
    f->kkey[j] = key;
    f->koff[j] = off;
    f->nkey++;
    return off;
}
const uint8_t *interp_cap_arena(void) {
    Frame *f = ip_building();
    return f ? f->arena : NULL;
}

__attribute__((noinline)) int interp_cap_surface(const InterpSurfDesc *d) {
    Frame *f = ip_building();
    if (!f || f->failed) return -1;
    for (uint32_t i = f->nsurf; i-- > 0;) {
        const InterpSurfDesc *e = &f->surf[i].d;
        if (e->key == d->key && e->addr == d->addr && e->w == d->w && e->h == d->h && e->ph == d->ph &&
            e->fmt == d->fmt && e->depth == d->depth && e->display == d->display && e->scale == d->scale)
            return (int)i;
    }
    if(f->scene && f->nsurf>=SCENE_SURFACE_LIMIT){
        interp_cap_fail(INTERP_FB_OVERFLOW);return -1;
    }
    if (f->nsurf == f->capsurf) {
        f->capsurf = f->capsurf ? f->capsurf * 2 : 32;
        f->surf = xrealloc(f->surf, f->capsurf * sizeof *f->surf);
    }
    Surf *s = &f->surf[f->nsurf];
    memset(s, 0, sizeof *s);
    s->d = *d;
    return (int)f->nsurf++;
}

__attribute__((noinline)) int interp_cap_first_touch(int surf, int how) {
    Frame *f = ip_building();
    if (!f || f->failed || surf < 0 || (uint32_t)surf >= f->nsurf) return 0;
    Surf *s = &f->surf[surf];
    if (s->touched) return 0;
    s->touched = 1;
    return s->ver == 0 && how != INTERP_TOUCH_FULL && g_seed_on;
}

__attribute__((noinline)) void interp_cap_seed(int surf, uintptr_t seed) {
    Frame *f = ip_building();
    if (!f || surf < 0 || (uint32_t)surf >= f->nsurf) { if (seed) render_replay_seed_free(seed); return; }
    Surf *s = &f->surf[surf];
    if (s->seed) render_replay_seed_free(s->seed);
    s->seed = seed;
    g_perf.seeds_taken++;
}

static __attribute__((noinline)) int64_t ip_stage_put(Frame *f, uint8_t **buf, size_t *len, size_t *cap, const void *src, size_t n) {
    if (!f || f->failed) return -1;
    size_t at = (*len + 15) & ~(size_t)15;
    if (at>g_stage_max || n>g_stage_max-at || at>0x7FFFFFF0u || n>0x7FFFFFF0u-at) { interp_cap_fail(INTERP_FB_OVERFLOW); return -1; }
    if(f->scene && ((uint64_t)f->alen+f->vlen+f->ilen-*len+at+n>SCENE_PACKET_BUDGET)){
        interp_cap_fail(INTERP_FB_OVERFLOW);return -1;
    }
    uint64_t start=f->scene_profile?ip_now_ns():0;
    if (at + n > *cap) {
        size_t c = *cap ? *cap : 1u << 20;
        while (c < at + n) c *= 2;
        *buf = xrealloc(*buf, c);
        *cap = c;
    }
    if (at > *len) memset(*buf + *len, 0, at - *len);
    if (n) memcpy(*buf + at, src, n);
    *len = at + n;
    if(f->scene_profile)f->scene_stage_ns+=ip_now_ns()-start;
    return (int64_t)at;
}
__attribute__((noinline)) int64_t interp_cap_vtx(const void *src, size_t n) {
    Frame *f = ip_building();
    return f ? ip_stage_put(f, &f->vst, &f->vlen, &f->vcap, src, n) : -1;
}
__attribute__((noinline)) int64_t interp_cap_idx(const void *src, size_t n) {
    Frame *f = ip_building();
    return f ? ip_stage_put(f, &f->ist, &f->ilen, &f->icap, src, n) : -1;
}

static int64_t ip_owned_append(void *ctx,uint32_t kind,const void *src,size_t n){
    Frame *f=ctx;
    return kind==DVR_RANGE_VERTEX?ip_stage_put(f,&f->vst,&f->vlen,&f->vcap,src,n):
                                  ip_stage_put(f,&f->ist,&f->ilen,&f->icap,src,n);
}
int64_t interp_cap_owned_range(uint32_t kind,uint64_t generation,const void *source,
                              size_t source_size,size_t offset,size_t length){
    Frame *f=ip_building();if(!f||f->failed)return -1;
    int64_t at=dvr_replay_range_stage(&g_capture_ranges,kind,g_range_on?generation:0,
        source,source_size,offset,length,kind==DVR_RANGE_VERTEX?f->vlen:f->ilen,ip_owned_append,f);
    if(at<0)interp_cap_fail(INTERP_FB_UNCAPTURED_DRAW);
    return at;
}

static Node *ip_node_new(Frame *f, uint8_t type, uint32_t rec) {
    if (f->nnode == f->capnode) {
        f->capnode = f->capnode ? f->capnode * 2 : 1024;
        f->node = xrealloc(f->node, f->capnode * sizeof *f->node);
    }
    Node *n = &f->node[f->nnode++];
    memset(n, 0, sizeof *n);
    n->type = type;
    n->rec = rec;
    return n;
}
static bool ip_surf_ok(const Frame *f, int32_t s) { return s >= 0 && (uint32_t)s < f->nsurf; }
static void ip_node_read(Frame *f, Node *n, int32_t s) {
    if (!ip_surf_ok(f, s)) return;
    for (int k = 0; k < n->nr; k++)
        if (n->r[k].surf == s) return;   /* the same version read twice */
    if (n->nr >= 6) { interp_cap_fail(INTERP_FB_UNCAPTURED_DRAW); return; }
    n->r[n->nr++] = (NodeR){s, f->surf[s].ver};
}
static void ip_node_write(Frame *f, Node *n, int32_t s, int load) {
    if (!ip_surf_ok(f, s) || n->nw >= 2) return;
    f->surf[s].ver++;
    n->w[n->nw++] = (NodeW){s, f->surf[s].ver, (uint8_t)(load != 0)};
}

__attribute__((noinline)) void interp_cap_fill(const InterpFill *fl) {
    Frame *f = ip_building();
    if (!f || f->failed || !ip_surf_ok(f, fl->surf)) return;
    uint32_t off = ip_arena_put(f, REC_FILL, 0, fl, sizeof *fl);
    if (!off) return;
    Node *n = ip_node_new(f, REC_FILL, off);
    ip_node_write(f, n, fl->surf, 0);   /* whole-surface clear: no load */
}

__attribute__((noinline)) void interp_cap_blit(const InterpBlit *b) {
    Frame *f = ip_building();
    if (!f || f->failed || !ip_surf_ok(f, b->src) || !ip_surf_ok(f, b->dst)) return;
    InterpBlit bb = *b;
    bb.post_clear = 0;   /* replayed by its own CLEAR node */
    uint32_t off = ip_arena_put(f, REC_BLIT, b->kind, &bb, sizeof bb);
    if (!off) return;
    Node *n = ip_node_new(f, REC_BLIT, off);
    ip_node_read(f, n, b->src);
    ip_node_write(f, n, b->dst, !b->full_dst);
    if (!b->post_clear) return;
    /* the scissor clear of the copied rows: a new version of the source over the rest of it */
    InterpClear c = {b->src, {b->pc[0], b->pc[1], b->pc[2], b->pc[3]}};
    off = ip_arena_put(f, REC_CLEAR, 0, &c, sizeof c);
    if (!off) return;
    n = ip_node_new(f, REC_CLEAR, off);
    /* The actual post-transfer clear is on the source colour-only FBO.
       A whole physical colour attachment overwrite does not load its old
       version. Partial clears must preserve the untouched colour; do not
       infer any overwrite of the separate depth attachment. */
    const InterpSurfDesc *d = &f->surf[b->src].d;
    bool full = !d->depth && d->w > 0 && d->ph > 0 && d->scale > 0 &&
        b->pc[0] == 0 && b->pc[1] == 0 &&
        (int64_t)b->pc[2] == (int64_t)d->w * d->scale &&
        (int64_t)b->pc[3] == (int64_t)d->ph * d->scale;
    ip_node_write(f, n, b->src, !full);
}

__attribute__((noinline)) void interp_cap_draw(const InterpDraw *d) {
    Frame *f = ip_building();
    if (!f || f->failed) return;
    bool cw = (d->rw & INTERP_RW_C_WRITE) != 0, dw = (d->rw & INTERP_RW_D_WRITE) != 0;
    bool dr = (d->rw & INTERP_RW_D_READ) != 0;
    /* Sampling a texture attached to the bound draw framebuffer is an undefined feedback loop in core GL
       (GL 3.3 core §4.4.3, GLES 3.2 §9.3.1) whatever the write masks say: never replay it. That includes the
       2D texture a cube unit leaves bound on its own unit (PAIR_RTT) */
    for (int i = 0; i < 3; i++) {
        const InterpUnit *u = &d->unit[i];
        int32_t s = u->mode == INTERP_UNIT_RTT ? u->surf
                  : u->mode == INTERP_UNIT_CUBE && u->pair == INTERP_PAIR_RTT ? u->pair_surf : -1;
        if (s < 0) continue;
        if (s == d->surf_c || s == d->surf_d) { interp_cap_fail(INTERP_FB_UNCAPTURED_DRAW); return; }
    }
    /* d belongs to the caller (the renderer's pending draw), outside the
       building arena. Copy the packet once, then attach provenance in its
       aligned, private record before publishing the graph node. */
    DvrSceneDrawResources resources;
    if(f->scene){
        /* Resolve independent resource versions while the canonical draw
           still owns its material and all resolved texture state. */
        uint64_t start=f->scene_profile?ip_now_ns():0;
        int captured=f->nnode<SCENE_NODE_LIMIT&&render_scene_capture_resources(d,&resources);
        if(f->scene_profile)f->scene_resource_ns+=ip_now_ns()-start;
        if(!captured){
            interp_cap_fail(INTERP_FB_MISSING_RESOURCE);return;
        }
        if(f->nnode>=f->scene_draw_cap){
            uint32_t cap=f->scene_draw_cap?f->scene_draw_cap:1024;
            while(cap<=f->nnode)cap*=2;
            f->scene_draws=xrealloc(f->scene_draws,cap*sizeof *f->scene_draws);
            f->scene_draw_cap=cap;
        }
        f->scene_draws[f->nnode]=resources;
    }
    uint32_t off = ip_arena_put(f, REC_DRAW, (uint16_t)d->kind, d, sizeof *d);
    if (!off) return;
    InterpDraw *packet = (InterpDraw *)(void *)(f->arena + off);
    packet->temporal = (f->temporal_frame >= 0) ? g_temporal_exec : (DvrTemporalTag){0};
    Node *n = ip_node_new(f, REC_DRAW, off);
    for (int i = 0; i < 3; i++) {
        const InterpUnit *u = &d->unit[i];
        if (u->mode == INTERP_UNIT_RTT) ip_node_read(f, n, u->surf);
        else if (!f->scene && (u->mode == INTERP_UNIT_TEX2D || u->mode == INTERP_UNIT_CUBE)) ip_tref_add(f, u->tex);
        if (!f->scene && u->mode == INTERP_UNIT_CUBE && u->pair == INTERP_PAIR_TEX) ip_tref_add(f, u->pair_tex);
        /* the surface a cube unit leaves bound in 2D: replayed bound to its twin at this version */
        if (u->mode == INTERP_UNIT_CUBE && u->pair == INTERP_PAIR_RTT) ip_node_read(f, n, u->pair_surf);
    }
    /* a written attachment: blends / tests against what it held (load). A colour attachment masked off is a read
       of its current version (conservative). The depth / stencil attachment is a dependency only when the draw
       tests or writes it: with both tests off (and so no depth / stencil writes) nothing of it reaches the
       output - no node read, and the replay binds the colour twin alone (render_replay_draw) */
    if (ip_surf_ok(f, d->surf_c)) { if (cw) ip_node_write(f, n, d->surf_c, 1); else ip_node_read(f, n, d->surf_c); }
    if (ip_surf_ok(f, d->surf_d)) { if (dw) ip_node_write(f, n, d->surf_d, 1); else if (dr) ip_node_read(f, n, d->surf_d); }
    f->draws++;
    if (d->kind == INTERP_DRAW_EXT) f->ext_draws++;
    g_perf.draws_captured++;
}

/* ================================================================== submissions */

static void ip_perf_fallback(InterpFallback why) {
    if ((unsigned)why < INTERP_FB_COUNT) g_perf.fallback[why]++;
}

__attribute__((noinline)) void interp_submission_abort(void) {
    if (!g_cap_on) return;
    render_cap_end();   /* closes the GL error window (the frame is dropped anyway) */
    g_cap_on = 0;
    if (g_build >= 0) {
        if(g_fr[g_build].scene){
            scene_resource_mark_created();
            dvr_capture_abort(&g_scene_slots,g_build);
            g_scene_skipped++;
        }
        ip_frame_clear(&g_fr[g_build]);
    }
    g_build = -1;
    g_perf.aborted++;
}

static void ip_submission_begin_slot(uint32_t submission_id,int b,int scene) {
    Frame *f = &g_fr[b];
    ip_frame_clear(f);
    dvr_replay_range_reset(&g_capture_ranges);
    f->capture_epoch=g_capture_epoch==UINT64_MAX?0:++g_capture_epoch;
    f->observers=0;
    f->state = FR_BUILDING;
    f->scene=scene;
    /* Time individual hot capture operations only on one tick per 120.
       The ordinary capture_ms window includes native rendering, so it
       cannot by itself identify capture overhead. */
    f->scene_profile=scene&&submission_id%120u==0;
    f->scene_resource_ns=f->scene_stage_ns=0;
    if(scene)f->scene_info.world_epoch=scene_epoch();
    f->submission_id = submission_id;
    f->cfg_gen = interp_cfg_gen();
    f->inval_gen = interp_inval_gen();
    f->t_begin = ip_now_ns();
    g_build = b;
    g_cap_on = 1;
    g_perf.submissions++;
    render_cap_entry();   /* inherited targets and logical state */
}
__attribute__((noinline)) void interp_submission_begin(uint32_t submission_id) {
    ip_cfg_load();
    if (!g_enabled || g_replaying || dvr_scene_producer_enabled()) return;
    if (g_cap_on) interp_submission_abort();
    int b=0;
    while (b==g_curr || b==g_prev)b++;
    ip_submission_begin_slot(submission_id,b,0);
}
int dvr_scene_capture_begin(uint32_t submission_id,long platform_frame,int32_t area) {
    ip_cfg_load();
    if(!dvr_scene_producer_enabled()||g_replaying)return 0;
    if(g_cap_on)interp_submission_abort();
    if(area>=0&&area!=g_scene_last_area){
        if(g_scene_last_area>=0)dvr_scene_capture_discontinuity();
        g_scene_last_area=area;
    }
    int b=dvr_capture_reserve(&g_scene_slots);
    if(b<0){g_scene_skipped++;return 0;}
    ip_submission_begin_slot(submission_id,b,1);
    interp_temporal_capture_begin(platform_frame,area);
    return 1;
}

/* exact dependency closure of the top output (see interp.h) */
static __attribute__((noinline)) void ip_closure(Frame *f, uintptr_t top_display, uintptr_t right_display,uintptr_t bottom_display) {
    f->out_node = -1;
    f->right_out_node = -1;
    f->bottom_out_node=-1;
    for (uint32_t i = f->nnode; i-- > 0;) {
        const Node *n = &f->node[i];
        if (n->type != REC_BLIT || !n->nw) continue;
        const Surf *s = &f->surf[n->w[0].surf];
        if (!s->d.display) continue;
        if (f->out_node < 0 && s->d.addr == top_display) {
            f->out_node = (int32_t)i; f->out_surf = n->w[0].surf;
        }
        if (right_display && f->right_out_node < 0 && s->d.addr == right_display) {
            f->right_out_node = (int32_t)i; f->right_out_surf = n->w[0].surf;
        }
        if(bottom_display && f->bottom_out_node<0 && s->d.addr==bottom_display){
            f->bottom_out_node=(int32_t)i;f->bottom_out_surf=n->w[0].surf;
        }
        if (f->out_node >= 0 && (!right_display || f->right_out_node >= 0) &&
            (!bottom_display||f->bottom_out_node>=0)) break;
    }
    if (f->out_node < 0 || (right_display && (f->right_out_node < 0 || f->right_out_surf == f->out_surf))) {
        f->eligible = 0; f->why = INTERP_FB_NO_OUTPUT; return;
    }
    /* needed (surface, version) bitmap: versions 0 .. surf.ver of every surface */
    uint32_t total = 0;
    for (uint32_t i = 0; i < f->nsurf; i++) { f->surf[i].need_base = total; total += f->surf[i].ver + 1; f->surf[i].used = 0; }
    uint8_t *need = calloc(total ? total : 1, 1);
    if (!need) abort();
#define NEED(s, v) need[f->surf[s].need_base + (v)]
    for (uint32_t i = 0; i < f->nnode; i++) f->node[i].keep = f->node[i].eye_mask = 0;
    int32_t last = f->right_out_node > f->out_node ? f->right_out_node : f->out_node;
    if(f->bottom_out_node>last)last=f->bottom_out_node;
    for (int32_t i = last; i >= 0; i--) {
        Node *n = &f->node[i];
        uint8_t eyes=(i==f->out_node?1:0)|(i==f->right_out_node?2:0)|(i==f->bottom_out_node?4:0);
        for (int k = 0; k < n->nw; k++) eyes |= NEED(n->w[k].surf,n->w[k].ver);
        if (!eyes) continue;
        n->keep = 1;
        n->eye_mask=eyes;
        for (int k = 0; k < n->nw; k++) {
            f->surf[n->w[k].surf].used = 1;
            if (n->w[k].load) NEED(n->w[k].surf, n->w[k].ver - 1) |= eyes;
        }
        for (int k = 0; k < n->nr; k++) {
            f->surf[n->r[k].surf].used = 1;
            NEED(n->r[k].surf, n->r[k].ver) |= eyes;
        }
    }
    f->eligible = 1;
    for (uint32_t s = 0; s < f->nsurf; s++) {
        Surf *sf = &f->surf[s];
        sf->need0 = NEED(s, 0) && sf->used;
        if (!sf->need0) continue;
        if (sf->seed) { f->seeds_needed++; continue; }
        f->eligible = 0;
        f->why = INTERP_FB_UNCAPTURED_DEP;
    }
#undef NEED
    free(need);
    for (uint32_t i = 0; i < f->nnode; i++) {
        if (!f->node[i].keep) continue;
        f->kept++;
        if (f->node[i].type != REC_DRAW) continue;
        f->kept_draws++;
        if (ip_rec_hdr(f, f->node[i].rec)->kind == INTERP_DRAW_EXT) f->kept_ext_draws++;
    }
}

static int scene_prepare_bracket(Frame *f,const Frame *p);
static void scene_classify_optical(Frame *f);
static int scene_finish_surfaces(Frame *f) {
    if(f->nsurf>f->scene_surface_cap){
        f->scene_surfaces=xrealloc(f->scene_surfaces,f->nsurf*sizeof *f->scene_surfaces);
        f->scene_surface_cap=f->nsurf;
    }
    for(uint32_t i=0;i<f->nsurf;i++){
        Surf *s=&f->surf[i];
        DvrSceneSurface *d=&f->scene_surfaces[i];
        *d=(DvrSceneSurface){.d=s->d,.seed_resource=DVR_SCENE_NO_RESOURCE,
            .final_version=0,.used=s->used};
        if(s->need0){
            DvrSceneResource r={.type=DVR_SCENE_RESOURCE_SEED};
            if(!s->seed || !render_scene_seed_desc(s->seed,&r.texture) ||
                g_scene_resource_serial==UINT64_MAX)return 0;
            r.producer_id=s->d.addr;r.lifetime=r.version=++g_scene_resource_serial;
            d->seed_resource=scene_frame_resource(f,&r,DVR_SCENE_NO_RESOURCE);
            if(d->seed_resource==DVR_SCENE_NO_RESOURCE)return 0;
        }
    }
    for(uint32_t i=0;i<f->nnode;i++){
        const Node *n=&f->node[i];
        if(!n->keep)continue;
        for(unsigned k=0;k<n->nw;k++){
            DvrSceneSurface *s=&f->scene_surfaces[n->w[k].surf];
            s->eye_mask|=n->eye_mask;
            s->final_version=n->w[k].ver;
        }
        for(unsigned k=0;k<n->nr;k++)f->scene_surfaces[n->r[k].surf].eye_mask|=n->eye_mask;
    }
    return 1;
}
static int scene_has_bottom_transfer(const Frame *f,uintptr_t bottom) {
    if(!bottom)return 0;
    for(uint32_t i=f->nnode;i-- >0;){
        const Node *n=&f->node[i];
        if(n->type==REC_BLIT&&n->nw&&f->surf[n->w[0].surf].d.display&&
           f->surf[n->w[0].surf].d.addr==bottom)return 1;
    }
    return 0;
}
static int scene_publish(Frame *f,int b) {
    int pslot=g_scene_slots.current;
    Frame *p=pslot>=0?&g_fr[pslot]:NULL;
    int adjacent=p&&p->scene_info.world_epoch==f->scene_info.world_epoch&&
        p->scene_info.tick!=UINT64_MAX&&p->scene_info.tick+1==f->scene_info.tick&&
        p->scene_info.tick_complete_qpc<f->scene_info.tick_complete_qpc&&
        p->scene_info.qpc_hz==f->scene_info.qpc_hz&&p->scene_info.area==f->scene_info.area&&
        p->cfg_gen==f->cfg_gen&&p->inval_gen==f->inval_gen;
    if(adjacent)scene_prepare_bracket(f,p);
    else f->scene_info.flags|=DVR_SCENE_DISCONTINUITY;
    if(p && p->scene_info.world_epoch==f->scene_info.world_epoch &&
       (f->scene_info.tick<=p->scene_info.tick ||
        f->scene_info.tick_complete_qpc<=p->scene_info.tick_complete_qpc))return 0;
    if(g_scene_sequence==UINT64_MAX)return 0;
    f->scene_info.scene_sequence=g_scene_sequence+1;
    if(!dvr_capture_publish(&g_scene_slots,b,adjacent))return 0;
    g_scene_sequence++;
    g_scene_published++;
    return 1;
}
static __attribute__((noinline)) int ip_submission_seal(uintptr_t top_display, uintptr_t right_display,
                                                       uintptr_t bottom_display,const DvrScenePacketInfo *scene_info) {
    Frame *f = ip_building();
    if (!f) return 0;
    if(f->scene){
        if(!scene_info || !scene_info->tick || !scene_info->qpc_hz ||
            !scene_info->tick_input_qpc ||
            scene_info->tick_complete_qpc<scene_info->tick_input_qpc ||
            scene_info->area<0 || scene_info->area!=f->temporal_area){
            interp_submission_abort();return 0;
        }
        uint64_t epoch=f->scene_info.world_epoch;
        f->scene_info=*scene_info;
        f->scene_info.world_epoch=epoch;
        f->scene_info.bottom_resource=DVR_SCENE_NO_RESOURCE;
        if(!f->failed&&bottom_display&&!scene_has_bottom_transfer(f,bottom_display)){
            uint64_t start=f->scene_profile?ip_now_ns():0;
            f->scene_info.bottom_resource=render_scene_bottom_resource(bottom_display,scene_info->tick);
            if(f->scene_profile)f->scene_resource_ns+=ip_now_ns()-start;
            if(f->scene_info.bottom_resource==DVR_SCENE_NO_RESOURCE && scene_info->panel_bottom)
                interp_cap_fail(INTERP_FB_MISSING_RESOURCE);
        }
    }
    uint64_t t0 = ip_now_ns();
    f->capture_ns=t0-f->t_begin;
    f->range_requests=g_capture_ranges.requests;f->range_hits=g_capture_ranges.hits;
    f->range_reused=g_capture_ranges.reused_bytes;f->range_copied=g_capture_ranges.copied_bytes;
    render_cap_end();   /* a GL error the submission left pending: the canonical output is not what was captured */
    g_cap_on = 0;
    g_perf.submit_ns += t0 - f->t_begin;
    if (t0 - f->t_begin > g_perf.submit_ns_max) g_perf.submit_ns_max = t0 - f->t_begin;
    ip_ring_put(INTERP_PCT_SUBMIT, t0 - f->t_begin);
    if (f->failed) {
        f->eligible = 0;
    } else if (interp_cfg_gen() != f->cfg_gen) {
        f->eligible = 0; f->why = INTERP_FB_CFG_GEN;
    } else if (interp_inval_gen() != f->inval_gen) {
        f->eligible = 0; f->why = INTERP_FB_INVAL_GEN;   /* invalidated while it was captured */
    } else {
        ip_closure(f, top_display, right_display,bottom_display);
    }
    uint64_t t_upload=ip_now_ns();f->closure_ns=t_upload-t0;
    /* the staged vertices / indices into the frame's own buffers */
    if (!f->scene && f->eligible && (!render_replay_upload(0, f->vst, f->vlen, &f->vbo, &f->vbo_cap) ||
                        !render_replay_upload(1, f->ist, f->ilen, &f->ibo, &f->ibo_cap))) {
        f->eligible = 0;
        f->why = INTERP_FB_MISSING_RESOURCE;
    }
    f->upload_ns=ip_now_ns()-t_upload;
    if(f->scene){
        /* The renderer owns its private VBO/IBO. Only immutable CPU staging
           bytes and immutable shared texture/seed versions cross threads. */
        scene_resource_mark_created();
        if(f->eligible && (f->scene_info.world_epoch!=scene_epoch() ||
           !scene_finish_surfaces(f))) {
            f->eligible=0;f->why=INTERP_FB_MISSING_RESOURCE;
        }
        if(f->eligible){
            f->scene_info.cfg_gen=f->cfg_gen;f->scene_info.inval_gen=f->inval_gen;
            f->scene_info.node_count=f->nnode;f->scene_info.surface_count=f->nsurf;
            f->scene_info.left_output=f->out_surf;f->scene_info.right_output=f->right_out_surf;
            f->scene_info.bottom_output=f->bottom_out_surf;
            f->scene_info.flags=DVR_SCENE_COMPLETE|DVR_SCENE_ELIGIBLE|
                (f->scene_info.camera.valid?DVR_SCENE_CAMERA_VALID:0)|
                (f->scene_info.panel_enabled?DVR_SCENE_PANEL_VALID:0)|
                ((f->bottom_out_surf>=0||f->scene_info.bottom_resource!=DVR_SCENE_NO_RESOURCE)?DVR_SCENE_BOTTOM_VALID:0);
            scene_classify_optical(f);
            ip_gl_load();
            if(!igl_fence_sync||!SDL_GL_GetCurrentContext()||!glFlush||
               !(f->scene_fence=igl_fence_sync(IGL_SYNC_GPU_COMMANDS_COMPLETE,0))){
                f->eligible=0;f->why=INTERP_FB_MISSING_RESOURCE;
            }else glFlush(); /* submit the fence to the shared context; never wait */
        }
    }
    if(f->temporal_frame>=0&&!f->scene){
        /* Exact versioned dependencies; conservative unknown external
           consumers remain unknown, even if the output closure prunes a node. */
        int complete=f->eligible&&f->nsurf<=128&&f->nnode<=2048&&f->observers<=256;
        fprintf(stderr,"DVR_TEMPORAL_DEP: pair=%u frame=%ld area=%d surfaces=%u nodes=%u left=%d right=%d observers=%u complete=%d external_unknown=1\n",
            f->submission_id,f->temporal_frame,f->temporal_area,f->nsurf,f->nnode,f->out_node,f->right_out_node,f->observers,complete);
        if(complete){
            for(unsigned i=0;i<f->nsurf;i++){
                const Surf *s=&f->surf[i];
                fprintf(stderr,"DVR_TEMPORAL_SURF: pair=%u id=%u addr=%llx ver=%u size=%d/%d/%d fmt=%d scale=%d depth=%u display=%u seed=%u\n",
                    f->submission_id,i,(unsigned long long)s->d.addr,s->ver,s->d.w,s->d.h,s->d.ph,s->d.fmt,s->d.scale,s->d.depth,s->d.display,s->need0);
            }
            for(unsigned i=0;i<f->nnode;i++){
                const Node *n=&f->node[i];
                fprintf(stderr,"DVR_TEMPORAL_NODE: pair=%u id=%u type=%u keep=%u eyes=%u writes=",f->submission_id,i,n->type,n->keep,n->eye_mask);
                for(unsigned k=0;k<n->nw;k++)fprintf(stderr,"%s%d:%u:%u",k?",":"",n->w[k].surf,n->w[k].ver,n->w[k].load);
                fputs(" reads=",stderr);
                for(unsigned k=0;k<n->nr;k++)fprintf(stderr,"%s%d:%u",k?",":"",n->r[k].surf,n->r[k].ver);
                fputc('\n',stderr);
            }
        }
    }
    if (f->eligible) {
        g_perf.eligible++;
        g_perf.nodes_kept += f->kept;
        g_perf.nodes_pruned += f->nnode - f->kept;
    } else {
        ip_perf_fallback(f->why);
    }
    f->state = FR_SEALED;
    if (f->alen > g_perf.arena_bytes_max) g_perf.arena_bytes_max = f->alen;
    if (f->vlen > g_perf.vtx_bytes_max) g_perf.vtx_bytes_max = f->vlen;
    if (f->ilen > g_perf.idx_bytes_max) g_perf.idx_bytes_max = f->ilen;
    int result=f->eligible;
    if(f->scene){
        int b=g_build;
        if(result)result=scene_publish(f,b);
        if(!result){
            dvr_capture_abort(&g_scene_slots,b);
            g_scene_skipped++;
        }
        if(f->scene_profile)
            fprintf(stderr,"DVR_SCENE_PROFILE: tick=%llu ok=%d native_capture_ms=%.3f resource_ms=%.3f stage_copy_ms=%.3f closure_ms=%.3f seal_ms=%.3f range_requests=%llu range_hits=%llu range_reused=%llu range_copied=%llu\n",
                (unsigned long long)f->scene_info.tick,result,f->capture_ns/1e6,
                f->scene_resource_ns/1e6,f->scene_stage_ns/1e6,f->closure_ns/1e6,(ip_now_ns()-t0)/1e6,
                (unsigned long long)f->range_requests,(unsigned long long)f->range_hits,
                (unsigned long long)f->range_reused,(unsigned long long)f->range_copied);
        /* Only the producer reclaims unpublished/unleased slots. A slot
           retired by the consumer is eligible for reclamation next tick. */
        if(g_scene_published<=2||g_scene_published%120==0||(!result&&g_scene_skipped<=8))
            fprintf(stderr,"DVR_SCENE_PRODUCER: tick=%llu published=%llu skipped=%llu ok=%d why=%s nodes=%u kept=%u resources=%u bytes=%zu/%zu/%zu cache_bytes=%zu hits=%llu misses=%llu moving_eyes=%u capture_ms=%.3f\n",
                (unsigned long long)f->scene_info.tick,(unsigned long long)g_scene_published,
                (unsigned long long)g_scene_skipped,result,interp_fallback_name(f->why),
                f->nnode,f->kept,f->scene_resource_count,f->alen,f->vlen,f->ilen,g_scene_cache_bytes,
                (unsigned long long)g_scene_cache_hits,(unsigned long long)g_scene_cache_misses,
                f->scene_moving_eyes,f->capture_ns/1e6);
        for(int i=0;i<DVR_CAPTURE_SLOT_COUNT;i++)
            if(g_fr[i].scene&&!dvr_capture_slot_live(&g_scene_slots,i))ip_frame_clear(&g_fr[i]);
    }else{
        /* Legacy synchronous diagnostic rotation. */
        if(g_prev>=0)ip_frame_clear(&g_fr[g_prev]);
        g_prev=g_curr;g_curr=g_build;
    }
    g_build = -1;
    g_perf.sealed++;
    ip_retire_process();
    uint64_t t1 = ip_now_ns();
    g_perf.seal_ns += t1 - t0;
    if (t1 - t0 > g_perf.seal_ns_max) g_perf.seal_ns_max = t1 - t0;
    ip_ring_put(INTERP_PCT_SEAL, t1 - t0);
    return result;
}

int interp_submission_seal(uintptr_t top_display) { return ip_submission_seal(top_display,0,0,NULL); }

int interp_submission_seal_pair(uintptr_t left_display, uintptr_t right_display) {
    if (!left_display || !right_display || left_display == right_display) {
        interp_submission_abort();
        return 0;
    }
    return ip_submission_seal(left_display,right_display,0,NULL);
}
int dvr_scene_capture_seal(uintptr_t left,uintptr_t right,uintptr_t bottom,const DvrScenePacketInfo *info) {
    if(!dvr_scene_capturing())return 0;
    if(!left||!right||left==right){interp_submission_abort();return 0;}
    return ip_submission_seal(left,right,bottom,info);
}
uint64_t dvr_scene_last_published_sequence(void) {return g_scene_sequence;}

int dvr_scene_try_acquire(DvrSceneLease *out) {
    if(!out||out->current||out->previous)return 0;
    DvrCaptureLease l=DVR_CAPTURE_LEASE_INIT;
    if(!dvr_capture_acquire(&g_scene_slots,&l))return 0;
    out->token=l;
    out->previous=l.previous>=0?&g_fr[l.previous]:NULL;
    out->current=&g_fr[l.current];
    if(!dvr_scene_packet_admissible(out->current)){
        dvr_scene_release(out);return 0;
    }
    return 1;
}
void dvr_scene_release(DvrSceneLease *lease) {
    if(!lease||!lease->current)return;
    dvr_capture_release(&g_scene_slots,&lease->token);
    lease->current=lease->previous=NULL;
}
const DvrScenePacketInfo *dvr_scene_packet_info(const DvrScenePacket *packet) {
    return packet&&packet->scene&&packet->state==FR_SEALED?&packet->scene_info:NULL;
}
int dvr_scene_packet_view(const DvrScenePacket *f,DvrScenePacketView *out) {
    if(!out||!dvr_scene_packet_info(f))return 0;
    *out=(DvrScenePacketView){f->arena,f->vst,f->ist,f->alen,f->vlen,f->ilen,
        f->node,f->scene_surfaces,f->scene_resources,f->nnode,f->nsurf,f->scene_resource_count};
    return 1;
}
int dvr_scene_draw_resources(const DvrScenePacket *f,uint32_t i,DvrSceneDrawResources *out) {
    if(!out||!dvr_scene_packet_info(f)||i>=f->nnode||f->node[i].type!=REC_DRAW||
       i>=f->scene_draw_cap)return 0;
    *out=f->scene_draws[i];return 1;
}
int dvr_scene_packet_ready(const DvrScenePacket *f) {
    if(!dvr_scene_packet_info(f)||!f->scene_fence||!igl_client_wait_sync)return 0;
    GLenum r=igl_client_wait_sync(f->scene_fence,0,0);
    return r==IGL_ALREADY_SIGNALED||r==IGL_CONDITION_SATISFIED;
}
int dvr_scene_packet_admissible(const DvrScenePacket *f) {
    const DvrScenePacketInfo *i=dvr_scene_packet_info(f);
    return i&&(i->flags&(DVR_SCENE_COMPLETE|DVR_SCENE_ELIGIBLE))==(DVR_SCENE_COMPLETE|DVR_SCENE_ELIGIBLE)&&
        i->world_epoch==scene_epoch()&&i->cfg_gen==interp_cfg_gen();
}
static void scene_sample_endpoint(const Frame *f,uint64_t target,DvrSceneSample *out) {
    const DvrScenePacketInfo *i=&f->scene_info;
    *out=(DvrSceneSample){NULL,f,i->world_epoch,i->tick_complete_qpc,i->tick,i->tick,1.f,
        target==i->tick_complete_qpc?DVR_SCENE_ENDPOINT:DVR_SCENE_HELD_WORLD};
}
int dvr_scene_sample(const DvrSceneLease *lease,uint64_t target,DvrSceneSample *out) {
    if(!lease||!out||!dvr_scene_packet_admissible(lease->current))return 0;
    const Frame *c=lease->current,*p=lease->previous;
    uint64_t end=c->scene_info.tick_complete_qpc;
    if(target>=end||!dvr_scene_packet_admissible(p)){
        scene_sample_endpoint(c,target,out);return 1;
    }
    uint64_t start=p->scene_info.tick_complete_qpc;
    if(target<=start||c->scene_pair_previous!=p->scene_info.scene_sequence||
       c->scene_moving_eyes!=3||start>=end){
        scene_sample_endpoint(p,target,out);return 1;
    }
    float alpha=(float)((double)(target-start)/(double)(end-start));
    *out=(DvrSceneSample){p,c,c->scene_info.world_epoch,target,p->scene_info.tick,
        c->scene_info.tick,alpha,DVR_SCENE_INTERPOLATED};
    return 1;
}
int dvr_scene_sample_draw(const DvrSceneSample *sample,uint32_t i,float out_affine[12],uint32_t *flags) {
    if(!sample||!flags||!sample->current||i>=sample->current->nnode||
       sample->current->node[i].type!=REC_DRAW)return 0;
    *flags=DVR_SCENE_DRAW_DISCRETE;
    const Frame *f=sample->current;
    if(sample->mode!=DVR_SCENE_INTERPOLATED)return 1;
    if(!sample->previous||f->scene_pair_previous!=sample->previous->scene_info.scene_sequence||
       i>=f->scene_pair_cap||!f->scene_pairs[i].valid){
        return 1; /* discrete current endpoint for unmatched draws */
    }
    if(!out_affine||!dvr_rigid_eval_rt64(&f->scene_pairs[i],sample->alpha,out_affine))return 0;
    *flags=DVR_SCENE_DRAW_AFFINE;return 1;
}

void interp_reset(void) {
    interp_submission_abort();
    dvr_scene_capture_discontinuity();
    (void)dvr_capture_withdraw(&g_scene_slots);
    for (int i = 0; i < DVR_CAPTURE_SLOT_COUNT; i++) {
        Frame *f = &g_fr[i];
        if(dvr_capture_slot_live(&g_scene_slots,i))continue;
        ip_frame_clear(f);   /* stamps what it names with its last replay's fence point */
        /* frame-owned buffers: a replay of this frame may still be reading them */
        ip_retire(RET_BUF, f->vbo);
        ip_retire(RET_BUF, f->ibo);
        f->vbo = f->ibo = 0;
        f->vbo_cap = f->ibo_cap = 0;
    }
    g_curr = g_prev = g_build = -1;
    g_out_tex = 0;
    ip_retire_process();
}

int interp_dvr_classes(InterpDvrClasses *out) {
    if (!out) return 0;
    memset(out, 0, sizeof *out);
    const Frame *f = g_curr >= 0 ? &g_fr[g_curr] : NULL;
    if (!f || f->state != FR_SEALED || !f->eligible || f->out_node < 0) return 0;
    InterpBlit blit;
    memcpy(&blit, f->arena + f->node[f->out_node].rec, sizeof blit);
    int top = blit.src;
    if (top < 0 || (uint32_t)top >= f->nsurf) return 0;
    out->top_width = (uint32_t)f->surf[top].d.w;
    out->top_height = (uint32_t)f->surf[top].d.h;
    for (uint32_t i = 0; i < f->nnode; ++i) {
        const Node *n = &f->node[i];
        if (!n->keep || n->type != REC_DRAW) continue;
        InterpDraw d;
        memcpy(&d, f->arena + n->rec, sizeof d);
        int prog = render_replay_program_id(&d, f->arena);
        int direct = d.surf_c == top;
        if (prog == RPROG_FONT_RECT) { ++out->layout; out->direct_layout += direct; }
        else if (prog == RPROG_H3D_DEFAULT) { ++out->world; out->direct_world += direct; }
        else { ++out->other; out->direct_other += direct; }
    }
    return 1;
}

/* ================================================================== replay */

static uintptr_t *g_twins; static size_t g_captwins;
static GLuint g_tq[2]; static int g_tq_pending[2], g_tq_next;

static __attribute__((noinline)) void ip_gpu_timer_poll(void) {
    if (!igl_gen_queries) return;
    for (int i = 0; i < 2; i++) {
        if (!g_tq_pending[i]) continue;
        GLuint avail = 0;
        igl_get_query_objectuiv(g_tq[i], IGL_QUERY_RESULT_AVAILABLE, &avail);
        if (!avail) continue;
        uint64_t ns = 0;
        igl_get_query_objectui64v(g_tq[i], IGL_QUERY_RESULT, &ns);
        g_perf.gpu_ns += ns;
        g_perf.gpu_samples++;
        ip_ring_put(INTERP_PCT_GPU, ns);
        g_tq_pending[i] = 0;
    }
}

static InterpStatus ip_replay_fail(InterpFallback r, InterpFallback *why) {
    g_perf.fallbacks++;
    ip_perf_fallback(r);
    g_out_tex = 0;
    if (why) *why = r;
    return INTERP_CANONICAL;
}

static InterpFallback ip_gens_check(const Frame *f) {
    if (interp_cfg_gen() != f->cfg_gen) return INTERP_FB_CFG_GEN;
    if (interp_inval_gen() != f->inval_gen) return INTERP_FB_INVAL_GEN;
    return INTERP_FB_NONE;
}

/* The top display is produced by its last complete transfer. Extract
   only terminal layout writes on that transfer's source. A later
   dependency on those writes, or a later non-layout write, makes the
   split ambiguous and rejects the entire diagnostic output. */
static int g_dvr_split;
static unsigned g_dvr_hud_tex;
static const float *g_dvr_eye_clip;
static InterpDvrOutput g_dvr_output;
typedef struct { int32_t source; uint32_t transfer, first, count; } DvrHudPlan;
static int ip_dvr_hud_plan(const Frame *f, DvrHudPlan *p) {
    *p = (DvrHudPlan){ .source = -1, .first = UINT32_MAX };
    for (uint32_t i = 0; i < f->nnode; ++i) {
        const Node *n = &f->node[i];
        if (!n->keep) continue;
        if (n->type == REC_BLIT) {
            InterpBlit b; memcpy(&b, f->arena + n->rec, sizeof b);
            if (b.dst == f->out_surf && b.full_dst && b.kind == INTERP_BLIT_TRANSFER) {
                p->source = b.src; p->transfer = i;
            }
        }
    }
    if (p->source < 0 || (uint32_t)p->source >= f->nsurf) return 0;
    const InterpSurfDesc *sd = &f->surf[p->source].d;
    InterpBlit final; memcpy(&final, f->arena + f->node[p->transfer].rec, sizeof final);
    if (final.s[0] || final.s[1] || final.s[2] != sd->w*sd->scale ||
        final.s[3] != sd->ph*sd->scale) return 0;
    for (uint32_t i = 0; i < f->nnode; ++i) {
        const Node *n = &f->node[i];
        if (!n->keep) continue;
        int writes = 0, reads = 0, out_writes = 0;
        for (unsigned k = 0; k < n->nw; ++k) {
            writes |= n->w[k].surf == p->source;
            out_writes |= n->w[k].surf == f->out_surf;
        }
        for (unsigned k = 0; k < n->nr; ++k) reads |= n->r[k].surf == p->source;
        if (i > p->transfer && out_writes) return 0;
        if (i == p->transfer) continue;
        if (i < p->transfer && writes && n->type == REC_DRAW) {
            InterpDraw d; memcpy(&d, f->arena + n->rec, sizeof d);
            int cls = render_dvr_hud_class(&d, f->arena);
            if (cls < 0) return 0;
            if (cls == 1 && d.surf_c == p->source && !reads) {
                if (p->first == UINT32_MAX) p->first = i;
                ++p->count;
                continue;
            }
        }
        if (p->first != UINT32_MAX && (reads || writes)) return 0;
    }
    return 1;
}

/* All direct H3D draws must use one coherent captured camera for the
   initial stereo integration. Other pass matrices remain untouched. */
static int ip_dvr_camera(const Frame *f, int top, InterpDvrCamera *out) {
    InterpDvrCamera cam = {0};
    if (top < 0 || (uint32_t)top >= f->nsurf) return 0;
    cam.raw_w = f->surf[top].d.w; cam.raw_h = f->surf[top].d.ph;
    for (uint32_t i=0; i<f->nnode; ++i) {
        const Node *n=&f->node[i];
        if (!n->keep || n->type!=REC_DRAW) continue;
        InterpDraw d; memcpy(&d,f->arena+n->rec,sizeof d);
        if (d.surf_c != top || render_replay_program_id(&d,f->arena)!=RPROG_H3D_DEFAULT) continue;
        float v[12], p[16];
        if (!render_dvr_camera_read(&d,f->arena,v,p)) return 0;
        if (!cam.draws) { memcpy(cam.view,v,sizeof v); memcpy(cam.projection,p,sizeof p); }
        else if (memcmp(cam.view,v,sizeof v) || memcmp(cam.projection,p,sizeof p)) return 0;
        ++cam.draws;
    }
    if (!cam.draws) return 0;
    *out=cam;
    return 1;
}
int interp_dvr_source_camera(InterpDvrCamera *out) {
    const Frame *f=g_curr>=0?&g_fr[g_curr]:NULL;
    if (!out || !f || f->state!=FR_SEALED || !f->eligible || ip_gens_check(f) || f->out_node<0) return 0;
    InterpBlit b; memcpy(&b,f->arena+f->node[f->out_node].rec,sizeof b);
    return ip_dvr_camera(f,b.src,out);
}

__attribute__((noinline)) InterpStatus interp_replay_frame(float alpha, int out_w, int out_h, InterpFallback *why) {
    ip_cfg_load();
    uint64_t t0 = ip_now_ns();
    g_perf.replays++;
    g_out_tex = 0;   /* nothing is published until the final check below */
    if (why) *why = INTERP_FB_NONE;
    if (!g_enabled) return ip_replay_fail(INTERP_FB_DISABLED, why);
    if (g_replaying || g_cap_on) return ip_replay_fail(INTERP_FB_REENTRANT, why);
    if (!(alpha == 1.0f)) return ip_replay_fail(INTERP_FB_ALPHA, why);
    Frame *f = g_curr >= 0 ? &g_fr[g_curr] : NULL;
    if (!f || f->state != FR_SEALED) return ip_replay_fail(INTERP_FB_NO_FRAME, why);
    if (!f->eligible) return ip_replay_fail(f->why ? f->why : INTERP_FB_NO_FRAME, why);
    InterpFallback g = ip_gens_check(f);
    if (g) return ip_replay_fail(g, why);
    DvrHudPlan hud_plan;
    uintptr_t hud = 0;
    if (g_dvr_split && (f->right_out_node >= 0 || !ip_dvr_hud_plan(f, &hud_plan)))
        return ip_replay_fail(INTERP_FB_UNCAPTURED_DRAW, why);
    InterpDvrCamera camera = {0};
    if (g_dvr_eye_clip && (!g_dvr_split || !ip_dvr_camera(f,hud_plan.source,&camera)))
        return ip_replay_fail(INTERP_FB_UNCAPTURED_DRAW, why);
    if (!render_replay_begin()) return ip_replay_fail(INTERP_FB_NO_GL, why);
    g_replaying = 1;
    ip_gl_load();
    ip_gpu_timer_poll();
    int tq = -1;
    GLint tq_active = 0;   /* another GL user's GL_TIME_ELAPSED query in progress: this replay is not timed (a Begin
                              would fail - an error the replay would be judged by - and the End would end theirs) */
    if (igl_gen_queries && !g_tq_pending[g_tq_next])
        igl_get_queryiv(IGL_TIME_ELAPSED, 0x8865 /* GL_CURRENT_QUERY */, &tq_active);
    if (igl_gen_queries && !g_tq_pending[g_tq_next] && !tq_active) {
        if (!g_tq[g_tq_next]) igl_gen_queries(1, &g_tq[g_tq_next]);
        tq = g_tq_next;
        igl_begin_query(IGL_TIME_ELAPSED, g_tq[tq]);
    }
    InterpFallback r = INTERP_FB_NONE;
    if (f->nsurf > g_captwins) { g_captwins = f->nsurf * 2; g_twins = xrealloc(g_twins, g_captwins * sizeof *g_twins); }
    for (uint32_t s = 0; s < f->nsurf && !r; s++) {
        g_twins[s] = 0;
        if (!f->surf[s].used) continue;
        /* allocation, completeness and the seed copy: any failure is a whole-frame fallback */
        g_twins[s] = render_replay_twin(&f->surf[s].d, f->surf[s].need0 ? f->surf[s].seed : 0);
        if (!g_twins[s]) r = INTERP_FB_MISSING_RESOURCE;
    }
    if (g_dvr_split && !r && hud_plan.count) {
        hud = render_dvr_hud_begin(&f->surf[hud_plan.source].d);
        if (!hud) r = INTERP_FB_MISSING_RESOURCE;
    }
    uint32_t draws = 0, ext_draws = 0;
    for (uint32_t i = 0; i < f->nnode && !r; i++) {
        const Node *n = &f->node[i];
        if (!n->keep) continue;
        /* validated before every node: an invalidation mid-frame drops the WHOLE replay */
        IP_TEST_HOOK(g_node_hook, (int)i);
        if ((r = ip_gens_check(f)) != INTERP_FB_NONE) break;
        int ok = 0;
        switch (n->type) {
        case REC_DRAW: {
            InterpDraw d;
            memcpy(&d, f->arena + n->rec, sizeof d);
            if (g_dvr_split && i >= hud_plan.first && i < hud_plan.transfer &&
                d.surf_c == hud_plan.source && render_dvr_hud_class(&d, f->arena) == 1)
                ok = render_dvr_hud_draw(&d, f->arena, g_twins, f->vbo, f->ibo, hud);
            else if (g_dvr_eye_clip && d.surf_c == hud_plan.source &&
                     render_replay_program_id(&d,f->arena)==RPROG_H3D_DEFAULT)
                ok = render_dvr_world_draw(&d,f->arena,g_twins,f->vbo,f->ibo,g_dvr_eye_clip);
            else if(g_temporal_affines&&g_temporal_affines[i].use)
                ok=render_replay_affine_draw(&d,f->arena,g_twins,f->vbo,f->ibo,g_temporal_affines[i].matrix);
            else if(g_temporal_offsets && (g_temporal_offsets[i][0] || g_temporal_offsets[i][1] || g_temporal_offsets[i][2]))
                ok=render_replay_temporal_draw(&d,f->arena,g_twins,f->vbo,f->ibo,g_temporal_offsets[i]);
            else ok = render_replay_draw(&d, f->arena, g_twins, f->vbo, f->ibo);
            draws++;
            if (ok && d.kind == INTERP_DRAW_EXT) ext_draws++;
            break;
        }
        case REC_FILL: {
            InterpFill fl;
            memcpy(&fl, f->arena + n->rec, sizeof fl);
            ok = render_replay_fill(g_twins[fl.surf], &fl);
            break;
        }
        case REC_BLIT: {
            InterpBlit b;
            memcpy(&b, f->arena + n->rec, sizeof b);
            ok = render_replay_blit(&b, g_twins);
            break;
        }
        case REC_CLEAR: {
            InterpClear c;
            memcpy(&c, f->arena + n->rec, sizeof c);
            ok = render_replay_clear(g_twins[c.surf], &c);
            break;
        }
        default: break;
        }
        if (!ok) r = INTERP_FB_MISSING_RESOURCE;
    }
    if (!r) {
        render_replay_set_output(0, g_twins[f->out_surf]);
        render_replay_set_output(1, f->right_out_node >= 0 ? g_twins[f->right_out_surf] : 0);
        if (out_w > 0 && out_h > 0 && !render_replay_scanout(0, out_w, out_h)) r = INTERP_FB_MISSING_RESOURCE;
        if (!r && f->right_out_node >= 0 && out_w > 0 && out_h > 0 && !render_replay_scanout(1, out_w, out_h))
            r = INTERP_FB_MISSING_RESOURCE;
    }
    if (tq >= 0) {
        igl_end_query(IGL_TIME_ELAPSED);
        g_tq_pending[tq] = 1;
        g_tq_next ^= 1;
    }
    /* still under the render lock (render_replay_begin .. _end): a producer that changes renderer state and bumps a
       generation inside that lock (render_display_register / _unregister, render_set_scale...) either finished
       before the replay took the lock - the per-node checks saw it - or starts after the replay released it, by
       which time everything this replay read is final. So the bump-vs-write order INSIDE such a producer's critical
       section is unobservable here; the order matters only for lock-free readers, which is why producers still
       bump before they write (sequentially consistent). The check after the fence below covers the lock-free
       producers (h3d / fragment-lighting / fog registries) that may bump at any time. */
    if (!r) r = ip_gens_check(f);
    if (!render_replay_end() && !r) r = INTERP_FB_MISSING_RESOURCE;
    g_replaying = 0;
    /* last use: a fence point after every command of this replay. Queued objects a retained frame still
       names (it may be replayed again) wait for it; so do this frame's own texture references when it
       is dropped (ip_frame_clear) */
    uint64_t fence = ip_fence_mark();
    f->last_replay_fence = fence;
    ip_retire_stamp(NULL, fence);
    /* a loader / configuration change while the replay ran (after the per-node checks, during the scan-out
       or the fence): the output may mix old and new data - discard it */
    IP_TEST_HOOK(g_post_hook);
    if (!r) r = ip_gens_check(f);
    uint64_t dt = ip_now_ns() - t0;
    g_perf.replay_ns += dt;
    if (dt > g_perf.replay_ns_max) g_perf.replay_ns_max = dt;
    ip_ring_put(INTERP_PCT_REPLAY, dt);
    f->replayed_ext_draws = r ? 0 : ext_draws;
    if (r) return ip_replay_fail(r, why);
    g_out_tex = out_w > 0 && out_h > 0 ? render_replay_screen_tex(0) : 0;
    if (g_dvr_split) {
        g_dvr_hud_tex = render_dvr_hud_tex(hud);
        const InterpSurfDesc *sd=&f->surf[hud_plan.source].d;
        g_dvr_output=(InterpDvrOutput){g_out_tex,g_dvr_hud_tex,out_w,out_h,
            hud ? sd->w*sd->scale : 0,hud ? sd->ph*sd->scale : 0,camera.draws,hud_plan.count};
    }
    g_perf.replayed++;
    g_perf.draws_replayed += draws;
    return INTERP_REPLAYED;
}

int interp_replay_native_pair(unsigned tex[2], InterpFallback *why) {
    if (!tex) return 0;
    tex[0] = tex[1] = 0;
    Frame *f = g_curr >= 0 ? &g_fr[g_curr] : NULL;
    if (!f || f->state != FR_SEALED || f->right_out_node < 0) {
        if (why) *why = f && f->why ? f->why : INTERP_FB_NO_OUTPUT;
        return 0;
    }
    if (interp_replay_frame(1.0f, 0, 0, why) != INTERP_REPLAYED) return 0;
    unsigned l = render_replay_disp_tex(0), r = render_replay_disp_tex(1);
    if (!l || !r || l == r) { if (why) *why = INTERP_FB_NO_OUTPUT; return 0; }
    tex[0] = l; tex[1] = r;
    return 1;
}

/* Exact captured index bytes and vertex attributes, independent of their
 * allocation offsets. Compare only the indexed extent, including constants. */
#include "dvr_temporal_geometry.h"
static void ip_geometry_provenance(const InterpDraw *d,DvrGeometryProvenance *p,
                                  DvrImmutableSlice slices[1+RENDER_MAX_ATTRIBS]) {
    memset(p,0,sizeof *p);
    uint64_t bytes=(uint64_t)d->count*d->index_type;
    if(d->index_generation&&bytes<=UINT32_MAX){
        slices[0]=(DvrImmutableSlice){d->index_generation,0,d->ioff,(uint32_t)bytes,DVR_RANGE_INDEX};
        p->index=&slices[0];
        p->extrema=(DvrExactIndexExtrema){d->index_generation,0,d->count,d->index_min,d->index_max,d->index_type,1};
    }
    for(unsigned i=0;i<RENDER_MAX_ATTRIBS;i++)if(d->attr[i].enabled&&d->vertex_generation&&d->attr_extent[i]){
        slices[i+1]=(DvrImmutableSlice){d->vertex_generation,d->attr_source[i],d->attr[i].offset,d->attr_extent[i],DVR_RANGE_VERTEX};
        p->attr[i]=&slices[i+1];
    }
}
static int ip_temporal_geometry(const Frame *a,const InterpDraw *x,const Frame *b,const InterpDraw *y,InterpTemporalReport *report) {
    DvrCapturedGeometry ag={a->vst,a->ist,a->vlen,a->ilen},bg={b->vst,b->ist,b->vlen,b->ilen};
    DvrGeometryProvenance ap,bp;
    DvrImmutableSlice as[1+RENDER_MAX_ATTRIBS],bs[1+RENDER_MAX_ATTRIBS];
    ip_geometry_provenance(x,&ap,as);ip_geometry_provenance(y,&bp,bs);
    DvrGeometryWork work;
    int equal=dvr_temporal_geometry_equal_proven(&ag,x,&ap,&bg,y,&bp,&work);
    report->compare_requested+=work.vertex.requested;report->compare_actual+=work.vertex.compared;
    report->index_proven+=work.index_proven;report->vertex_proven+=work.vertex_proven;
    report->index_compared+=work.index_compared;report->index_scanned+=work.index_scanned;
    return equal;
}

/* Output association and dependency ownership are different. A shared
 * source's partial post-transfer clear conservatively retains versions
 * from the first eye for the second. For the offline motion probe only,
 * associate direct world draws by the actual ordered transfer that
 * consumes that source and by membership in its version closure. Keep
 * the full eye_mask for strict admission (shared attachment hazards). */
static int ip_temporal_eye(const Frame *f,const Node *n,const InterpDraw *d){
    int32_t ordinal=(int32_t)(n-f->node);
    if(f->out_node<0||f->right_out_node<0||ordinal<0||d->surf_c<0)return 0;
    int first=f->out_node<f->right_out_node?1:2;
    int32_t first_transfer=first==1?f->out_node:f->right_out_node;
    int32_t last_transfer=first==1?f->right_out_node:f->out_node;
    int eye=ordinal<first_transfer?first:3-first;
    int32_t transfer=eye==first?first_transfer:last_transfer;
    if(ordinal>=transfer||!(n->eye_mask&eye))return 0;
    InterpBlit bl;memcpy(&bl,f->arena+f->node[transfer].rec,sizeof bl);
    return d->surf_c==bl.src?eye:0;
}
static int ip_temporal_pass(const Frame *a,const Node *nx,const InterpDraw *x,
                           const Frame *b,const Node *ny,const InterpDraw *y){
    int eye=ip_temporal_eye(a,nx,x);
    if(!eye||eye!=ip_temporal_eye(b,ny,y)||x->rw!=y->rw||x->behind!=y->behind||x->behind_units!=y->behind_units)return 0;
    if(a->surf[x->surf_c].d.addr!=b->surf[y->surf_c].d.addr)return 0;
    if((x->surf_d<0)!=(y->surf_d<0))return 0;
    if(x->surf_d>=0&&a->surf[x->surf_d].d.addr!=b->surf[y->surf_d].d.addr)return 0;
    return 1;
}

#include "dvr_rigid_correspondence.h"
static DvrRigidEndpoint ip_rigid_id(const Frame *f,const Node *n,const InterpDraw *d){
    DvrRigidEndpoint e={0};
    int eye=ip_temporal_eye(f,n,d);
    if(!eye||d->surf_c<0||(unsigned)d->surf_c>=f->nsurf||
       (d->surf_d>=0&&(unsigned)d->surf_d>=f->nsurf))return e;
    uint64_t color=f->surf[d->surf_c].d.addr,depth=d->surf_d>=0?f->surf[d->surf_d].d.addr:0;
    if(!color||color>UINT32_MAX||depth>UINT32_MAX)return e;
    e.tag=d->temporal;e.lifetime=d->temporal.lifetime;e.pass=(color<<32)|depth;
    e.submesh=d->index_generation;e.eye=eye-1;
    return e;
}
static uint32_t *ip_rigid_correspondence(const Frame *p,const Frame *c,InterpTemporalReport *r){
    if(p->nnode>DVR_RIGID_MATCH_MAX||c->nnode>DVR_RIGID_MATCH_MAX)return NULL;
    DvrRigidEndpoint *pe=calloc(p->nnode,sizeof *pe),*ce=calloc(c->nnode,sizeof *ce);
    DvrRigidMatchScratch *scratch=malloc(sizeof *scratch);
    uint32_t *map=malloc(c->nnode*sizeof *map);
    if(!pe||!ce||!scratch||!map){free(pe);free(ce);free(scratch);free(map);return NULL;}
    /* Include every captured authoritative ID, even if its draw would be
       rejected by a subsequent motion/shader gate. */
    for(unsigned side=0;side<2;side++){
        const Frame *f=side?c:p;DvrRigidEndpoint *out=side?ce:pe;
        for(uint32_t i=0;i<f->nnode;i++)if(f->node[i].type==REC_DRAW){
            InterpDraw d;memcpy(&d,f->arena+f->node[i].rec,sizeof d);
            out[i]=ip_rigid_id(f,&f->node[i],&d);
        }
    }
    DvrRigidMatchReport mr;
    if(!dvr_rigid_match_explicit(pe,p->nnode,ce,c->nnode,scratch,map,&mr)){free(map);map=NULL;}
    else{r->explicit_matched=mr.matched;r->explicit_ambiguous=mr.ambiguous;r->explicit_missing=mr.missing;r->explicit_invalid=mr.invalid;}
    free(pe);free(ce);free(scratch);return map;
}
static int ip_temporal_rigid(const Frame *p,const Node *pn,const InterpDraw *y,
                            const Frame *c,const Node *cn,const InterpDraw *x,
                            unsigned eye,float alpha,float out[12],int *changed) {
    if(!eye||pn->eye_mask!=eye||cn->eye_mask!=eye)return 0;
    /* Native primary attachment identity, not a local arena ID. */
    uint64_t color=c->surf[x->surf_c].d.addr;
    uint64_t depth=x->surf_d>=0?c->surf[x->surf_d].d.addr:0;
    if(!color||color>UINT32_MAX||depth>UINT32_MAX)return 0;
    if(ip_gens_check(p)||ip_gens_check(c))return 0;
    return render_temporal_rigid_admit(y,p->arena,x,c->arena,
        (color<<32)|depth,eye-1,p->submission_id,c->submission_id,c->temporal_area,
        c->cfg_gen,c->inval_gen,alpha,out,changed);
}

/* Camera association is established from actual captured H3D world
 * matrices and ordered eye transfers, not by guessing the draw ordinal. */
static void scene_classify_optical(Frame *f) {
    DvrSceneCamera *cam=&f->scene_info.camera;
    if(!cam->valid)return;
    unsigned eyes=0;
    for(uint32_t i=0;i<f->nnode;i++){
        const Node *n=&f->node[i];
        if(!n->keep||n->type!=REC_DRAW)continue;
        const InterpDraw *d=(const InterpDraw *)(const void *)(f->arena+n->rec);
        int eye=ip_temporal_eye(f,n,d);
        if(!eye||!d->blk[INTERP_BLK_STATE]||!d->blk[INTERP_BLK_VSF])continue;
        DvrSceneState st;DvrSceneVsf vs;
        memcpy(&st,f->arena+d->blk[INTERP_BLK_STATE],sizeof st);
        if(st.prog_id!=RPROG_H3D_DEFAULT)continue;
        memcpy(&vs,f->arena+d->blk[INTERP_BLK_VSF],sizeof vs);
        int equal=1;
        for(int k=0;k<12;k++)if(!isfinite(vs.vsf[90*4+k])||
            fabsf(vs.vsf[90*4+k]-cam->authored_view[eye-1][k])>1e-4f){equal=0;break;}
        if(!equal)continue;
        f->scene_draws[i].flags|=DVR_SCENE_DRAW_OPTICAL;
        f->scene_draws[i].optical_eye=(uint32_t)eye;
        eyes|=eye;
    }
    if(eyes!=3){cam->valid=0;f->scene_info.flags&=~DVR_SCENE_CAMERA_VALID;}
}
static int scene_same_resource(const Frame *p,uint32_t a,const Frame *c,uint32_t b) {
    if(a==DVR_SCENE_NO_RESOURCE||b==DVR_SCENE_NO_RESOURCE)return a==b;
    return a<p->scene_resource_count&&b<c->scene_resource_count&&
        p->scene_resources[a].type==c->scene_resources[b].type&&
        p->scene_resources[a].version==c->scene_resources[b].version;
}
static int scene_prepare_bracket(Frame *c,const Frame *p) {
    c->scene_moving_eyes=0;c->scene_pair_previous=0;
    if(c->nnode>c->scene_pair_cap){
        c->scene_pairs=xrealloc(c->scene_pairs,c->nnode*sizeof *c->scene_pairs);
        c->scene_pair_cap=c->nnode;
    }
    memset(c->scene_pairs,0,c->nnode*sizeof *c->scene_pairs);
    InterpTemporalReport report={0};
    uint32_t *map=ip_rigid_correspondence(p,c,&report);
    if(!map)return 0;
    for(uint32_t i=0;i<c->nnode;i++){
        const Node *cn=&c->node[i];
        uint32_t j=map[i];
        if(!cn->keep||cn->type!=REC_DRAW||j>=p->nnode)continue;
        const Node *pn=&p->node[j];
        if(!pn->keep||pn->type!=REC_DRAW)continue;
        InterpDraw x,y;
        memcpy(&x,c->arena+cn->rec,sizeof x);memcpy(&y,p->arena+pn->rec,sizeof y);
        int eye=ip_temporal_eye(c,cn,&x);
        if(!eye||cn->eye_mask!=eye||pn->eye_mask!=eye||!x.temporal.command_proven||
           !y.temporal.command_proven||x.instance_count||y.instance_count||
           x.shadow_receiver||y.shadow_receiver||!ip_temporal_pass(c,cn,&x,p,pn,&y)||
           !x.blk[INTERP_BLK_STATE]||!y.blk[INTERP_BLK_STATE]||
           !x.blk[INTERP_BLK_VSF]||!y.blk[INTERP_BLK_VSF])continue;
        const DvrSceneDrawResources *xr=&c->scene_draws[i],*yr=&p->scene_draws[j];
        if(!scene_same_resource(p,yr->program,c,xr->program))continue;
        int resources_equal=1;
        for(int k=0;k<3;k++)if(!scene_same_resource(p,yr->texture[k],c,xr->texture[k])||
            !scene_same_resource(p,yr->paired_texture[k],c,xr->paired_texture[k]))resources_equal=0;
        if(!resources_equal)continue;
        DvrSceneState ps,cs;DvrSceneVsf pv,cv;
        memcpy(&ps,p->arena+y.blk[INTERP_BLK_STATE],sizeof ps);
        memcpy(&cs,c->arena+x.blk[INTERP_BLK_STATE],sizeof cs);
        if(memcmp(&ps,&cs,sizeof ps))continue;
        memcpy(&pv,p->arena+y.blk[INTERP_BLK_VSF],sizeof pv);
        memcpy(&cv,c->arena+x.blk[INTERP_BLK_VSF],sizeof cv);
        DvrRigidEndpoint pe=ip_rigid_id(p,pn,&y),ce=ip_rigid_id(c,cn,&x);
        pe.submission=p->submission_id;ce.submission=c->submission_id;
        pe.area=p->temporal_area;ce.area=c->temporal_area;
        pe.cfg_gen=p->cfg_gen;ce.cfg_gen=c->cfg_gen;
        pe.inval_gen=p->inval_gen;ce.inval_gen=c->inval_gen;
        pe.proof=y.temporal.proof;ce.proof=x.temporal.proof;
        pe.sealed=ce.sealed=pe.eligible=ce.eligible=1;
        pe.prog_id=ps.prog_id;ce.prog_id=cs.prog_id;
        pe.variant=ps.prog_variant;ce.variant=cs.prog_variant;
        pe.vsb=pv.vsb;ce.vsb=cv.vsb;
        pe.vsf=pv.vsf;ce.vsf=cv.vsf;pe.vsf_count=ce.vsf_count=RENDER_VS_FLOATS*4;
        if(dvr_rigid_prepare_rt64(&pe,&ce,c->cfg_gen,c->inval_gen,
            ip_temporal_geometry(p,&y,c,&x,&report),1.0471975512f,&c->scene_pairs[i])!=DVR_RIGID_OK)continue;
        if(memcmp(c->scene_pairs[i].previous,c->scene_pairs[i].current,12*sizeof(float)))c->scene_moving_eyes|=eye;
    }
    free(map);
    c->scene_pair_previous=p->scene_info.scene_sequence;
    return 1;
}

int interp_replay_temporal_pair(float alpha,unsigned tex[2],InterpTemporalReport *report,InterpFallback *why) {
    InterpTemporalReport r={0};
    if(report)*report=r;
    if(!tex)return 0;
    tex[0]=tex[1]=0;
    if(why)*why=INTERP_FB_NO_FRAME;
    if(g_curr<0||g_prev<0||g_replaying||g_temporal_offsets||__atomic_load_n(&g_temporal_overflow,__ATOMIC_RELAXED))return 0;
    const Frame *c=&g_fr[g_curr],*p=&g_fr[g_prev];
    if(!c->eligible||!p->eligible||!p->kept||c->state!=FR_SEALED||p->state!=FR_SEALED||
       c->right_out_node<0||p->right_out_node<0||c->submission_id!=p->submission_id+1||
       c->temporal_frame<1||p->temporal_frame!=c->temporal_frame-1||
       c->temporal_area<0||p->temporal_area!=c->temporal_area||
       c->cfg_gen!=p->cfg_gen||c->inval_gen!=p->inval_gen||!isfinite(alpha)||alpha<0.f||alpha>1.f)return 0;
    r.previous=p->submission_id;r.current=c->submission_id;
    uint64_t start=ip_now_ns();
    dvr_temporal_index_reset(&g_temporal_index);
    for(uint32_t j=0;j<p->nnode;j++){
        if(!p->node[j].keep||p->node[j].type!=REC_DRAW)continue;
        InterpDraw y;memcpy(&y,p->arena+p->node[j].rec,sizeof y);
        if(dvr_temporal_index_add(&g_temporal_index,&y.temporal,j)<0){
            if(why)*why=INTERP_FB_OVERFLOW;return 0;
        }
    }
    float (*offset)[3]=calloc(c->nnode,sizeof *offset);
    TemporalAffine *affine=calloc(c->nnode,sizeof *affine);
    if(!offset||!affine){free(offset);free(affine);if(why)*why=INTERP_FB_OVERFLOW;return 0;}
    uint32_t *rigid_map=ip_rigid_correspondence(p,c,&r);
    for(uint32_t i=0;i<c->nnode;i++) {
        if(!c->node[i].keep||c->node[i].type!=REC_DRAW)continue;
        InterpDraw x;memcpy(&x,c->arena+c->node[i].rec,sizeof x);
        if(!x.temporal.owner)continue;
        r.tagged++;
        int eye=ip_temporal_eye(c,&c->node[i],&x);
        if(!eye||x.kind!=INTERP_DRAW_EXT||x.instance_count||x.shadow_receiver||
           render_replay_program_id(&x,c->arena)!=RPROG_H3D_DEFAULT){r.rejected++;continue;}
        DvrTemporalTag match={0};int ambiguous=0;unsigned matches=0;uint32_t match_node=0;
        uint32_t handle=0,j=0;
        if(dvr_temporal_index_find(&g_temporal_index,&x.temporal,&handle)<0){free(rigid_map);free(affine);free(offset);if(why)*why=INTERP_FB_OVERFLOW;return 0;}
        while(dvr_temporal_index_next(&g_temporal_index,&handle,&j)>0) {
            r.candidate_visits++;
            InterpDraw y;memcpy(&y,p->arena+p->node[j].rec,sizeof y);
            if(!dvr_temporal_same(&x.temporal,&y.temporal)||!ip_temporal_pass(c,&c->node[i],&x,p,&p->node[j],&y)||
               !ip_temporal_geometry(c,&x,p,&y,&r))continue;
            if(match.owner && memcmp(match.xyz,y.temporal.xyz,sizeof match.xyz)){ambiguous=1;break;}
            match=y.temporal;match_node=j;matches++;
        }
        if(!match.owner){r.unmatched++;continue;}
        if(ambiguous||!dvr_temporal_delta(&match,&x.temporal,alpha,offset[i])){r.rejected++;continue;}
        r.matched++;
        float mag=sqrtf(offset[i][0]*offset[i][0]+offset[i][1]*offset[i][1]+offset[i][2]*offset[i][2]);
        InterpDraw y;memcpy(&y,p->arena+p->node[match_node].rec,sizeof y);
        int changed=0;
        if(matches==1 && rigid_map&&rigid_map[i]==match_node&&ip_temporal_rigid(p,&p->node[match_node],&y,c,&c->node[i],&x,eye,alpha,affine[i].matrix,&changed)) {
            r.rigid_ok++;
            if(changed){r.rigid_moving++;affine[i].use=1;memset(offset[i],0,sizeof offset[i]);}
        }else r.rigid_rejected++;
        if(mag>0.f||changed){r.moving++;r.moving_eye[eye-1]++;}
        if(mag>0.f&&(c->node[i].eye_mask!=eye||p->node[match_node].eye_mask!=eye))r.shared_moving++;
        /* Raw marker overwrite/copy coverage is not established by the
           registration or shader proof. Count separately; no live admission. */
        if(!x.temporal.command_proven||!y.temporal.command_proven)r.unproven_command++;
        if(mag>r.max_offset)r.max_offset=mag;
    }
    r.match_ns=ip_now_ns()-start;
    int ok=0;
    if((r.moving_eye[0]&&r.moving_eye[1])||alpha==1.f) {
        g_temporal_offsets=offset;
        g_temporal_affines=affine;
        uint64_t replay_start=ip_now_ns();
        ok=interp_replay_native_pair(tex,why);
        r.replay_ns=ip_now_ns()-replay_start;
        g_temporal_offsets=NULL;
        g_temporal_affines=NULL;
    } else if(why)*why=INTERP_FB_ALPHA;
    if(report)*report=r;
    free(rigid_map);free(affine);free(offset);return ok;
}

unsigned interp_replay_output_tex(void) { return g_out_tex; }
int interp_replay_dvr_hud(int out_w, int out_h, unsigned *hud, InterpFallback *why) {
    if (!hud || g_dvr_split || out_w <= 0 || out_h <= 0) return 0;
    *hud = 0;
    g_dvr_hud_tex = 0;
    g_dvr_split = 1;
    InterpStatus status = interp_replay_frame(1.0f, out_w, out_h, why);
    g_dvr_split = 0;
    if (status != INTERP_REPLAYED || !g_out_tex) return 0;
    *hud = g_dvr_hud_tex;
    return 1;
}

int interp_replay_dvr_view(const float target[16], int out_w, int out_h,
                           InterpDvrOutput *out, InterpFallback *why) {
    if (!target || !out || g_dvr_eye_clip || g_dvr_split) return 0;
    memset(out,0,sizeof *out);
    g_dvr_eye_clip=target;
    unsigned hud=0;
    int ok=interp_replay_dvr_hud(out_w,out_h,&hud,why);
    g_dvr_eye_clip=NULL;
    if (ok) *out=g_dvr_output;
    return ok;
}

/* ================================================================== maintenance / telemetry */

__attribute__((noinline)) void interp_frame_maintenance(void) {
    g_maint_tick++;
    if (interp_retire_pending() || g_nfq) ip_retire_process();
    if (g_enabled > 0) ip_gpu_timer_poll();
    if (g_perf_on > 0) {
        static uint32_t n;
        if (++n % 600 == 0) interp_perf_report(stderr);
    }
}

void interp_perf_note_present(uint64_t present_delta_ns, uint32_t queue_depth, uint32_t missed_slots,
                              uint64_t guest_tick_delay_ns) {
    g_perf.presents++;
    g_perf.missed_slots += missed_slots;
    g_perf.queue_depth = queue_depth;
    if (queue_depth > g_perf.queue_depth_max) g_perf.queue_depth_max = queue_depth;
    ip_ring_put(INTERP_PCT_PRESENT, present_delta_ns);
    ip_ring_put(INTERP_PCT_GUEST_DELAY, guest_tick_delay_ns);
}

static int ip_cmp_u64(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return x < y ? -1 : x > y;
}
/* nearest-rank percentile of a sorted series */
static uint64_t ip_pct(const uint64_t *v, uint32_t n, unsigned pct) {
    if (!n) return 0;
    uint32_t k = (uint32_t)(((uint64_t)n * pct + 99) / 100);
    return v[(k ? k : 1) - 1];
}

void interp_perf_get(InterpPerf *out) {
    if (!out) return;
    *out = g_perf;
    static uint64_t tmp[INTERP_PERF_RING];
    for (int i = 0; i < INTERP_PCT_COUNT; i++) {
        const PerfRing *r = &g_ring[i];
        memcpy(tmp, r->v, r->n * sizeof *tmp);
        qsort(tmp, r->n, sizeof *tmp, ip_cmp_u64);
        out->pct_samples[i] = r->n;
        out->p50[i] = ip_pct(tmp, r->n, 50);
        out->p95[i] = ip_pct(tmp, r->n, 95);
        out->p99[i] = ip_pct(tmp, r->n, 99);
    }
}
void interp_perf_reset(void) {
    memset(&g_perf, 0, sizeof g_perf);
    memset(g_ring, 0, sizeof g_ring);
}

void interp_perf_report(FILE *fp) {
    if (!fp) return;
    InterpPerf pv;
    interp_perf_get(&pv);
    const InterpPerf *p = &pv;
    double sub = p->sealed ? (double)p->submit_ns / (double)p->sealed / 1e6 : 0.0;
    double seal = p->sealed ? (double)p->seal_ns / (double)p->sealed / 1e6 : 0.0;
    double rep = p->replays ? (double)p->replay_ns / (double)p->replays / 1e6 : 0.0;
    double gpu = p->gpu_samples ? (double)p->gpu_ns / (double)p->gpu_samples / 1e6 : -1.0;
    fprintf(fp, "interp-perf: submissions %llu sealed %llu eligible %llu aborted %llu | replays %llu ok %llu fallback %llu |"
            " submit %.3f ms (max %.3f) seal %.3f ms (max %.3f) replay %.3f ms (max %.3f) gpu %.3f ms |"
            " draws %llu/%llu nodes kept %llu pruned %llu | arena %llu KiB vtx %llu KiB idx %llu KiB | seeds %llu"
            " tex retired %llu deleted %llu deferred %llu | fences %llu grace %llu\n",
            (unsigned long long)p->submissions, (unsigned long long)p->sealed, (unsigned long long)p->eligible,
            (unsigned long long)p->aborted, (unsigned long long)p->replays, (unsigned long long)p->replayed,
            (unsigned long long)p->fallbacks, sub, (double)p->submit_ns_max / 1e6, seal, (double)p->seal_ns_max / 1e6,
            rep, (double)p->replay_ns_max / 1e6, gpu, (unsigned long long)p->draws_replayed,
            (unsigned long long)p->draws_captured, (unsigned long long)p->nodes_kept, (unsigned long long)p->nodes_pruned,
            (unsigned long long)(p->arena_bytes_max >> 10), (unsigned long long)(p->vtx_bytes_max >> 10),
            (unsigned long long)(p->idx_bytes_max >> 10), (unsigned long long)p->seeds_taken,
            (unsigned long long)p->tex_retired, (unsigned long long)p->tex_deleted, (unsigned long long)p->retire_deferred,
            (unsigned long long)p->fences, (unsigned long long)p->null_fence_grace);
    static const char *const PCT_NAME[INTERP_PCT_COUNT] = {"submit", "seal", "replay", "gpu", "present", "guest-delay"};
    fprintf(fp, "interp-perf: p50 / p95 / p99 (ms):");
    for (int i = 0; i < INTERP_PCT_COUNT; i++)
        if (p->pct_samples[i])
            fprintf(fp, " %s %.3f / %.3f / %.3f (n %llu)", PCT_NAME[i], (double)p->p50[i] / 1e6, (double)p->p95[i] / 1e6,
                    (double)p->p99[i] / 1e6, (unsigned long long)p->pct_samples[i]);
    fprintf(fp, " | presents %llu missed slots %llu queue %llu (max %llu)\n", (unsigned long long)p->presents,
            (unsigned long long)p->missed_slots, (unsigned long long)p->queue_depth, (unsigned long long)p->queue_depth_max);
    fprintf(fp, "interp-perf: fallback reasons:");
    for (int i = 1; i < INTERP_FB_COUNT; i++)
        if (p->fallback[i]) fprintf(fp, " %s %llu", FB_NAME[i], (unsigned long long)p->fallback[i]);
    fputc('\n', fp);
}

#ifdef ALBW_TEST_HOOKS
int interp_debug_draw_eyes(uint32_t counts[4]) {
    memset(counts, 0, 4 * sizeof *counts);
    if (g_curr < 0 || !g_fr[g_curr].eligible) return 0;
    const Frame *f = &g_fr[g_curr];
    for (uint32_t i = 0; i < f->nnode; ++i) {
        const Node *n = &f->node[i];
        if (n->keep && n->type == REC_DRAW) ++counts[n->eye_mask & 3];
    }
    return 1;
}
#endif

int interp_debug_frame_info(int which, InterpFrameInfo *out) {
    int idx = which == 0 ? g_curr : which == 1 ? g_prev : g_build;
    memset(out, 0, sizeof *out);
    if (idx < 0 || g_fr[idx].state == FR_EMPTY) return 0;
    const Frame *f = &g_fr[idx];
    out->valid = 1;
    out->sealed = f->state == FR_SEALED;
    out->eligible = f->eligible;
    out->why = f->why;
    out->submission_id = f->submission_id;
    out->cfg_gen = f->cfg_gen;
    out->inval_gen = f->inval_gen;
    out->nodes = f->nnode;
    out->kept = f->kept;
    out->draws = f->draws;
    out->kept_draws = f->kept_draws;
    out->ext_draws = f->ext_draws;
    out->kept_ext_draws = f->kept_ext_draws;
    out->replayed_ext_draws = f->replayed_ext_draws;
    out->surfaces = f->nsurf;
    out->seeds_needed = f->seeds_needed;
    out->texrefs = f->ntref;
    out->ops = f->ops;
    out->arena_bytes = f->alen;
    out->vtx_bytes = f->vlen;
    out->idx_bytes = f->ilen;
    out->range_requests=f->range_requests;out->range_hits=f->range_hits;
    out->range_reused=f->range_reused;out->range_copied=f->range_copied;
    out->raw_bytes_omitted=f->raw_bytes_omitted;out->capture_ns=f->capture_ns;
    out->closure_ns=f->closure_ns;out->upload_ns=f->upload_ns;
    return 1;
}
