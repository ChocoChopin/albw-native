/* Included by platform.c after native window, layout, pacing and UI helpers.
 * Opt-in Windows desktop demonstration, same SDL window and game. The
 * original context owns every swap; an independent shared-context consumer
 * owns only private command execution and immutable fractional LCD output. */
#include "dvr_desktop_120.h"
#include "../render/dvr_command_native.h"
#include "../render/dvr_stream_inventory.h"
#include <float.h>
#include <pthread.h>

typedef struct {
    unsigned state;
    DvrDesktopEndpointTicket ticket;
    DvrStreamGlOutput output;
} Dvr120Sample;
typedef struct {
    SDL_GLContext context;
    pthread_t thread;
    DvrDesktopComposite *compositor;
    Dvr120Mailbox inbox;
    Dvr120Sample sample;
    unsigned stop,ready,normal,needs_root,rejected,samples,expired,dropped;
    GLenum (GLPCS *wait_sync)(void *,GLbitfield,uint64_t);
    void (GLPCS *delete_sync)(void *);
    void (GLPCS *delete_textures)(GLsizei,const GLuint *);
} Dvr120Consumer;
static Dvr120Consumer dvr120_consumer;
static Dvr120Offer dvr120_native_offer;
static DvrDesktopEndpointTicket dvr120_last_ticket;
static uint64_t dvr120_last_swap, dvr120_mid_swap;
static int dvr120_restore_interval,dvr120_native_swap_ok;
static unsigned dvr120_native_frames,dvr120_offers,dvr120_early,dvr120_presented,dvr120_late;
static unsigned dvr120_missed_deadline,dvr120_swap_fail,dvr120_restore_fail;
static int dvr120_enabled;

static uint64_t dvr120_clock(void *unused) { (void)unused; return plat_ticks_ns(); }
static void *dvr120_proc(const char *name) { return (void *)(uintptr_t)SDL_GL_GetProcAddress(name); }
static void dvr120_release_output(Dvr120Consumer *c,DvrStreamGlOutput *o) {
    if(o->fence)c->delete_sync(o->fence);
    if(o->texture[0]||o->texture[1])c->delete_textures(2,o->texture);
    *o=(DvrStreamGlOutput){0};
}
static void dvr120_reap(Dvr120Consumer *c) {
    if(dvr120_claim(&c->sample.state,DVR120_RETIRED,DVR120_WRITING)) {
        dvr120_release_output(c,&c->sample.output);
        __atomic_store_n(&c->sample.state,DVR120_EMPTY,__ATOMIC_RELEASE);
    }
}
static int dvr120_publish_sample(Dvr120Consumer *c,const Dvr120Offer *offer,DvrStreamGlOutput *out) {
    /* The window never waits for this slot. Replacing a READY sample drops
     * an obsolete optional raster, not a queued display frame. */
    if(!dvr120_claim(&c->sample.state,DVR120_EMPTY,DVR120_WRITING)&&
       !dvr120_claim(&c->sample.state,DVR120_READY,DVR120_WRITING)&&
       !dvr120_claim(&c->sample.state,DVR120_RETIRED,DVR120_WRITING))return 0;
    dvr120_release_output(c,&c->sample.output);
    c->sample.ticket=offer->ticket;c->sample.output=*out;
    *out=(DvrStreamGlOutput){0};
    __atomic_store_n(&c->sample.state,DVR120_READY,__ATOMIC_RELEASE);
    return 1;
}
static void *dvr120_worker(void *opaque) {
    Dvr120Consumer *c=opaque;
    if(!SDL_GL_MakeCurrent(win,c->context))return (void *)(uintptr_t)1;
    c->delete_sync=(void (GLPCS *)(void *))dvr120_proc("glDeleteSync");
    c->delete_textures=(void (GLPCS *)(GLsizei,const GLuint *))dvr120_proc("glDeleteTextures");
    DvrStreamInventory *inventory=dvr_stream_inventory_create(8192);
    if(!inventory||!c->delete_sync||!c->delete_textures) {
        dvr_stream_inventory_destroy(inventory);SDL_GL_MakeCurrent(NULL,NULL);return (void *)(uintptr_t)1;
    }
    DvrDesktopEndpoint *endpoint=NULL;
    DvrCmdJournal *journal=NULL;
    unsigned scale=0,wide_rows=0;
    __atomic_store_n(&c->ready,1,__ATOMIC_RELEASE);
    while(!__atomic_load_n(&c->stop,__ATOMIC_ACQUIRE)) {
        dvr120_reap(c);
        Dvr120Offer offer;
        if(!dvr120_take(&c->inbox,&offer)){SDL_DelayNS(250000);continue;}
        if(!endpoint||journal!=offer.journal||scale!=offer.scale||wide_rows!=offer.wide_rows) {
            dvr_desktop_endpoint_destroy(endpoint);endpoint=NULL;
            journal=offer.journal;scale=offer.scale;wide_rows=offer.wide_rows;
            DvrStreamGlOptions options={.scale=scale,.wide_rows=wide_rows,.max_resources=8192,
                .max_surfaces=256,.max_resource_bytes=(size_t)128<<20,.polyofs_scale=1,
                .keep_scanout=1,.require_observed=1};
            endpoint=dvr_desktop_endpoint_create_observed(journal,dvr120_proc,&options,8192);
            if(!endpoint){++c->rejected;continue;}
        }
        DvrDesktopSampleOffer sample={.clock=dvr120_clock,.deadline_ns=offer.deadline_ns,
            .alpha=.5f,.max_turn_rad=3.14159265f,.max_translation=FLT_MAX,.op_budget=4000000};
        DvrDesktopEndpointResult result=dvr_desktop_endpoint_prepare_observed(endpoint,&offer.ticket,
            4000000,dvr_stream_inventory_read,inventory,offer.deadline_ns?&sample:NULL);
        if(result==DVR_DESKTOP_NEEDS_ROOT||result==DVR_DESKTOP_REJECTED) {
            if(result==DVR_DESKTOP_NEEDS_ROOT)++c->needs_root;else ++c->rejected;
            dvr_native_request_root(journal);continue;
        }
        if(result!=DVR_DESKTOP_READY&&result!=DVR_DESKTOP_PENDING)continue;
        ++c->normal;
        if(!offer.deadline_ns)continue;
        DvrStreamGlOutput out={0};
        do {
            result=dvr_desktop_sample_take(endpoint,&offer.ticket,dvr120_clock,NULL,&out);
            if(result!=DVR_DESKTOP_PENDING)break;
            SDL_DelayNS(100000);
        } while(!__atomic_load_n(&c->stop,__ATOMIC_ACQUIRE)&&plat_ticks_ns()<offer.deadline_ns);
        if(result==DVR_DESKTOP_READY&&plat_ticks_ns()<offer.deadline_ns) {
            if(dvr120_publish_sample(c,&offer,&out))++c->samples;else ++c->dropped;
        } else if(result==DVR_DESKTOP_EXPIRED||plat_ticks_ns()>=offer.deadline_ns)++c->expired;
        dvr120_release_output(c,&out);
    }
    /* Main joins only at shutdown, with no outstanding window-side claim. */
    dvr120_release_output(c,&c->sample.output);
    dvr_desktop_endpoint_destroy(endpoint);dvr_stream_inventory_destroy(inventory);
    SDL_GL_MakeCurrent(NULL,NULL);return NULL;
}

static int dvr120_on(const char *key) { const char *v=getenv(key);return v&&!strcmp(v,"1"); }
static __attribute__((noinline)) int dvr_desktop120_start(void) {
    if(!dvr120_on("ALBW_DVR_DESKTOP120")||dvr120_on("ALBW_DVR_VR")||g_gl_es)return 0;
    /* First demonstration uses native default shader state, not diagnostic
     * shader overrides. Production command receipts carry scanout rotation. */
    if(!dvr120_on("ALBW_DVR_COMMAND_OBSERVE")||!dvr120_on("ALBW_DVR_COMMAND_CLOSURE")) {
        fprintf(stderr,"DVR_DESKTOP120: strict command publication not enabled\n");return 0;
    }
    const char *const overrides[]={"ALBW_H3D_FLIPV","ALBW_H3D_NOCULL","ALBW_H3D_DFUNC_VAR",
        "ALBW_TEX_FORCE_LINEAR","ALBW_TEX_LODBIAS","ALBW_CULL_FLIP","ALBW_POLYOFS_SCALE","ALBW_EFT_FRAG",NULL};
    for(unsigned i=0;overrides[i];++i)if(getenv(overrides[i])) {
        fprintf(stderr,"DVR_DESKTOP120: unverified shader override %s, native retained\n",overrides[i]);return 0;
    }
    Dvr120Consumer *c=&dvr120_consumer;
    int native_interval=0;
    if(!SDL_GL_GetSwapInterval(&native_interval))return 0;
    c->compositor=dvr_desktop_composite_create(dvr120_proc);
    c->wait_sync=(GLenum (GLPCS *)(void *,GLbitfield,uint64_t))dvr120_proc("glClientWaitSync");
    if(!c->compositor||!c->wait_sync)goto disabled;
    int share=0;SDL_GL_GetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT,&share);
    if(!SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT,1))goto disabled;
    c->context=SDL_GL_CreateContext(win);
    SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT,share);
    if(!SDL_GL_MakeCurrent(win,ctx)) {
        if(c->context)SDL_GL_DestroyContext(c->context);
        c->context=NULL;
        if(!SDL_GL_MakeCurrent(win,ctx))return -1;
        goto disabled;
    }
    int actual_interval=0;
    if(!SDL_GL_GetSwapInterval(&actual_interval)||actual_interval!=native_interval) {
        if(!SDL_GL_SetSwapInterval(native_interval)||!SDL_GL_GetSwapInterval(&actual_interval)||actual_interval!=native_interval)
            return -1;
    }
    if(!c->context)goto disabled;
    /* Use the port's existing guest pthread startup/TLS bridge, not an
     * unregistered Windows callback running Linux-ABI guest code. */
    if(pthread_create(&c->thread,NULL,dvr120_worker,c))goto disabled;
    dvr120_enabled=1;fprintf(stderr,"DVR_DESKTOP120: independent consumer requested, native swap owner unchanged\n");return 0;
disabled:
    if(c->context)SDL_GL_DestroyContext(c->context);
    c->context=NULL;dvr_desktop_composite_destroy(c->compositor);c->compositor=NULL;
    fprintf(stderr,"DVR_DESKTOP120: unavailable, ordinary native presentation retained\n");return 0;
}
static __attribute__((noinline)) void dvr_desktop120_stop(void) {
    if(!dvr120_enabled)return;
    Dvr120Consumer *c=&dvr120_consumer;
    __atomic_store_n(&c->stop,1,__ATOMIC_RELEASE);
    void *result=NULL;int joined=pthread_join(c->thread,&result);
    SDL_GL_MakeCurrent(win,ctx);SDL_GL_DestroyContext(c->context);c->context=NULL;
    dvr_desktop_composite_destroy(c->compositor);c->compositor=NULL;
    fprintf(stderr,"DVR_DESKTOP120: worker_exit=%d native=%u offers=%u early=%u normal=%u root=%u rejected=%u sample_ready=%u sample_expired=%u dropped=%u midpoint_presented=%u late=%u missed_deadline=%u swap_fail=%u restore_fail=%u\n",
        joined?joined:(int)(uintptr_t)result,dvr120_native_frames,dvr120_offers,dvr120_early,c->normal,c->needs_root,c->rejected,c->samples,c->expired,c->dropped,
        dvr120_presented,dvr120_late,dvr120_missed_deadline,dvr120_swap_fail,dvr120_restore_fail);
    dvr120_enabled=0;
}
static int dvr120_simple_layout(void) {
    /* No missing or duplicated native UI on intermediate swaps. Other
     * modes retain the original exact native presentation until their
     * overlay lifetime has a separate proven contract. */
    return !g_separate&&!plat_single_screen_active()&&!g_layout_editing&&g_layout_edit.mode==LAYOUT_EDIT_NONE&&
        !g_menu_open&&!g_ne_state&&!g_ne_open&&!g_zoom_preview_active&&!g_osd_count&&
        g_layout_cfg.fps_mode!=LAYOUT_FPS_OVERLAY&&!at_title()&&g_layout.visible[SCREEN_TOP]&&g_layout.ww>0&&g_layout.wh>0;
}
static int dvr120_locked(void) {
    return g_dbg_speed==100&&g_vsync_k==2&&g_vsync_lock&&g_pace.locked&&g_vsync_hz>119.f&&g_vsync_hz<121.f;
}
static __attribute__((noinline)) void dvr_desktop120_offer(void) {
    if(!dvr120_enabled)return;
    dvr120_native_offer=(Dvr120Offer){0};dvr120_mid_swap=0;
    if(!__atomic_load_n(&dvr120_consumer.ready,__ATOMIC_ACQUIRE))return;
    extern long g_plat_frames;
    Dvr120Offer *o=&dvr120_native_offer;
    o->journal=dvr_native_normal_journal();
    o->platform_frame=g_plat_frames;
    if(!o->journal||!dvr_native_normal_present_ticket(o->platform_frame,&o->ticket.tick,&o->ticket.seal_ns))return;
    o->scale=(unsigned)render_get_scale();o->wide_rows=(unsigned)TOP_W;
    if(dvr120_locked()&&dvr120_simple_layout()) {
        uint64_t period=(uint64_t)(1e9/(double)g_vsync_hz+.5);
        o->deadline_ns=dvr120_deadline(&dvr120_last_ticket,&o->ticket,dvr120_last_swap,period,plat_ticks_ns(),1000000);
        if(o->deadline_ns)++dvr120_early;
    }
    if(dvr120_offer(&dvr120_consumer.inbox,o))++dvr120_offers;
}
static void dvr120_exact_lcds(void) {
    unsigned tex[2]={screens[0].color,screens[1].color};
    if(!dvr_desktop_composite_draw(dvr120_consumer.compositor,0,&g_layout,&g_layout_cfg,tex))
        plat_composite(&g_layout);
}
static __attribute__((noinline)) void dvr_desktop120_intermediate(SDL_Window *last) {
    if(!dvr120_enabled||last!=win||!dvr120_native_offer.deadline_ns||!dvr120_locked()||!dvr120_simple_layout())return;
    Dvr120Consumer *c=&dvr120_consumer;
    Dvr120Offer *o=&dvr120_native_offer;
    if(plat_ticks_ns()>=o->deadline_ns){++dvr120_late;return;}
    if(!dvr120_claim(&c->sample.state,DVR120_READY,DVR120_READING))return;
    Dvr120Sample *s=&c->sample;
    DvrDesktopEndpointTicket current={0};
    extern long g_plat_frames;
    int interval=0;
    if(!dvr120_same(&s->ticket,&o->ticket)||s->output.previous_tick!=dvr120_last_ticket.tick.tick||s->output.alpha!=.5f||
       g_plat_frames!=o->platform_frame+1||
       !dvr_native_normal_present_ticket(o->platform_frame,&current.tick,&current.seal_ns)||!dvr120_same(&current,&o->ticket)||
       !SDL_GL_GetSwapInterval(&interval)||(interval!=2&&interval!=-2))goto release;
    GLenum ready=c->wait_sync(s->output.fence,0,0);
    if(ready!=0x911A&&ready!=0x911C)goto release;
    if(plat_ticks_ns()>=o->deadline_ns){++dvr120_late;goto release;}
    if(!SDL_GL_SetSwapInterval(1)){++dvr120_swap_fail;goto restore;}
    int actual=0;
    if(!SDL_GL_GetSwapInterval(&actual)||actual!=1){++dvr120_swap_fail;goto restore;}
    if(!dvr_desktop_composite_draw(c->compositor,0,&g_layout,&g_layout_cfg,s->output.texture)) {
        dvr120_exact_lcds();goto restore;
    }
    if(plat_ticks_ns()>=o->deadline_ns){++dvr120_late;dvr120_exact_lcds();goto restore;}
    /* Split the existing two-refresh wait only when the fractional raster
     * is already ready. No wait for the worker, no fabricated intermediate
     * and no fractional frame following its newer exact endpoint. */
    if(!SDL_GL_SwapWindow(win)){++dvr120_swap_fail;dvr120_exact_lcds();goto restore;}
    dvr120_mid_swap=plat_ticks_ns();++dvr120_presented;
    dvr120_exact_lcds();dvr120_restore_interval=interval;goto release;
restore:
    if(!SDL_GL_SetSwapInterval(interval))++dvr120_restore_fail;
release:
    __atomic_store_n(&s->state,DVR120_RETIRED,__ATOMIC_RELEASE);
}
static __attribute__((noinline)) void dvr_desktop120_presented(uint64_t swap_ret) {
    if(!dvr120_enabled)return;
    ++dvr120_native_frames;
    if(dvr120_restore_interval) {
        if(!SDL_GL_SetSwapInterval(dvr120_restore_interval))++dvr120_restore_fail;
        dvr120_restore_interval=0;
    }
    if(dvr120_mid_swap&&dvr120_last_swap&&dvr120_locked()) {
        uint64_t period=(uint64_t)(1e9/(double)g_vsync_hz+.5);
        /* CPU swap-return evidence only; physical scanout needs independent
         * timing acceptance. Count any additional refresh of delay. */
        if(swap_ret>dvr120_last_swap+2*period+period/2)++dvr120_missed_deadline;
    }
    if(dvr120_native_swap_ok){dvr120_last_swap=swap_ret;dvr120_last_ticket=dvr120_native_offer.ticket;}
    else {dvr120_last_swap=0;dvr120_last_ticket=(DvrDesktopEndpointTicket){0};}
}
