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
/* Try once; copy only the newest complete normal ticket, then release.
 * A subsequent bridge call rechecks that exact ticket against its own lease. */
int dvr_stream_inventory_latest_ticket(DvrCmdJournal *,DvrDesktopEndpointTicket *);
#endif
