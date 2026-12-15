/* Consumer adapter for the one shared producer journal ABI. It interprets
 * leased command ranges in chronological order, not a second recording. */
#ifndef DVR_STREAM_JOURNAL_H
#define DVR_STREAM_JOURNAL_H
#include "dvr_command_journal.h"
#include "dvr_stream_commands.h"

typedef struct DvrStreamInterpreter DvrStreamInterpreter;
typedef struct {
    int (*begin)(void *, const DvrCmdFrame *);
    /* Leased payloads are valid only during this callback/frame. Persistent
     * resources must be copied or uploaded into private renderer ownership. */
    int (*event)(void *, const DvrCmdEvent *, const void *bytes, const DvrCmdVersion *);
    int (*op)(void *, const DvrCmdLocation *, const ROp *);
    /* On failure, discard partial unpublished output and invalidate any
     * private delta state. A later independent frame may rebase. */
    int (*end)(void *, int success);
    /* Optional original request preparation. The range is already immutable
     * and complete; this is never invoked for a partial request. */
    int (*prepare_request)(void *,const DvrCmdJournal *,const DvrCmdFrame *,uint32_t first,uint32_t end);
} DvrStreamInterpreterOps;

typedef enum {
    DVR_STREAM_FRAME_OK, DVR_STREAM_FRAME_BASE, DVR_STREAM_FRAME_EVENT,
    DVR_STREAM_FRAME_WALK, DVR_STREAM_FRAME_BACKEND
} DvrStreamFrameResult;

/* Diagnostic only. Cursor names the command that attempted the read, not
 * a guessed address or the next unrelated journal event. */
typedef struct {
    DvrCmdLocation location;
    uint32_t next_event;
    DvrStreamWalkResult walk;
    uint64_t key;
    /* Actual retained walk path for the current operation. These are
     * frame-local range event indices, never cross-tick identities. */
    DvrStreamCommandLocation command;
} DvrStreamReadCursor;

DvrStreamInterpreter *dvr_stream_interpreter_create(size_t token_capacity);
void dvr_stream_interpreter_destroy(DvrStreamInterpreter *);
void dvr_stream_interpreter_invalidate(DvrStreamInterpreter *);
const DvrCmdTick *dvr_stream_interpreter_applied(const DvrStreamInterpreter *);
/* Seed only from a live applied interpreter whose matching private GL state
 * has independently been cloned. Strict observed replay reissues tokens;
 * no borrowed token dictionary or arbitrary tick setter. */
int dvr_stream_interpreter_clone_observed_base(DvrStreamInterpreter *,const DvrStreamInterpreter *);
/* Apply a leased endpoint once. Never retain frame or version pointers.
 * Endpoint re-rendering and scheduling are separate consumer concerns. */
DvrStreamFrameResult dvr_stream_interpreter_apply(DvrStreamInterpreter *,
    const DvrCmdJournal *, const DvrCmdFrame *, const DvrStreamInterpreterOps *,
    void *context, size_t op_budget, DvrStreamWalkStats *);
/* Same normal admission and applied-tick rules, with exact read cursor
 * evidence for the strict OBS reducer. This is not candidate promotion. */
DvrStreamFrameResult dvr_stream_interpreter_apply_checked(DvrStreamInterpreter *,
    const DvrCmdJournal *,const DvrCmdFrame *,const DvrStreamInterpreterOps *,
    void *,size_t,DvrStreamWalkStats *,DvrStreamReadCursor *);
/* A single checked transaction over monotonically growing views of the same
 * pinned frame. Only final=1 establishes the applied tick or calls end with
 * success. The caller keeps the lease and callbacks alive until finish/cancel.
 * No incomplete command, replay of a prefix, or presentation of an open view. */
DvrStreamFrameResult dvr_stream_interpreter_submit_checked(DvrStreamInterpreter *,
    const DvrCmdJournal *,const DvrCmdFrame *,int final,const DvrStreamInterpreterOps *,
    void *,size_t,DvrStreamWalkStats *,DvrStreamReadCursor *);
void dvr_stream_interpreter_cancel_submission(DvrStreamInterpreter *,const DvrStreamInterpreterOps *,void *);
/* Separate candidate inspection: only a candidate-only lease on a fresh
 * scratch interpreter, never records an applied tick, even on success. */
DvrStreamFrameResult dvr_stream_interpreter_inspect_candidate(DvrStreamInterpreter *,
    const DvrCmdJournal *,const DvrCmdLease *,const DvrStreamInterpreterOps *,
    void *,size_t,DvrStreamWalkStats *,DvrStreamReadCursor *);
#endif
