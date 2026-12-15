/* Consumer-owned draw correspondence evidence. No native draw-state recorder,
 * no addresses/ordinals as cross-tick object identity. Only retained source
 * versions and explicit authoritative semantic scope may admit a match. */
#ifndef DVR_STREAM_SEMANTICS_H
#define DVR_STREAM_SEMANTICS_H
#include "dvr_stream_gl.h"
#include "dvr_stream_state.h"
#include "dvr_command_payloads.h"

typedef struct DvrStreamWriterPlan DvrStreamWriterPlan;
typedef struct DvrStreamWriterHistory DvrStreamWriterHistory;

typedef struct {
    DvrRigidId id;
    uint64_t palette_layout; /* authoritative bone-to-slot identity, 0 unknown */
    unsigned world_eligible;
} DvrStreamSemanticScope;
typedef int (*DvrStreamScopeLookup)(void *,const DvrCmdLocation *,DvrStreamSemanticScope *);

/* Authoritative inventory input for strict observed execution. The native
 * source adapter must prove membership at the actual executed cursor and
 * stable lifetimes at the original authoring boundaries. These are NOT
 * derivable from a ROp, draw ordinal, command pointer or scope tag alone.
 * 00330B40 and 003308E0 both call 00170558 but have distinct branches. */
enum DvrStreamSemanticBranch {
    DVR_SEM_UNPROVED=0, DVR_SEM_OPAQUE=1, DVR_SEM_ZSURFACE, DVR_SEM_DEPTH_ONLY,
    DVR_SEM_FADE_COLOR, DVR_SEM_TRANSLUCENT, DVR_SEM_OTHER_WORLD,
    DVR_SEM_INDEPENDENT_NONWORLD
};
enum {
    /* All geometry-dependent uses of this object are accounted for; this
     * occurrence is safe to substitute without a related pass changing. */
    DVR_SEM_SINGLE_WORLD=1u,
    /* Whole-pass proof including non-draw consumers (view-space lighting,
     * normals, generated coordinates, effects/shadows). Every dependent
     * operation can be reproduced by the proposed direct camera change. */
    DVR_SEM_DIRECT_CAMERA_CLOSED=1u
};
typedef struct {
    uint64_t world,pass,camera,projection_space;
    unsigned draw_count, camera_coverage;
} DvrStreamSemanticPassReceipt;
typedef struct {
    DvrCmdLocation at; /* exact executed draw location in THIS frame */
    DvrStreamSemanticScope scope;
    unsigned pass_index, branch, flags;
} DvrStreamSemanticDrawReceipt;

typedef struct {
    DvrCmdResourceBinding binding;
    uint64_t generation;
    const void *data; /* borrowed while collecting, never retained by the record */
} DvrStreamSourceView;
typedef struct {
    DvrStreamSourceView layout,index,vertex[H3D_MAX_VBUF];
    unsigned used_vertices;
} DvrStreamGeometryView;
/* Exact shader palette read set for retained geometry. Non-matrix-aligned
 * indices are deliberately not proved by this helper. */
int dvr_stream_palette_mask(const DvrStreamState *,const DvrStreamGeometryView *,unsigned *);
/* Native-issued exact read set, or the independent legacy fixture path.
 * The selected immutable geometry is already checked by the executor. */
int dvr_stream_selected_palette(const DvrStreamState *,const DvrStreamGeometryView *,const DvrCmdDrawIssued *,unsigned *);
/* Exactly the unnormalized attribute conversion used by the private VAO. */
int dvr_stream_geometry_attribute(const DvrStreamGeometryView *,unsigned reg,unsigned vertex,float out[4]);
typedef struct {
    uint64_t generation,source,bytes;
    uint32_t flags,w,h,encoding;
} DvrStreamTexLevelProof;
typedef struct {
    RTexUnit unit;
    DvrStreamTexLevelProof level[16];
    unsigned levels,force_linear,tex2_tc1,flipv;
    float extra_lod_bias;
} DvrStreamUVProof;

DvrStreamSemanticSet *dvr_stream_semantic_create(unsigned capacity,DvrStreamScopeLookup,void *);
/* Strict sets never use the legacy fixture lookup. Inventory arrays are
 * copied, bounded by capacity; caller supplies validated author-side scope
 * evidence, not reconstructed IDs. Exact endpoint execution is independent
 * of fractional eligibility. Explicit UNPROVED has zero scope/flags and
 * pass_index=UINT_MAX, is counted at its exact issued cursor, and prevents
 * fractional sealing of the whole set. Missing/malformed receipts reject
 * inventory validation. A complete inventory may have zero known passes. */
DvrStreamSemanticSet *dvr_stream_semantic_create_observed(unsigned capacity);
int dvr_stream_semantic_begin_observed(DvrStreamSemanticSet *,const DvrCmdJournal *,const DvrCmdFrame *,
    const DvrStreamSemanticPassReceipt *,unsigned np,
    const DvrStreamSemanticDrawReceipt *,unsigned nd);
/* Collect strict inventory during actual normal observed GL execution. A
 * rejected inventory disables interpolation, not the exact endpoint. */
DvrStreamFrameResult dvr_stream_gl_endpoint_collect_observed(DvrStreamGl *,const DvrCmdJournal *,
    const DvrCmdFrame *,DvrStreamGlOutput *,size_t,DvrStreamWalkStats *,DvrStreamSemanticSet *,
    const DvrStreamSemanticPassReceipt *,unsigned,const DvrStreamSemanticDrawReceipt *,unsigned);
void dvr_stream_semantic_destroy(DvrStreamSemanticSet *);
/* The set must not outlive the source journal. */
void dvr_stream_semantic_begin(DvrStreamSemanticSet *,const DvrCmdJournal *,const DvrCmdTick *);
void dvr_stream_semantic_end(DvrStreamSemanticSet *,int success);
/* Cheap exact readiness of a sealed strict set for a prospective scratch
 * clone. No journal walk or resource access; not a match or lineage proof. */
int dvr_stream_semantic_ready(const DvrStreamSemanticSet *,const DvrCmdJournal *,
    const DvrCmdTick *,uint64_t seal_ns);
/* Collector overflow or unknown geometry suppresses fractional admission;
 * neither changes the exact endpoint rendering result. */
void dvr_stream_semantic_draw(DvrStreamSemanticSet *,const DvrCmdLocation *,
    const DvrStreamState *,const ROp *,const DvrStreamGeometryView *,
    const DvrStreamUVProof uv[DVR_STREAM_UV],const DvrCmdDrawIssued *issued);
/* Executor-observed additional camera-dependent fragment state disqualifies
 * direct camera replacement, even if the author asserted pass coverage. */
void dvr_stream_semantic_camera_inhibit_last(DvrStreamSemanticSet *);

typedef struct {
    DvrStreamGlMatches view;
    DvrStreamTransformEndpoint *previous,*current;
    DvrCmdLocation *current_locations;
} DvrStreamSemanticMatches;
/* Both complete sets must remain alive during the sample. Exact resource
 * generation identity is conservative: changed generations are not treated
 * as equivalent merely because their pointers/hash/byte count agree. */
int dvr_stream_semantic_matches(const DvrStreamSemanticSet *,const DvrStreamSemanticSet *,
    const DvrCmdJournal *,const DvrCmdLease *,float max_turn_rad,float max_translation,DvrStreamSemanticMatches *);
void dvr_stream_semantic_matches_release(DvrStreamSemanticMatches *);
typedef struct { unsigned draw,record; } DvrStreamSemanticReplay;
/* Recheck exact actual current draw provenance and immutable selections
 * during the scratch pass, before issuing the draw. No record/receipt is
 * permitted to disappear or be replayed twice. */
int dvr_stream_semantic_replay_draw(const DvrStreamSemanticSet *,DvrStreamSemanticReplay *,
    const DvrCmdLocation *,const DvrStreamState *,const ROp *,const DvrStreamGeometryView *,const DvrStreamUVProof [DVR_STREAM_UV],
    const DvrCmdDrawIssued *issued);
int dvr_stream_semantic_replay_end(const DvrStreamSemanticSet *,const DvrStreamSemanticReplay *);
/* Original-writer closure is independent of the legacy full-pass matcher.
 * Every actual write invalidates/establishes its exact register destinations.
 * All actual shader reads are checked, including unknown and nonworld draws. */
void dvr_stream_semantic_writer_write(DvrStreamSemanticSet *,const ROp *,const DvrCmdTransformWriter *);
void dvr_stream_semantic_writer_draw(DvrStreamSemanticSet *,const DvrCmdFrame *,const DvrCmdLocation *,
    const DvrStreamState *,const ROp *,const DvrStreamGeometryView *,const DvrCmdObservation *,
    const unsigned nonpalette[3],unsigned palette);
/* Consumer-only cumulative observations. No producer trace or GPU readback. */
enum DvrWriterGroupReject {
    DVR_WRITER_ADMITTED=0,DVR_WRITER_DRAW_PROOF,DVR_WRITER_DRAW_ID,DVR_WRITER_DRAW_CAMERA,
    DVR_WRITER_DRAW_STATE,DVR_WRITER_DRAW_GEOMETRY,DVR_WRITER_DRAW_UNIFORM,DVR_WRITER_DRAW_VIEW,
    DVR_WRITER_DRAW_PALETTE,DVR_WRITER_MEMBER,DVR_WRITER_VALUE,DVR_WRITER_MATH,
    DVR_WRITER_COMPOSITION,DVR_WRITER_UNCHANGED,DVR_WRITER_REJECT_COUNT
};
typedef struct {
    uint64_t pairs,pair_rejected,allocation_failed,groups;
    uint64_t outcome[DVR_WRITER_REJECT_COUNT];
    /* Production records original matrix operations, not actor groups. */
    uint64_t matched_operations,unmatched_operations;
    uint64_t camera_matched,camera_admitted;
} DvrStreamWriterPlanAudit;
/* CPU-only eligibility audit for an expired offer. It cannot render or
 * authorize presentation and uses the same sealed-pair planner. */
void dvr_stream_gl_audit_writer_pair(DvrStreamGl *,const DvrCmdJournal *,const DvrCmdLease *,
    const DvrStreamSemanticSet *,const DvrStreamSemanticSet *,float,float,float);
typedef struct {
    uint64_t frames,markers,values,used,grouped,blocked,conflicts,proved_draws,unknown_draws,sealed,invalid;
    uint64_t clone_attempts,cloned,sample_attempts,sample_rasters,sample_timely;
    DvrStreamWriterPlanAudit plan;
} DvrStreamWriterAudit;
void dvr_stream_gl_writer_plan_audit(const DvrStreamGl *,DvrStreamWriterPlanAudit *);
/* Production counterpart of Shipwright's previous/current authored matrix
 * recordings and replacement map. Draws are NOT the temporal identity.
 * The current execution checks every actual affected read, not an old draw
 * multiset. History stores original values only, never sampled values. */
DvrStreamWriterHistory *dvr_stream_writer_history_create(unsigned capacity);
void dvr_stream_writer_history_destroy(DvrStreamWriterHistory *);
void dvr_stream_writer_history_reset(DvrStreamWriterHistory *);
int dvr_stream_writer_history_begin(DvrStreamWriterHistory *,const DvrCmdJournal *,
    const DvrCmdFrame *,float alpha,DvrStreamWriterPlanAudit *);
int dvr_stream_writer_history_request(DvrStreamWriterHistory *,const DvrCmdJournal *,
    const DvrCmdFrame *,unsigned first,unsigned end);
void dvr_stream_writer_history_write(DvrStreamWriterHistory *,const ROp *,const DvrCmdTransformWriter *,const DvrCmdCameraWriter *);
int dvr_stream_writer_history_uniforms(DvrStreamWriterHistory *,const DvrStreamState *,
    const unsigned read_rows[3],float private_vsf[RENDER_VS_FLOATS*4]);
/* Negative: source history invalid, zero: valid history/no publishable
 * substitution, positive: changed, fully checked current substitution. */
int dvr_stream_writer_history_end(DvrStreamWriterHistory *,int executed,uint64_t seal);
void dvr_stream_semantic_writer_audit(const DvrStreamSemanticSet *,DvrStreamWriterAudit *);
int dvr_stream_semantic_has_writer(const DvrStreamSemanticSet *);
DvrStreamWriterPlan *dvr_stream_writer_plan(const DvrStreamSemanticSet *,const DvrStreamSemanticSet *,
    const DvrCmdJournal *,const DvrCmdLease *,float turn,float translation,float alpha,DvrStreamWriterPlanAudit *);
/* Unsealed current inventory plus exact original token versions. A proposal
 * is not presentation authority; the entire real scratch replay must close
 * the transaction, including every dependent read and unused prior draw. */
DvrStreamWriterPlan *dvr_stream_writer_propose(const DvrStreamSemanticSet *,DvrStreamSemanticSet *,
    const DvrCmdJournal *,const DvrCmdLease *,float,float,float,DvrStreamWriterPlanAudit *);
DvrStreamFrameResult dvr_stream_gl_sample_before_normal(DvrStreamGl *,const DvrStreamGl *,const DvrCmdJournal *,
    const DvrCmdLease *,const DvrStreamSemanticSet *,DvrStreamSemanticSet *,
    const DvrStreamSemanticPassReceipt *,unsigned,const DvrStreamSemanticDrawReceipt *,unsigned,
    float,float,float,DvrStreamGlOutput *,size_t,DvrStreamWriterAudit *);
void dvr_stream_writer_plan_release(DvrStreamWriterPlan *);
void dvr_stream_writer_plan_write(DvrStreamWriterPlan *,const ROp *,const DvrCmdTransformWriter *);
/* -1: replay mismatch, 0: unchanged, 1: sampled uniform destination(s). */
int dvr_stream_writer_plan_draw(DvrStreamWriterPlan *,const DvrCmdFrame *,const DvrCmdLocation *,
    const DvrStreamState *,const ROp *,const DvrStreamGeometryView *,const DvrCmdObservation *,
    const unsigned nonpalette[3],unsigned palette,float private_vsf[RENDER_VS_FLOATS*4]);
int dvr_stream_writer_plan_end(const DvrStreamWriterPlan *);
/* Camera preparation is deliberately separate from per-draw substitutions.
 * Only complete strict passes, exact leased lineage and identical projection
 * admit math. This does not apply it; the executor must still reproduce all
 * view-dependent operations atomically, or retain the authored camera. */
int dvr_stream_semantic_camera_pair(const DvrStreamSemanticSet *,const DvrStreamSemanticSet *,
    const DvrCmdJournal *,const DvrCmdLease *,uint64_t pass,float max_turn_rad,
    float max_translation,DvrStreamCameraPair *);
#endif
