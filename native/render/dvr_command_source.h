/* Producer-side cursor bookkeeping at the EXISTING command execution
 * boundaries. No renderer state, GL calls, consumer waits or draw snapshots. */
#ifndef DVR_COMMAND_SOURCE_H
#define DVR_COMMAND_SOURCE_H
#include "dvr_command_payloads.h"

typedef struct DvrCmdSource DvrCmdSource;
typedef struct {
    uint64_t ranges, markers, definitions, stale, blobs, returns, requests;
    uint64_t resources, rejected, incomplete, observations;
} DvrCmdSourceStats;

/* token_slots is the native pool's slot bound, not a hash capacity. The
 * low 20 bits of the existing marker identify its 1-based slot. */
DvrCmdSource *dvr_cmd_source_create(DvrCmdLimits limits, uint32_t token_slots);
int dvr_cmd_source_destroy(DvrCmdSource *s);
DvrCmdJournal *dvr_cmd_source_journal(DvrCmdSource *s);
DvrCmdSourceStats dvr_cmd_source_stats(const DvrCmdSource *s);
int dvr_cmd_source_begin(DvrCmdSource *s, DvrCmdTick tick);
void dvr_cmd_source_scope(DvrCmdSource *s, uint64_t world, uint64_t camera, uint32_t pass);
uint64_t dvr_cmd_source_request(DvrCmdSource *s, const DvrCmdGraphicsRequest *r);
void dvr_cmd_source_raw(DvrCmdSource *s, uint64_t address, const void *bytes, uint32_t size);
/* Compare actual native marker scanning with the retained segment. Reject
 * changed marker presence/token; unrelated ignored PICA words need not match. */
void dvr_cmd_source_raw_word(DvrCmdSource *s,uint32_t offset,int marker,uint32_t token);
void dvr_cmd_source_blob(DvrCmdSource *s, uint64_t address, DvrCmdRef version, uint32_t ops);
/* revision is a native registration identity, never a hash. A stale marker
 * has op=NULL; a live marker needs a nonzero revision. Definition payload
 * is copied only when its exact token+revision is new in the lineage. */
void dvr_cmd_source_marker(DvrCmdSource *s, uint32_t offset, uint32_t token,
                           uint64_t revision, const ROp *op);
void dvr_cmd_source_decoded(DvrCmdSource *s, uint32_t index);
/* Exactly the native terminal CALL size read. For a valid nonzero count,
 * next points to its actual next segment, not the preceding nominal range. */
void dvr_cmd_source_return(DvrCmdSource *s, uint32_t call_offset, uint32_t units,
                           const void *next);
void dvr_cmd_source_resource(DvrCmdSource *s, const DvrCmdResourceBinding *b,
                             uint64_t key, DvrCmdRef version);
void dvr_cmd_source_unbind(DvrCmdSource *s, const DvrCmdResourceBinding *b, uint64_t key);
void dvr_cmd_source_observation(DvrCmdSource *s,const DvrCmdObservation *o,uint64_t key);
/* Execution-local semantic evidence is optional for exact rendering. Native
 * suppresses an incomplete writer or original pass before appending it. */
int dvr_cmd_source_camera_valid(const DvrCmdSource *s,const DvrCmdCameraWriter *w,uint64_t address);
int dvr_cmd_source_pass_valid(const DvrCmdSource *s,const DvrCmdPassEnd *p);
void dvr_cmd_source_draw_membership(const DvrCmdSource *s,uint64_t pass,DvrCmdDrawIssued *draw);
/* Exact active invocation key, never derived from a guest op pointer. */
uint64_t dvr_cmd_source_invocation(const DvrCmdSource *s);
int dvr_cmd_source_cursor(const DvrCmdSource *s,DvrCmdLocation *out);
void dvr_cmd_source_leave(DvrCmdSource *s);
/* Expose immutable original draw/request submission prefixes; never a
 * display seal. A draw boundary includes its exact command and inputs. */
int dvr_cmd_source_submission_publish(DvrCmdSource *s);
void dvr_cmd_source_reject(DvrCmdSource *s);
void dvr_cmd_source_cut(DvrCmdSource *s);
/* Source metadata and payload coverage are necessary, not sufficient.
 * Caller must establish independent state/resource closure (including
 * persistent surfaces) before allowing consumer-visible publication. */
int dvr_cmd_source_finish(DvrCmdSource *s, const DvrCmdPresent *present,
                          uint64_t seal_ns, int closure_proven);
/* Explicit diagnostic candidate, never a display-eligible frame. */
int dvr_cmd_source_finish_candidate(DvrCmdSource *s,const DvrCmdPresent *present,uint64_t seal_ns);
#endif
