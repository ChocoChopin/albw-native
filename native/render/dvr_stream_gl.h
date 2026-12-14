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
DvrStreamFrameResult dvr_stream_gl_endpoint_collect(DvrStreamGl *,const DvrCmdJournal *,
    const DvrCmdFrame *,DvrStreamGlOutput *,size_t op_budget,DvrStreamWalkStats *,DvrStreamSemanticSet *);
typedef struct {
    DvrStreamReadCursor cursor;
    const char *reason; /* static diagnostic string */
    uint64_t dependency;
    unsigned detail; /* register, unit, stage or state-bit index */
    unsigned draws_checked, presents_checked;
    /* Authored identity evidence is diagnostic; absent pass/camera authority
     * never authorizes correspondence or fractional output. */
    unsigned authored_calls_checked, authored_draws_checked, authored_palette_checked, authored_unscoped;
} DvrStreamCandidateReport;
/* Diagnostic scratch context only. No texture/fence output, no applied
 * state, no promotion; even a successful result remains a candidate. */
DvrStreamFrameResult dvr_stream_gl_inspect_candidate(DvrStreamGl *,const DvrCmdJournal *,
    const DvrCmdLease *,size_t,DvrStreamWalkStats *,DvrStreamCandidateReport *);
/* Scratch executor only, with no applied endpoint state. The current frame
 * must declare independent completeness (base_tick=0); never reapply a
 * delta onto an already mutated state. Both endpoints remain leased during
 * this synchronous consumer call. The scratch base is discarded afterward.
 * A sample with no admitted changed geometry/UV is not published. */
DvrStreamFrameResult dvr_stream_gl_sample(DvrStreamGl *,const DvrCmdJournal *,
    const DvrCmdLease *,const DvrStreamGlMatches *,float alpha,
    DvrStreamGlOutput *,size_t op_budget,DvrStreamWalkStats *);
int dvr_stream_gl_output_ready(DvrStreamGl *,const DvrStreamGlOutput *);
void dvr_stream_gl_output_release(DvrStreamGl *,DvrStreamGlOutput *);
const char *dvr_stream_gl_error(const DvrStreamGl *);
#endif
