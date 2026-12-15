/* Opt-in native execution observer. All mutation belongs to the original GL
 * owner; no context sharing, new synchronization, or consumer wait. */
#ifndef DVR_COMMAND_NATIVE_H
#define DVR_COMMAND_NATIVE_H
#include "dvr_command_source.h"

extern unsigned dvr_native_observer_enabled;
extern unsigned dvr_native_resource_enabled;
static inline int dvr_native_observing(void) {
    return __atomic_load_n(&dvr_native_observer_enabled,__ATOMIC_RELAXED)!=0;
}
/* Only persistent upload/storage mutation boundaries may use this flag.
 * Explicit startup tracking never enables command/draw observation early. */
static inline int dvr_native_resource_observing(void) {
    return __atomic_load_n(&dvr_native_resource_enabled,__ATOMIC_RELAXED)!=0;
}
void dvr_native_resource_bootstrap(void); /* once on original renderer GL init */
/* GL owner only. The returned pointer is NULL outside the source window. */
DvrCmdSource *dvr_native_source(void);
/* For private closure diagnostics only; only acquire_candidate can read
 * native unproved observations. No consumer/presentation is started here. */
DvrCmdJournal *dvr_native_candidate_journal(void);
/* Production consumer access: only an actual successful strict normal seal
 * publishes this handle. It is retained for process lifetime; NULL means no
 * current normal offer. Borrow for normal acquire/read/release only. The
 * caller must revalidate its exact ticket before presentation. No wait. */
DvrCmdJournal *dvr_native_normal_journal(void);
/* Production command source, including an unsealed first/root tick. This
 * handle conveys no presentation authority. The source owns its lifetime. */
DvrCmdJournal *dvr_native_submission_journal(void);
/* Any thread, one try-once normal lease. Outputs are zero on failure;
 * identity.time_ns and seal_ns use the original plat_ticks_ns() clock.
 * A snapshot may be superseded immediately; check it again before use. */
int dvr_native_normal_ticket(DvrCmdJournal *journal,DvrCmdTick *identity,uint64_t *seal_ns);
/* Original GL owner only, immediately after the actual present seal. The
 * platform frame must match this exact successful normal publication; a
 * new tick, failed/extra present, cut or end of window invalidates it. */
int dvr_native_normal_present_ticket(long platform_frame,DvrCmdTick *identity,uint64_t *seal_ns);
/* Consumer missed an exact delta base: ask the owner to try an independent
 * root at its next begin. One atomic latch, no producer wait or guarantee
 * that the next original operations prove a complete root. */
int dvr_native_request_root(DvrCmdJournal *journal);
/* Inclusive platform-frame window, checked before clocks/area queries or
 * allocating observer state unless startup tracking was explicitly enabled. */
int dvr_native_window(long platform_frame);
void dvr_native_tick_begin(uint64_t time_ns, int32_t area);
void dvr_native_tick_end(void);
void dvr_native_present(const DvrCmdPresent *present, uint64_t seal_ns);
/* Mutation may occur on loader threads. Only the GL owner performs a cut;
 * other threads set an atomic discontinuity latch, never write the journal. */
void dvr_native_discontinuity(void);
/* Guest memory replacement retires host camera lifetimes even when the
 * command observer is disabled. */
void dvr_native_camera_lifetime_reset(void);
void dvr_native_unproven(void); /* missing source dependency, keep observing */
/* Owner-only seal-to-next-begin and active-source coverage. These flags identify actual
 * canonical mutation boundaries, not pixel/state equality or frame closure.
 * The same watch word is zero on the disabled renderer. */
enum {
    DVR_NATIVE_GAP_COMMAND=1u<<0, DVR_NATIVE_GAP_FILL=1u<<1,
    DVR_NATIVE_GAP_TRANSFER=1u<<2, DVR_NATIVE_GAP_COPY=1u<<3,
    DVR_NATIVE_GAP_DISPLAY=1u<<4, DVR_NATIVE_GAP_TARGET=1u<<5,
    DVR_NATIVE_GAP_STATE=1u<<6, DVR_NATIVE_GAP_DRAW=1u<<7,
    DVR_NATIVE_GAP_MUTABLE_ACCESS=1u<<8, DVR_NATIVE_GAP_REPLAY=1u<<9,
    DVR_NATIVE_GAP_CUT=1u<<10, DVR_NATIVE_GAP_PRESENT=1u<<11,
    DVR_NATIVE_GAP_LINEAGE=1u<<12,DVR_NATIVE_GAP_GL_FAULT=1u<<13
};
typedef struct {
    DvrCmdTick previous,current;
    uint64_t previous_seal_ns,epoch;
    unsigned mutations,previous_structure,clean;
} DvrNativeGapAudit;
extern unsigned dvr_native_gap_watch;
enum { DVR_NATIVE_WATCH_GAP=1u,DVR_NATIVE_WATCH_ROOT=2u };
enum {
    DVR_NATIVE_ROOT_UNSCOPED=1u<<0,DVR_NATIVE_ROOT_DRAW_DROPPED=1u<<1,
    DVR_NATIVE_ROOT_OVERRIDE=1u<<2,DVR_NATIVE_ROOT_BAD_SCOPE=1u<<3,
    DVR_NATIVE_ROOT_REPLAY=1u<<4,DVR_NATIVE_ROOT_RESET=1u<<5,
    DVR_NATIVE_ROOT_UNKNOWN_STATE=1u<<6,DVR_NATIVE_ROOT_UNKNOWN_SURFACE=1u<<7,
    DVR_NATIVE_ROOT_GL_FAULT=1u<<8,DVR_NATIVE_ROOT_REQUEST_ORDER=1u<<9,
    DVR_NATIVE_ROOT_RESOURCE=1u<<10,DVR_NATIVE_ROOT_TERMINAL=1u<<11,
    DVR_NATIVE_ROOT_PUBLICATION=1u<<12
};
enum {
    DVR_NATIVE_SURFACE_TARGET=1,DVR_NATIVE_SURFACE_DRAW_COLOR,DVR_NATIVE_SURFACE_DRAW_DEPTH,
    DVR_NATIVE_SURFACE_BLIT_SOURCE,DVR_NATIVE_SURFACE_BLIT_DEST,DVR_NATIVE_SURFACE_RTT,
    DVR_NATIVE_SURFACE_SCANOUT,DVR_NATIVE_SURFACE_REGISTRY_EFFECT,DVR_NATIVE_SURFACE_REASON_COUNT
};
typedef struct {
    uint64_t generation,key,request,source,occurrence;
    DvrCmdCursor at;
    unsigned reason,observation;
} DvrNativeSurfaceFailure;
typedef struct {
    uint64_t operations,draw_operations,draws_issued;
    unsigned blockers,reset_seen,source_complete,first_blocker;
    unsigned first_state,first_detail;
    DvrNativeSurfaceFailure surface;
} DvrNativeRootAudit;
/* Stable aggregate first_state codes. first_detail is a mask, unit, row,
 * program, or vertex according to the category. Zero means not a state read. */
enum {
    DVR_NATIVE_READ_WRITER=1,DVR_NATIVE_READ_FRAGMENT,DVR_NATIVE_READ_TEV_STAGE,
    DVR_NATIVE_READ_TEV_CONSTANT,DVR_NATIVE_READ_TEV_BUFFER,DVR_NATIVE_READ_TEXTURE,
    DVR_NATIVE_READ_FOG,DVR_NATIVE_READ_LIGHT,DVR_NATIVE_READ_ATTRIB,
    DVR_NATIVE_READ_ROW,DVR_NATIVE_READ_PROGRAM,DVR_NATIVE_READ_PALETTE,
    DVR_NATIVE_READ_DYNAMIC
};
void dvr_native_gap_note(unsigned mutations);
static inline void dvr_native_gap_write(unsigned mutations) {
    if (__atomic_load_n(&dvr_native_gap_watch,__ATOMIC_RELAXED)) dvr_native_gap_note(mutations);
}
/* Wrap the original ROp only after its actual raw/decoded source position
 * has been recorded. A recursive CALL saves/restores the parent's scope. */
void dvr_native_recorded_op(const ROp *op);
void dvr_native_check_op(const ROp *op);
void dvr_native_root_block(unsigned reason);
void dvr_native_root_draw_issued(const DvrCmdDrawIssued *draw);
void dvr_native_root_draw_submit(const DvrCmdDrawIssued *draw);
/* Invoked at the actual issued draw by render.c. Only the existing logical
 * state is read transiently, solely to prove explicit source writer masks. */
/* Optional bounded first-blocker receipt. These are the applied shadow
 * values at the original draw, not a GL query or authority for coverage. */
typedef struct {
    unsigned valid,scissor_valid,depth_func_valid,stencil_valid;
    int vp[4],sc[4];
    unsigned scissor,depth_test,depth_write,depth_func,color_mask;
    unsigned stencil_test,stencil_func,stencil_ref,stencil_mask,stencil_write;
    unsigned stencil_fail,stencil_zfail,stencil_zpass;
    unsigned blend,logic,cull,cull_valid,cull_face,poly_offset;
    double near_value,far_value;
} DvrNativeAppliedDraw;
int dvr_native_surface_probe_needed(void);
int dvr_native_depth_overwrite_needed(void);
unsigned render_dvr_root_draw_state(const DvrCmdDrawIssued *draw);
unsigned dvr_native_root_draw_state(int program,int variant,const RFragState *frag,
    unsigned tex_enable,unsigned tex2_tc1,const RTexUnit *units,unsigned fog_mode,const float *vsf,unsigned bools,
    const DvrCmdDrawIssued *draw,const DvrNativeAppliedDraw *applied);
int dvr_native_closure_active(void);
int dvr_native_closure_tracking(void);
/* Retained provenance of only the three canonical depth-range writers.
 * This is logical renderer state, not an assumed default or a predecessor
 * pixel/state lease. A raw mutable accessor or replay invalidates it. */
enum { DVR_NATIVE_RANGE_RESET=DVR_CMD_RANGE_RESET,DVR_NATIVE_RANGE_FRAG=DVR_CMD_RANGE_FRAG,DVR_NATIVE_RANGE_DEPTHMAP=DVR_CMD_RANGE_DEPTHMAP };
typedef DvrCmdRetainedRange DvrNativeRangeProof;
void dvr_native_range_write(unsigned writer,const RFragState *frag);
void dvr_native_range_invalidate(void);
int dvr_native_range_proof(const RFragState *actual,DvrNativeRangeProof *proof);
void dvr_native_initial_range(const RFragState *actual);
int dvr_native_initial_writers(void);
/* Whole, uniform writes actually issued by the native owner. Never infer
 * depth from a color-only post-transfer clear, or pixels from allocation. */
enum { DVR_NATIVE_CLEAR_FILL=DVR_CMD_CLEAR_FILL,DVR_NATIVE_CLEAR_POST_TRANSFER=DVR_CMD_CLEAR_POST_TRANSFER,
    DVR_NATIVE_CLEAR_POST_TRANSFER_COMPOSED=DVR_CMD_CLEAR_POST_TRANSFER_COMPOSED };
typedef struct {
    uint64_t generation,epoch,writer_generation;
    unsigned fault_serial,writer,value,bits;
} DvrNativeSurfaceClearProof;
uint64_t dvr_native_surface_epoch(void);
void dvr_native_surface_invalidate(void);
void dvr_native_initial_clear(const DvrCmdSurfaceDesc *surface,const DvrNativeSurfaceClearProof *proof);
#ifdef ALBW_TEST_HOOKS
int render_dvr_test_surface_clear(uintptr_t addr,int depth,DvrNativeSurfaceClearProof *out);
#endif
void dvr_native_root_reset(int begin);
static inline int dvr_native_root_watching(void) {
    return !!(__atomic_load_n(&dvr_native_gap_watch,__ATOMIC_RELAXED)&DVR_NATIVE_WATCH_ROOT);
}
static inline void dvr_native_root_unsupported(unsigned reason) {
    if(dvr_native_root_watching())dvr_native_root_block(reason);
}
/* One registry snapshot per independently rooted candidate, at its first
 * already locked native renderer operation. No additional lock. */
int dvr_native_registry_begin(void);
void dvr_native_observation(const DvrCmdObservation *o,uint64_t key);
uint64_t dvr_native_request(const DvrCmdGraphicsRequest *request);
void dvr_native_request_end(uint64_t request);
/* Narrow GL-owner author scope around an existing SDK CALL helper. No TLS,
 * guest words, render lock or source append during authoring. Unmatched or
 * foreign-thread calls are not attributed. The actual marker is associated
 * under render_rec's existing lock; the receipt is emitted only on execution. */
uint64_t dvr_native_author_epoch(void);
int dvr_native_author_arm(const DvrCmdAuthoredCall *call);
int dvr_native_author_take(uint32_t blob,uint32_t bytes,DvrCmdAuthoredCall *call);
void dvr_native_author_end(void);
uint32_t *render_rec_authored(uint32_t *p,const ROp *op,const DvrCmdAuthoredCall *call);
uint32_t *render_rec_authored_range(uint32_t *p,const ROp *op,const DvrCmdAuthoredRange *range);
uint32_t *render_rec_transform_writer(uint32_t *p,const ROp *op,const DvrCmdTransformWriter *writer);
uint32_t *render_rec_transform_operands(uint32_t *p,const ROp *op,const DvrCmdTransformWriter *writer,const DvrCmdBoneOperands *operands);
/* Original command-list storage lifecycle. Model tags may outlive their
 * recording tick only within the exact still-sealed list generation. */
void render_dvr_author_list_reset(const void *base,uint32_t bytes);
void render_dvr_author_list_retire(const void *base);
void render_dvr_author_list_seal(const void *base,uint32_t used);
void render_dvr_author_report(void);
/* Wrap original eye/role recording. Only its exact queued requests carry
 * the token into execution. Closing recording is not closing execution. */
uint64_t dvr_native_pass_begin(uint32_t renderer,uint32_t role,uint32_t eye);
void dvr_native_pass_end(uint64_t token);
uint64_t dvr_native_pass_record_request(void);
void dvr_native_pass_request_begin(uint64_t token);
void dvr_native_pass_request_end(uint64_t token);
uint64_t dvr_native_camera_generation(void);
uint32_t *render_rec_camera(uint32_t *p,const ROp *op,const DvrCmdCameraWriter *writer);
void dvr_native_camera_execute(const DvrCmdCameraWriter *writer,uint64_t address);
/* revision=0 is a one-off native dynamic translation. Registered blobs
 * have nonzero host-only revision assigned under their existing lock. */
void dvr_native_blob_enter(uintptr_t address, const ROp *ops, uint32_t count, uint64_t revision);
void dvr_native_blob_op(uint32_t index);
void dvr_native_blob_leave(void);
/* Exact upload source, not reconstructed per-draw geometry. The returned
 * bytes remain valid until dvr_native_upload_done on this thread. */
typedef struct { const void *bytes; DvrCmdRef ref; } DvrNativeUpload;
DvrNativeUpload dvr_native_upload(const DvrCmdResourceBinding *binding,const void *bytes);
void dvr_native_upload_done(DvrNativeUpload *upload);
/* Draw-local read-set proof. Transfer ownership of the exact already
 * uploaded immutable attribute/index span until this original draw returns.
 * No new upload, data copy, or retained guest storage. */
void dvr_native_dynamic_attribute(uintptr_t key,unsigned type,unsigned count,unsigned stride,
    const float *constant,uint32_t first,uint32_t last);
void dvr_native_dynamic_select(const DvrCmdResourceBinding *binding,DvrNativeUpload *upload);
/* Actual persistent upload boundary. owner_id/name are private native
 * identities, never included in the published resource payload. Cache
 * misses/collisions are conservative; selected old bytes are never read
 * again from mutable game memory. */
const void *dvr_native_cache_upload(const DvrCmdResourceBinding *binding,const void *bytes,
                                    uintptr_t owner_id,uint32_t name,int reuse_identical);
void dvr_native_select_resource(const DvrCmdResourceBinding *binding,uintptr_t owner_id,uint32_t name);
void dvr_native_select_layout(const DvrCmdResourceBinding *binding,const DvrCmdH3dLayout *layout,
                              uintptr_t owner_id,uint32_t vao);
void dvr_native_texture_invalidate(uint32_t name);
/* Sparse profiling brackets exclusively surround observer work, not native
 * draw/GL execution. Sampled elapsed includes clock-call/preemption cost. */
extern unsigned dvr_native_profile_active;
uint64_t dvr_native_profile_clock(void);
void dvr_native_profile_record(uint64_t start);
static inline uint64_t dvr_native_profile_begin(void) {
    return __atomic_load_n(&dvr_native_profile_active,__ATOMIC_RELAXED)?dvr_native_profile_clock():0;
}
static inline void dvr_native_profile_end(uint64_t start) { if(start)dvr_native_profile_record(start); }
#ifdef ALBW_TEST_HOOKS
/* Ownership-only fixtures deliberately use diagnostic candidates. */
int dvr_native_test_begin(DvrCmdLimits limits,uint64_t tick);
int dvr_native_test_finish(uint64_t seal_ns,int unused);
DvrCmdJournal *dvr_native_test_journal(void);
DvrCmdSourceStats dvr_native_test_stats(void);
DvrNativeGapAudit dvr_native_test_gap(void);
void dvr_native_test_root_watch(void);
void dvr_native_test_enable_closure(void);
DvrNativeRootAudit dvr_native_test_root(void);
void dvr_native_test_stop(void);
#endif
#endif
