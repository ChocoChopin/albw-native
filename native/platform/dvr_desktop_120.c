/* Included by platform.c after native window, layout, pacing and UI helpers.
 * Opt-in Windows desktop demonstration, same SDL window and game. The
 * original context owns every swap; an independent shared-context consumer
 * owns only private command execution and immutable fractional LCD output. */
#include "dvr_desktop_120.h"
#include "../render/dvr_command_native.h"
#include <float.h>
#include <limits.h>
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
    Dvr120Mailbox phase; /* actual source configuration and prior native swap */
    Dvr120Sample sample;
    unsigned stop,ready,normal,advanced,needs_root,rejected,samples,expired,dropped;
    GLenum (GLPCS *wait_sync)(void *,GLbitfield,uint64_t);
    void (GLPCS *delete_sync)(void *);
    void (GLPCS *delete_textures)(GLsizei,const GLuint *);
} Dvr120Consumer;
static Dvr120Consumer dvr120_consumer;
static Dvr120Offer dvr120_native_offer;
static DvrDesktopEndpointTicket dvr120_last_ticket;
static uint64_t dvr120_last_swap, dvr120_mid_swap;
static int dvr120_restore_interval;
static unsigned dvr120_native_frames,dvr120_offers,dvr120_early,dvr120_presented,dvr120_late;
static unsigned dvr120_missed_deadline,dvr120_swap_fail,dvr120_restore_fail;
static int dvr120_enabled;

static uint64_t dvr120_clock(void *unused) { (void)unused; return plat_ticks_ns(); }
static void *dvr120_proc(const char *name) { return (void *)(uintptr_t)SDL_GL_GetProcAddress(name); }
#include "dvr_desktop_120_trace.h"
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
typedef struct {Dvr120Consumer *consumer;const Dvr120Offer *offer;unsigned attempted;} Dvr120EarlyPublish;
static int dvr120_publish_early(void *opaque,DvrStreamGlOutput *out){
    Dvr120EarlyPublish *p=opaque;Dvr120Consumer *c=p->consumer;const Dvr120Offer *o=p->offer;
    p->attempted=1;
    GLenum ready=0;
    while(!__atomic_load_n(&c->stop,__ATOMIC_ACQUIRE)&&plat_ticks_ns()<o->deadline_ns){
        ready=c->wait_sync(out->fence,0,0);
        if(ready!=0x911B)break;
        SDL_DelayNS(50000);
    }
    uint64_t now=plat_ticks_ns();
    if(now>=o->deadline_ns){++c->expired;dvr120_trace_sample(o,T120_EXPIRED,0,0);return 0;}
    if(ready!=0x911A&&ready!=0x911C){dvr120_trace_sample(o,T120_REJECTED,0,0);return 0;}
    DvrStreamGlOutput raster=*out;
    int published=dvr120_publish_sample(c,o,out);
    dvr120_trace_sample(o,T120_READY,raster.previous_tick,now);
    if(!published){++c->dropped;dvr120_trace_sample(o,T120_DROPPED,raster.previous_tick,now);return 0;}
    ++c->samples;
    if(dvr120_raster_at(o->platform_frame+1)&&dvr120_raster_at(o->platform_frame))
        dvr120_capture_raster(&dvr120_worker_trace,o->platform_frame+1,&o->ticket,T120_MIDPOINT,raster.previous_tick,raster.texture,raster.width,raster.height);
    return 1;
}
/* The trace observes only the already prepared exact output. Keep at most
 * one pending receipt (not a lease, texture copy, queue or extra wait).
 * The ordinary consumer may overwrite it; absence of a fence observation
 * stays pending, never inferred from a later delta or source count. */
typedef struct {
    Dvr120Offer offer;
    DvrDesktopEndpointTicket confirmed;
    unsigned state; /* 1=pending fence, 2=confirmed, selected raster not read */
} Dvr120NormalTrace;
static void dvr120_confirm_normal(Dvr120NormalTrace *n,uint64_t stamp) {
    if(!dvr120_trace_ticket(n->offer.platform_frame+1,&n->offer.ticket))return;
    if(dvr120_same(&n->confirmed,&n->offer.ticket)) {
        dvr120_trace_normal(&n->offer,T120_DUPLICATE,0);n->state=0;return;
    }
    dvr120_trace_normal(&n->offer,T120_EXECUTED,stamp);
    n->confirmed=n->offer.ticket;
    n->state=dvr120_raster_at(n->offer.platform_frame+1)?2:0;
}
static void dvr120_observe_normal(DvrDesktopEndpoint *endpoint,Dvr120NormalTrace *n,int capture) {
    if(!dvr120_trace_enabled||!n->state||(n->state==2&&!capture))return;
    const DvrStreamGlOutput *out=NULL;
    DvrDesktopEndpointResult r=dvr_desktop_endpoint_prepared_output(endpoint,&n->offer.ticket,&out);
    if(r==DVR_DESKTOP_READY) {
        if(n->state==1)dvr120_confirm_normal(n,plat_ticks_ns());
        if(n->state==2&&capture) {
            dvr120_capture_raster(&dvr120_worker_trace,n->offer.platform_frame+1,&n->offer.ticket,
                T120_INDEPENDENT,0,out->texture,out->width,out->height);
            n->state=0;
        }
    } else if(r!=DVR_DESKTOP_PENDING) {
        if(n->state==2)++dvr120_worker_trace.raster_errors;
        n->state=0;
    }
}
static void *dvr120_worker(void *opaque) {
    Dvr120Consumer *c=opaque;
    if(!SDL_GL_MakeCurrent(win,c->context)) {
        fprintf(stderr,"DVR_DESKTOP120: worker startup failed: shared context: %s\n",SDL_GetError());
        return (void *)(uintptr_t)1;
    }
    c->delete_sync=(void (GLPCS *)(void *))dvr120_proc("glDeleteSync");
    c->delete_textures=(void (GLPCS *)(GLsizei,const GLuint *))dvr120_proc("glDeleteTextures");
    const char *validate_env=getenv("ALBW_DVR_DESKTOP120_VALIDATE_EXACT");
    const int validate=validate_env&&!strcmp(validate_env,"1");
    if(!c->delete_sync||!c->delete_textures) {
        fprintf(stderr,"DVR_DESKTOP120: worker startup failed: sync=%d textures=%d\n",
            !!c->delete_sync,!!c->delete_textures);
        SDL_GL_MakeCurrent(NULL,NULL);return (void *)(uintptr_t)1;
    }
    DvrDesktopEndpoint *endpoint=NULL;
    DvrCmdJournal *journal=NULL;
    unsigned scale=0,wide_rows=0;
    float polyofs_scale=0.f;
    uint64_t recovered=0;
    DvrStreamWriterAudit writer_audit={0};
    DvrStreamResidentAudit resident_audit={0};
    Dvr120NormalTrace normal_trace={0};
    Dvr120Offer phase={0};
    Dvr120Offer pending={0};uint64_t pending_begin=0;
    uint64_t submitted_frames=0,submitted_prefixes=0,submitted_events=0,submitted_before_seal=0,submitted_cpu_ns=0;
    fprintf(stderr,"DVR_DESKTOP120: independent consumer ready, route=%s\n",validate?"exact-validation":"resident-writer");
    __atomic_store_n(&c->ready,1,__ATOMIC_RELEASE);
    while(!__atomic_load_n(&c->stop,__ATOMIC_ACQUIRE)) {
        dvr120_reap(c);
        dvr120_observe_normal(endpoint,&normal_trace,1);
        Dvr120Offer incoming;
        if(dvr120_take(&c->inbox,&incoming)){
            if(!validate&&pending.ticket.tick.tick){
                dvr120_trace_advance(&pending,DVR_DESKTOP_STALE,pending_begin,plat_ticks_ns());
                if(pending.deadline_ns)dvr120_trace_sample(&pending,T120_UNAVAILABLE,0,0);
            }
            pending=incoming;pending_begin=plat_ticks_ns();
        }
        if(!validate)dvr120_take(&c->phase,&phase);
        Dvr120Offer config=validate?pending:phase;
        DvrCmdJournal *active_source=validate?config.journal:dvr_native_submission_journal();
        if(!validate&&endpoint&&journal!=active_source)dvr_desktop_endpoint_cancel_submission(endpoint);
        if(config.journal&&config.journal==active_source&&
           (!endpoint||journal!=config.journal||scale!=config.scale||wide_rows!=config.wide_rows||polyofs_scale!=config.polyofs_scale)) {
            recovered+=dvr_desktop_endpoint_recovered(endpoint);
            dvr_desktop_endpoint_writer_audit(endpoint,&writer_audit);
            dvr_desktop_endpoint_resident_audit(endpoint,&resident_audit);
            dvr_desktop_endpoint_destroy(endpoint);endpoint=NULL;
            journal=config.journal;scale=config.scale;wide_rows=config.wide_rows;
            polyofs_scale=config.polyofs_scale;
            DvrStreamGlOptions options={.scale=scale,.wide_rows=wide_rows,.max_resources=8192,
                .max_surfaces=256,.max_resource_bytes=(size_t)128<<20,.polyofs_scale=polyofs_scale,
                .keep_scanout=1,.require_observed=1};
            endpoint=validate?dvr_desktop_endpoint_create(journal,dvr120_proc,&options):
                dvr_desktop_endpoint_create_resident(journal,dvr120_proc,&options);
            if(!endpoint){++c->rejected;if(validate)dvr120_trace_normal(&pending,T120_REJECTED,0);
                else if(pending.ticket.tick.tick)dvr120_trace_advance(&pending,DVR_DESKTOP_REJECTED,pending_begin,plat_ticks_ns());
                pending=(Dvr120Offer){0};SDL_DelayNS(250000);continue;}
        }
        /* Execution is driven solely by source availability, including roots
         * and missed open-prefix claims. A window offer is only a permit to
         * publish a completed fractional result. */
        if(!validate&&endpoint&&journal==active_source&&journal==phase.journal){
            float alpha=phase.deadline_ns>plat_ticks_ns()?.5f:0.f;
            DvrDesktopEndpointResult step=dvr_desktop_endpoint_poll_submission(endpoint,&phase.ticket,4000000,alpha,dvr120_clock,NULL);
            if(step==DVR_DESKTOP_ADVANCED){
                ++c->advanced;DvrDesktopSubmissionTiming t=dvr_desktop_endpoint_submission_timing(endpoint);
                dvr120_trace_source(&t);
                if(t.prefixes){
                    ++submitted_frames;submitted_prefixes+=t.prefixes;submitted_events+=t.events;submitted_cpu_ns+=t.cpu_ns;
                    if(t.first_ns<t.completed.seal_ns)++submitted_before_seal;
                }
            }else if(step==DVR_DESKTOP_NEEDS_ROOT||step==DVR_DESKTOP_REJECTED){
                if(step==DVR_DESKTOP_NEEDS_ROOT)++c->needs_root;else ++c->rejected;
                if(c->needs_root+c->rejected<=8)fprintf(stderr,"DVR_DESKTOP120: original submission rejected: %s\n",dvr_desktop_endpoint_error(endpoint));
                dvr_native_request_root(journal);
            }
        }
        if(!pending.ticket.tick.tick){SDL_DelayNS(250000);continue;}
        Dvr120Offer offer=pending;
        Dvr120EarlyPublish publication={.consumer=c,.offer=&offer};
        DvrDesktopSampleOffer sample={.clock=dvr120_clock,.deadline_ns=offer.deadline_ns,
            .alpha=.5f,.max_turn_rad=3.14159265f,.max_translation=FLT_MAX,.op_budget=4000000,
            .publish=dvr120_publish_early,.publish_context=&publication};
        DvrDesktopEndpointResult result=!endpoint||journal!=offer.journal||scale!=offer.scale||wide_rows!=offer.wide_rows||polyofs_scale!=offer.polyofs_scale?
            DVR_DESKTOP_UNAVAILABLE:validate?dvr_desktop_endpoint_prepare(endpoint,&offer.ticket,4000000):
            dvr_desktop_endpoint_prepare_resident(endpoint,&offer.ticket,4000000,offer.deadline_ns?&sample:NULL);
        if(!validate&&result==DVR_DESKTOP_PENDING&&offer.deadline_ns>plat_ticks_ns()){
            SDL_DelayNS(250000);continue;
        }
        pending=(Dvr120Offer){0};
        if(!validate){
            dvr120_trace_advance(&offer,result,pending_begin,plat_ticks_ns());
        }
        if(validate&&dvr120_trace_ticket(offer.platform_frame+1,&offer.ticket)) {
            normal_trace.offer=offer;normal_trace.state=0;
            if(result==DVR_DESKTOP_READY)dvr120_confirm_normal(&normal_trace,plat_ticks_ns());
            else {
                dvr120_trace_normal(&offer,dvr120_trace_result(result,1),0);
                if(result==DVR_DESKTOP_PENDING||result==DVR_DESKTOP_STALE)normal_trace.state=1;
            }
        }
        if(result==DVR_DESKTOP_NEEDS_ROOT||result==DVR_DESKTOP_REJECTED) {
            if(result==DVR_DESKTOP_NEEDS_ROOT)++c->needs_root;else ++c->rejected;
            if(c->needs_root+c->rejected<=8)fprintf(stderr,"DVR_DESKTOP120: endpoint rejected: tick=%llu result=%u reason=%s\n",
                (unsigned long long)offer.ticket.tick.tick,(unsigned)result,dvr_desktop_endpoint_error(endpoint));
            dvr_native_request_root(journal);continue;
        }
        if(!validate){
            if(offer.deadline_ns&&!publication.attempted)dvr120_trace_sample(&offer,T120_UNAVAILABLE,0,0);
            continue;
        }
        if(result!=DVR_DESKTOP_READY&&result!=DVR_DESKTOP_PENDING)continue;
        ++c->normal;
        dvr120_observe_normal(endpoint,&normal_trace,1);
    }
    /* Main joins only at shutdown, with no outstanding window-side claim. */
    dvr120_observe_normal(endpoint,&normal_trace,1);
    fprintf(stderr,"DVR120_CONTINUITY: recovered_predecessors=%llu\n",
        (unsigned long long)(recovered+dvr_desktop_endpoint_recovered(endpoint)));
    fprintf(stderr,"DVR120_SUBMISSIONS: frames=%llu prefixes=%llu events=%llu first_before_seal=%llu cpu_ns=%llu\n",
        (unsigned long long)submitted_frames,(unsigned long long)submitted_prefixes,(unsigned long long)submitted_events,
        (unsigned long long)submitted_before_seal,(unsigned long long)submitted_cpu_ns);
    dvr_desktop_endpoint_writer_audit(endpoint,&writer_audit);
    dvr_desktop_endpoint_resident_audit(endpoint,&resident_audit);
    fprintf(stderr,"DVR120_RESIDENT advanced=%llu raster_frames=%llu raster_draws=%llu skipped_draws=%llu retained_blockers=%llu dependency_rejections=%llu\n",
        (unsigned long long)resident_audit.advanced,(unsigned long long)resident_audit.raster_frames,
        (unsigned long long)resident_audit.raster_draws,(unsigned long long)resident_audit.skipped_draws,
        (unsigned long long)resident_audit.retained_blockers,(unsigned long long)resident_audit.dependency_rejections);
#define W(field) (unsigned long long)writer_audit.field
    fprintf(stderr,"DVR120_WRITER frames=%llu markers=%llu values=%llu used=%llu grouped=%llu blocked=%llu conflicts=%llu proved_draws=%llu unknown_draws=%llu sealed=%llu invalid=%llu clone_attempts=%llu cloned=%llu sample_attempts=%llu sample_rasters=%llu sample_timely=%llu\n",
        W(frames),W(markers),W(values),W(used),W(grouped),W(blocked),W(conflicts),W(proved_draws),W(unknown_draws),
        W(sealed),W(invalid),W(clone_attempts),W(cloned),W(sample_attempts),W(sample_rasters),W(sample_timely));
    fprintf(stderr,"DVR120_WRITER_PLAN pairs=%llu pair_rejected=%llu allocation_failed=%llu groups=%llu admitted=%llu proof=%llu identity=%llu camera_identity=%llu state=%llu geometry=%llu uniform=%llu view=%llu palette=%llu member=%llu value=%llu math=%llu composition=%llu unchanged=%llu\n",
        W(plan.pairs),W(plan.pair_rejected),W(plan.allocation_failed),W(plan.groups),W(plan.outcome[DVR_WRITER_ADMITTED]),
        W(plan.outcome[DVR_WRITER_DRAW_PROOF]),W(plan.outcome[DVR_WRITER_DRAW_ID]),W(plan.outcome[DVR_WRITER_DRAW_CAMERA]),
        W(plan.outcome[DVR_WRITER_DRAW_STATE]),W(plan.outcome[DVR_WRITER_DRAW_GEOMETRY]),W(plan.outcome[DVR_WRITER_DRAW_UNIFORM]),
        W(plan.outcome[DVR_WRITER_DRAW_VIEW]),W(plan.outcome[DVR_WRITER_DRAW_PALETTE]),W(plan.outcome[DVR_WRITER_MEMBER]),
        W(plan.outcome[DVR_WRITER_VALUE]),W(plan.outcome[DVR_WRITER_MATH]),W(plan.outcome[DVR_WRITER_COMPOSITION]),W(plan.outcome[DVR_WRITER_UNCHANGED]));
    fprintf(stderr,"DVR120_WRITER_HISTORY matched=%llu unmatched=%llu camera_matched=%llu camera_admitted=%llu\n",
        W(plan.matched_operations),W(plan.unmatched_operations),W(plan.camera_matched),W(plan.camera_admitted));
#undef W
    dvr120_release_output(c,&c->sample.output);
    dvr_desktop_endpoint_destroy(endpoint);
    SDL_GL_MakeCurrent(NULL,NULL);return NULL;
}

static int dvr120_on(const char *key) { const char *v=getenv(key);return v&&!strcmp(v,"1"); }
static __attribute__((noinline)) int dvr_desktop120_start(void) {
    dvr120_trace_start();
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
    if(!dvr120_enabled){dvr120_trace_finish(1);return;}
    Dvr120Consumer *c=&dvr120_consumer;
    __atomic_store_n(&c->stop,1,__ATOMIC_RELEASE);
    void *result=NULL;int joined=pthread_join(c->thread,&result);
    if(joined) {
        /* Without a joined worker, neither its counters nor GL objects
         * may be read/destroyed by the owner. Fail closed at shutdown. */
        fprintf(stderr,"DVR_DESKTOP120: worker_exit=%d worker_counters_unavailable=1 missed_deadline=%u swap_fail=%u restore_fail=%u\n",
            joined,dvr120_missed_deadline,dvr120_swap_fail,dvr120_restore_fail);
        dvr120_enabled=0;dvr120_trace_finish(0);return;
    }
    SDL_GL_MakeCurrent(win,ctx);SDL_GL_DestroyContext(c->context);c->context=NULL;
    dvr_desktop_composite_destroy(c->compositor);c->compositor=NULL;
    fprintf(stderr,"DVR_DESKTOP120: worker_exit=%d native=%u offers=%u early=%u normal_prepared=%u advanced=%u root=%u rejected=%u sample_ready=%u sample_expired=%u dropped=%u midpoint_presented=%u late=%u missed_deadline=%u swap_fail=%u restore_fail=%u\n",
        (int)(uintptr_t)result,dvr120_native_frames,dvr120_offers,dvr120_early,c->normal,c->advanced,c->needs_root,c->rejected,c->samples,c->expired,c->dropped,
        dvr120_presented,dvr120_late,dvr120_missed_deadline,dvr120_swap_fail,dvr120_restore_fail);
    dvr120_enabled=0;
    dvr120_trace_finish(1);
}
static int dvr120_simple_layout(void) {
    /* No missing or duplicated native UI on intermediate swaps. Other
     * modes retain the original exact native presentation until their
     * overlay lifetime has a separate proven contract. */
    return !g_separate&&!plat_single_screen_active()&&!g_layout_editing&&g_layout_edit.mode==LAYOUT_EDIT_NONE&&
        !g_menu_open&&!g_ne_state&&!g_ne_open&&!g_zoom_preview_active&&!g_osd_count&&
        !at_title()&&g_layout.visible[SCREEN_TOP]&&g_layout.ww>0&&g_layout.wh>0;
}
static int dvr120_locked(void) {
    return g_dbg_speed==100&&g_vsync_k==2&&g_vsync_lock&&g_pace.locked&&g_vsync_hz>119.f&&g_vsync_hz<121.f;
}
/* The owner publishes actual configuration at the beginning of the source
 * tick, before any request, even when there is no prior successful seal. */
void dvr_desktop120_source_begin(DvrCmdJournal *journal) {
    if(!dvr120_enabled||!journal)return;
    Dvr120Offer phase={.journal=journal,.ticket=dvr120_last_ticket,
        .scale=(unsigned)render_get_scale(),.wide_rows=(unsigned)TOP_W,
        .polyofs_scale=render_get_polyofs_scale(),.platform_frame=g_plat_frames};
    if(dvr120_last_swap&&phase.ticket.tick.tick&&dvr120_locked()&&dvr120_simple_layout()){
        uint64_t period=(uint64_t)(1e9/(double)g_vsync_hz+.5);
        if(period>1000000&&dvr120_last_swap<=UINT64_MAX-period)
            phase.deadline_ns=dvr120_last_swap+period-1000000;
    }
    dvr120_offer(&dvr120_consumer.phase,&phase);
}
static int dvr_desktop120_early_phase(void) {
    return dvr120_enabled&&__atomic_load_n(&dvr120_consumer.ready,__ATOMIC_ACQUIRE)&&
        dvr120_locked()&&dvr120_simple_layout();
}
static __attribute__((noinline)) void dvr_desktop120_offer(void) {
    extern long g_plat_frames;
    long frame=g_plat_frames+1;
    int measured=dvr120_trace_measured(frame);
    if(!dvr120_enabled&&!measured)return;
    dvr120_native_offer=(Dvr120Offer){0};dvr120_mid_swap=0;
    Dvr120Offer *o=&dvr120_native_offer;
    uint64_t offer_ns=0;unsigned accepted=0;
    if(dvr120_enabled&&__atomic_load_n(&dvr120_consumer.ready,__ATOMIC_ACQUIRE)) {
        o->journal=dvr_native_normal_journal();
        o->platform_frame=g_plat_frames;
        if(o->journal&&dvr_native_normal_present_ticket(o->platform_frame,&o->ticket.tick,&o->ticket.seal_ns)) {
            o->scale=(unsigned)render_get_scale();o->wide_rows=(unsigned)TOP_W;
            o->polyofs_scale=render_get_polyofs_scale();
            if(dvr120_locked()&&dvr120_simple_layout()) {
                uint64_t period=(uint64_t)(1e9/(double)g_vsync_hz+.5);
                offer_ns=plat_ticks_ns();
                o->deadline_ns=dvr120_deadline(&dvr120_last_ticket,&o->ticket,dvr120_last_swap,period,offer_ns,1000000);
                if(o->deadline_ns)++dvr120_early;
            }
            if(!offer_ns&&dvr120_trace_ticket(frame,&o->ticket))offer_ns=plat_ticks_ns();
            if(dvr120_offer(&dvr120_consumer.inbox,o)){++dvr120_offers;accepted=1;}else o->deadline_ns=0;
        }
    }
    if(dvr120_trace_ticket(frame,&o->ticket)) {
        dvr120_trace_native_ticket=o->ticket;
        /* Disabled/worker-not-ready: read the actual native ticket solely
         * for evidence, not as a mailbox offer or scheduler predecessor. */
        if(!dvr120_trace_native_ticket.tick.tick)
            dvr_native_normal_present_ticket(g_plat_frames,&dvr120_trace_native_ticket.tick,&dvr120_trace_native_ticket.seal_ns);
        if(!offer_ns)offer_ns=plat_ticks_ns();
        if(frame==DVR120_TRACE_FIRST) {
            int interval=0;if(!SDL_GL_GetSwapInterval(&interval))interval=0;
            unsigned hz=g_vsync_hz>0.f&&g_vsync_hz<10000.f?(unsigned)(g_vsync_hz*1000.f+.5f):0;
            dvr120_trace_run(frame,dvr120_enabled,hz,interval,!g_separate,
                g_dbg_speed==100&&g_vsync_lock&&g_pace.locked);
        }
        dvr120_trace_offer_row(frame,&dvr120_trace_native_ticket,offer_ns,o->deadline_ns,accepted);
        if(dvr120_raster_at(frame)) {
            unsigned tex[2]={screens[0].color,screens[1].color};
            unsigned width[2]={(unsigned)screens[0].w,(unsigned)screens[1].w};
            unsigned height[2]={(unsigned)screens[0].h,(unsigned)screens[1].h};
            dvr120_capture_raster(&dvr120_owner_trace,frame,&dvr120_trace_native_ticket,
                T120_REFERENCE,0,tex,width,height);
        }
    }
}
static int dvr120_fps_overlay(void) {
    if(g_layout_cfg.fps_mode!=LAYOUT_FPS_OVERLAY)return 1;
    UiMetrics m;
    ui_get_window_metrics(win,g_layout.ww,g_layout.wh,&m);
    if(!ui_begin(g_layout.ww,g_layout.wh))return 0;
    ui_fps_pill(&g_layout,&m,uid_maxf(13.0f*m.scale,13.0f));
    ui_end();
    return 1;
}
static void dvr120_exact_lcds(void) {
    unsigned tex[2]={screens[0].color,screens[1].color};
    if(!dvr_desktop_composite_draw(dvr120_consumer.compositor,0,&g_layout,&g_layout_cfg,tex)||!dvr120_fps_overlay())
        plat_composite(&g_layout);
}
static __attribute__((noinline)) void dvr_desktop120_intermediate(SDL_Window *last) {
    if(!dvr120_enabled||last!=win||!dvr120_native_offer.deadline_ns||!dvr120_locked()||!dvr120_simple_layout())return;
    Dvr120Consumer *c=&dvr120_consumer;
    Dvr120Offer *o=&dvr120_native_offer;
    /* An optional sample cannot delay native submission. */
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
    if(!dvr120_fps_overlay()){dvr120_exact_lcds();goto restore;}
    uint64_t submit_ns=plat_ticks_ns();
    if(submit_ns>=o->deadline_ns){++dvr120_late;dvr120_exact_lcds();goto restore;}
    /* Split the existing two-refresh wait only when the fractional raster
     * is already ready. No wait for the worker, no fabricated intermediate
     * and no fractional frame following its newer exact endpoint. */
    int ok=SDL_GL_SwapWindow(win);
    uint64_t return_ns=plat_ticks_ns();
    dvr120_trace_swap(g_plat_frames,&s->ticket,1,s->output.previous_tick,g_pad_timing.snap_ns,
        submit_ns,return_ns,o->deadline_ns,actual,ok);
    if(!ok){++dvr120_swap_fail;dvr120_exact_lcds();goto restore;}
    dvr120_mid_swap=return_ns;++dvr120_presented;
    dvr120_exact_lcds();dvr120_restore_interval=interval;goto release;
restore:
    if(!SDL_GL_SetSwapInterval(interval)||!SDL_GL_GetSwapInterval(&actual)||actual!=interval)++dvr120_restore_fail;
release:
    __atomic_store_n(&s->state,DVR120_RETIRED,__ATOMIC_RELEASE);
}
/* Owner hook before perf_present_begin; query only in the opt-in measured
 * window, and never insert a second timestamp between perf and native swap. */
static int dvr_desktop120_swap_interval(void) {
    int interval=0;
    if(dvr120_trace_measured(g_plat_frames)&&!SDL_GL_GetSwapInterval(&interval))interval=0;
    return interval;
}
static __attribute__((noinline)) void dvr_desktop120_presented(long frame,uint64_t input_ns,
        uint64_t submit_ns,uint64_t swap_ret,int interval,int ok) {
    dvr120_trace_swap(frame,&dvr120_trace_native_ticket,0,0,input_ns,submit_ns,swap_ret,0,interval,ok);
    if(!dvr120_enabled)return;
    ++dvr120_native_frames;
    if(dvr120_restore_interval) {
        int actual=0;
        if(!SDL_GL_SetSwapInterval(dvr120_restore_interval)||!SDL_GL_GetSwapInterval(&actual)||
           actual!=dvr120_restore_interval)++dvr120_restore_fail;
        dvr120_restore_interval=0;
    }
    if(dvr120_mid_swap&&dvr120_last_swap&&dvr120_locked()) {
        uint64_t period=(uint64_t)(1e9/(double)g_vsync_hz+.5);
        /* CPU swap-return evidence only; physical scanout needs independent
         * timing acceptance. Count any additional refresh of delay. */
        if(swap_ret>dvr120_last_swap+2*period+period/2)++dvr120_missed_deadline;
    }
    if(ok){dvr120_last_swap=swap_ret;dvr120_last_ticket=dvr120_native_offer.ticket;}
    else {dvr120_last_swap=0;dvr120_last_ticket=(DvrDesktopEndpointTicket){0};}
}
