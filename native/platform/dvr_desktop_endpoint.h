#ifndef DVR_DESKTOP_ENDPOINT_H
#define DVR_DESKTOP_ENDPOINT_H
#include "dvr_desktop_composite.h"
#include "../render/dvr_stream_gl.h"

/* Consumer-owned endpoint bridge for the existing desktop window owner.
 * This is not a new window, native swap hook, pacing policy or candidate
 * inspector. All calls run in one dedicated consumer GL context. The
 * journal outlives the bridge; no lease survives a call. */
typedef struct DvrDesktopEndpoint DvrDesktopEndpoint;
typedef struct {
    DvrCmdTick tick;
    uint64_t seal_ns;
} DvrDesktopEndpointTicket;
typedef enum {
    DVR_DESKTOP_READY, DVR_DESKTOP_PENDING, DVR_DESKTOP_UNAVAILABLE,
    DVR_DESKTOP_STALE, DVR_DESKTOP_NEEDS_ROOT, DVR_DESKTOP_REJECTED
} DvrDesktopEndpointResult;

DvrDesktopEndpoint *dvr_desktop_endpoint_create(DvrCmdJournal *,
    void *(*get_proc)(const char *),const DvrStreamGlOptions *);
void dvr_desktop_endpoint_destroy(DvrDesktopEndpoint *);

/* Execute only the exact expected newest complete publication. Repeated
 * offers do not apply a delta twice. Private GL copies own their lifetime;
 * no producer wait, extra frame queue or retained journal lease. */
DvrDesktopEndpointResult dvr_desktop_endpoint_prepare(DvrDesktopEndpoint *,
    const DvrDesktopEndpointTicket *,size_t op_budget);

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
const char *dvr_desktop_endpoint_error(const DvrDesktopEndpoint *);
#endif
