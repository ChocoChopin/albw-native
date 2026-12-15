#ifndef DVR_DESKTOP_ENDPOINT_H
#define DVR_DESKTOP_ENDPOINT_H
#include "dvr_desktop_composite.h"
#include "../render/dvr_stream_gl.h"
#include "../render/dvr_stream_semantics.h"

/* Consumer-owned endpoint bridge for the existing desktop window owner.
 * This is not a new window, native swap hook, pacing policy or candidate
 * inspector. All calls run in one dedicated consumer GL context. The
 * journal outlives the bridge. Only a growing original-submission lease
 * survives a call, until seal, loss or cancellation. */
typedef struct DvrDesktopEndpoint DvrDesktopEndpoint;
typedef struct {
    DvrCmdTick tick;
    uint64_t seal_ns;
} DvrDesktopEndpointTicket;
typedef enum {
    DVR_DESKTOP_READY, DVR_DESKTOP_PENDING, DVR_DESKTOP_UNAVAILABLE,
    DVR_DESKTOP_STALE, DVR_DESKTOP_NEEDS_ROOT, DVR_DESKTOP_REJECTED,
    DVR_DESKTOP_EXPIRED, DVR_DESKTOP_ADVANCED
} DvrDesktopEndpointResult;

/* Production adapter borrows authoritative in-band inventory from THIS
 * leased frame. The bridge never retains these arrays or infers identities. */
typedef struct {
    const DvrStreamSemanticPassReceipt *passes;
    const DvrStreamSemanticDrawReceipt *draws;
    unsigned pass_count,draw_count,transform_writers;
} DvrDesktopInventory;
typedef int (*DvrDesktopInventoryRead)(void *,const DvrCmdJournal *,
    const DvrCmdFrame *,DvrDesktopInventory *);
typedef uint64_t (*DvrDesktopClock)(void *);
typedef struct {
    DvrDesktopClock clock;
    void *clock_context;
    uint64_t deadline_ns;
    float alpha,max_turn_rad,max_translation;
    size_t op_budget;
    /* Transfer a completed fractional raster. Callback owns fence/deadline
     * checks; on success it consumes output. No lease or producer wait is
     * transferred. */
    int (*publish)(void *,DvrStreamGlOutput *);
    void *publish_context;
} DvrDesktopSampleOffer;

DvrDesktopEndpoint *dvr_desktop_endpoint_create(DvrCmdJournal *,
    void *(*get_proc)(const char *),const DvrStreamGlOptions *);
/* Legacy scratch/semantic validation fixture, not production scheduling. */
DvrDesktopEndpoint *dvr_desktop_endpoint_create_observed(DvrCmdJournal *,
    void *(*get_proc)(const char *),const DvrStreamGlOptions *,unsigned capacity);
/* Production resident renderer. No diagnostic normal executor or scratch
 * clone. ADVANCED acknowledges logical state, NOT an exact endpoint raster. */
DvrDesktopEndpoint *dvr_desktop_endpoint_create_resident(DvrCmdJournal *,
    void *(*get_proc)(const char *),const DvrStreamGlOptions *);
DvrDesktopEndpointResult dvr_desktop_endpoint_prepare_resident(DvrDesktopEndpoint *,
    const DvrDesktopEndpointTicket *,size_t op_budget,const DvrDesktopSampleOffer *);
/* Poll the source independently of window offers, including its first root.
 * A missed open prefix is recoverable from the same immutable journal, not
 * from a presentation offer. The previous native swap controls alpha only.
 * The open lease stays private; sealed offers only authorize publishing. */
typedef struct {
    uint64_t tick,first_ns,last_ns,cpu_ns;
    unsigned prefixes,events;
    DvrDesktopEndpointTicket completed;
    uint64_t complete_ns;
    unsigned total_events;
} DvrDesktopSubmissionTiming;
DvrDesktopEndpointResult dvr_desktop_endpoint_poll_submission(DvrDesktopEndpoint *,
    const DvrDesktopEndpointTicket *previous,size_t op_budget,float alpha,DvrDesktopClock,void *);
DvrDesktopSubmissionTiming dvr_desktop_endpoint_submission_timing(const DvrDesktopEndpoint *);
void dvr_desktop_endpoint_cancel_submission(DvrDesktopEndpoint *);
void dvr_desktop_endpoint_resident_audit(const DvrDesktopEndpoint *,DvrStreamResidentAudit *);
void dvr_desktop_endpoint_destroy(DvrDesktopEndpoint *);

/* Execute the exact expected newest complete publication, optionally applying
 * its single already-leased adjacent predecessor for private state recovery.
 * Repeated offers do not apply a delta twice. Private GL copies own their lifetime;
 * no producer wait, extra frame queue or retained journal lease. */
DvrDesktopEndpointResult dvr_desktop_endpoint_prepare(DvrDesktopEndpoint *,
    const DvrDesktopEndpointTicket *,size_t op_budget);
/* Legacy validation only: the exact endpoint is always applied once, even when semantic inventory,
 * scratch eligibility or deadline fails. Optional sample uses the SAME
 * current/previous lease; no sample may replace the applied normal state. */
DvrDesktopEndpointResult dvr_desktop_endpoint_prepare_observed(DvrDesktopEndpoint *,
    const DvrDesktopEndpointTicket *,size_t op_budget,DvrDesktopInventoryRead,void *,
    const DvrDesktopSampleOffer *);
/* Actual complete private predecessor executions, not presented frames. */
uint64_t dvr_desktop_endpoint_recovered(const DvrDesktopEndpoint *);
void dvr_desktop_endpoint_writer_audit(const DvrDesktopEndpoint *,DvrStreamWriterAudit *);

/* Compose only a fence-ready exact endpoint into a NONZERO private FBO.
 * Check the newest publication both before and after drawing. Any failure
 * leaves the native framebuffer and its presentation schedule untouched;
 * the caller must discard a rejected private raster. */
DvrDesktopEndpointResult dvr_desktop_endpoint_compose(DvrDesktopEndpoint *,
    const DvrDesktopEndpointTicket *,unsigned private_fbo,
    const Layout *,const LayoutConfig *);

/* Revalidate the exact prepared ticket immediately before consumer use.
 * READY is raster readiness, NOT permission to swap: the existing window
 * owner must additionally prove actual input lineage, layout/overlay state
 * and native submission deadline. No fractional sample is admitted here. */
DvrDesktopEndpointResult dvr_desktop_endpoint_current(DvrDesktopEndpoint *,
    const DvrDesktopEndpointTicket *);
/* Diagnostic only: observe the exact private normal output's fence without
 * acquiring a publication, changing endpoint state or granting admission.
 * On READY the borrowed immutable output lives until the next mutating
 * endpoint call. Caller is the owning worker context; never retain it. */
DvrDesktopEndpointResult dvr_desktop_endpoint_prepared_output(const DvrDesktopEndpoint *,
    const DvrDesktopEndpointTicket *,const DvrStreamGlOutput **borrowed);
/* Raster readiness only. The existing window owner must still prove the
 * actual input/display timeline; no delayed swap policy is implied. */
DvrDesktopEndpointResult dvr_desktop_sample_current(DvrDesktopEndpoint *,
    const DvrDesktopEndpointTicket *,DvrDesktopClock,void *);
DvrDesktopEndpointResult dvr_desktop_sample_compose(DvrDesktopEndpoint *,
    const DvrDesktopEndpointTicket *,DvrDesktopClock,void *,unsigned private_fbo,
    const Layout *,const LayoutConfig *);
/* Transfer an already fence-ready fractional raster to the window owner.
 * The caller owns its immutable textures and sync until the last window use;
 * release in a context in the same GL share group. No lease is transferred. */
DvrDesktopEndpointResult dvr_desktop_sample_take(DvrDesktopEndpoint *,
    const DvrDesktopEndpointTicket *,DvrDesktopClock,void *,DvrStreamGlOutput *);
const char *dvr_desktop_endpoint_error(const DvrDesktopEndpoint *);
#endif
