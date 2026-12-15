/* Display-independent ownership of existing command ranges and immutable
 * dependency versions. Standalone: no renderer, platform or clock hooks.
 * One producer owns all mutation/allocation; consumers only lease/read/release.
 * No producer wait, consumer mutex, required sample delay or graphics work. */
#ifndef DVR_COMMAND_JOURNAL_H
#define DVR_COMMAND_JOURNAL_H
#include <stddef.h>
#include <stdint.h>

enum { DVR_CMD_FRAME_SLOTS = 5, DVR_CMD_MAX_LEASES = 2 };
typedef struct DvrCmdJournal DvrCmdJournal;

typedef struct {
    uint32_t events_per_frame, bytes_per_frame, versions;
    size_t version_bytes;
} DvrCmdLimits;

/* tick is process-monotonic, nonzero. scene/cut identify continuity;
 * time_ns is the authoritative tick timestamp, not a presentation deadline.
 * base_tick=0 declares independent dependency/state completeness; otherwise
 * the consumer MUST have applied exactly that tick in this scene/cut.
 * This storage layer does not prove the producer's completeness declaration. */
typedef struct {
    uint64_t tick, scene, cut, time_ns, base_tick;
} DvrCmdTick;

enum DvrCmdEventKind {
    DVR_CMD_RANGE = 1,       /* existing native marker/PICA bytes */
    DVR_CMD_REQUEST,         /* original graphics request descriptor */
    DVR_CMD_TOKEN,           /* exact token -> immutable ROp definition */
    DVR_CMD_BLOB,            /* exact CALL -> decoded command version */
    DVR_CMD_RESOURCE,        /* exact resource generation/binding */
    DVR_CMD_UNBIND,          /* ordered retirement or namespace invalidation */
    DVR_CMD_RETURN,          /* native-observed terminal CALL size slot */
    DVR_CMD_PRESENT,         /* native presentation selection, not a swap */
    DVR_CMD_OBSERVATION      /* actual native registry/operation outcome, inline */
};
enum DvrCmdVersionKind {
    DVR_CMD_V_TOKEN = 1, DVR_CMD_V_BLOB, DVR_CMD_V_RESOURCE, DVR_CMD_V_RANGE
};
enum DvrCmdCursorKind {
    DVR_CMD_CURSOR_NONE = 0, DVR_CMD_CURSOR_RAW, DVR_CMD_CURSOR_DECODED
};
enum { DVR_CMD_TOKEN_STALE = 1u }; /* only on a TOKEN event; native-proven miss */
enum { DVR_CMD_RETURN_MAX_UNITS = 1u << 21 }; /* native 8-byte units */
typedef struct { uint32_t kind, segment, offset; } DvrCmdCursor;

/* Frame-local occurrence is a command invocation, not cross-tick object
 * identity. World/camera/pass are scope IDs, not correspondence proof.
 * at: RAW byte offset relative to the start of this exact segment, or
 * DECODED op index (segment=0). RANGE/BLOB entry uses offset=0.
 * caller: exact triggering CALL site in parent. Root has parent=0 and
 * caller=NONE. A chained continuation RANGE keeps the same occurrence,
 * parent=self, caller=previous segment's CALL site, at.segment=next segment.
 * Bindings become visible immediately before the op at their cursor;
 * journal order breaks ties. Request/present use NONE cursors. source is
 * the original guest address or, for binding events, the exact logical key.
 * RETURN uses at=the raw CALL site and source=actual size-slot address
 * (selected range source + at.offset + 8). Its inline uint32_t is the
 * exact value native read, even if outside the nominal RANGE. A nonzero
 * value <= RETURN_MAX_UNITS requires the next event to be the continuation
 * RANGE, starting at source+8 and containing exactly units*8 bytes.
 * Consumer validates the size-slot address against its selected prior range;
 * missing native metadata is not permission to read farther into raw bytes.
 * No cursor or pointer alone authorizes a semantic match across ticks. */
typedef struct {
    uint64_t occurrence, parent, source, world, camera;
    uint32_t pass, kind, flags;
    DvrCmdCursor at, caller;
} DvrCmdLocation;

/* A handle is an immutable generation, not merely an address/token.
 * Zero generation means no dependency. Keep producer ownership until the
 * last needed append; frame pins keep it alive independently thereafter. */
typedef struct { uint64_t generation; uint32_t slot; } DvrCmdRef;
#define DVR_CMD_NO_REF ((DvrCmdRef){0,0})
typedef struct {
    uint64_t key, generation;
    uint32_t kind;
    size_t size;
    const void *data;
} DvrCmdVersion;

typedef struct {
    DvrCmdLocation location;
    DvrCmdRef version;
    uint32_t offset, size;
} DvrCmdEvent;

typedef struct {
    DvrCmdTick tick;
    uint64_t seal_ns; /* actual source seal in the tick's clock domain */
    uint32_t flags; /* DVR_CMD_FRAME_CANDIDATE is never display-ready */
    uint32_t event_count, byte_count;
    const DvrCmdEvent *events;
    const uint8_t *bytes;
} DvrCmdFrame;
enum { DVR_CMD_FRAME_CANDIDATE=1u };

typedef struct {
    const DvrCmdFrame *previous, *current;
    /* A loss occurred after current; previous is withheld. Current remains
     * an honest held sample, never a fabricated tick or fresh publication. */
    int held_after_loss;
    uint8_t previous_slot, current_slot; /* private; zero means absent */
} DvrCmdLease;
#define DVR_CMD_LEASE_INIT {0}

/* One lease on the existing frame storage, exposed only through completed
 * original submission boundaries. The immutable view grows monotonically;
 * OPEN is not a sealed frame or presentation authority. The producer may
 * continue appending without waiting for this reader. */
typedef struct {
    DvrCmdFrame view;
    uint8_t slot;
} DvrCmdSubmissionLease;
enum DvrCmdSubmissionState {
    DVR_CMD_SUBMISSION_LOST=0,DVR_CMD_SUBMISSION_OPEN,DVR_CMD_SUBMISSION_SEALED
};

typedef struct {
    uint64_t published, lost, range_bytes_copied;
    uint64_t version_bytes_copied, version_bytes_adopted, reclaimed_frames;
    uint64_t candidates; /* never counted as complete publications */
    size_t live_version_bytes, peak_version_bytes;
    uint32_t live_versions, peak_versions;
} DvrCmdStats;

/* Fixed event/range allocation at creation, no allocations in append or
 * publication. Version payloads are bounded by the configured live bytes
 * and count; ownership transfers only on successful adopt. Destructor runs
 * on producer reclamation, never on consumer threads or inside atomics;
 * it must not reenter this journal. */
typedef void (*DvrCmdDispose)(void *data, void *context);
DvrCmdJournal *dvr_cmd_create(DvrCmdLimits limits);
/* Stop/join consumers first. Returns 0 if a build or lease is still active. */
int dvr_cmd_destroy(DvrCmdJournal *j);
DvrCmdRef dvr_cmd_version_adopt(DvrCmdJournal *j, uint32_t kind, uint64_t key,
                               void *data, size_t size, DvrCmdDispose dispose, void *context);
DvrCmdRef dvr_cmd_version_copy(DvrCmdJournal *j, uint32_t kind, uint64_t key,
                              const void *data, size_t size);
/* A zero-byte BLOB copy denotes an existing empty decoded registration,
 * not a missing/raw CALL. Other version kinds require nonzero bytes. */
int dvr_cmd_version_release(DvrCmdJournal *j, DvrCmdRef ref);
/* Producer only: inspect an owned immutable version before binding it.
 * This view expires with the producer's ownership, independent of leases. */
const DvrCmdVersion *dvr_cmd_version_owned(DvrCmdJournal *j, DvrCmdRef ref);
/* Reclaim only unpublished, unleased frames. Bounded by configured limits. */
void dvr_cmd_collect(DvrCmdJournal *j);

/* Failed valid begin (pressure or missing exact base) records loss. A failed
 * append poisons this build: commit cannot expose a partial sample. Caller
 * must abort if a required dependency version could not be created.
 * RANGE accepts either inline bytes (offset/size into frame->bytes, not
 * necessarily aligned), or a whole immutable RANGE version (size=0,
 * no inline bytes). All other version bindings use their exact key.
 * RETURN is a four-byte inline value with no version; continuation shape
 * is validated during append/commit. */
int dvr_cmd_begin(DvrCmdJournal *j, DvrCmdTick tick);
int dvr_cmd_append(DvrCmdJournal *j, DvrCmdLocation location,
                   const void *bytes, uint32_t size, DvrCmdRef version);
/* Producer only. The last inline event's retained bytes remain immutable
 * throughout this build, including after subsequent appends. */
const void *dvr_cmd_build_last_bytes(DvrCmdJournal *j, uint32_t *size);
int dvr_cmd_submission_publish(DvrCmdJournal *j);
int dvr_cmd_commit(DvrCmdJournal *j, uint64_t seal_ns);
/* Structurally valid source observation with unproved dependency/state
 * completeness. Only base_tick=0; this is NOT a complete independent base.
 * Normal acquire/apply refuse it. No pair or display admission. */
int dvr_cmd_commit_candidate(DvrCmdJournal *j,uint64_t seal_ns);
void dvr_cmd_abort(DvrCmdJournal *j);
/* Explicit discontinuity: immediately prevents new leases of old scene;
 * existing leases remain valid. Next publication must be independent. */
void dvr_cmd_cut(DvrCmdJournal *j);
DvrCmdStats dvr_cmd_stats(const DvrCmdJournal *j); /* producer only */

/* A consumer gets newest available current immediately, previous only if
 * coherent. Try-once acquire may fail during contention. Keep each lease
 * unique and release after final CPU/GPU use. No pointer may outlive lease. */
int dvr_cmd_acquire(DvrCmdJournal *j, DvrCmdLease *lease);
int dvr_cmd_acquire_candidate(DvrCmdJournal *j,DvrCmdLease *lease);
void dvr_cmd_release(DvrCmdJournal *j, DvrCmdLease *lease);
int dvr_cmd_submission_acquire(DvrCmdJournal *,DvrCmdSubmissionLease *);
enum DvrCmdSubmissionState dvr_cmd_submission_snapshot(const DvrCmdJournal *,DvrCmdSubmissionLease *);
void dvr_cmd_submission_release(DvrCmdJournal *,DvrCmdSubmissionLease *);
const DvrCmdVersion *dvr_cmd_event_version(const DvrCmdJournal *j,
                                           const DvrCmdEvent *event);
/* Consumer-side proof of an observed size-slot read against the exact
 * selected range. Does not reread the size slot in raw storage (a CALL
 * may have changed it). Walker must also prove this was its terminal CALL.
 * On success units is the native observed value, including stop values. */
int dvr_cmd_return_value(const DvrCmdJournal *j, const DvrCmdFrame *frame,
                         const DvrCmdEvent *range, const DvrCmdEvent *observed,
                         uint32_t *units);
int dvr_cmd_can_apply(const DvrCmdFrame *frame, const DvrCmdTick *applied);
#endif
