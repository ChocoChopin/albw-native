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
} DvrStreamInterpreterOps;

typedef enum {
    DVR_STREAM_FRAME_OK, DVR_STREAM_FRAME_BASE, DVR_STREAM_FRAME_EVENT,
    DVR_STREAM_FRAME_WALK, DVR_STREAM_FRAME_BACKEND
} DvrStreamFrameResult;

DvrStreamInterpreter *dvr_stream_interpreter_create(size_t token_capacity);
void dvr_stream_interpreter_destroy(DvrStreamInterpreter *);
void dvr_stream_interpreter_invalidate(DvrStreamInterpreter *);
const DvrCmdTick *dvr_stream_interpreter_applied(const DvrStreamInterpreter *);
/* Apply a leased endpoint once. Never retain frame or version pointers.
 * Endpoint re-rendering and scheduling are separate consumer concerns. */
DvrStreamFrameResult dvr_stream_interpreter_apply(DvrStreamInterpreter *,
    const DvrCmdJournal *, const DvrCmdFrame *, const DvrStreamInterpreterOps *,
    void *context, size_t op_budget, DvrStreamWalkStats *);
#endif
