/* Exercise the actual consumer walker with the native marker format. */
#include "../dvr_stream_commands.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    ROp child[3];
    uint32_t tail[2];
    unsigned n, missing_child, missing_marker, reject_op, recurse;
    unsigned kinds[32];
    DvrStreamCommandLocation seen[32];
} Fixture;

static DvrStreamMarkerResult marker(void *ctx, const DvrStreamCommandLocation *at,
        uint32_t token, ROp *out) {
    Fixture *f = ctx;
    if (f->missing_marker || token == 99) return DVR_STREAM_MARKER_MISSING;
    if (token == 90) return DVR_STREAM_MARKER_STALE;
    if (token == 1) {
        /* One deduplicated token, two distinct occurrence resolutions. */
        out->type = at->depth ? ROP_FOG : ROP_VS_FLOAT;
    } else if (token == 2) {
        out->type = ROP_CALL;
        out->u.call.addr = 0x12340000;
        out->u.call.size = 16;
    } else if (token == 3) out->type = ROP_DRAW;
    else if (token == 4) out->type = ROP_TEV;
    else return DVR_STREAM_MARKER_MISSING;
    return DVR_STREAM_MARKER_LIVE;
}

static int child(void *ctx, const DvrStreamCommandLocation *at, const ROp *op,
        DvrStreamCommandView *view) {
    Fixture *f = ctx;
    if (f->missing_child) return 0;
    assert(op->type == ROP_CALL);
    if (f->recurse) {
        *view = (DvrStreamCommandView){.version = 40 + at->depth,
            .kind = DVR_STREAM_DECODED_COMMANDS, .data.decoded = f->child,
            .extent = 1, .length = 1};
    } else if (!at->depth) {
        *view = (DvrStreamCommandView){.version = 20, .kind = DVR_STREAM_DECODED_COMMANDS,
            .data.decoded = f->child, .extent = 3, .length = 3};
    } else {
        *view = (DvrStreamCommandView){.version = 30, .kind = DVR_STREAM_RAW_COMMANDS,
            .data.raw = (const unsigned char *)f->tail, .extent = sizeof f->tail,
            .length = sizeof f->tail};
    }
    return 1;
}

static int visit(void *ctx, const DvrStreamCommandLocation *at, const ROp *op) {
    Fixture *f = ctx;
    assert(at->request == 77 && f->n < 32);
    f->kinds[f->n] = op->type;
    f->seen[f->n++] = *at;
    return !f->reject_op;
}

static DvrStreamWalkResult run(Fixture *f, const uint32_t *data, size_t len,
        size_t extent, size_t budget, DvrStreamWalkStats *stats) {
    f->n = 0;
    DvrStreamCommandView v = {.version = 10, .kind = DVR_STREAM_RAW_COMMANDS,
        .data.raw = (const unsigned char *)data, .extent = extent, .length = len};
    const DvrStreamCommandCallbacks cb = {.marker=marker, .child=child, .op=visit};
    return dvr_stream_walk_commands(&v, 77, &cb, f, budget, stats);
}

int main(void) {
    Fixture f = {0};
    f.child[0].type = ROP_PROGRAM;
    f.child[1].type = ROP_CALL;
    f.child[2].type = ROP_DRAW;
    f.tail[0] = 1;
    f.tail[1] = RENDER_MARK;
    const uint32_t stream[] = {0, 90, RENDER_MARK, 1, RENDER_MARK,
        2, RENDER_MARK, 1, 0, 4, RENDER_MARK};
    DvrStreamWalkStats stats;
    assert(run(&f, stream, 9 * 4, sizeof stream, 100, &stats) == DVR_STREAM_WALK_OK);
    const unsigned expected[] = {ROP_VS_FLOAT, ROP_CALL, ROP_PROGRAM,
        ROP_CALL, ROP_FOG, ROP_DRAW, ROP_TEV};
    assert(f.n == sizeof expected / sizeof expected[0]);
    assert(!memcmp(f.kinds, expected, sizeof expected));
    assert(stats.ops == 7 && stats.calls == 2 && stats.continuations == 1 && stats.stale_markers == 1);
    assert(f.seen[0].depth == 0 && f.seen[0].path[0].offset == 12);
    assert(f.seen[4].depth == 2 && f.seen[4].path[0].offset == 20 &&
        f.seen[4].path[1].version == 20 && f.seen[4].path[1].offset == 1 &&
        f.seen[4].path[2].version == 30 && f.seen[4].path[2].offset == 0);
    assert(f.seen[6].depth == 0 && f.seen[6].path[0].offset == 36);
    /* A full native request already covers the tail; do not replay twice. */
    assert(run(&f, stream, sizeof stream, sizeof stream, 100, &stats) == DVR_STREAM_WALK_OK);
    assert(f.n == 7 && stats.continuations == 0);
    assert(run(&f, stream, 9 * 4, 9 * 4, 100, &stats) == DVR_STREAM_WALK_MISSING_CONTINUATION);
    assert(run(&f, stream, 7 * 4, 7 * 4, 100, &stats) == DVR_STREAM_WALK_MISSING_CONTINUATION);
    assert(run(&f, stream, sizeof stream, sizeof stream, 6, &stats) == DVR_STREAM_WALK_LIMIT);
    assert(stats.ops == 6);
    f.missing_child = 1;
    assert(run(&f, stream, sizeof stream, sizeof stream, 100, &stats) == DVR_STREAM_WALK_MISSING_CHILD);
    f.missing_child = 0;
    f.missing_marker = 1;
    assert(run(&f, stream, sizeof stream, sizeof stream, 100, &stats) == DVR_STREAM_WALK_MISSING_MARKER);
    f.missing_marker = 0;
    f.reject_op = 1;
    assert(run(&f, stream, sizeof stream, sizeof stream, 100, &stats) == DVR_STREAM_WALK_EXECUTION);
    f.reject_op = 0;
    f.child[0].type = ROP_COUNT;
    assert(run(&f, stream, sizeof stream, sizeof stream, 100, &stats) == DVR_STREAM_WALK_BAD_OP);
    f.child[0].type = ROP_CALL;
    f.recurse = 1;
    const uint32_t loop[] = {2, RENDER_MARK, 0, 0};
    assert(run(&f, loop, sizeof loop, sizeof loop, 100, &stats) == DVR_STREAM_WALK_OK);
    assert(f.n == DVR_STREAM_CALL_DEPTH + 1 && f.seen[f.n - 1].depth == DVR_STREAM_CALL_DEPTH);
    /* Original addresses need not align with the byte copy. */
    unsigned char unaligned[9] = {0};
    const uint32_t draw[] = {3, RENDER_MARK};
    memcpy(unaligned + 1, draw, sizeof draw);
    DvrStreamCommandView v = {.version = 5, .kind = DVR_STREAM_RAW_COMMANDS,
        .data.raw = unaligned, .extent = 9, .length = 9, .alignment_skip = 1};
    const DvrStreamCommandCallbacks cb = {.marker=marker, .child=child, .op=visit};
    f.n = 0;
    assert(dvr_stream_walk_commands(&v, 77, &cb, &f, 1, &stats) == DVR_STREAM_WALK_OK);
    assert(f.n == 1 && f.seen[0].path[0].offset == 1 && f.kinds[0] == ROP_DRAW);
    v.length = 10;
    assert(dvr_stream_walk_commands(&v, 77, &cb, &f, 1, &stats) == DVR_STREAM_WALK_BAD_VIEW);
    puts("retained command walker: nested raw/decoded, occurrence, chain, stale, bounds PASS");
    return 0;
}
