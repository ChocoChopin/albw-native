#include "dvr_command_native.h"
#include "h3d.h"
#include "dvr_command_coverage.h"
#include "dvr_h3d_lifetime.h"
#include "../platform/platform.h"
#include "../platform/gl.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

unsigned dvr_native_observer_enabled;
unsigned dvr_native_resource_enabled;
unsigned dvr_native_profile_active;
unsigned dvr_native_gap_watch;
static DvrCmdSource *source;
/* Published once a strict normal seal succeeds. Production source lifetime
 * is the process; withdrawal never frees it. Only test teardown destroys
 * the source, after the test consumer has stopped. */
static DvrCmdJournal *normal_journal;
static unsigned normal_root_requested;
static struct {
    DvrCmdTick identity;
    uint64_t seal_ns;
    long platform_frame;
    int valid;
} normal_present; /* original owner only */
static pthread_t owner;
static unsigned discontinuity;
static int attempted, active;
static unsigned depth;
static uint64_t tick, cut=1, scene, start_ns, report_count;
static int32_t last_area=-1;
typedef struct { uintptr_t address; uint64_t revision; DvrCmdRef ref; } BlobCache;
static BlobCache *blobs;
static uint32_t blob_slots;
typedef struct { uintptr_t owner; uint32_t name; DvrCmdResourceBinding binding; DvrCmdRef ref; uint64_t emitted_tick; uint16_t emitted_levels; } ResourceCache;
static ResourceCache *resources;
static uint32_t resource_slots;
/* The consumer replaces exact descriptor generations, independently of the
 * native cache owner. This is a witness of emitted definitions in this one
 * candidate, not a second resource ownership cache. A collision merely
 * forgets an optimization; it cannot suppress a required definition. */
typedef struct { DvrCmdResourceBinding binding; DvrCmdRef ref; uint64_t epoch; } DefinitionCache;
static DefinitionCache *definitions;
static uint64_t resource_uploads, resource_reuse, resource_misses, unproven;
static uint64_t resource_miss_kind[DVR_CMD_RES_LIGHT_LUT+1], resource_copy_failures;
static uint64_t startup_uploads,startup_bytes,startup_cuts;
static int bootstrap_attempted,bootstrap_enabled;
static int incomplete,registry_started,missing_recorded;
static unsigned registry_closed,scanout_seen,scanout_valid,scanout_bad;
static DvrCmdTick current_identity,gap_previous;
static uint64_t gap_seal,gap_epoch=1,gap_checks,gap_clean,gap_blocked;
static unsigned gap_mutations,gap_previous_structure,gap_mutation_union;
static DvrNativeGapAudit gap_last;
static DvrNativeRootAudit root_audit,root_last;
static const ROp *recorded_op;
static unsigned recorded_issued,recorded_submitted,root_resetting;
static DvrCmdDrawIssued recorded_input;
static uint64_t root_complete_count,root_blocked_count;
typedef struct {
    uint64_t normal_roots,normal_deltas,rejected_roots,rejected_deltas;
    uint64_t longest_chain,current_chain,last_tick,last_base,last_seal_ns;
    uint64_t first_hist[13];
    uint64_t surface_hist[DVR_NATIVE_SURFACE_REASON_COUNT];
    DvrNativeSurfaceFailure surface;
    unsigned first_blocker,blocker_union,first_state,first_detail;
} NativeClosureStats;
static NativeClosureStats closure_stats;
static DvrNativeCoverage coverage;
static DvrNativeRangeProof range_writer;
static uint64_t range_generation;
static unsigned range_valid;
static uint64_t surface_epoch=1;
typedef struct { DvrCmdRef ref; DvrCmdResourceBinding binding; } NativeSelected;
static struct { NativeSelected layout,index,vertex[H3D_MAX_VBUF]; } selected;
/* Diagnostic only: retain one first issued draw per missing attachment,
 * never a frame history. Copy bounded CPU-owned immutable selections; the
 * normal journal, admission decisions and GL execution remain unchanged. */
enum { SURFACE_PROBE_VERTICES=48, SURFACE_PROBE_RESOURCES=2+H3D_MAX_VBUF };
typedef struct {
    uint64_t generation,key,bytes;
    unsigned stride,count;
} SurfaceProbeResource;
typedef struct {
    long frame;
    uint64_t tick;
    DvrNativeSurfaceFailure failure;
    DvrCmdDrawIssued draw;
    DvrNativeAppliedDraw applied;
    RFragState frag;
    int program,variant;
    unsigned bools,tex_enable,fog_mode,palette,op_flags,n,geometry_complete;
    uint64_t op_pointer;
    unsigned op_a,op_b,op_c;
    SurfaceProbeResource resources[SURFACE_PROBE_RESOURCES];
    unsigned vertex[SURFACE_PROBE_VERTICES],attributes[SURFACE_PROBE_VERTICES];
    float attr[SURFACE_PROBE_VERTICES][3][4]; /* position, bone index, weights */
    float vsf[RENDER_VS_FLOATS*4];
} SurfaceProbe;
static SurfaceProbe surface_probes[2];
static int surface_probe_enabled;
/* First distinct failures only; no live uniform values, GL queries or
 * measured-window logging. These identify the actual original draw. */
typedef struct {
    DvrNativeReadFailure failure;
    DvrCmdLocation at;
    long frame;
    uint64_t tick;
    int program,variant;
    unsigned bools,tex_enable,tex2_tc1;
} NativeReadProbe;
static NativeReadProbe read_probes[8];
static unsigned read_probe_count;
static struct {
    NativeSelected stream,index;
    uintptr_t key;
    uint32_t type,count,stride,first,last;
    float constant[4];
    int enabled;
} dynamic_input;
typedef struct { uint64_t generations[2+H3D_MAX_VBUF]; unsigned mode,mask; } PaletteProof;
static PaletteProof palette_proofs[256];
static int closure_enabled,normal_previous,request_deferred,submission_enabled;
/* Owner-only boundary audit. A dispatch is recorded before native request
 * execution; publication is counted only when immutable storage is exposed. */
static uint64_t submission_dispatches,submission_completions,submission_publications;
static uint64_t submission_draw_publications;
static uint64_t submission_roots,submission_dispatch_ns,submission_after_dispatch_ns,submission_max_ns;
static unsigned closure_fault_serial;
static DvrCmdGraphicsRequest deferred_request;
static uint64_t request_occurrence,request_ticket;
static uint32_t request_kind;
static long window_first,window_last=119,platform_frame;
static int window_configured,window_invalid,window_ended;
static unsigned profile_every;
static uint64_t author_epoch;
static DvrCmdAuthoredCall author_call;
static int author_armed;
/* Original recording and dispatch are separate. The gfx request sidecar
 * carries this exact token, without changing the guest-saved request ABI. */
typedef struct {
    uint64_t token;
    uint32_t renderer,role,eye,draws;
    unsigned claimed,invalid,has_group,sealed,pending;
    DvrCmdCameraWriter group;
} AuthoredPass;
enum { AUTHORED_PASS_SLOTS=64 };
static AuthoredPass authored_passes[AUTHORED_PASS_SLOTS];
static unsigned authored_pass_count;
static AuthoredPass *recording_pass,*executing_pass;
static uint64_t authored_pass_serial;
static struct {uint64_t passes,claimed,queued,dispatched,camera,closed,armed,taken;} author_audit;
static uint64_t profile_ns,profile_hooks,init_ns;
static DvrCmdStats profile_before;
/* Exact sparse phase receipts are written only on sampled ticks and flushed
 * after the inclusive window. Never put extra diagnostic I/O in the measured
 * tick. 4096 is the configured maximum inclusive window length. */
typedef struct {
    long frame;
    uint64_t tick,begin_ns,alloc_ns,sync_ns,start_log_ns,source_begin_ns;
    uint64_t seal_work_ns,profile_log_ns,report_log_ns,read_ns,read_calls,writer_ops;
    uint64_t observer_ns,hooks,bytes,version_bytes,adopted_bytes;
    int candidate;
} NativePhaseReceipt;
static NativePhaseReceipt phase_current,phase_receipts[4096];
static unsigned phase_n,phase_sampling;
static uint64_t bootstrap_log_ns,phase_dropped,phase_discarded;
/* Typed diagnostic snapshots, formatted only after the sampled window.
 * At most 36 periodic reports for 4096 ordinary ticks. Extra ticks can
 * exhaust this budget; an explicit invalid end then prevents acceptance. */
typedef struct {
    DvrCmdSourceStats a;
    DvrCmdStats b;
    long platform_frame;
    uint64_t tick,scene,cut,last_seal_ns,start_ns;
    uint64_t resource_uploads,resource_reuse,resource_misses,unproven;
    uint64_t startup_uploads,startup_bytes,startup_cuts,resource_copy_failures;
    uint64_t gap_checks,gap_clean,gap_blocked,root_complete_count,root_blocked_count;
    int bootstrap_enabled,closure_enabled;
    unsigned gap_mutation_union;
    DvrNativeGapAudit gap_last;
    DvrNativeRootAudit root_last;
    NativeClosureStats closure_stats;
    uint64_t resource_miss_kind[DVR_CMD_RES_LIGHT_LUT+1];
} NativeReport;
static NativeReport reports[64];
static unsigned report_n;
static uint64_t report_dropped;
static int bootstrap_receipt,start_receipt,observer_ok;
static uint64_t bootstrap_init_ns;
static struct {
    uint64_t uploads,bytes,cuts,failures;
    size_t retained,peak;
} startup_snapshot;
static void phase_abort(void) {
    if(phase_sampling)++phase_discarded;
    phase_sampling=0;
    __atomic_store_n(&dvr_native_profile_active,0,__ATOMIC_RELAXED);
}
static uint64_t phase_elapsed(uint64_t start) {
    uint64_t now=start?plat_ticks_ns():0;
    return now>=start?now-start:0;
}
static int owner_thread(void) { return __atomic_load_n(&dvr_native_resource_enabled,__ATOMIC_ACQUIRE) && pthread_equal(pthread_self(),owner); }
static void normal_withdraw(void) {
    normal_present.valid=0;
    __atomic_store_n(&normal_journal,NULL,__ATOMIC_RELEASE);
}
void dvr_native_gap_note(unsigned mutations) {
    if(!owner_thread()) { dvr_native_discontinuity(); return; }
    unsigned watch=__atomic_load_n(&dvr_native_gap_watch,__ATOMIC_RELAXED);
    if(watch&DVR_NATIVE_WATCH_GAP)gap_mutations|=mutations;
    if((watch&DVR_NATIVE_WATCH_ROOT)&&active) {
        if(mutations&DVR_NATIVE_GAP_REPLAY)dvr_native_root_block(DVR_NATIVE_ROOT_REPLAY);
        if((mutations&DVR_NATIVE_GAP_TARGET)&&!root_resetting&&(!recorded_op||recorded_op->type!=ROP_TARGET))
            dvr_native_root_block(DVR_NATIVE_ROOT_UNSCOPED);
        if(!recorded_op&&!root_resetting&&(mutations&(DVR_NATIVE_GAP_COMMAND|DVR_NATIVE_GAP_STATE|
            DVR_NATIVE_GAP_DRAW|DVR_NATIVE_GAP_MUTABLE_ACCESS|DVR_NATIVE_GAP_TARGET)))dvr_native_root_block(DVR_NATIVE_ROOT_UNSCOPED);
    }
}
void dvr_native_root_block(unsigned reason) {
    if(!owner_thread()){dvr_native_discontinuity();return;}
    if(!active||!dvr_native_root_watching())return;
    unsigned first=!(root_audit.blockers&reason);
    if(!root_audit.first_blocker)root_audit.first_blocker=reason;
    root_audit.blockers|=reason;
    if(first)dvr_native_unproven();
}
static int draw_op(const ROp *op) {
    return op->type==ROP_DRAW||(op->type==ROP_EXT&&op->u.ext.kind==H3D_DRAW);
}
void dvr_native_check_op(const ROp *op) {
    if(!owner_thread()){dvr_native_discontinuity();return;}
    if(active&&dvr_native_root_watching()&&op!=recorded_op)dvr_native_root_block(DVR_NATIVE_ROOT_UNSCOPED);
}
static void record_draw_input(const DvrCmdDrawIssued *draw,unsigned flags) {
    if(closure_enabled){
        uint64_t p=dvr_native_profile_begin();
        DvrCmdSource *s=dvr_native_source();
        uint64_t key=dvr_cmd_source_invocation(s);
        DvrCmdDrawIssued shape=dvr_cmd_draw_shape(recorded_op), actual={0};
        if(draw){actual=*draw;actual.domain=shape.domain;}
        int valid=draw&&key&&request_kind==DVR_CMD_REQ_COMMAND&&
            dvr_cmd_draw_matches(shape,actual);
        dvr_native_profile_end(p);
        if(!valid)
            dvr_native_root_block(DVR_NATIVE_ROOT_BAD_SCOPE);
        else if(!(root_audit.blockers&DVR_NATIVE_ROOT_OVERRIDE)){
            DvrCmdObservation o={.kind=DVR_CMD_OBS_DRAW_ISSUED,.flags=flags,.u.draw=actual};
            dvr_cmd_source_draw_membership(s,executing_pass&&!executing_pass->invalid?executing_pass->token:0,&o.u.draw);
            if(!root_audit.blockers){
                p=dvr_native_profile_begin();
                o.u.draw.palette_mask=render_dvr_root_draw_state(draw);
                if(p){phase_current.read_ns+=phase_elapsed(p);++phase_current.read_calls;}
                dvr_native_profile_end(p);
            }
            dvr_native_observation(&o,key);
            if(flags==DVR_CMD_OBS_SUBMITTED&&!root_audit.blockers&&coverage.registry==2&&
               dvr_cmd_source_submission_publish(s))++submission_draw_publications;
        }
    }
}
void dvr_native_root_draw_submit(const DvrCmdDrawIssued *draw) {
    if(!submission_enabled||!active||!dvr_native_root_watching())return;
    if(!owner_thread()){dvr_native_discontinuity();return;}
    if(!draw||!recorded_op||!draw_op(recorded_op)||recorded_issued||recorded_submitted){
        dvr_native_root_block(DVR_NATIVE_ROOT_BAD_SCOPE);return;
    }
    recorded_input=*draw;recorded_submitted=1;
    record_draw_input(draw,DVR_CMD_OBS_SUBMITTED);
}
void dvr_native_root_draw_issued(const DvrCmdDrawIssued *draw) {
    if(!owner_thread()){dvr_native_discontinuity();return;}
    if(!active||!dvr_native_root_watching())return;
    if(!recorded_op||!draw_op(recorded_op)||recorded_issued++) {
        dvr_native_root_block(DVR_NATIVE_ROOT_BAD_SCOPE);return;
    }
    ++root_audit.draws_issued;
    if(executing_pass){if(executing_pass->draws==UINT32_MAX)executing_pass->invalid=1;else ++executing_pass->draws;}
    if(recorded_submitted){
        const DvrCmdDrawIssued *a=&recorded_input;
        if(!draw||!dvr_cmd_draw_matches(*a,*draw)||a->instances!=draw->instances||
           a->instance_key!=draw->instance_key||a->instance_generation!=draw->instance_generation)
            dvr_native_root_block(DVR_NATIVE_ROOT_BAD_SCOPE);
    }else record_draw_input(draw,DVR_CMD_OBS_EXECUTED);
}
int dvr_native_closure_active(void) {
    return owner_thread()&&active&&closure_enabled&&dvr_native_root_watching();
}
int dvr_native_closure_tracking(void) { return owner_thread()&&closure_enabled; }
uint64_t dvr_native_surface_epoch(void) {
    return dvr_native_closure_tracking()&&!__atomic_load_n(&discontinuity,__ATOMIC_ACQUIRE)?surface_epoch:0;
}
void dvr_native_surface_invalidate(void) {
    if(!owner_thread()){dvr_native_discontinuity();return;}
    if(surface_epoch)surface_epoch=surface_epoch==UINT64_MAX?0:surface_epoch+1;
}
void dvr_native_range_invalidate(void) {
    __atomic_store_n(&range_valid,0,__ATOMIC_RELEASE);
}
void dvr_native_range_write(unsigned writer,const RFragState *frag) {
    if(!owner_thread()){dvr_native_range_invalidate();return;}
    if(!closure_enabled)return;
    dvr_native_range_invalidate();
    if(!frag||writer<DVR_NATIVE_RANGE_RESET||writer>DVR_NATIVE_RANGE_DEPTHMAP||
       range_generation==UINT64_MAX||frag->wbuffer>1||!isfinite(frag->depth_near)||!isfinite(frag->depth_far))return;
    range_writer=(DvrNativeRangeProof){.generation=++range_generation,.writer=writer,.wbuffer=frag->wbuffer,
        .near_value=frag->depth_near,.far_value=frag->depth_far};
    __atomic_store_n(&range_valid,1,__ATOMIC_RELEASE);
}
int dvr_native_range_proof(const RFragState *actual,DvrNativeRangeProof *proof) {
    if(!dvr_native_closure_tracking()||!actual||!proof||!__atomic_load_n(&range_valid,__ATOMIC_ACQUIRE))return 0;
    /* Recheck the exact live logical fields: a raw escape, a different
     * mutation or a noncanonical restore must never become a seed. */
    if(actual->wbuffer!=range_writer.wbuffer||memcmp(&actual->depth_near,&range_writer.near_value,sizeof(float))||
       memcmp(&actual->depth_far,&range_writer.far_value,sizeof(float))){dvr_native_range_invalidate();return 0;}
    *proof=range_writer;
    return !!__atomic_load_n(&range_valid,__ATOMIC_ACQUIRE);
}
int dvr_native_initial_writers(void) {
    return dvr_native_closure_active()&&!current_identity.base_tick&&registry_started&&!registry_closed;
}
void dvr_native_initial_range(const RFragState *actual) {
    if(!dvr_native_initial_writers())return;
    DvrNativeRangeProof proof;
    if(!dvr_native_range_proof(actual,&proof)||!dvr_cmd_retained_range_valid(&proof))return;
    DvrCmdObservation o={.kind=DVR_CMD_OBS_RETAINED_RANGE,.flags=DVR_CMD_OBS_EXECUTED,.u.range=proof};
    dvr_native_observation(&o,0);
}
void dvr_native_initial_clear(const DvrCmdSurfaceDesc *surface,const DvrNativeSurfaceClearProof *proof) {
    if(!dvr_native_initial_writers()||!surface||!proof||
       proof->generation!=surface->generation||proof->epoch!=dvr_native_surface_epoch()||!proof->epoch||
       proof->fault_serial!=__atomic_load_n(&g_dvr_gl_fault_serial,__ATOMIC_RELAXED))return;
    DvrCmdObservation o={.kind=DVR_CMD_OBS_RETAINED_CLEAR,.flags=DVR_CMD_OBS_EXECUTED,
        .u.retained_clear={.surface=*surface,.epoch=current_identity.cut,.writer_generation=proof->writer_generation,
            .writer=proof->writer,.value=proof->value,.bits=proof->bits}};
    if(dvr_cmd_retained_clear_valid(&o.u.retained_clear))dvr_native_observation(&o,surface->key);
}
static unsigned selected_palette(unsigned variant,unsigned bools);
static int selected_dynamic(int program,unsigned bools,unsigned coordinates,const float *vsf,DvrNativeReadFailure *failure);
static void capture_surface_probe(int program,int variant,const RFragState *frag,unsigned tex_enable,
    unsigned fog_mode,const float *vsf,unsigned bools,unsigned palette,const DvrCmdDrawIssued *draw,
    const DvrNativeAppliedDraw *applied);
int dvr_native_surface_probe_needed(void) {
    if(!surface_probe_enabled||!dvr_native_closure_active()||root_audit.blockers)return 0;
    if(coverage.color&&!nc_known(&coverage,coverage.color)&&!surface_probes[0].failure.reason)return 1;
    return coverage.depth_attached&&!nc_known(&coverage,coverage.depth)&&!surface_probes[1].failure.reason;
}
int dvr_native_depth_overwrite_needed(void) {
    return dvr_native_closure_active()&&!root_audit.blockers&&coverage.depth_attached&&
        !nc_known(&coverage,coverage.depth);
}
static void dynamic_release(void) {
    if(dynamic_input.stream.ref.generation)dvr_cmd_version_release(dvr_cmd_source_journal(source),dynamic_input.stream.ref);
    if(dynamic_input.index.ref.generation)dvr_cmd_version_release(dvr_cmd_source_journal(source),dynamic_input.index.ref);
    memset(&dynamic_input,0,sizeof dynamic_input);
}
void dvr_native_dynamic_attribute(uintptr_t key,unsigned type,unsigned count,unsigned stride,
    const float *constant,uint32_t first,uint32_t last) {
    if(!dvr_native_closure_active()||!recorded_op||recorded_op->type!=ROP_DRAW)return;
    dynamic_input.enabled=1;dynamic_input.key=key;dynamic_input.type=type;dynamic_input.count=count;
    dynamic_input.stride=stride;dynamic_input.first=first;dynamic_input.last=last;
    if(!key&&constant)memcpy(dynamic_input.constant,constant,sizeof dynamic_input.constant);
}
void dvr_native_dynamic_select(const DvrCmdResourceBinding *b,DvrNativeUpload *u) {
    if(!dynamic_input.enabled||!u->ref.generation)return;
    NativeSelected *sel=b->kind==DVR_CMD_RES_STREAM?&dynamic_input.stream:
        b->kind==DVR_CMD_RES_INDEX?&dynamic_input.index:NULL;
    if(!sel||sel->ref.generation){dvr_native_root_block(DVR_NATIVE_ROOT_BAD_SCOPE);return;}
    *sel=(NativeSelected){u->ref,*b};u->ref=DVR_CMD_NO_REF;
}
static void surface_block(unsigned reason,unsigned observation,uint64_t generation,uint64_t key) {
    if(!root_audit.surface.reason){
        DvrNativeSurfaceFailure *f=&root_audit.surface;
        *f=(DvrNativeSurfaceFailure){.reason=reason,.observation=observation,.generation=generation,.key=key,.request=request_occurrence};
        DvrNativeSurface *s=nc_surface(&coverage,generation);
        if(!f->key&&s)f->key=s->desc.key;
        DvrCmdLocation loc;
        if(dvr_cmd_source_cursor(source,&loc)){f->source=loc.source;f->occurrence=loc.occurrence;f->at=loc.at;}
    }
    dvr_native_root_block(DVR_NATIVE_ROOT_UNKNOWN_SURFACE);
}
static void surface_observation_block(const DvrCmdObservation *o) {
    const DvrCmdSurfaceDesc *sd=&o->u.surface.src,*dd=&o->u.surface.dst;
    unsigned reason=DVR_NATIVE_SURFACE_REGISTRY_EFFECT;
    const DvrCmdSurfaceDesc *d=dd;
    switch(o->kind){
    case DVR_CMD_OBS_TRANSFER:case DVR_CMD_OBS_COPY:
        if(!nc_known(&coverage,sd->generation)){reason=DVR_NATIVE_SURFACE_BLIT_SOURCE;d=sd;}
        else if(!(o->flags&DVR_CMD_OBS_FULL_DST)&&!nc_known(&coverage,dd->generation))reason=DVR_NATIVE_SURFACE_BLIT_DEST;
        break;
    case DVR_CMD_OBS_RTT:reason=DVR_NATIVE_SURFACE_RTT;d=sd;break;
    case DVR_CMD_OBS_SCANOUT:reason=DVR_NATIVE_SURFACE_SCANOUT;d=sd;break;
    case DVR_CMD_OBS_TARGET:reason=DVR_NATIVE_SURFACE_TARGET;break;
    default:break;
    }
    surface_block(reason,o->kind,d->generation,d->key);
}
unsigned dvr_native_root_draw_state(int program,int variant,const RFragState *frag,
    unsigned tex_enable,unsigned tex2_tc1,const RTexUnit *units,unsigned fog_mode,const float *vsf,unsigned bools,
    const DvrCmdDrawIssued *draw,const DvrNativeAppliedDraw *applied) {
    if(!dvr_native_closure_active()||!recorded_op)return 0;
    unsigned palette=program==RPROG_H3D_DEFAULT?selected_palette((unsigned)variant,bools):0;
    DvrNativeReadFailure failure={0};
    if(coverage.range_seed){
        DvrNativeRangeProof proof;
        if(!dvr_native_range_proof(frag,&proof))coverage.writes.frag&=~NF_RANGE;
    }
    if(!nc_draw(&coverage.writes,recorded_op,program,variant,tex_enable,units,fog_mode,vsf,bools,fraglight_env(),palette,&failure)||
       !selected_dynamic(program,bools,dvr_cmd_font_texcoord_mask(tex_enable,tex2_tc1),vsf,&failure)){
        if(!root_audit.first_blocker){
            root_audit.first_state=failure.category;root_audit.first_detail=failure.detail;
            unsigned i=0;
            for(;i<read_probe_count;i++){
                const NativeReadProbe *p=read_probes+i;
                if(p->failure.category==failure.category&&p->failure.detail==failure.detail&&
                   p->program==program&&p->variant==variant&&p->tex_enable==tex_enable&&p->tex2_tc1==tex2_tc1)break;
            }
            if(i==read_probe_count&&i<sizeof read_probes/sizeof *read_probes){
                NativeReadProbe *p=read_probes+read_probe_count++;
                *p=(NativeReadProbe){.failure=failure,.frame=platform_frame,.tick=tick,.program=program,
                    .variant=variant,.bools=bools,.tex_enable=tex_enable,.tex2_tc1=tex2_tc1};
                dvr_cmd_source_cursor(source,&p->at);
            }
        }
        dvr_native_root_block(DVR_NATIVE_ROOT_UNKNOWN_STATE);
    }
    /* A depth-independent overwrite can carry a conditional coverage
     * obligation. The consumer must prove every sample was actually written
     * before exposing any result; this ledger does not assert raster coverage. */
    if(coverage.registry!=2||!coverage.ready||(!coverage.color&&!coverage.depth))
        surface_block(DVR_NATIVE_SURFACE_TARGET,DVR_CMD_OBS_DRAW_ISSUED,coverage.color?coverage.color:coverage.depth,0);
    else if(coverage.color&&frag->color_mask&&!nc_known(&coverage,coverage.color))
        surface_block(DVR_NATIVE_SURFACE_DRAW_COLOR,DVR_CMD_OBS_DRAW_ISSUED,coverage.color,0);
    else if(coverage.depth_attached&&(frag->depth_test||frag->depth_write||frag->stencil_test)&&!nc_known(&coverage,coverage.depth)){
        DvrNativeSurface *d=nc_surface(&coverage,coverage.depth);
        if(!root_audit.blockers&&d&&d->desc.fmt==RDEPTH_D24S8&&program!=RPROG_EFT&&
           dvr_cmd_depth_overwrite(frag)&&applied&&applied->valid&&applied->depth_func_valid&&applied->stencil_valid&&
           applied->depth_test&&applied->depth_write&&applied->depth_func==0x0207&&
           applied->stencil_test&&applied->stencil_func==0x0207&&applied->stencil_write==255&&
           !applied->stencil_fail&&!applied->stencil_zfail&&!applied->stencil_zpass)
            d->known=2; /* conditional, never a retained clear or a GL result */
        else surface_block(DVR_NATIVE_SURFACE_DRAW_DEPTH,DVR_CMD_OBS_DRAW_ISSUED,coverage.depth,0);
    }
    if(applied)capture_surface_probe(program,variant,frag,tex_enable,fog_mode,vsf,bools,palette,draw,applied);
    return !root_audit.blockers&&draw&&draw->ext?palette:0;
}
void dvr_native_recorded_op(const ROp *op) {
    if(!dvr_native_root_watching()||!dvr_native_source()){render_exec_op(op);return;}
    const ROp *saved=recorded_op;
    unsigned issued=recorded_issued,submitted=recorded_submitted;
    DvrCmdDrawIssued input=recorded_input;
    if(saved&&saved->type!=ROP_CALL)dvr_native_root_block(DVR_NATIVE_ROOT_BAD_SCOPE);
    recorded_op=op;recorded_issued=recorded_submitted=0;
    ++root_audit.operations;
    if(closure_enabled&&(request_kind!=DVR_CMD_REQ_COMMAND||!registry_closed||scanout_seen))
        dvr_native_root_block(DVR_NATIVE_ROOT_REQUEST_ORDER);
    if(closure_enabled&&!root_audit.blockers){
        nc_write(&coverage.writes,op);
        if(phase_sampling)++phase_current.writer_ops;
    }
    int draw=draw_op(op)&&(!closure_enabled||dvr_cmd_draw_shape(op).count);
    if(draw){++root_audit.draw_operations;if(closure_enabled)memset(&selected,0,sizeof selected);}
    render_exec_op(op);
    if(draw&&closure_enabled)dynamic_release();
    if(draw&&!recorded_issued)dvr_native_root_block(DVR_NATIVE_ROOT_DRAW_DROPPED);
    recorded_op=saved;recorded_issued=issued;recorded_submitted=submitted;recorded_input=input;
}
void dvr_native_root_reset(int begin) {
    if(!owner_thread()){dvr_native_discontinuity();return;}
    if(!active||!dvr_native_root_watching())return;
    if(begin) {
        if(root_resetting||recorded_op||root_audit.operations||root_audit.reset_seen)
            dvr_native_root_block(DVR_NATIVE_ROOT_RESET);
        root_resetting=1;
        /* Initial reset may be observed inside the first root, but its
         * unstated fields are never seeded into the independent proof. */
        if(closure_enabled&&coverage.linked)dvr_native_root_block(DVR_NATIVE_ROOT_RESET);
    } else {
        if(!root_resetting)dvr_native_root_block(DVR_NATIVE_ROOT_RESET);
        root_resetting=0;root_audit.reset_seen=1;
    }
    /* A real initial reset is an operation boundary, not proof that all
     * state has been written. The consumer must still check every read. */
}
static void root_begin(int watching) {
    root_audit=(DvrNativeRootAudit){0};recorded_op=NULL;recorded_issued=recorded_submitted=root_resetting=0;
    recording_pass=executing_pass=NULL;authored_pass_count=0;
    if(watching)__atomic_fetch_or(&dvr_native_gap_watch,DVR_NATIVE_WATCH_ROOT,__ATOMIC_RELEASE);
}
static int root_complete(const DvrCmdPresent *present) {
    return present&&!incomplete&&!root_audit.blockers&&!recorded_op&&!root_resetting&&!request_ticket&&
        registry_started&&registry_closed&&scanout_seen==3&&!scanout_bad&&scanout_valid==3&&present->valid_mask==3&&
        root_audit.draw_operations==root_audit.draws_issued;
}
static void closure_account(int complete,int ok,uint64_t seal) {
    if(!closure_enabled)return;
    if(!complete&&!root_audit.first_blocker){
        unsigned reason=incomplete?DVR_NATIVE_ROOT_RESOURCE:DVR_NATIVE_ROOT_TERMINAL;
        root_audit.first_blocker=reason;root_audit.blockers|=reason;
    }
    if(complete&&!ok){
        root_audit.blockers|=DVR_NATIVE_ROOT_PUBLICATION;
        if(!root_audit.first_blocker)root_audit.first_blocker=DVR_NATIVE_ROOT_PUBLICATION;
    }
    closure_stats.last_tick=current_identity.tick;closure_stats.last_base=current_identity.base_tick;
    closure_stats.last_seal_ns=seal;closure_stats.first_blocker=root_audit.first_blocker;
    closure_stats.blocker_union|=root_audit.blockers;
    closure_stats.first_state=root_audit.first_state;closure_stats.first_detail=root_audit.first_detail;
    closure_stats.surface=root_audit.surface;
    if(root_audit.surface.reason&&root_audit.surface.reason<DVR_NATIVE_SURFACE_REASON_COUNT)
        ++closure_stats.surface_hist[root_audit.surface.reason];
    if(complete&&ok){
        if(current_identity.base_tick){++closure_stats.normal_deltas;++closure_stats.current_chain;}
        else {++closure_stats.normal_roots;closure_stats.current_chain=1;}
        if(closure_stats.current_chain>closure_stats.longest_chain)closure_stats.longest_chain=closure_stats.current_chain;
    }else{
        if(current_identity.base_tick)++closure_stats.rejected_deltas;
        else ++closure_stats.rejected_roots;
        closure_stats.current_chain=0;
        for(unsigned i=0;i<13;i++)if(root_audit.first_blocker&(1u<<i)){++closure_stats.first_hist[i];break;}
    }
}
static void root_close(int ok,const DvrCmdPresent *present) {
    if(!(__atomic_fetch_and(&dvr_native_gap_watch,~DVR_NATIVE_WATCH_ROOT,__ATOMIC_ACQ_REL)&DVR_NATIVE_WATCH_ROOT))return;
    root_audit.source_complete=ok&&root_complete(present);
    root_last=root_audit;
    if(root_audit.source_complete)++root_complete_count;else ++root_blocked_count;
}
static void gap_close(DvrCmdTick current,int begun) {
    gap_last=(DvrNativeGapAudit){0};
    if(!(__atomic_exchange_n(&dvr_native_gap_watch,0,__ATOMIC_ACQ_REL)&DVR_NATIVE_WATCH_GAP))return;
    unsigned dirty=gap_mutations;
    if(!begun||gap_previous.tick==UINT64_MAX||current.tick!=gap_previous.tick+1||
       current.scene!=gap_previous.scene||current.cut!=gap_previous.cut||
       gap_previous.time_ns>gap_seal||gap_seal>current.time_ns||
       current.time_ns<=gap_previous.time_ns||(!normal_previous&&gap_previous.base_tick)||current.base_tick)
        dirty|=DVR_NATIVE_GAP_LINEAGE;
    if(dirty||!gap_previous_structure) {
        if(gap_epoch!=UINT64_MAX)++gap_epoch;
        ++gap_blocked;
    } else ++gap_clean;
    ++gap_checks;gap_mutation_union|=dirty;
    gap_last=(DvrNativeGapAudit){.previous=gap_previous,.current=current,
        .previous_seal_ns=gap_seal,.epoch=gap_epoch,.mutations=dirty,
        .previous_structure=gap_previous_structure,.clean=!dirty&&gap_previous_structure};
    /* Only a successfully published, independently rooted NORMAL predecessor
     * can give this gap witness a persistent-state meaning. */
}
static void gap_open(int ok,const DvrCmdPresent *present,uint64_t seal) {
    gap_previous=current_identity;gap_seal=seal;gap_mutations=0;
    gap_previous_structure=ok&&present&&!incomplete&&registry_started&&registry_closed&&
        scanout_seen==3&&!scanout_bad&&scanout_valid==present->valid_mask;
    __atomic_store_n(&dvr_native_gap_watch,ok?DVR_NATIVE_WATCH_GAP:0,__ATOMIC_RELEASE);
}
uint64_t dvr_native_author_epoch(void) {
    return owner_thread()&&active&&!__atomic_load_n(&discontinuity,__ATOMIC_ACQUIRE)?author_epoch:0;
}
int dvr_native_author_arm(const DvrCmdAuthoredCall *call) {
    if(!dvr_native_author_epoch()||!call||author_armed||!call->blob||!call->bytes||
       !dvr_cmd_authored_call_owner_valid(call)||!call->mesh||!call->submesh||
       call->palette_count>20||call->pass||call->camera||call->branch>DVR_CMD_BRANCH_OTHER_WORLD)return 0;
    author_call=*call; author_armed=1; ++author_audit.armed; return 1;
}
int dvr_native_author_take(uint32_t blob,uint32_t bytes,DvrCmdAuthoredCall *call) {
    if(!call||!dvr_native_author_epoch()||!author_armed||author_call.blob!=blob||author_call.bytes!=bytes)return 0;
    *call=author_call; author_armed=0; ++author_audit.taken; return 1;
}
void dvr_native_author_end(void) { if(owner_thread())author_armed=0; }
uint64_t dvr_native_pass_begin(uint32_t renderer,uint32_t role,uint32_t eye) {
    if(!dvr_native_author_epoch()||!closure_enabled)return 0;
    if(recording_pass){recording_pass->invalid=1;return 0;}
    if(!renderer||role>2||eye>2||authored_pass_serial==UINT64_MAX||recorded_op||request_ticket||authored_pass_count==AUTHORED_PASS_SLOTS)return 0;
    recording_pass=&authored_passes[authored_pass_count++];
    *recording_pass=(AuthoredPass){.token=++authored_pass_serial,.renderer=renderer,.role=role,.eye=eye};
    ++author_audit.passes;
    return recording_pass->token;
}
uint64_t dvr_native_camera_generation(void) {
    if(!dvr_native_author_epoch()||!recording_pass||recording_pass->invalid)return 0;
    if(recording_pass->claimed){recording_pass->invalid=1;return 0;}
    recording_pass->claimed=1;++author_audit.claimed;return recording_pass->token;
}
uint64_t dvr_native_pass_record_request(void) {
    if(!dvr_native_author_epoch()||!recording_pass||recording_pass->invalid)return 0;
    if(recording_pass->pending==UINT32_MAX){recording_pass->invalid=1;return 0;}
    ++recording_pass->pending;++author_audit.queued;return recording_pass->token;
}
void dvr_native_pass_request_begin(uint64_t token) {
    if(!dvr_native_author_epoch())return;
    if(executing_pass){executing_pass->invalid=1;executing_pass=NULL;return;}
    if(!token||!authored_pass_count)return;
    uint64_t base=authored_passes[0].token;
    if(token<base||token-base>=authored_pass_count)return;
    AuthoredPass *p=&authored_passes[token-base];
    if(p->token!=token||!p->pending||p->invalid)return;
    executing_pass=p;++author_audit.dispatched;
}
#ifdef ALBW_TEST_HOOKS
/* The isolated native fixtures need not link the original constructor
 * wrappers. Without the actual registry they can prove frame-local scope
 * only; a nonzero stable tuple must fail closed. */
extern int dvr_h3d_lifetime_current(uint32_t,unsigned,unsigned,uint32_t,uint32_t,uint32_t,
    const DvrH3dLifetimeProof *) __attribute__((weak));
extern void dvr_h3d_pass_lifetime_reset(void) __attribute__((weak));
#endif
void dvr_native_camera_lifetime_reset(void) {
#ifdef ALBW_TEST_HOOKS
    if(!dvr_h3d_pass_lifetime_reset)return;
#endif
    dvr_h3d_pass_lifetime_reset();
}
static int camera_lifetime_current(const DvrCmdCameraWriter *w) {
    if(!dvr_cmd_camera_writer_valid(w))return 0;
    if(!w->renderer_lifetime)return 1;
#ifdef ALBW_TEST_HOOKS
    if(!dvr_h3d_lifetime_current)return 0;
#endif
    DvrH3dLifetimeProof p={w->renderer_lifetime,w->pass_lifetime,w->camera_lifetime,w->projection_lifetime};
    return dvr_h3d_lifetime_current(w->renderer,w->role,w->eye,w->camera,w->view_object,w->projection_object,&p);
}
void dvr_native_camera_execute(const DvrCmdCameraWriter *w,uint64_t address) {
    AuthoredPass *p=executing_pass;
    if(!dvr_native_author_epoch()||!p||p->invalid||!w)return;
    if(!p->claimed||w->generation!=p->token||w->renderer!=p->renderer||
       w->role!=p->role||w->eye!=p->eye||!camera_lifetime_current(w)||
       (w->part==DVR_CMD_CAMERA_PROJECTION?p->has_group:
        (!p->has_group||!dvr_cmd_camera_same_group(&p->group,w)))){
        p->invalid=1;return;
    }
    DvrCmdSource *s=dvr_native_source();
    if(!dvr_cmd_source_camera_valid(s,w,address)){p->invalid=1;return;}
    if(w->part==DVR_CMD_CAMERA_PROJECTION){p->group=*w;p->has_group=1;}
    DvrCmdObservation o={.kind=DVR_CMD_OBS_CAMERA_WRITER,.flags=DVR_CMD_OBS_EXECUTED,.u.camera_writer=*w};
    dvr_native_observation(&o,address);++author_audit.camera;
}
static void authored_pass_finish(AuthoredPass *a) {
    if(!a->sealed||a->pending||a->invalid)return;
    DvrCmdPassEnd p={.generation=a->token,.renderer=a->renderer,.role=a->role,
        .eye=a->eye,.draws=a->draws,
        .renderer_lifetime=a->group.renderer_lifetime,.pass_lifetime=a->group.pass_lifetime,
        .camera_lifetime=a->group.camera_lifetime,.projection_lifetime=a->group.projection_lifetime};
    if(dvr_native_author_epoch()&&a->claimed&&a->has_group&&
       camera_lifetime_current(&a->group)&&registry_closed&&!recorded_op&&!request_ticket){
        DvrCmdSource *s=dvr_native_source();
        if(dvr_cmd_source_pass_valid(s,&p)){
            DvrCmdObservation o={.kind=DVR_CMD_OBS_PASS_END,.flags=DVR_CMD_OBS_EXECUTED,.u.pass_end=p};
            dvr_native_observation(&o,0);++author_audit.closed;
        }
    }
    a->invalid=1; /* consumed, never close twice */
}
void dvr_native_pass_request_end(uint64_t token) {
    if(!owner_thread())return;
    AuthoredPass *p=executing_pass;executing_pass=NULL;
    if(!p)return;
    if(p->token!=token||!p->pending){p->invalid=1;return;}
    --p->pending;authored_pass_finish(p);
}
void dvr_native_pass_end(uint64_t token) {
    if(!token||!owner_thread()||!recording_pass||token!=recording_pass->token)return;
    AuthoredPass *p=recording_pass;recording_pass=NULL;p->sealed=1;
    authored_pass_finish(p);
}
uint64_t dvr_native_profile_clock(void) { return owner_thread()?plat_ticks_ns():0; }
void dvr_native_profile_record(uint64_t t) {
    uint64_t now=plat_ticks_ns();
    if(now>=t)profile_ns+=now-t;
    ++profile_hooks;
}
static int start(DvrCmdLimits limits) {
    if (source) return owner_thread();
    source=dvr_cmd_source_create(limits,0xffffe);
    if (!source) return 0;
    blob_slots=limits.versions/4;
    if (blob_slots>8192) blob_slots=8192;
    if (!blob_slots) blob_slots=1;
    blobs=calloc(blob_slots,sizeof *blobs);
    resource_slots=blob_slots;
    if(resource_slots>=4)resource_slots&=~3u;
    resources=calloc(resource_slots,sizeof *resources);
    definitions=calloc(resource_slots,sizeof *definitions);
    if (!blobs || !resources || !definitions) {
        free(blobs); free(resources); free(definitions); blobs=NULL; resources=NULL; definitions=NULL;
        dvr_cmd_source_destroy(source); source=NULL; return 0;
    }
    owner=pthread_self();
    __atomic_store_n(&dvr_native_resource_enabled,1,__ATOMIC_RELEASE);
    return 1;
}
static void clear_resources(void) {
    DvrCmdJournal *j=dvr_cmd_source_journal(source);
    for (uint32_t i=0;i<resource_slots;i++) {
        if (resources[i].ref.generation) dvr_cmd_version_release(j,resources[i].ref);
        resources[i]=(ResourceCache){0};
    }
}
/* Before the next real upload, the GL owner withdraws old ownership. This
 * also applies before the window, so post-load startup uploads survive. */
static void sync_discontinuity(void) {
    if (__atomic_load_n(&discontinuity,__ATOMIC_ACQUIRE)) {
        /* Withdraw before clearing the cross-thread latch: a consumer must
         * never observe an old offer during the owner-side cut. */
        normal_withdraw();
        if(!__atomic_exchange_n(&discontinuity,0,__ATOMIC_ACQ_REL))return;
        dvr_native_gap_write(DVR_NATIVE_GAP_CUT);
        dvr_native_surface_invalidate();
        if(active){closure_account(0,0,0);phase_abort();}
        root_close(0,NULL);
        if(!dvr_native_observing())++startup_cuts;
        dvr_cmd_source_cut(source); clear_resources(); ++cut; active=0;normal_previous=0;
    }
}
DvrCmdSource *dvr_native_source(void) {
    if (!owner_thread() || !active) return NULL;
    sync_discontinuity();
    return active?source:NULL;
}
DvrCmdJournal *dvr_native_candidate_journal(void) {
    return __atomic_load_n(&dvr_native_observer_enabled,__ATOMIC_ACQUIRE)?dvr_cmd_source_journal(source):NULL;
}
DvrCmdJournal *dvr_native_submission_journal(void) {
    if(!__atomic_load_n(&dvr_native_observer_enabled,__ATOMIC_ACQUIRE)||!submission_enabled||
       __atomic_load_n(&discontinuity,__ATOMIC_ACQUIRE))return NULL;
    return dvr_cmd_source_journal(source);
}
DvrCmdJournal *dvr_native_normal_journal(void) {
    if(__atomic_load_n(&discontinuity,__ATOMIC_ACQUIRE))return NULL;
    DvrCmdJournal *j=__atomic_load_n(&normal_journal,__ATOMIC_ACQUIRE);
    return j&&!__atomic_load_n(&discontinuity,__ATOMIC_ACQUIRE)?j:NULL;
}
int dvr_native_normal_ticket(DvrCmdJournal *j,DvrCmdTick *identity,uint64_t *seal_ns) {
    if(identity)*identity=(DvrCmdTick){0};
    if(seal_ns)*seal_ns=0;
    if(!j||!identity||!seal_ns||j!=dvr_native_normal_journal())return 0;
    DvrCmdLease lease=DVR_CMD_LEASE_INIT;
    if(!dvr_cmd_acquire(j,&lease))return 0;
    int ok=!lease.held_after_loss&&!lease.current->flags&&j==dvr_native_normal_journal();
    if(ok){*identity=lease.current->tick;*seal_ns=lease.current->seal_ns;}
    dvr_cmd_release(j,&lease);
    return ok;
}
int dvr_native_normal_present_ticket(long frame,DvrCmdTick *identity,uint64_t *seal_ns) {
    if(identity)*identity=(DvrCmdTick){0};
    if(seal_ns)*seal_ns=0;
    if(!identity||!seal_ns||!owner_thread()||!normal_present.valid||
       normal_present.platform_frame!=frame||!dvr_native_normal_journal())return 0;
    *identity=normal_present.identity;*seal_ns=normal_present.seal_ns;
    return 1;
}
int dvr_native_request_root(DvrCmdJournal *j) {
    if(!j||(j!=dvr_native_normal_journal()&&j!=dvr_native_submission_journal()))return 0;
    __atomic_store_n(&normal_root_requested,1,__ATOMIC_RELEASE);
    return 1;
}
void dvr_native_discontinuity(void) {
    if (dvr_native_resource_observing()) __atomic_store_n(&discontinuity,1,__ATOMIC_RELEASE);
}
static void flush_deferred_request(DvrCmdSource *s) {
    if(!request_deferred)return;
    request_deferred=0;
    request_occurrence=dvr_cmd_source_request(s,&deferred_request);
    if(!request_occurrence)dvr_cmd_source_reject(s);
}
void dvr_native_observation(const DvrCmdObservation *o,uint64_t key) {
    uint64_t p=dvr_native_profile_begin();
    DvrCmdSource *s=dvr_native_source();
    if(s) {
        /* The strict root registry is its own initial snapshot. The original
         * first gfx request has been declared but has not executed; append
         * its descriptor immediately after the existing locked registry. */
        if(request_deferred&&!registry_started) {
            flush_deferred_request(s);
            dvr_native_root_block(DVR_NATIVE_ROOT_REQUEST_ORDER);
        }
        /* Surface effects require the actual enclosing graphics request,
         * not a synthetic request inferred from a later GL mutation. */
        if(dvr_native_root_watching()&&
           ((o->kind==DVR_CMD_OBS_FILL_END&&request_kind!=DVR_CMD_REQ_FILL)||
            (o->kind==DVR_CMD_OBS_TRANSFER&&request_kind!=DVR_CMD_REQ_TRANSFER)||
            (o->kind==DVR_CMD_OBS_COPY&&request_kind!=DVR_CMD_REQ_COPY)))
            dvr_native_root_block(DVR_NATIVE_ROOT_UNSCOPED);
        DvrCmdObservation copy=*o;
        copy.request=request_occurrence;
        dvr_cmd_source_observation(s,&copy,key);
        if(closure_enabled&&dvr_native_root_watching()&&!root_audit.blockers&&
           !nc_observation(&coverage,&copy))surface_observation_block(&copy);
        if(copy.kind==DVR_CMD_OBS_REGISTRY_END){
            registry_closed=1;flush_deferred_request(s);
        }
        if(copy.kind==DVR_CMD_OBS_SCANOUT) {
            unsigned slot=copy.u.surface.slot;
            if(slot>=2||(scanout_seen&(1u<<slot)))scanout_bad=1;
            else {scanout_seen|=1u<<slot;if(copy.flags&DVR_CMD_OBS_EXECUTED)scanout_valid|=1u<<slot;}
        }
    }
    else if(dvr_native_observing()&&!owner_thread())dvr_native_discontinuity();
    dvr_native_profile_end(p);
}
int dvr_native_registry_begin(void) {
    if(!dvr_native_source()||registry_started)return 0;
    registry_started=1; return 1;
}
static void missing_dependency(const DvrCmdResourceBinding *b) {
    if (owner_thread()) { if(active) {
        incomplete=1; ++unproven;
        if(closure_enabled&&dvr_native_root_watching()&&!root_audit.first_blocker){
            root_audit.first_blocker=DVR_NATIVE_ROOT_RESOURCE;
            root_audit.blockers|=DVR_NATIVE_ROOT_RESOURCE;
            root_audit.first_detail=b?b->kind:0;
        }
        if(!missing_recorded) {
            missing_recorded=1;
            DvrCmdObservation o={.kind=DVR_CMD_OBS_MISSING,.u.missing.reason=b?DVR_CMD_MISSING_SELECTED_RESOURCE:DVR_CMD_MISSING_OTHER};
            if(b)o.u.missing.binding=*b;
            dvr_native_observation(&o,b?b->source:0);
        }
    } }
    else dvr_native_discontinuity();
}
void dvr_native_unproven(void) { missing_dependency(NULL); }
static void discard(void) {
    if (active) { normal_withdraw();closure_account(0,0,0);root_close(0,NULL);dvr_cmd_source_cut(source); active=0; ++cut;normal_previous=0;dvr_native_surface_invalidate(); }
    phase_abort();
}
static void begin_source(DvrCmdTick identity,int watching) {
    normal_present.valid=0;
    current_identity=identity;
    if(closure_enabled){
        /* Decide the base before opening a journal slot. A failed delta
         * cannot become a candidate or be re-labelled as a root. */
        unsigned faults=__atomic_load_n(&g_dvr_gl_fault_serial,__ATOMIC_RELAXED);
        if(normal_previous&&faults!=closure_fault_serial)gap_mutations|=DVR_NATIVE_GAP_GL_FAULT;
        closure_fault_serial=faults;
        gap_close(identity,1);
        unsigned requested=__atomic_exchange_n(&normal_root_requested,0,__ATOMIC_ACQ_REL);
        int linked=!requested&&normal_previous&&gap_last.clean&&gap_epoch!=UINT64_MAX;
        if(linked)current_identity.base_tick=gap_previous.tick;
        gap_last.current=current_identity;
        normal_previous=0;
        nc_begin(&coverage,linked);
        active=dvr_cmd_source_begin(source,current_identity);
        root_begin(active);
        if(!active){
            normal_withdraw();
            root_audit.first_blocker=root_audit.blockers=DVR_NATIVE_ROOT_PUBLICATION;
            closure_account(0,0,0);
        }
        if(active){
            dvr_cmd_source_scope(source,current_identity.scene,0,0);
            if(linked){
                DvrCmdObservation o={.kind=DVR_CMD_OBS_CONTINUITY,.flags=DVR_CMD_OBS_CONTINUITY_COVERED,
                    .u.continuity={.previous=gap_previous,.current=current_identity,
                        .previous_seal_ns=gap_seal,.mutation_epoch=gap_epoch}};
                dvr_native_observation(&o,0);
            }
        }
    }else{
        active=dvr_cmd_source_begin(source,current_identity);
        gap_close(current_identity,active);root_begin(active&&watching);
        if(active&&watching)dvr_cmd_source_scope(source,current_identity.scene,0,0);
    }
}
static void report_window(void);
static void flush_reports(int end);
static void configure_window(void) {
    if (!window_configured) {
        window_configured=1;
        const char *e=getenv("ALBW_DVR_COMMAND_OBSERVE_RANGE");
        if (e&&*e) {
            char *end; long a=strtol(e,&end,10);
            if(end==e||*end!='-'||a<0) window_invalid=1;
            else {
                const char *p=end+1; long b=strtol(p,&end,10);
                if(end==p||*end||b<a||b-a>4095)window_invalid=1;
                else { window_first=a; window_last=b; }
            }
        }
        const char *p=getenv("ALBW_DVR_COMMAND_OBSERVE_PROFILE");
        if(p&&*p) { char *end; long n=strtol(p,&end,10); if(end!=p&&!*end&&n>0&&n<=4096)profile_every=(unsigned)n; }
        if(window_invalid)fprintf(stderr,"DVR_COMMAND: invalid inclusive range; observer not enabled\n");
    }
}
static DvrCmdLimits observer_limits(void) {
    return (DvrCmdLimits){65536,8u<<20,65536,128u<<20};
}
void dvr_native_resource_bootstrap(void) {
    if(bootstrap_attempted)return;
    bootstrap_attempted=1;
    const char *boot=getenv("ALBW_DVR_COMMAND_RESOURCE_BOOTSTRAP");
    if(!boot||strcmp(boot,"1"))return;
    const char *observe=getenv("ALBW_DVR_COMMAND_OBSERVE");
    if(!observe||strcmp(observe,"1"))return;
    const char *close=getenv("ALBW_DVR_COMMAND_CLOSURE");
    closure_enabled=close&&!strcmp(close,"1");
    const char *probe=getenv("ALBW_DVR_COMMAND_SURFACE_PROBE");
    surface_probe_enabled=closure_enabled&&probe&&!strcmp(probe,"1");
    configure_window();
    if(window_invalid||window_ended)return;
    uint64_t t=plat_ticks_ns();
    bootstrap_enabled=start(observer_limits());
    init_ns=plat_ticks_ns()-t;
    t=profile_every?plat_ticks_ns():0;
    bootstrap_receipt=1;bootstrap_init_ns=init_ns;
    if(t)bootstrap_log_ns=phase_elapsed(t);
}
static void flush_phases(void){
    for(unsigned i=0;i<phase_n;i++){
        const NativePhaseReceipt *p=phase_receipts+i;
        fprintf(stderr,"DVR_COMMAND_PROFILE: frame=%ld tick=%llu observer_ns=%llu hooks=%llu bytes=%llu version_bytes=%llu adopted_bytes=%llu candidate=%d\n",
            p->frame,(unsigned long long)p->tick,(unsigned long long)p->observer_ns,(unsigned long long)p->hooks,
            (unsigned long long)p->bytes,(unsigned long long)p->version_bytes,(unsigned long long)p->adopted_bytes,p->candidate);
        fprintf(stderr,"DVR_COMMAND_PHASE: frame=%ld tick=%llu begin_ns=%llu alloc_ns=%llu sync_ns=%llu start_log_ns=%llu source_begin_ns=%llu seal_work_ns=%llu profile_log_ns=%llu report_log_ns=%llu closure_read_ns=%llu closure_reads=%llu writer_ops=%llu\n",
            p->frame,(unsigned long long)p->tick,(unsigned long long)p->begin_ns,(unsigned long long)p->alloc_ns,
            (unsigned long long)p->sync_ns,(unsigned long long)p->start_log_ns,(unsigned long long)p->source_begin_ns,
            (unsigned long long)p->seal_work_ns,(unsigned long long)p->profile_log_ns,(unsigned long long)p->report_log_ns,
            (unsigned long long)p->read_ns,(unsigned long long)p->read_calls,(unsigned long long)p->writer_ops);
    }
    if(phase_n)fprintf(stderr,"DVR_COMMAND_PHASE_END: receipts=%u bootstrap_log_ns=%llu init_ns=%llu deferred=1\n",
        phase_n,(unsigned long long)bootstrap_log_ns,(unsigned long long)init_ns);
    phase_n=0;
}
int dvr_native_window(long frame) {
    configure_window();
    if(window_invalid||window_ended||frame<window_first)return 0;
    if(frame>window_last) {
        if(owner_thread()) {
            normal_withdraw();
            discard();
            if(closure_enabled)dvr_cmd_cut(dvr_cmd_source_journal(source));
            report_window();flush_reports(1);
            __atomic_store_n(&dvr_native_gap_watch,0,__ATOMIC_RELEASE);
            __atomic_store_n(&dvr_native_profile_active,0,__ATOMIC_RELAXED);
            __atomic_store_n(&dvr_native_observer_enabled,0,__ATOMIC_RELEASE);
            __atomic_store_n(&dvr_native_resource_enabled,0,__ATOMIC_RELEASE);
        }else if(!source&&(start_receipt||bootstrap_receipt))flush_reports(0);
        window_ended=1; return 0;
    }
    platform_frame=frame; return 1;
}
void dvr_native_tick_begin(uint64_t time_ns,int32_t area) {
    /* Outer elapsed includes initialization and snapshot capture preceding the
     * historical observer_ns bracket; start time is not a frame timestamp. */
    unsigned sample=profile_every&&(tick%profile_every==0)&&!depth&&(!source||owner_thread());
    uint64_t outer=sample?plat_ticks_ns():0;
    if(!depth&&owner_thread())discard();
    if(sample){phase_current=(NativePhaseReceipt){.frame=platform_frame,.tick=tick+1};phase_sampling=1;}
    if (!attempted) {
        attempted=1;
        const char *e=getenv("ALBW_DVR_COMMAND_OBSERVE");
        if (e && !strcmp(e,"1")) {
            uint64_t t=plat_ticks_ns(); int ok=start(observer_limits());
            uint64_t elapsed=phase_elapsed(t);
            if(!bootstrap_enabled)init_ns=elapsed;
            if(sample)phase_current.alloc_ns=elapsed;
            if(ok) {
                const char *close=getenv("ALBW_DVR_COMMAND_CLOSURE");
                closure_enabled=close&&!strcmp(close,"1");
                const char *desktop=getenv("ALBW_DVR_DESKTOP120"),*exact=getenv("ALBW_DVR_DESKTOP120_VALIDATE_EXACT");
                submission_enabled=closure_enabled&&desktop&&!strcmp(desktop,"1")&&(!exact||strcmp(exact,"1"));
                const char *probe=getenv("ALBW_DVR_COMMAND_SURFACE_PROBE");
                surface_probe_enabled=closure_enabled&&probe&&!strcmp(probe,"1");
                t=sample?plat_ticks_ns():0;sync_discontinuity();
                if(t)phase_current.sync_ns+=phase_elapsed(t);
                t=sample?plat_ticks_ns():0;
                if(bootstrap_enabled){
                    DvrCmdStats b=dvr_cmd_stats(dvr_cmd_source_journal(source));
                    startup_snapshot.uploads=startup_uploads;startup_snapshot.bytes=startup_bytes;
                    startup_snapshot.retained=b.live_version_bytes;startup_snapshot.peak=b.peak_version_bytes;
                    startup_snapshot.cuts=startup_cuts;startup_snapshot.failures=resource_copy_failures;
                }
                if(t)phase_current.start_log_ns+=phase_elapsed(t);
                __atomic_store_n(&dvr_native_observer_enabled,1,__ATOMIC_RELEASE);
            }
            t=sample?plat_ticks_ns():0;
            start_receipt=1;observer_ok=ok;
            if(t)phase_current.start_log_ns+=phase_elapsed(t);
        }
    }
    if (!dvr_native_observing() || !owner_thread() || depth++!=0) return;
    uint64_t sync=sample?plat_ticks_ns():0;sync_discontinuity();
    if(sync)phase_current.sync_ns+=phase_elapsed(sync);
    if (area!=last_area) { normal_withdraw();last_area=area; ++scene; ++cut; }
    start_ns=time_ns;
    incomplete=registry_started=missing_recorded=0;
    registry_closed=scanout_seen=scanout_valid=scanout_bad=0;
    request_occurrence=request_ticket=0;request_kind=0;request_deferred=0;
    author_armed=0; ++author_epoch;
    profile_ns=profile_hooks=0;
    __atomic_store_n(&dvr_native_profile_active,!!sample,__ATOMIC_RELAXED);
    if(sample)profile_before=dvr_cmd_stats(dvr_cmd_source_journal(source));
    uint64_t p=dvr_native_profile_begin();
    begin_source((DvrCmdTick){++tick,scene,cut,time_ns,0},1);
    /* Platform configuration belongs to this original source tick, not
     * to a previously accepted presentation offer. */
    extern void dvr_desktop120_source_begin(DvrCmdJournal *) __attribute__((weak));
    if(active&&submission_enabled&&dvr_desktop120_source_begin)
        dvr_desktop120_source_begin(dvr_cmd_source_journal(source));
    if(p)phase_current.source_begin_ns=phase_elapsed(p);
    dvr_native_profile_end(p);
    if(outer)phase_current.begin_ns=phase_elapsed(outer);
}
void dvr_native_tick_end(void) { if (owner_thread()&&depth) --depth; }
static uint64_t last_seal_ns;
static void report_window(void) {
    if(report_n>=sizeof reports/sizeof *reports){++report_dropped;return;}
    NativeReport *r=reports+report_n++;
    *r=(NativeReport){.a=dvr_cmd_source_stats(source),.b=dvr_cmd_stats(dvr_cmd_source_journal(source)),
        .platform_frame=platform_frame,
        .tick=tick,
        .scene=scene,
        .cut=cut,
        .last_seal_ns=last_seal_ns,
        .start_ns=start_ns,
        .resource_uploads=resource_uploads,
        .resource_reuse=resource_reuse,
        .resource_misses=resource_misses,
        .unproven=unproven,
        .startup_uploads=startup_uploads,
        .startup_bytes=startup_bytes,
        .startup_cuts=startup_cuts,
        .resource_copy_failures=resource_copy_failures,
        .gap_checks=gap_checks,
        .gap_clean=gap_clean,
        .gap_blocked=gap_blocked,
        .root_complete_count=root_complete_count,
        .root_blocked_count=root_blocked_count,
        .bootstrap_enabled=bootstrap_enabled,
        .closure_enabled=closure_enabled,
        .gap_mutation_union=gap_mutation_union,
        .gap_last=gap_last,
        .root_last=root_last,
        .closure_stats=closure_stats};
    memcpy(r->resource_miss_kind,resource_miss_kind,sizeof r->resource_miss_kind);
}
static void emit_report(const NativeReport *r,const char *kind) {
        DvrCmdSourceStats a=r->a;
        DvrCmdStats b=r->b;
        fprintf(stderr,"DVR_COMMAND: kind=%s frame=%ld tick=%llu scene=%llu cut=%llu window_ns=%llu requests=%llu ranges=%llu markers=%llu definitions=%llu stale=%llu blobs=%llu returns=%llu resources=%llu observations=%llu bytes=%llu version_bytes=%llu adopted_bytes=%llu live_bytes=%zu peak_bytes=%zu uploads=%llu selected_reuse=%llu selected_missing=%llu unproven=%llu rejected=%llu incomplete=%llu published=%llu candidates=%llu lost=%llu\n",
            kind,r->platform_frame,
            (unsigned long long)r->tick,(unsigned long long)r->scene,(unsigned long long)r->cut,
            (unsigned long long)(r->last_seal_ns>=r->start_ns?r->last_seal_ns-r->start_ns:0),
            (unsigned long long)a.requests,(unsigned long long)a.ranges,(unsigned long long)a.markers,
            (unsigned long long)a.definitions,(unsigned long long)a.stale,(unsigned long long)a.blobs,
            (unsigned long long)a.returns,(unsigned long long)a.resources,(unsigned long long)a.observations,(unsigned long long)b.range_bytes_copied,
            (unsigned long long)b.version_bytes_copied,(unsigned long long)b.version_bytes_adopted,b.live_version_bytes,b.peak_version_bytes,
            (unsigned long long)r->resource_uploads,(unsigned long long)r->resource_reuse,
            (unsigned long long)r->resource_misses,(unsigned long long)r->unproven,(unsigned long long)a.rejected,
            (unsigned long long)a.incomplete,(unsigned long long)b.published,(unsigned long long)b.candidates,(unsigned long long)b.lost);
        fprintf(stderr,"DVR_COMMAND_RESOURCE: kind=%s frame=%ld bootstrap=%d startup_uploads=%llu startup_bytes=%llu startup_cuts=%llu copy_failures=%llu missing_other=%llu missing_layout=%llu missing_vertex=%llu missing_index=%llu missing_stream=%llu missing_instance=%llu missing_texture=%llu missing_program=%llu missing_fog=%llu missing_light=%llu\n",
            kind,r->platform_frame,r->bootstrap_enabled,(unsigned long long)r->startup_uploads,(unsigned long long)r->startup_bytes,
            (unsigned long long)r->startup_cuts,(unsigned long long)r->resource_copy_failures,
            (unsigned long long)r->resource_miss_kind[0],(unsigned long long)r->resource_miss_kind[DVR_CMD_RES_H3D_LAYOUT],
            (unsigned long long)r->resource_miss_kind[DVR_CMD_RES_VERTEX],(unsigned long long)r->resource_miss_kind[DVR_CMD_RES_INDEX],
            (unsigned long long)r->resource_miss_kind[DVR_CMD_RES_STREAM],(unsigned long long)r->resource_miss_kind[DVR_CMD_RES_INSTANCE],
            (unsigned long long)r->resource_miss_kind[DVR_CMD_RES_TEXTURE_LEVEL],(unsigned long long)r->resource_miss_kind[DVR_CMD_RES_PROGRAM_ALIAS],
            (unsigned long long)r->resource_miss_kind[DVR_CMD_RES_FOG_LUT],(unsigned long long)r->resource_miss_kind[DVR_CMD_RES_LIGHT_LUT]);
        fprintf(stderr,"DVR_COMMAND_GAP: kind=%s frame=%ld checks=%llu clean=%llu blocked=%llu mutations=%x last_mutations=%x previous=%llu current=%llu previous_seal_ns=%llu epoch=%llu prior_structure=%u last_clean=%u; diagnostic_only\n",
            kind,r->platform_frame,(unsigned long long)r->gap_checks,(unsigned long long)r->gap_clean,
            (unsigned long long)r->gap_blocked,r->gap_mutation_union,r->gap_last.mutations,
            (unsigned long long)r->gap_last.previous.tick,(unsigned long long)r->gap_last.current.tick,
            (unsigned long long)r->gap_last.previous_seal_ns,(unsigned long long)r->gap_last.epoch,
            r->gap_last.previous_structure,r->gap_last.clean);
        fprintf(stderr,"DVR_COMMAND_ROOT: kind=%s frame=%ld source_complete=%llu blocked=%llu last_blockers=%x last_ops=%llu last_draw_ops=%llu last_issued=%llu last_reset=%u last_source_complete=%u; consumer_read_proof_required\n",
            kind,r->platform_frame,(unsigned long long)r->root_complete_count,(unsigned long long)r->root_blocked_count,r->root_last.blockers,
            (unsigned long long)r->root_last.operations,(unsigned long long)r->root_last.draw_operations,(unsigned long long)r->root_last.draws_issued,
            r->root_last.reset_seen,r->root_last.source_complete);
        if(r->closure_enabled){
            fprintf(stderr,"DVR_COMMAND_CLOSURE: kind=%s frame=%ld normal_roots=%llu normal_deltas=%llu rejected_roots=%llu rejected_deltas=%llu longest_chain=%llu current_chain=%llu last_tick=%llu last_base=%llu last_seal_ns=%llu first_blocker=%x blocker_union=%x first_state=%u first_detail=%u",
                kind,r->platform_frame,(unsigned long long)r->closure_stats.normal_roots,(unsigned long long)r->closure_stats.normal_deltas,
                (unsigned long long)r->closure_stats.rejected_roots,(unsigned long long)r->closure_stats.rejected_deltas,
                (unsigned long long)r->closure_stats.longest_chain,(unsigned long long)r->closure_stats.current_chain,
                (unsigned long long)r->closure_stats.last_tick,(unsigned long long)r->closure_stats.last_base,
                (unsigned long long)r->closure_stats.last_seal_ns,r->closure_stats.first_blocker,r->closure_stats.blocker_union,
                r->closure_stats.first_state,r->closure_stats.first_detail);
            for(unsigned i=0;i<13;i++)fprintf(stderr," first_b%u=%llu",i,(unsigned long long)r->closure_stats.first_hist[i]);
            const DvrNativeSurfaceFailure *f=&r->closure_stats.surface;
            fprintf(stderr," surface_reason=%u surface_generation=%llu surface_key=%llx surface_request=%llu surface_source=%llx surface_occurrence=%llu surface_cursor=%u surface_segment=%u surface_offset=%u surface_event=%u",
                f->reason,(unsigned long long)f->generation,(unsigned long long)f->key,(unsigned long long)f->request,
                (unsigned long long)f->source,(unsigned long long)f->occurrence,f->at.kind,f->at.segment,f->at.offset,f->observation);
            for(unsigned i=1;i<DVR_NATIVE_SURFACE_REASON_COUNT;i++)fprintf(stderr," surface_b%u=%llu",i,(unsigned long long)r->closure_stats.surface_hist[i]);
            fputc('\n',stderr);
        }
}
static void flush_surface_probes(void) {
    for(unsigned i=0;i<2;i++){
        const SurfaceProbe *p=surface_probes+i;
        const DvrNativeSurfaceFailure *f=&p->failure;
        if(!f->reason)continue;
        const RFragState *s=&p->frag;
        const DvrNativeAppliedDraw *a=&p->applied;
        const DvrCmdDrawIssued *d=&p->draw;
        fprintf(stderr,"DVR_COMMAND_SURFACE_PROBE: frame=%ld tick=%llu reason=%u generation=%llu key=%llx request=%llu source=%llx occurrence=%llu cursor=%u segment=%u offset=%u program=%d variant=%d ext=%u count=%u primitive=%u indexed=%u index_u16=%u instances=%u instance_key=%llx instance_generation=%llu op_flags=%x op_pointer=%llx op_a=%u op_b=%u op_c=%u palette=%x bools=%x tex=%x fog=%u captured_indices=%u geometry_complete=%u diagnostic_only=1\n",
            p->frame,(unsigned long long)p->tick,f->reason,(unsigned long long)f->generation,(unsigned long long)f->key,
            (unsigned long long)f->request,(unsigned long long)f->source,(unsigned long long)f->occurrence,f->at.kind,f->at.segment,f->at.offset,
            p->program,p->variant,d->ext,d->count,d->primitive,d->indexed,d->index_u16,d->instances,
            (unsigned long long)d->instance_key,(unsigned long long)d->instance_generation,p->op_flags,
            (unsigned long long)p->op_pointer,p->op_a,p->op_b,p->op_c,p->palette,p->bools,p->tex_enable,p->fog_mode,p->n,p->geometry_complete);
        fprintf(stderr,"DVR_COMMAND_SURFACE_PROBE_STATE: reason=%u logical_depth=%u/%u/%u stencil=%u/%u/%u/%u/%u/%u/%u/%u alpha=%u/%u/%u blend=%u/%u/%u/%u/%u/%u/%u logic=%u/%u color_mask=%x cull=%u poly=%u/%a wbuffer=%u range=%a/%a\n",
            f->reason,s->depth_test,s->depth_write,s->depth_func,s->stencil_test,s->stencil_func,s->stencil_ref,s->stencil_mask,s->stencil_write,
            s->stencil_fail,s->stencil_zfail,s->stencil_zpass,s->alpha_test,s->alpha_func,s->alpha_ref,
            s->blend_enable,s->eq_rgb,s->eq_a,s->src_rgb,s->dst_rgb,s->src_a,s->dst_a,s->logic_enable,s->logic_op,
            s->color_mask,s->cull,s->poly_offset_enable,(double)s->poly_offset_units,s->wbuffer,(double)s->depth_near,(double)s->depth_far);
        fprintf(stderr,"DVR_COMMAND_SURFACE_PROBE_APPLIED: reason=%u valid=%u scissor_valid=%u depth_func_valid=%u stencil_valid=%u vp=%d,%d,%d,%d scissor=%u sc=%d,%d,%d,%d depth=%u/%u/%x stencil=%u/%x/%u/%x/%x/%x/%x/%x color_mask=%x blend=%u logic=%u cull=%u/%u/%x poly=%u range=%a/%a\n",
            f->reason,a->valid,a->scissor_valid,a->depth_func_valid,a->stencil_valid,
            a->vp[0],a->vp[1],a->vp[2],a->vp[3],a->scissor,a->sc[0],a->sc[1],a->sc[2],a->sc[3],
            a->depth_test,a->depth_write,a->depth_func,a->stencil_test,a->stencil_func,a->stencil_ref,a->stencil_mask,a->stencil_write,
            a->stencil_fail,a->stencil_zfail,a->stencil_zpass,a->color_mask,a->blend,a->logic,a->cull,a->cull_valid,a->cull_face,a->poly_offset,a->near_value,a->far_value);
        for(unsigned j=0;j<SURFACE_PROBE_RESOURCES;j++){
            const SurfaceProbeResource *v=p->resources+j;
            if(v->generation)fprintf(stderr,"DVR_COMMAND_SURFACE_PROBE_RESOURCE: reason=%u slot=%u generation=%llu key=%llx bytes=%llu stride=%u count=%u\n",
                f->reason,j,(unsigned long long)v->generation,(unsigned long long)v->key,(unsigned long long)v->bytes,v->stride,v->count);
        }
        for(unsigned j=0;j<p->n;j++){
            fprintf(stderr,"DVR_COMMAND_SURFACE_PROBE_VERTEX: reason=%u ordinal=%u index=%u attr_mask=%x",f->reason,j,p->vertex[j],p->attributes[j]);
            for(unsigned k=0;k<3;k++)if(p->attributes[j]&(1u<<k))fprintf(stderr," attr%u=%a,%a,%a,%a",k,
                (double)p->attr[j][k][0],(double)p->attr[j][k][1],(double)p->attr[j][k][2],(double)p->attr[j][k][3]);
            fputc('\n',stderr);
        }
        for(unsigned j=0;j<RENDER_VS_FLOATS;j++)fprintf(stderr,"DVR_COMMAND_SURFACE_PROBE_UNIFORM: reason=%u c=%u values=%a,%a,%a,%a\n",
            f->reason,j,(double)p->vsf[j*4],(double)p->vsf[j*4+1],(double)p->vsf[j*4+2],(double)p->vsf[j*4+3]);
    }
    memset(surface_probes,0,sizeof surface_probes);
}
static void flush_reports(int end) {
    uint64_t started=plat_ticks_ns();
    if(bootstrap_receipt)
        fprintf(stderr,"DVR_COMMAND_BOOTSTRAP: %s init_ns=%llu; persistent uploads only before range=%ld-%ld\n",
            bootstrap_enabled?"enabled":"unavailable",(unsigned long long)bootstrap_init_ns,window_first,window_last);
    if(start_receipt){
        if(bootstrap_enabled&&observer_ok)fprintf(stderr,"DVR_COMMAND_BOOTSTRAP: window_start uploads=%llu bytes=%llu retained_bytes=%zu peak_bytes=%zu cuts=%llu copy_failures=%llu\n",
            (unsigned long long)startup_snapshot.uploads,(unsigned long long)startup_snapshot.bytes,startup_snapshot.retained,startup_snapshot.peak,
            (unsigned long long)startup_snapshot.cuts,(unsigned long long)startup_snapshot.failures);
        fprintf(stderr,"DVR_COMMAND: source observer %s range=%ld-%ld profile_every=%u init_ns=%llu; %s\n",
            observer_ok?"enabled":"unavailable",window_first,window_last,profile_every,(unsigned long long)init_ns,
            closure_enabled?"strict native closure enabled":"candidates only");
    }
    for(unsigned i=0;i<report_n;i++)
        emit_report(reports+i,end&&i+1==report_n&&!report_dropped&&!phase_dropped?"end":"sample");
    if(end&&submission_enabled)fprintf(stderr,"DVR_COMMAND_SUBMISSION: dispatches=%llu completions=%llu published_at_completion=%llu draw_inputs_at_submission=%llu root_requests=%llu dispatch_to_publication_ns=%llu max_dispatch_to_publication_ns=%llu\n",
        (unsigned long long)submission_dispatches,(unsigned long long)submission_completions,
        (unsigned long long)submission_publications,(unsigned long long)submission_draw_publications,(unsigned long long)submission_roots,
        (unsigned long long)submission_after_dispatch_ns,(unsigned long long)submission_max_ns);
    flush_phases();
    flush_surface_probes();
    for(unsigned i=0;i<read_probe_count;i++){
        const NativeReadProbe *p=read_probes+i;
        fprintf(stderr,"DVR_COMMAND_READ_FAILURE: frame=%ld tick=%llu category=%u detail=%u program=%d variant=%d bools=%x tex=%x tex2_tc1=%u source=%llx occurrence=%llu segment=%u offset=%u\n",
            p->frame,(unsigned long long)p->tick,p->failure.category,p->failure.detail,p->program,p->variant,
            p->bools,p->tex_enable,p->tex2_tc1,(unsigned long long)p->at.source,(unsigned long long)p->at.occurrence,
            p->at.at.segment,p->at.at.offset);
    }
    read_probe_count=0;
    if(start_receipt&&closure_enabled)
        fprintf(stderr,"DVR_COMMAND_AUTHOR: passes=%llu claimed=%llu queued=%llu dispatched=%llu camera=%llu closed=%llu armed=%llu taken=%llu\n",
            (unsigned long long)author_audit.passes,(unsigned long long)author_audit.claimed,
            (unsigned long long)author_audit.queued,(unsigned long long)author_audit.dispatched,
            (unsigned long long)author_audit.camera,(unsigned long long)author_audit.closed,
            (unsigned long long)author_audit.armed,(unsigned long long)author_audit.taken);
    if(start_receipt&&closure_enabled)render_dvr_author_report();
    if(start_receipt||bootstrap_receipt)
        fprintf(stderr,"DVR_COMMAND: kind=diagnostics deferred=1 dropped_reports=%llu dropped_profiles=%llu discarded_profiles=%llu flush_ns=%llu\n",
            (unsigned long long)report_dropped,(unsigned long long)phase_dropped,(unsigned long long)phase_discarded,
            (unsigned long long)phase_elapsed(started));
    report_n=0;start_receipt=bootstrap_receipt=0;
}
void dvr_native_present(const DvrCmdPresent *present,uint64_t seal_ns) {
    uint64_t p=dvr_native_profile_begin();
    DvrCmdSource *s=dvr_native_source();
    if (!s) {
        if(owner_thread()){
            normal_withdraw();
            if(closure_enabled)dvr_cmd_cut(dvr_cmd_source_journal(source));
        }
        dvr_native_gap_write(DVR_NATIVE_GAP_PRESENT); dvr_native_profile_end(p); return;
    }
    if(request_ticket)dvr_cmd_source_reject(s);
    if(closure_enabled){
        /* Only the explicit proof mode checks undrained canonical GL errors
         * at this already-existing seal; no GPU fence or wait is introduced. */
        unsigned err=gl_err_drain();
        unsigned faults=__atomic_load_n(&g_dvr_gl_fault_serial,__ATOMIC_RELAXED);
        if(err||faults!=closure_fault_serial)dvr_native_root_block(DVR_NATIVE_ROOT_GL_FAULT);
        closure_fault_serial=faults;
    }
    int complete=closure_enabled&&dvr_native_root_watching()&&coverage.registry==2&&root_complete(present);
    /* Only this original seal can publish a proved source. A committed
     * candidate never enters the normal lineage; a failed delta aborts. */
    int ok=complete||current_identity.base_tick?dvr_cmd_source_finish(s,present,seal_ns,complete):
        dvr_cmd_source_finish_candidate(s,present,seal_ns);
    normal_previous=ok&&complete;
    if(normal_previous){
        normal_present.identity=current_identity;
        normal_present.seal_ns=seal_ns;
        normal_present.platform_frame=platform_frame;
        normal_present.valid=1;
        __atomic_store_n(&normal_journal,dvr_cmd_source_journal(s),__ATOMIC_RELEASE);
    }else normal_withdraw();
    closure_account(complete,ok,seal_ns);
    root_close(ok,present);
    active=0; last_seal_ns=seal_ns;
    gap_open(ok,present,seal_ns);
    if(p)phase_current.seal_work_ns=phase_elapsed(p);
    dvr_native_profile_end(p);
    if (__atomic_exchange_n(&dvr_native_profile_active,0,__ATOMIC_RELAXED)) {
        uint64_t log=plat_ticks_ns();
        DvrCmdStats b=dvr_cmd_stats(dvr_cmd_source_journal(s));
        phase_current.observer_ns=profile_ns;phase_current.hooks=profile_hooks;
        phase_current.bytes=b.range_bytes_copied-profile_before.range_bytes_copied;
        phase_current.version_bytes=b.version_bytes_copied-profile_before.version_bytes_copied;
        phase_current.adopted_bytes=b.version_bytes_adopted-profile_before.version_bytes_adopted;
        phase_current.candidate=ok&&!normal_previous;
        phase_current.profile_log_ns=phase_elapsed(log);
    }
    if (++report_count==1 || report_count%120==0 || platform_frame==window_last){
        uint64_t log=phase_sampling?plat_ticks_ns():0;
        report_window();
        if(log)phase_current.report_log_ns=phase_elapsed(log);
    }
    if(phase_sampling){
        if(phase_n<sizeof phase_receipts/sizeof *phase_receipts)phase_receipts[phase_n++]=phase_current;
        else ++phase_dropped;
    }
    phase_sampling=0;
}
uint64_t dvr_native_request(const DvrCmdGraphicsRequest *r) {
    uint64_t p=dvr_native_profile_begin();
    DvrCmdSource *s=dvr_native_source();
    uint64_t observed=0;
    if (s) {
        if(request_ticket||!r)dvr_cmd_source_reject(s);
        else {
            if(closure_enabled&&scanout_seen)dvr_native_root_block(DVR_NATIVE_ROOT_REQUEST_ORDER);
            if(closure_enabled&&!registry_started){
                deferred_request=*r;request_deferred=1;request_ticket=UINT64_MAX;
            }else request_ticket=request_occurrence=dvr_cmd_source_request(s,r);
            request_kind=request_ticket?r->kind:0;
            observed=request_ticket;
            if(submission_enabled&&observed){++submission_dispatches;submission_dispatch_ns=plat_ticks_ns();}
        }
    }
    else if (dvr_native_observing()&&!owner_thread()) dvr_native_discontinuity();
    dvr_native_profile_end(p);
    return observed;
}
void dvr_native_request_end(uint64_t request) {
    if(!request)return;
    DvrCmdSource *s=dvr_native_source(); if(!s)return;
    if(request!=request_ticket) { dvr_cmd_source_reject(s); return; }
    if(request_deferred){flush_deferred_request(s);dvr_native_root_block(DVR_NATIVE_ROOT_REQUEST_ORDER);}
    DvrCmdObservation o={.kind=DVR_CMD_OBS_REQUEST_END,.u.surface.value=request_kind};
    dvr_native_observation(&o,0);
    request_occurrence=request_ticket=0;request_kind=0;
    if(submission_enabled){
        ++submission_completions;
        if(!root_audit.blockers&&coverage.registry==2&&dvr_cmd_source_submission_publish(s)){
            ++submission_publications;
            if(!current_identity.base_tick)++submission_roots;
            uint64_t now=plat_ticks_ns();
            if(now>=submission_dispatch_ns){uint64_t elapsed=now-submission_dispatch_ns;
                submission_after_dispatch_ns+=elapsed;if(elapsed>submission_max_ns)submission_max_ns=elapsed;}
        }
    }
}
static void blob_enter(uintptr_t address,const ROp *ops,uint32_t count,uint64_t revision) {
    DvrCmdSource *s=dvr_native_source(); if (!s) return;
    DvrCmdJournal *j=dvr_cmd_source_journal(s);
    if ((uint64_t)count*sizeof(ROp)>SIZE_MAX) { dvr_cmd_source_reject(s); return; }
    BlobCache *b=revision?&blobs[((address>>2)*2654435761u)%blob_slots]:NULL;
    if (b && (b->address!=address || b->revision!=revision)) {
        if (b->ref.generation) dvr_cmd_version_release(j,b->ref);
        *b=(BlobCache){0};
    }
    DvrCmdRef ref=b?b->ref:DVR_CMD_NO_REF;
    if (!ref.generation) {
        ref=dvr_cmd_version_copy(j,DVR_CMD_V_BLOB,address,ops,(size_t)count*sizeof(ROp));
        if (b && ref.generation) *b=(BlobCache){address,revision,ref};
    }
    if (!ref.generation) { dvr_cmd_source_reject(s); return; }
    dvr_cmd_source_blob(s,address,ref,count);
    if (!b) dvr_cmd_version_release(j,ref);
}
void dvr_native_blob_enter(uintptr_t address,const ROp *ops,uint32_t count,uint64_t revision) {
    uint64_t p=dvr_native_profile_begin(); blob_enter(address,ops,count,revision); dvr_native_profile_end(p);
}
void dvr_native_blob_op(uint32_t index) {
    uint64_t p=dvr_native_profile_begin(); DvrCmdSource *s=dvr_native_source();
    if(s)dvr_cmd_source_decoded(s,index);
    dvr_native_profile_end(p);
}
void dvr_native_blob_leave(void) {
    uint64_t p=dvr_native_profile_begin(); DvrCmdSource *s=dvr_native_source();
    if(s)dvr_cmd_source_leave(s);
    dvr_native_profile_end(p);
}
static int same_buffer(const DvrCmdResourceBinding *a,const DvrCmdResourceBinding *b);
static int reusable_definition(const DvrCmdResourceBinding *b) {
    return b->kind==DVR_CMD_RES_H3D_LAYOUT || b->kind==DVR_CMD_RES_VERTEX;
}
static int same_definition_key(const DvrCmdResourceBinding *a,const DvrCmdResourceBinding *b) {
    return a->kind==b->kind && a->source==b->source &&
        (b->kind!=DVR_CMD_RES_VERTEX || (a->u.buffer.layout==b->u.buffer.layout && a->u.buffer.buffer==b->u.buffer.buffer));
}
static void emit_resource(DvrCmdSource *s,const DvrCmdResourceBinding *b,DvrCmdRef ref,int reuse) {
    /* Index selection is intentionally excluded: relative PICA indices can
     * select a relocated address, and the consumer needs the exact draw
     * cursor even when the immutable bytes have already been defined. */
    if (reusable_definition(b)) {
        uint64_t h=b->source*UINT64_C(0x9e3779b185ebca87)+b->kind;
        if(b->kind==DVR_CMD_RES_VERTEX)h^=b->u.buffer.layout*UINT64_C(0xc2b2ae3d27d4eb4f)+b->u.buffer.buffer;
        h^=h>>33; h*=UINT64_C(0xff51afd7ed558ccd); h^=h>>33;
        uint32_t ways=resource_slots<4?resource_slots:4;
        DefinitionCache *set=&definitions[(h%(resource_slots/ways))*ways],*d=NULL,*empty=NULL;
        for(uint32_t i=0;i<ways;i++) {
            if(set[i].epoch!=author_epoch) { if(!empty)empty=&set[i]; continue; }
            if(same_definition_key(&set[i].binding,b)) { d=&set[i]; break; }
        }
        if(!d)d=empty?empty:&set[(h>>32)%ways];
        if(reuse && d->epoch==author_epoch && d->ref.generation==ref.generation && d->ref.slot==ref.slot &&
           same_buffer(&d->binding,b)) return;
        /* An unsuccessful source append poisons the entire candidate. No
         * later usable candidate can inherit this witness (new epoch). */
        dvr_cmd_source_resource(s,b,b->source,ref);
        *d=(DefinitionCache){.binding=*b,.ref=ref,.epoch=author_epoch};
    } else dvr_cmd_source_resource(s,b,b->source,ref);
}
static DvrNativeUpload upload(const DvrCmdResourceBinding *b,const void *bytes) {
    DvrNativeUpload u={.bytes=bytes};
    DvrCmdSource *s=dvr_native_source(); if (!s) return u;
    if (!b || !bytes || !b->bytes || b->bytes>SIZE_MAX) { dvr_cmd_source_reject(s); return u; }
    DvrCmdJournal *j=dvr_cmd_source_journal(s);
    u.ref=dvr_cmd_version_copy(j,DVR_CMD_V_RESOURCE,b->source,bytes,(size_t)b->bytes);
    const DvrCmdVersion *v=dvr_cmd_version_owned(j,u.ref);
    if (!v) { dvr_cmd_source_reject(s); return u; }
    emit_resource(s,b,u.ref,0);
    u.bytes=v->data;
    return u;
}
DvrNativeUpload dvr_native_upload(const DvrCmdResourceBinding *b,const void *bytes) {
    uint64_t p=dvr_native_profile_begin(); DvrNativeUpload u=upload(b,bytes); dvr_native_profile_end(p); return u;
}
void dvr_native_upload_done(DvrNativeUpload *u) {
    uint64_t p=dvr_native_profile_begin();
    if (u->ref.generation) dvr_cmd_version_release(dvr_cmd_source_journal(source),u->ref);
    *u=(DvrNativeUpload){0};
    dvr_native_profile_end(p);
}
/* This bounded table caches only the original upload payload. It never
 * reconstructs a draw from the currently bound GL state. For an index
 * buffer the selected layout may differ; the actual upload bytes do not. */
static uint32_t resource_sub(const DvrCmdResourceBinding *b) {
    return b->kind==DVR_CMD_RES_TEXTURE_LEVEL ? ((uint32_t)b->u.texture.face<<8)|b->u.texture.level : b->u.buffer.buffer;
}
/* Four exact-key ways, fixed capacity, no per-draw recency updates. Only
 * a real upload can evict a conflicting owner; selection never inserts. */
static ResourceCache *resource_slot(const DvrCmdResourceBinding *b,uintptr_t owner,int insert) {
    uint32_t sub=resource_sub(b);
    uint64_t h=(uint64_t)owner*2654435761u + b->kind*0x9e3779b9u;
    h^=(uint64_t)sub*0x85ebca6bu;
    /* Aligned layout/index owners must not alias in the low table bits. */
    h^=h>>33; h*=UINT64_C(0xff51afd7ed558ccd); h^=h>>33;
    uint32_t ways=resource_slots<4?resource_slots:4;
    ResourceCache *set=&resources[(h%(resource_slots/ways))*ways],*empty=NULL;
    for(uint32_t i=0;i<ways;i++) {
        ResourceCache *c=&set[i];
        if(!c->ref.generation) { if(!empty)empty=c; continue; }
        if(c->owner==owner&&c->binding.kind==b->kind&&resource_sub(&c->binding)==sub)return c;
    }
    if(!insert)return NULL;
    return empty?empty:&set[(h>>32)%ways];
}
static int same_buffer(const DvrCmdResourceBinding *a,const DvrCmdResourceBinding *b) {
    if (a->kind!=b->kind || a->source!=b->source || a->bytes!=b->bytes || a->flags!=b->flags) return 0;
    if (a->kind==DVR_CMD_RES_H3D_LAYOUT || a->kind==DVR_CMD_RES_PROGRAM_ALIAS ||
        a->kind==DVR_CMD_RES_FOG_LUT || a->kind==DVR_CMD_RES_LIGHT_LUT) return 1;
    if (a->kind==DVR_CMD_RES_TEXTURE_LEVEL) {
        return a->u.texture.base==b->u.texture.base &&
            !memcmp(a->u.texture.faces,b->u.texture.faces,sizeof a->u.texture.faces) &&
            a->u.texture.w==b->u.texture.w && a->u.texture.h==b->u.texture.h &&
            a->u.texture.level_w==b->u.texture.level_w && a->u.texture.level_h==b->u.texture.level_h &&
            a->u.texture.fmt==b->u.texture.fmt && a->u.texture.cube==b->u.texture.cube &&
            a->u.texture.face==b->u.texture.face && a->u.texture.level==b->u.texture.level &&
            a->u.texture.levels==b->u.texture.levels && a->u.texture.encoding==b->u.texture.encoding;
    }
    if (a->kind!=DVR_CMD_RES_VERTEX && a->kind!=DVR_CMD_RES_INDEX) return 0;
    return (a->kind==DVR_CMD_RES_INDEX || a->u.buffer.layout==b->u.buffer.layout) &&
        a->u.buffer.buffer==b->u.buffer.buffer && a->u.buffer.element_count==b->u.buffer.element_count &&
        a->u.buffer.stride==b->u.buffer.stride && a->u.buffer.dst_offset==b->u.buffer.dst_offset &&
        a->u.buffer.index_u16==b->u.buffer.index_u16;
}
static const void *cache_upload(const DvrCmdResourceBinding *b,const void *bytes,
                                    uintptr_t owner_id,uint32_t name,int reuse_identical) {
    if (!owner_thread()) { dvr_native_discontinuity(); return bytes; }
    if (!b || !bytes || !b->bytes || b->bytes>SIZE_MAX || !owner_id) { dvr_native_unproven(); return bytes; }
    sync_discontinuity();
    DvrCmdJournal *j=dvr_cmd_source_journal(source);
    ResourceCache *c=resource_slot(b,owner_id,1);
    const DvrCmdVersion *old=dvr_cmd_version_owned(j,c->ref);
    if (reuse_identical && old && c->owner==owner_id && c->name==name && same_buffer(&c->binding,b) &&
        old->size==b->bytes && !memcmp(old->data,bytes,old->size)) return old->data;
    if (c->ref.generation) dvr_cmd_version_release(j,c->ref);
    *c=(ResourceCache){0};
    DvrCmdRef ref=dvr_cmd_version_copy(j,DVR_CMD_V_RESOURCE,b->source,bytes,(size_t)b->bytes);
    const DvrCmdVersion *v=dvr_cmd_version_owned(j,ref);
    if (!dvr_cmd_resource_size_valid(b,v)) {
        if(ref.generation)dvr_cmd_version_release(j,ref);
        ++resource_copy_failures;
        dvr_native_unproven(); return bytes;
    }
    *c=(ResourceCache){.owner=owner_id,.name=name,.binding=*b,.ref=ref};
    ++resource_uploads;
    if(!dvr_native_observing()) { ++startup_uploads; startup_bytes+=b->bytes; }
    return v->data;
}
const void *dvr_native_cache_upload(const DvrCmdResourceBinding *b,const void *bytes,
                                    uintptr_t owner_id,uint32_t name,int reuse_identical) {
    uint64_t p=dvr_native_profile_begin();
    const void *v=cache_upload(b,bytes,owner_id,name,reuse_identical);
    dvr_native_profile_end(p); return v;
}
static void select_resource(const DvrCmdResourceBinding *b,uintptr_t owner_id,uint32_t name) {
    DvrCmdSource *s=dvr_native_source(); if(!s)return;
    ResourceCache *c=resource_slot(b,owner_id,0);
    if (!c || c->name!=name || !same_buffer(&c->binding,b)) {
        ++resource_misses;
        ++resource_miss_kind[b->kind<=DVR_CMD_RES_LIGHT_LUT?b->kind:0];
        /* A previously emitted exact key is not evidence of the current
         * selected generation. The first missing receipt fails closed. */
        missing_dependency(b); return;
    }
    if(closure_enabled&&recorded_op&&recorded_op->type==ROP_EXT&&recorded_op->u.ext.kind==H3D_DRAW){
        NativeSelected *d=b->kind==DVR_CMD_RES_H3D_LAYOUT?&selected.layout:b->kind==DVR_CMD_RES_INDEX?&selected.index:
            b->kind==DVR_CMD_RES_VERTEX&&b->u.buffer.buffer<H3D_MAX_VBUF?&selected.vertex[b->u.buffer.buffer]:NULL;
        if(d)*d=(NativeSelected){c->ref,*b};
    }
    /* A texture level is keyed by the complete original descriptor. Once
     * defined in this independently rooted candidate, repeated sampling of
     * the same immutable level does not need another definition event. */
    int persistent_definition=b->kind==DVR_CMD_RES_TEXTURE_LEVEL || b->kind==DVR_CMD_RES_PROGRAM_ALIAS ||
        b->kind==DVR_CMD_RES_FOG_LUT || b->kind==DVR_CMD_RES_LIGHT_LUT;
    uint16_t levels=b->kind==DVR_CMD_RES_TEXTURE_LEVEL?
        ((uint16_t)b->u.texture.uploaded_levels<<8)|b->u.texture.selected_levels:0;
    if (!persistent_definition || c->emitted_tick!=tick || c->emitted_levels!=levels) {
        emit_resource(s,b,c->ref,1);
        c->emitted_tick=tick;
        c->emitted_levels=levels;
    }
    ++resource_reuse;
}
void dvr_native_select_resource(const DvrCmdResourceBinding *b,uintptr_t owner_id,uint32_t name) {
    uint64_t p=dvr_native_profile_begin(); select_resource(b,owner_id,name); dvr_native_profile_end(p);
}
void dvr_native_select_layout(const DvrCmdResourceBinding *b,const DvrCmdH3dLayout *l,uintptr_t owner_id,uint32_t vao) {
    if(!dvr_native_source())return;
    ResourceCache *c=resource_slot(b,owner_id,0);
    const DvrCmdVersion *v=c?dvr_cmd_version_owned(dvr_cmd_source_journal(source),c->ref):NULL;
    if(!v||c->name!=vao||v->size!=sizeof *l||memcmp(v->data,l,sizeof *l)){
        missing_dependency(b);return;
    }
    dvr_native_select_resource(b,owner_id,vao);
}
static const DvrCmdVersion *selected_version(const NativeSelected *s) {
    const DvrCmdVersion *v=dvr_cmd_version_owned(dvr_cmd_source_journal(source),s->ref);
    return v&&v->size==s->binding.bytes&&v->key==s->binding.source?v:NULL;
}
static int palette_attribute(const DvrCmdH3dLayout *l,const DvrCmdVersion *const *vv,unsigned reg,unsigned vertex,float out[4]) {
    const H3dAttr *a=NULL;
    for(unsigned i=0;i<l->nattr;i++)if(l->attr[i].reg==reg){if(a)return 0;a=&l->attr[i];}
    out[0]=out[1]=out[2]=0;out[3]=1;
    if(!a)return 1;
    if(a->fixed){memcpy(out,a->value,sizeof(float)*4);return 1;}
    const unsigned sz[]={1,1,2,4};
    unsigned b=l->nbuffers>1&&a->buf<l->nbuffers?a->buf:0;
    unsigned stride=l->nbuffers>1?l->bstride[b]:l->stride;
    if(a->type>3||!a->comps||a->comps>4||!stride||b>=H3D_MAX_VBUF||!vv[b])return 0;
    uint64_t off=(uint64_t)vertex*stride+a->offset;
    if(off>vv[b]->size||(uint64_t)a->comps*sz[a->type]>vv[b]->size-off)return 0;
    const unsigned char *p=(const unsigned char*)vv[b]->data+(size_t)off;
    for(unsigned i=0;i<a->comps;i++,p+=sz[a->type]){
        if(a->type==RATTR_BYTE){int8_t x;memcpy(&x,p,1);out[i]=x;}
        else if(a->type==RATTR_UBYTE)out[i]=*p;
        else if(a->type==RATTR_SHORT){int16_t x;memcpy(&x,p,2);out[i]=x;}
        else memcpy(out+i,p,4);
    }
    return 1;
}
static int palette_bone(float x,unsigned *mask) {
    float row=x*3.f;
    if(!isfinite(row)||row<0||row>57||truncf(row)!=row||(unsigned)row%3)return 0;
    *mask|=1u<<((unsigned)row/3);return 1;
}
static unsigned selected_palette(unsigned variant,unsigned bools) {
    unsigned skin=variant&7u;
    int smooth=skin==H3D_SKIN_SS||skin==H3D_SKIN_S2||((skin==H3D_SKIN_ANY||skin==H3D_SKIN_U2)&&(bools&2));
    if(!smooth&&!(bools&4))return 1;
    const DvrCmdVersion *layout=selected_version(&selected.layout),*index=selected_version(&selected.index),*vv[H3D_MAX_VBUF]={0};
    if(!layout||layout->size!=sizeof(DvrCmdH3dLayout)||!index)return 0;
    const DvrCmdH3dLayout *l=layout->data;
    if(l->nattr>RENDER_MAX_ATTRIBS||l->nbuffers>H3D_MAX_VBUF)return 0;
    unsigned nb=l->nbuffers>1?l->nbuffers:1;
    PaletteProof key={.generations={layout->generation,index->generation},.mode=skin|(bools&(2u|4u|256u))<<3};
    uint64_t hash=layout->generation*2654435761u+index->generation+key.mode;
    for(unsigned b=0;b<nb;b++){
        vv[b]=selected_version(&selected.vertex[b]);if(!vv[b])return 0;
        key.generations[b+2]=vv[b]->generation;hash=(hash^vv[b]->generation)*UINT64_C(1099511628211);
    }
    PaletteProof *cached=&palette_proofs[hash%256];
    if(cached->mask&&cached->mode==key.mode&&!memcmp(cached->generations,key.generations,sizeof key.generations))return cached->mask;
    unsigned n=selected.index.binding.u.buffer.element_count,u16=selected.index.binding.u.buffer.index_u16!=0,mask=0;
    if(!n||n>(1u<<20)||(uint64_t)n*(u16?2:1)!=index->size)return 0;
    const unsigned char *ix=index->data;
    int four=skin==H3D_SKIN_SS||skin==H3D_SKIN_ANY;
    for(unsigned i=0;i<n;i++){
        unsigned vi=u16?(unsigned)ix[2*i]|(unsigned)ix[2*i+1]<<8:ix[i];float bones[4],w[4];
        if(!palette_attribute(l,vv,7,vi,bones)||!palette_bone(bones[0],&mask))return 0;
        if(!smooth)continue;
        if(!palette_attribute(l,vv,8,vi,w)||!isfinite(w[0])||!isfinite(w[1])||!isfinite(w[2])||!isfinite(w[3])||!palette_bone(bones[1],&mask))return 0;
        if(four&&w[2]!=0&&!palette_bone(bones[2],&mask))return 0;
        if(four&&(bools&256u)&&w[3]!=0&&!palette_bone(bones[3],&mask))return 0;
    }
    key.mask=mask;*cached=key;return mask;
}
static int dynamic_component(const DvrCmdVersion *v,unsigned vertex,unsigned component,float *out){
    if(!dynamic_input.enabled||vertex<dynamic_input.first||vertex>dynamic_input.last||component>=4)return 0;
    if(!dynamic_input.key){*out=dynamic_input.constant[component];return 1;}
    unsigned type=dynamic_input.type,n=dynamic_input.count;
    if(type>3||!n||n>4||!v)return 0;
    if(component>=n){*out=component==3?1.f:0.f;return 1;}
    const unsigned sz[]={1,1,2,4};
    unsigned stride=dynamic_input.stride?dynamic_input.stride:n*sz[type];
    uint64_t off=(uint64_t)vertex*stride+component*sz[type];
    if(off>UINT64_MAX-dynamic_input.key)return 0;
    uint64_t key=dynamic_input.key+off;
    if(key<v->key||key-v->key>v->size||sz[type]>v->size-(key-v->key))return 0;
    const unsigned char *p=(const unsigned char *)v->data+(size_t)(key-v->key);
    if(type==RATTR_BYTE){int8_t x;memcpy(&x,p,1);*out=x;}
    else if(type==RATTR_UBYTE)*out=*p;
    else if(type==RATTR_SHORT){int16_t x;memcpy(&x,p,2);*out=x;}
    else memcpy(out,p,4);
    return 1;
}
static const DvrCmdVersion *probe_version(const NativeSelected *sel,SurfaceProbeResource *out) {
    const DvrCmdVersion *v=selected_version(sel);
    if(v)*out=(SurfaceProbeResource){v->generation,v->key,v->size,
        sel->binding.u.buffer.stride,sel->binding.u.buffer.element_count};
    return v;
}
static void capture_surface_probe(int program,int variant,const RFragState *frag,unsigned tex_enable,
    unsigned fog_mode,const float *vsf,unsigned bools,unsigned palette,const DvrCmdDrawIssued *draw,
    const DvrNativeAppliedDraw *applied) {
    unsigned reason=root_audit.surface.reason;
    if(!surface_probe_enabled||!draw||!applied||
       (reason!=DVR_NATIVE_SURFACE_DRAW_COLOR&&reason!=DVR_NATIVE_SURFACE_DRAW_DEPTH))return;
    SurfaceProbe *p=&surface_probes[reason-DVR_NATIVE_SURFACE_DRAW_COLOR];
    if(p->failure.reason)return;
    *p=(SurfaceProbe){.frame=platform_frame,.tick=tick,.failure=root_audit.surface,.draw=*draw,
        .applied=*applied,.frag=*frag,.program=program,.variant=variant,.bools=bools,
        .tex_enable=tex_enable,.fog_mode=fog_mode,.palette=palette,.op_flags=recorded_op->flags};
    memcpy(p->vsf,vsf,sizeof p->vsf);
    const DvrCmdVersion *iv=NULL,*sv=NULL,*vv[H3D_MAX_VBUF]={0};
    const DvrCmdH3dLayout *l=NULL;
    if(draw->ext){
        p->op_pointer=recorded_op->u.ext.ptr;p->op_a=recorded_op->u.ext.a;
        p->op_b=recorded_op->u.ext.b;p->op_c=recorded_op->u.ext.c;
        const DvrCmdVersion *lv=probe_version(&selected.layout,&p->resources[0]);
        iv=probe_version(&selected.index,&p->resources[1]);
        if(!lv||lv->size!=sizeof *l)return;
        l=lv->data;
        if(l->nattr>RENDER_MAX_ATTRIBS||l->nbuffers>H3D_MAX_VBUF)return;
        unsigned nb=l->nbuffers>1?l->nbuffers:1;
        for(unsigned i=0;i<nb;i++)if(!(vv[i]=probe_version(&selected.vertex[i],&p->resources[2+i])))return;
    }else{
        p->op_pointer=recorded_op->u.draw.indices;p->op_a=recorded_op->u.draw.first;
        p->op_b=recorded_op->u.draw.count;p->op_c=recorded_op->u.draw.prim;
        if(!dynamic_input.enabled)return;
        sv=probe_version(&dynamic_input.stream,&p->resources[2]);
        iv=probe_version(&dynamic_input.index,&p->resources[1]);
        if(dynamic_input.key&&!sv)return;
    }
    if(draw->indexed&&(!iv||iv->size!=(uint64_t)draw->count*(draw->index_u16?2u:1u)))return;
    unsigned limit=draw->count<SURFACE_PROBE_VERTICES?draw->count:SURFACE_PROBE_VERTICES;
    for(unsigned i=0;i<limit;i++){
        unsigned vi=draw->ext?i:dynamic_input.first+i;
        if(iv){const unsigned char *ix=iv->data;vi=draw->index_u16?(unsigned)ix[2*i]|(unsigned)ix[2*i+1]<<8:ix[i];}
        p->vertex[i]=vi;
        if(l){
            const unsigned reg[]={0,7,8};
            for(unsigned a=0;a<3;a++)if(palette_attribute(l,vv,reg[a],vi,p->attr[i][a]))p->attributes[i]|=1u<<a;
        }else{
            unsigned a=0;
            for(;a<4;a++)if(!dynamic_component(sv,vi,a,&p->attr[i][0][a]))break;
            if(a==4)p->attributes[i]=1;
        }
        ++p->n;
    }
    p->geometry_complete=p->n==draw->count;
    for(unsigned i=0;i<p->n;i++)if(p->attributes[i]!=(l?7u:1u))p->geometry_complete=0;
}
static int selected_dynamic(int program,unsigned bools,unsigned coordinates,const float *vsf,DvrNativeReadFailure *failure) {
    int font=program==RPROG_FONT_RECT,ext=recorded_op->type==ROP_EXT;
    if(!font&&(program!=RPROG_EFT||!(bools&16u)))return 1;
    DvrCmdDrawIssued shape=dvr_cmd_draw_shape(recorded_op);
    if(!shape.count||shape.count>(1u<<20))return nc_fail(failure,DVR_NATIVE_READ_DYNAMIC,shape.count);
    const DvrCmdVersion *iv=NULL,*sv=NULL,*vv[H3D_MAX_VBUF]={0};
    const DvrCmdH3dLayout *layout=NULL;
    if(ext){
        const DvrCmdVersion *lv=selected_version(&selected.layout);
        if(!lv||lv->size!=sizeof *layout)return nc_fail(failure,DVR_NATIVE_READ_DYNAMIC,0);
        layout=lv->data;
        if(layout->nattr>RENDER_MAX_ATTRIBS||layout->nbuffers>H3D_MAX_VBUF)
            return nc_fail(failure,DVR_NATIVE_READ_DYNAMIC,0);
        unsigned nb=layout->nbuffers>1?layout->nbuffers:1;
        for(unsigned b=0;b<nb;b++){vv[b]=selected_version(&selected.vertex[b]);if(!vv[b])return nc_fail(failure,DVR_NATIVE_READ_DYNAMIC,b);}
        iv=selected_version(&selected.index);
    }else{
        if(!dynamic_input.enabled)return nc_fail(failure,DVR_NATIVE_READ_DYNAMIC,0);
        if(dynamic_input.key)sv=selected_version(&dynamic_input.stream);
        if(shape.indexed)iv=selected_version(&dynamic_input.index);
    }
    if(shape.indexed&&(!iv||iv->size!=(uint64_t)shape.count*(shape.index_u16?2u:1u)))
        return nc_fail(failure,DVR_NATIVE_READ_DYNAMIC,0);
    unsigned seen[3]={0};
    for(unsigned i=0;i<shape.count;i++){
        unsigned vertex=ext?i:dynamic_input.first+i;
        if(iv){const unsigned char *p=iv->data;vertex=shape.index_u16?(unsigned)p[2*i]|(unsigned)p[2*i+1]<<8:p[i];}
        float x;
        if(ext){
            float attr[4];
            if(!palette_attribute(layout,vv,0,vertex,attr))return nc_fail(failure,DVR_NATIVE_READ_DYNAMIC,vertex);
            x=attr[font?0:2];
        }else if(!dynamic_component(sv,vertex,font?0:2,&x))return nc_fail(failure,DVR_NATIVE_READ_DYNAMIC,vertex);
        if(!font)x+=.5f;
        if(!isfinite(x)||x<0.f||x>(font?22.f:86.f))return nc_fail(failure,DVR_NATIVE_READ_DYNAMIC,vertex);
        unsigned slot=(unsigned)x,bit=1u<<(slot%32);
        if(seen[slot/32]&bit)continue;
        seen[slot/32]|=bit;
        if(font){if(!nc_font_record(&coverage.writes,vsf,bools,coordinates,slot,failure))return 0;}
        else if(!nc_rows(&coverage.writes,1+slot,10,failure))return 0;
    }
    return 1;
}
void dvr_native_texture_invalidate(uint32_t name) {
    if (!owner_thread()) { dvr_native_discontinuity(); return; }
    uint64_t p=dvr_native_profile_begin();
    sync_discontinuity();
    DvrCmdSource *s=dvr_native_source();
    DvrCmdJournal *j=dvr_cmd_source_journal(source);
    /* Only at an actual storage mutation, never on a draw. The renderer
     * supplies the private object name; no name enters the journal. */
    DvrCmdResourceBinding b={.kind=DVR_CMD_RES_TEXTURE_LEVEL};
    for (unsigned f=0;f<6;f++) for(unsigned l=0;l<16;l++) {
        b.u.texture.face=f; b.u.texture.level=l;
        ResourceCache *c=resource_slot(&b,name,0);
        if (c && c->binding.kind==DVR_CMD_RES_TEXTURE_LEVEL && c->name==name) {
            if(s&&c->emitted_tick==tick)dvr_cmd_source_unbind(s,&c->binding,c->binding.source);
            dvr_cmd_version_release(j,c->ref); *c=(ResourceCache){0};
        }
    }
    dvr_native_profile_end(p);
}
#ifdef ALBW_TEST_HOOKS
int dvr_native_test_begin(DvrCmdLimits limits,uint64_t t) {
    if (!start(limits) || active) return 0;
    sync_discontinuity();
    __atomic_store_n(&dvr_native_observer_enabled,1,__ATOMIC_RELEASE);
    attempted=1; tick=t; scene=1;
    incomplete=registry_started=missing_recorded=0;
    registry_closed=scanout_seen=scanout_valid=scanout_bad=0;
    request_occurrence=request_ticket=0;request_kind=0;request_deferred=0;
    author_armed=0; ++author_epoch;
    begin_source((DvrCmdTick){t,scene,cut,t*1000,0},0);
    return active;
}
int dvr_native_test_finish(uint64_t seal,int unused) {
    (void)unused;
    DvrCmdSource *s=dvr_native_source(); if(!s)return 0;
    DvrCmdPresent p={0}; active=0;
    return !incomplete?dvr_cmd_source_finish_candidate(s,&p,seal):
        dvr_cmd_source_finish(s,&p,seal,0);
}
DvrCmdJournal *dvr_native_test_journal(void) { return dvr_cmd_source_journal(source); }
DvrCmdSourceStats dvr_native_test_stats(void) { return dvr_cmd_source_stats(source); }
DvrNativeGapAudit dvr_native_test_gap(void) { return gap_last; }
void dvr_native_test_root_watch(void) { if(active&&owner_thread())root_begin(1); }
void dvr_native_test_enable_closure(void) { if(!active)closure_enabled=1; }
DvrNativeRootAudit dvr_native_test_root(void) { return root_last; }
void dvr_native_test_stop(void) {
    if(!owner_thread())return;
    normal_withdraw();
    __atomic_store_n(&normal_root_requested,0,__ATOMIC_RELAXED);
    discard();
    if(!dvr_cmd_source_destroy(source))abort();
    free(blobs); blobs=NULL; blob_slots=0;
    free(resources); resources=NULL; resource_slots=0;
    free(definitions); definitions=NULL;
    source=NULL; active=0; attempted=0; depth=0;closure_enabled=normal_previous=0;
    surface_probe_enabled=0;memset(surface_probes,0,sizeof surface_probes);
    dvr_native_range_invalidate();
    dvr_native_surface_invalidate();
    memset(palette_proofs,0,sizeof palette_proofs);
    __atomic_store_n(&dvr_native_gap_watch,0,__ATOMIC_RELEASE);
    __atomic_store_n(&dvr_native_observer_enabled,0,__ATOMIC_RELEASE);
    __atomic_store_n(&dvr_native_resource_enabled,0,__ATOMIC_RELEASE);
}
#endif
