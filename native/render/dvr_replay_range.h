/* Capture-side exact-range reuse for immutable uploaded geometry. All calls
 * belong to the existing capture owner; this is neither a resource registry
 * nor a cross-frame cache. The table contains only values, never a source
 * pointer, GL name, actor identity, or guest address. */
#ifndef DVR_REPLAY_RANGE_H
#define DVR_REPLAY_RANGE_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum { DVR_RANGE_VERTEX = 1, DVR_RANGE_INDEX = 2,
       DVR_RANGE_CAPACITY = 4096, DVR_RANGE_MAX_PROBES = 32 };

typedef struct {
    uint64_t generation; /* zero means empty, never a reusable upload */
    uint32_t source_offset, length, stage_offset, kind;
} DvrReplayRangeSlot;

typedef struct {
    uint64_t requests, hits, reused_bytes, copied_bytes, bypasses;
    uint32_t used;
    DvrReplayRangeSlot slot[DVR_RANGE_CAPACITY];
} DvrReplayRangeCache;

/* Call under the existing upload/shadow mutex. A saturated process-lifetime
 * counter permanently disables reuse for later uploads rather than aliasing
 * an old generation. It is host-only and must never be serialized. */
static inline uint64_t dvr_replay_range_next_generation(uint64_t *counter) {
    if (*counter == UINT64_MAX) return 0;
    return ++*counter;
}

/* Reset on every fresh capture, even when a retained frame's arena is
 * reused at the same address. Old frame draws retain numeric offsets, not
 * this table. The upload generation counter must not be reset by save load,
 * GL name reuse, resource reallocation or frame rotation. Zero bypasses. */
static inline void dvr_replay_range_reset(DvrReplayRangeCache *c) {
    memset(c, 0, sizeof *c);
}

static inline uint32_t dvr_replay_range_bucket(uint64_t generation, uint32_t kind,
                                                uint32_t off, uint32_t n) {
    /* Separate equality check below: the hash is only a table locator. */
    uint32_t h = (uint32_t)generation ^ (uint32_t)(generation >> 32) * 0x9e3779b9u;
    h ^= off * 0x85ebca6bu;
    h ^= n * 0xc2b2ae35u;
    h ^= kind * 0x27d4eb2fu;
    h ^= h >> 16; h *= 0x7feb352du;
    h ^= h >> 15; h *= 0x846ca68bu;
    h ^= h >> 16;
    return h & (DVR_RANGE_CAPACITY - 1u);
}

/* Same owner and staging alignment/cap as ip_stage_put. An unsuccessful
 * append must return -1. A hit never calls append or reads source bytes. */
typedef int64_t (*DvrReplayRangeAppend)(void *ctx, uint32_t kind,
                                       const void *bytes, size_t length);

/* generation names one immutable upload allocation, not a memory address.
 * source_offset is relative to that entire allocation (for multi-buffer
 * VtxShadow include sh->off[k], not just mn*stride). source_size describes
 * the live allocation; stage_size describes the current arena of kind.
 * The caller keeps source alive through this synchronous call. A fresh
 * generation is mandatory after any bytes change. Generic and append paths
 * without this ownership proof pass generation=0 or use ip_stage_put.
 *
 * Exact hit: reuse existing offset. Miss: append once then publish offset.
 * Full/probe-limited table: append normally, never discard a draw. Malformed
 * spans and inconsistent existing offsets fail closed. No partial overlap
 * coalescing, no cross-submission reuse, no hash-only acceptance. */
static inline int64_t dvr_replay_range_stage(DvrReplayRangeCache *c,
        uint32_t kind, uint64_t generation, const void *source, size_t source_size,
        size_t source_offset, size_t length, size_t stage_size,
        DvrReplayRangeAppend append, void *ctx) {
    if (!c || !append || !source || !length ||
        (kind != DVR_RANGE_VERTEX && kind != DVR_RANGE_INDEX) ||
        source_offset > source_size || length > source_size - source_offset ||
        stage_size > 0x7ffffff0u || length > 0x7ffffff0u) return -1;

    c->requests++;
    DvrReplayRangeSlot *empty = NULL;
    if (generation && source_offset <= UINT32_MAX) {
        uint32_t off = (uint32_t)source_offset, n = (uint32_t)length;
        uint32_t bucket = dvr_replay_range_bucket(generation, kind, off, n);
        for (unsigned probe = 0; probe < DVR_RANGE_MAX_PROBES; probe++) {
            DvrReplayRangeSlot *s = &c->slot[(bucket + probe) & (DVR_RANGE_CAPACITY - 1u)];
            if (!s->generation) { empty = s; break; }
            if (s->generation == generation && s->kind == kind &&
                s->source_offset == off && s->length == n) {
                if (s->stage_offset > stage_size || length > stage_size - s->stage_offset)
                    return -1;
                c->hits++;
                c->reused_bytes += length;
                return s->stage_offset;
            }
        }
    }
    if (c->used >= DVR_RANGE_CAPACITY / 2) empty = NULL;
    int64_t offset = append(ctx, kind, (const uint8_t *)source + source_offset, length);
    if (offset < 0 || (uint64_t)offset < stage_size || (offset & 15) ||
        (uint64_t)offset > 0x7ffffff0u ||
        length > 0x7ffffff0u - (uint64_t)offset) return -1;
    c->copied_bytes += length;
    if (empty) {
        *empty = (DvrReplayRangeSlot){generation, (uint32_t)source_offset,
                    (uint32_t)length, (uint32_t)offset, kind};
        c->used++;
    } else c->bypasses++;
    return offset;
}

#endif
