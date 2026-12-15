/* Independent desktop GL endpoint executor. The caller owns the GL context
 * and presentation policy. No clock, wait, native GL names or swap here. */
#ifndef DVR_STREAM_GL_H
#define DVR_STREAM_GL_H
#include "dvr_stream_journal.h"
#include "dvr_stream_transforms.h"

typedef struct DvrStreamGl DvrStreamGl;
typedef struct DvrStreamSemanticSet DvrStreamSemanticSet;
typedef struct {
    unsigned scale, wide_rows, max_resources, max_surfaces;
    size_t max_resource_bytes;
    int scanout_mode, force_linear, h3d_flipv, cull_flip, keep_scanout;
    unsigned eft_frag_mask;
    float polyofs_scale, texture_lod_bias;
    /* Production OBS consumers must require the complete observed route.
     * A missing registry must not downgrade to the legacy fixture path. */
    unsigned require_observed;
} DvrStreamGlOptions;
typedef struct {
    unsigned texture[2], width[2], height[2];
    void *fence;
    uint64_t tick, previous_tick, scene, cut, generation;
    float alpha;
} DvrStreamGlOutput;

/* Explicit fractional sample. The consumer's semantic collector must supply
 * the complete endpoint lists (including ineligible/duplicate draws), and
 * the current draw locations in the actual leased command stream. Frame-local
 * locations only address the substitution; they never prove correspondence.
 * Endpoint geometry/palette/binding equivalence must already be proven.
 * No policy for when to request or present this sample is implied. */
typedef struct {
    const DvrStreamTransformEndpoint *previous,*current;
    const DvrCmdLocation *current_locations;
    unsigned np,nc;
    float max_turn_rad,max_translation;
} DvrStreamGlMatches;

/* The output is upright landscape, bottom-left GL UV. It is never mutated
 * by subsequent renders. Start with a zeroed output and release it after
 * presentation has finished referencing it. Fence polling is nonblocking. */
DvrStreamGl *dvr_stream_gl_create(void *(*get_proc)(const char *),const DvrStreamGlOptions *);
void dvr_stream_gl_destroy(DvrStreamGl *);
DvrStreamFrameResult dvr_stream_gl_endpoint(DvrStreamGl *,const DvrCmdJournal *,
    const DvrCmdFrame *,DvrStreamGlOutput *,size_t op_budget,DvrStreamWalkStats *);
/* Resident production executor: alpha=0 advances original commands without
 * a presentation raster. A successful apply may have no output. Only a
 * complete, changed fractional execution returns an immutable output.
 * Never use this executor as an exact independent endpoint validator. */
typedef struct {
    uint64_t advanced,raster_frames,raster_draws,skipped_draws,retained_blockers,dependency_rejections;
} DvrStreamResidentAudit;
DvrStreamFrameResult dvr_stream_gl_resident(DvrStreamGl *,const DvrCmdJournal *,
    const DvrCmdFrame *,float alpha,DvrStreamGlOutput *,size_t op_budget);
/* Same resident executor over an immutable request-complete prefix. Output
 * remains empty until final=1 with the actual seal. Caller pins the frame
 * and supplies the same alpha and growing view through completion. */
DvrStreamFrameResult dvr_stream_gl_resident_submit(DvrStreamGl *,const DvrCmdJournal *,
    const DvrCmdFrame *,int final,float alpha,DvrStreamGlOutput *,size_t op_budget);
void dvr_stream_gl_resident_cancel(DvrStreamGl *);
void dvr_stream_gl_resident_audit(const DvrStreamGl *,DvrStreamResidentAudit *);
/* Invalidate private endpoint state on source loss/cut or journal change.
 * Already returned output textures remain independently owned and valid. */
void dvr_stream_gl_endpoint_invalidate(DvrStreamGl *);
DvrStreamFrameResult dvr_stream_gl_endpoint_collect(DvrStreamGl *,const DvrCmdJournal *,
    const DvrCmdFrame *,DvrStreamGlOutput *,size_t op_budget,DvrStreamWalkStats *,DvrStreamSemanticSet *);
typedef struct {
    DvrStreamReadCursor cursor;
    const char *reason; /* static diagnostic string */
    uint64_t dependency;
    unsigned detail; /* register, unit, stage or state-bit index */
    unsigned draws_checked, presents_checked;
    unsigned issued_draws_checked, issued_batches_checked; /* actual issuance, not semantic identity */
    /* Authored identity evidence is diagnostic; absent pass/camera authority
     * never authorizes correspondence or fractional output. */
    unsigned authored_calls_checked, authored_draws_checked, authored_palette_checked, authored_unscoped;
    unsigned camera_pairs_checked, complete_passes_checked, complete_pass_draws, authored_memberships_checked;
    /* Nonzero only after the initial registry was exactly reconciled with
     * a verified private predecessor. retained_tick denotes private known
     * state, never an admitted/display-ready endpoint. */
    uint64_t predecessor_tick,retained_tick;
} DvrStreamCandidateReport;
/* Diagnostic scratch context only. No texture/fence output, no applied
 * state, no promotion; even a successful result remains a candidate. */
DvrStreamFrameResult dvr_stream_gl_inspect_candidate(DvrStreamGl *,const DvrCmdJournal *,
    const DvrCmdLease *,size_t,DvrStreamWalkStats *,DvrStreamCandidateReport *);
/* Dedicated private diagnostic executor. A successful rooted observation
 * may establish a predecessor; ONLY an exact in-band producer continuity
 * receipt permits carrying its known state into the next candidate. No
 * caller assertion, extra lease, output, waiting or applied endpoint tick.
 * Journal must outlive this executor or be explicitly reset before reuse.
 * A failed attempt invalidates the predecessor, including its private GL
 * content. Missing receipt means an independent root, not continuity.
 * Once used for lineage, this executor cannot produce normal endpoints. */
DvrStreamFrameResult dvr_stream_gl_inspect_candidate_lineage(DvrStreamGl *,const DvrCmdJournal *,
    const DvrCmdLease *,size_t,DvrStreamWalkStats *,DvrStreamCandidateReport *);
void dvr_stream_gl_candidate_lineage_reset(DvrStreamGl *);
/* Scratch executor only, with no applied endpoint state. The current frame
 * must declare independent completeness (base_tick=0); never reapply a
 * delta onto an already mutated state. Both endpoints remain leased during
 * this synchronous consumer call. The scratch base is discarded afterward.
 * A sample with no admitted changed geometry/UV is not published. */
DvrStreamFrameResult dvr_stream_gl_sample(DvrStreamGl *,const DvrCmdJournal *,
    const DvrCmdLease *,const DvrStreamGlMatches *,float alpha,
    DvrStreamGlOutput *,size_t op_budget,DvrStreamWalkStats *);
/* Optional linked OBS sample transaction. Both executors belong to the same
 * current private GL context. While normal still holds the exact previous
 * endpoint, clone only its proven contents and persistent state into scratch.
 * The caller then executes/collects current normally and requests an explicit
 * fractional sample using both completed strict sets and the SAME lease.
 * The scratch clone is single-use; discard withdraws all authority but can
 * retain private allocation storage within the same source/cut. No native work,
 * retained lease, waiting, implicit alpha, or ordinary endpoint advancement. */
int dvr_stream_gl_prepare_linked_scratch(DvrStreamGl *scratch,const DvrStreamGl *normal,
    const DvrCmdJournal *,const DvrCmdLease *);
void dvr_stream_gl_discard_linked_scratch(DvrStreamGl *scratch);
DvrStreamFrameResult dvr_stream_gl_sample_observed(DvrStreamGl *scratch,const DvrStreamGl *normal,
    const DvrCmdJournal *,const DvrCmdLease *,const DvrStreamSemanticSet *previous,
    const DvrStreamSemanticSet *current,float max_turn_rad,float max_translation,float alpha,
    DvrStreamGlOutput *,size_t,DvrStreamWalkStats *);
int dvr_stream_gl_output_ready(DvrStreamGl *,const DvrStreamGlOutput *);
void dvr_stream_gl_output_release(DvrStreamGl *,DvrStreamGlOutput *);
const char *dvr_stream_gl_error(const DvrStreamGl *);
#endif
