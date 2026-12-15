/* Consumer-only traversal of retained native command storage. The adapter
 * owns every referenced view for the lifetime of a walk; opaque IDs never
 * authorize reading guest addresses or consulting the live ROp pool. */
#ifndef ALBW_DVR_STREAM_COMMANDS_H
#define ALBW_DVR_STREAM_COMMANDS_H
#include <stddef.h>
#include <stdint.h>
#include "render.h"

enum { DVR_STREAM_CALL_DEPTH = 8 };
typedef enum { DVR_STREAM_RAW_COMMANDS, DVR_STREAM_DECODED_COMMANDS } DvrStreamCommandKind;
typedef struct {
    uint64_t version; /* exact leased span identity, not semantic identity */
    DvrStreamCommandKind kind;
    union { const unsigned char *raw; const ROp *decoded; } data;
    size_t extent; /* raw bytes including retained continuations, or op count */
    size_t length; /* initial native request byte count, or decoded op count */
    unsigned alignment_skip; /* raw only: align original address upward to 4 */
} DvrStreamCommandView;

typedef struct {
    uint64_t version;
    size_t offset; /* raw byte offset or decoded op index */
    DvrStreamCommandKind kind;
} DvrStreamCommandSite;
typedef struct {
    uint64_t request; /* frame-local root request identity */
    unsigned depth;
    DvrStreamCommandSite path[DVR_STREAM_CALL_DEPTH + 1];
} DvrStreamCommandLocation;

/* Missing ownership is different from a token proven stale at native
 * execution. The former invalidates the retained command closure. */
typedef enum { DVR_STREAM_MARKER_MISSING, DVR_STREAM_MARKER_LIVE, DVR_STREAM_MARKER_STALE } DvrStreamMarkerResult;
typedef struct {
    DvrStreamMarkerResult (*marker)(void *, const DvrStreamCommandLocation *, uint32_t token, ROp *);
    /* A growing immutable source may return -1 before the child is supplied. */
    int (*child)(void *, const DvrStreamCommandLocation *, const ROp *, DvrStreamCommandView *);
    /* CALL is reported for structural context; only the walker expands it. */
    int (*op)(void *, const DvrStreamCommandLocation *, const ROp *);
    /* Optional explicit journal continuation: -2 not yet supplied,
     * -1 invalid/missing, 0 proven
     * terminal, 1 next independent span. The post-CALL observed slot is
     * authoritative; the child's work can change the initial range bytes. */
    int (*continuation)(void *, const DvrStreamCommandLocation *, DvrStreamCommandView *);
    /* Called before consuming an operation or its bindings. Zero leaves the
     * cursor untouched until the producer exposes another immutable prefix. */
    int (*ready)(void *, const DvrStreamCommandLocation *);
} DvrStreamCommandCallbacks;

typedef enum {
    DVR_STREAM_WALK_OK, DVR_STREAM_WALK_BAD_VIEW, DVR_STREAM_WALK_MISSING_MARKER,
    DVR_STREAM_WALK_MISSING_CHILD, DVR_STREAM_WALK_MISSING_CONTINUATION,
    DVR_STREAM_WALK_BAD_OP, DVR_STREAM_WALK_LIMIT, DVR_STREAM_WALK_EXECUTION,
    DVR_STREAM_WALK_WAIT
} DvrStreamWalkResult;
typedef struct {
    size_t ops, stale_markers, calls, continuations;
} DvrStreamWalkStats;

/* One traversal state, also used by the complete-frame diagnostic route.
 * Retained pointers remain valid only under the original source lease. */
typedef struct {
    DvrStreamCommandView view;
    size_t at,call_slot;
    unsigned segment,phase;
    ROp call;
} DvrStreamWalkLevel;
typedef struct {
    DvrStreamCommandLocation location;
    DvrStreamWalkLevel level[DVR_STREAM_CALL_DEPTH+1];
    unsigned active;
} DvrStreamWalkState;
DvrStreamWalkResult dvr_stream_walk_begin(DvrStreamWalkState *,const DvrStreamCommandView *,uint64_t request);
DvrStreamWalkResult dvr_stream_walk_resume(DvrStreamWalkState *,const DvrStreamCommandCallbacks *,void *,
    size_t op_budget,DvrStreamWalkStats *);

/* A location is frame-local provenance, never sufficient evidence of a
 * match across frames. Consume only adapter-owned bytes/ops. A failure may
 * occur after visiting a prefix: render into a private unpublished target. */
DvrStreamWalkResult dvr_stream_walk_commands(const DvrStreamCommandView *, uint64_t request,
    const DvrStreamCommandCallbacks *, void *context, size_t op_budget,
    DvrStreamWalkStats *stats);
#endif
