#ifndef DVR_STREAM_INVENTORY_H
#define DVR_STREAM_INVENTORY_H
#include "../platform/dvr_desktop_endpoint.h"

/* One bounded adapter per consumer. The bridge supplies its exact leased
 * frame; no frame/version/lease is retained. Returned arrays belong to the
 * adapter until the next read or destruction. Unknown membership is explicit
 * and cannot authorize fractional execution. */
typedef struct DvrStreamInventory DvrStreamInventory;
DvrStreamInventory *dvr_stream_inventory_create(unsigned capacity);
void dvr_stream_inventory_destroy(DvrStreamInventory *);
int dvr_stream_inventory_read(void *,const DvrCmdJournal *,const DvrCmdFrame *,DvrDesktopInventory *);
/* In-band, frame-local receipt audit, not stable correspondence. Only the
 * independent executor can prove the markers match the actual operation
 * walk. The audit is replaced on each read, and zeroed on failure. */
typedef struct {
    unsigned issued, paired_cameras, closed_passes, closed_draws;
    unsigned authored_draws, authored_closed_draws, branch[7];
    unsigned stable_passes,stable_draws,unproved_draws;
    /* Unknown non-layout draws: [camera membership][indexed H3D form]. */
    unsigned unknown[2][2],rect_layout,rect_in_camera;
    /* Overlapping reasons: missing author, lifetime, other eye, empty,
     * incompatible membership, repeated stable pass identity. */
    unsigned pass_missing_author,pass_missing_lifetime,pass_other_eye;
    unsigned pass_empty,pass_membership,pass_duplicate;
} DvrStreamInventoryAudit;
int dvr_stream_inventory_audit(const DvrStreamInventory *,DvrStreamInventoryAudit *);
/* Try once; copy only the newest complete normal ticket, then release.
 * A subsequent bridge call rechecks that exact ticket against its own lease. */
int dvr_stream_inventory_latest_ticket(DvrCmdJournal *,DvrDesktopEndpointTicket *);
#endif
