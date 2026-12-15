#include "dvr_stream_commands.h"
#include <string.h>

typedef struct {
    const DvrStreamCommandCallbacks *cb;
    void *context;
    DvrStreamCommandLocation location;
    size_t budget;
    DvrStreamWalkStats stats;
} Walk;

static DvrStreamWalkResult walk(Walk *, const DvrStreamCommandView *);

static DvrStreamWalkResult operation(Walk *w, const ROp *op) {
    if (op->type >= ROP_COUNT) return DVR_STREAM_WALK_BAD_OP;
    if (!w->budget) return DVR_STREAM_WALK_LIMIT;
    --w->budget;
    ++w->stats.ops;
    if (!w->cb->op(w->context, &w->location, op)) return DVR_STREAM_WALK_EXECUTION;
    if (op->type != ROP_CALL) return DVR_STREAM_WALK_OK;
    ++w->stats.calls;
    /* render_exec_op suppresses further CALL recursion at depth 8. The
     * outer raw scanner still processes a CALL's return segment. */
    if (w->location.depth == DVR_STREAM_CALL_DEPTH) return DVR_STREAM_WALK_OK;
    DvrStreamCommandView child = {0};
    if (!w->cb->child(w->context, &w->location, op, &child))
        return DVR_STREAM_WALK_MISSING_CHILD;
    ++w->location.depth;
    DvrStreamWalkResult r = walk(w, &child);
    --w->location.depth;
    return r;
}

static uint32_t word(const DvrStreamCommandView *v, size_t at) {
    uint32_t x;
    memcpy(&x, v->data.raw + at, sizeof x);
    return x;
}

static DvrStreamWalkResult walk(Walk *w, const DvrStreamCommandView *v) {
    if (!v || !v->version || v->length > v->extent) return DVR_STREAM_WALK_BAD_VIEW;
    DvrStreamCommandSite *site = &w->location.path[w->location.depth];
    *site = (DvrStreamCommandSite){v->version, 0, v->kind};
    if (v->kind == DVR_STREAM_DECODED_COMMANDS) {
        if (v->alignment_skip || (v->length && !v->data.decoded) ||
            v->extent > SIZE_MAX / sizeof(ROp)) return DVR_STREAM_WALK_BAD_VIEW;
        for (size_t i = 0; i < v->length; ++i) {
            site->offset = i;
            DvrStreamWalkResult r = operation(w, &v->data.decoded[i]);
            if (r != DVR_STREAM_WALK_OK) return r;
        }
        return DVR_STREAM_WALK_OK;
    }
    if (v->kind != DVR_STREAM_RAW_COMMANDS || v->alignment_skip > 3 ||
        (v->extent && !v->data.raw)) return DVR_STREAM_WALK_BAD_VIEW;
    if (v->length < 8) return DVR_STREAM_WALK_OK;
    DvrStreamCommandView span = *v;
    v = &span;
    size_t at = v->alignment_skip, end = v->length;
    for (unsigned segment = 0; ; ++segment) {
        size_t call_slot = SIZE_MAX;
        /* Match render_exec_cmds: search every aligned word, skip both
         * words of a live marker, and leave stale markers unexecuted. */
        while (at <= end && end - at >= 8) {
            if (word(v, at + 4) != RENDER_MARK) { at += 4; continue; }
            site->offset = at;
            ROp op = {0};
            DvrStreamMarkerResult m = w->cb->marker(w->context, &w->location, word(v, at), &op);
            if (m == DVR_STREAM_MARKER_STALE) {
                ++w->stats.stale_markers;
                at += 4;
                continue;
            }
            if (m != DVR_STREAM_MARKER_LIVE) return DVR_STREAM_WALK_MISSING_MARKER;
            DvrStreamWalkResult r = operation(w, &op);
            if (r != DVR_STREAM_WALK_OK) return r;
            at += 8;
            call_slot = op.type == ROP_CALL ? at : SIZE_MAX;
        }
        /* A terminal CALL's slot names a native return segment. A full
         * range already includes its tail; do not replay that tail twice. */
        if (call_slot == SIZE_MAX || end - call_slot > 8 || segment > 65536)
            return DVR_STREAM_WALK_OK;
        if (w->cb->continuation) {
            site->offset = call_slot - 8;
            DvrStreamCommandView following = {0};
            int r = w->cb->continuation(w->context,&w->location,&following);
            if (r < 0) return DVR_STREAM_WALK_MISSING_CONTINUATION;
            if (r == 0) return DVR_STREAM_WALK_OK;
            if (following.kind != DVR_STREAM_RAW_COMMANDS || !following.version ||
                !following.data.raw || following.length > following.extent ||
                following.alignment_skip > 3 || following.length < 8)
                return DVR_STREAM_WALK_BAD_VIEW;
            span = following;
            *site = (DvrStreamCommandSite){v->version,0,v->kind};
            at = v->alignment_skip;
            end = v->length;
            ++w->stats.continuations;
            continue;
        }
        if (v->extent - call_slot < 4) return DVR_STREAM_WALK_MISSING_CONTINUATION;
        uint32_t next = word(v, call_slot);
        if (!next || next > (1u << 21)) return DVR_STREAM_WALK_OK;
        if (v->extent - call_slot < 8 || (size_t)next > (v->extent - call_slot - 8) / 8)
            return DVR_STREAM_WALK_MISSING_CONTINUATION;
        at = call_slot + 8;
        end = at + (size_t)next * 8;
        ++w->stats.continuations;
    }
}

DvrStreamWalkResult dvr_stream_walk_commands(const DvrStreamCommandView *view, uint64_t request,
    const DvrStreamCommandCallbacks *cb, void *context, size_t op_budget, DvrStreamWalkStats *stats) {
    if (stats) *stats = (DvrStreamWalkStats){0};
    if (!cb || !cb->marker || !cb->child || !cb->op) return DVR_STREAM_WALK_BAD_VIEW;
    Walk w = {.cb = cb, .context = context, .location = {.request = request}, .budget = op_budget};
    DvrStreamWalkResult r = walk(&w, view);
    if (stats) *stats = w.stats;
    return r;
}
