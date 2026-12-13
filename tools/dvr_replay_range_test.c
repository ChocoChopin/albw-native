/* Standalone correctness test for the exact-range replay cache. No GL,
 * guest state, game build or timing workload. Run with C11 in i386 or x64. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "../native/render/dvr_replay_range.h"

typedef struct {
    uint8_t *bytes[2];
    size_t len[2], cap[2], calls;
    int fail_next;
} Fixture;

static int64_t append(void *ctx, uint32_t kind, const void *src, size_t n) {
    Fixture *f = ctx;
    unsigned k = kind - 1;
    f->calls++;
    if (f->fail_next) { f->fail_next = 0; return -1; }
    size_t at = (f->len[k] + 15u) & ~(size_t)15u;
    if (at > f->cap[k] || n > f->cap[k] - at) return -1;
    memset(f->bytes[k] + f->len[k], 0, at - f->len[k]);
    memcpy(f->bytes[k] + at, src, n);
    f->len[k] = at + n;
    return (int64_t)at;
}

static int64_t stage(DvrReplayRangeCache *c, Fixture *f, uint32_t kind,
        uint64_t gen, const void *src, size_t size, size_t off, size_t n) {
    int64_t result = dvr_replay_range_stage(c, kind, gen, src, size, off, n,
                                           f->len[kind - 1], append, f);
    if (result >= 0) {
        assert((uint64_t)result + n <= f->len[kind - 1]);
        assert(!memcmp(f->bytes[kind - 1] + result, (const uint8_t *)src + off, n));
    }
    return result;
}

static void reset(DvrReplayRangeCache *c, Fixture *f) {
    dvr_replay_range_reset(c);
    f->len[0] = f->len[1] = f->calls = 0;
    f->fail_next = 0;
}

int main(void) {
    DvrReplayRangeCache *c = calloc(1, sizeof *c);
    Fixture f = {0};
    f.cap[0] = f.cap[1] = 256 * 1024;
    for (unsigned k = 0; k < 2; k++) f.bytes[k] = malloc(f.cap[k]);
    assert(c && f.bytes[0] && f.bytes[1]);
    uint8_t src[256], saved[256];
    for (size_t i = 0; i < sizeof src; i++) src[i] = (uint8_t)(i * 13 + 5);
    memcpy(saved, src, sizeof src);
    uint64_t clock = 0, g = dvr_replay_range_next_generation(&clock);
    assert(g == 1);

    /* Two eyes and multiple passes can reference the same staged range. */
    assert(stage(c, &f, DVR_RANGE_VERTEX, g, src, sizeof src, 16, 48) == 0);
    assert(stage(c, &f, DVR_RANGE_VERTEX, g, src, sizeof src, 16, 48) == 0);
    assert(f.calls == 1 && c->hits == 1 && c->reused_bytes == 48);
    /* Exact span only. Different offsets, lengths and kind must not alias.
     * The 128 offset also models a second VtxShadow interleaved buffer. */
    assert(stage(c, &f, DVR_RANGE_VERTEX, g, src, sizeof src, 128, 48) == 48);
    assert(stage(c, &f, DVR_RANGE_VERTEX, g, src, sizeof src, 16, 32) == 96);
    assert(stage(c, &f, DVR_RANGE_INDEX, g, src, sizeof src, 16, 48) == 0);
    assert(stage(c, &f, DVR_RANGE_INDEX, g, src, sizeof src, 16, 48) == 0);
    assert(f.calls == 4 && c->hits == 2 && c->reused_bytes == 96);

    /* Same source address with a new upload generation is different. Old
     * staging stays immutable even after the original allocation changes. */
    memset(src, 0xCC, sizeof src);
    uint64_t g2 = dvr_replay_range_next_generation(&clock);
    assert(stage(c, &f, DVR_RANGE_VERTEX, g2, src, sizeof src, 16, 48) == 128);
    assert(!memcmp(f.bytes[0], saved + 16, 48));
    assert(stage(c, &f, DVR_RANGE_VERTEX, g2, src, sizeof src, 16, 48) == 128);
    /* Unproven input (e.g. generic/append, instances) must always copy. */
    assert(stage(c, &f, DVR_RANGE_VERTEX, 0, src, sizeof src, 16, 16) == 176);
    assert(stage(c, &f, DVR_RANGE_VERTEX, 0, src, sizeof src, 16, 16) == 192);
    assert(c->bypasses == 2);

    size_t calls = f.calls;
    assert(stage(c, &f, DVR_RANGE_VERTEX, g2, src, sizeof src, 250, 7) == -1);
    assert(stage(c, &f, DVR_RANGE_VERTEX, g2, src, sizeof src, SIZE_MAX, 1) == -1);
    assert(stage(c, &f, DVR_RANGE_VERTEX, g2, src, sizeof src, 1, SIZE_MAX) == -1);
    assert(stage(c, &f, DVR_RANGE_VERTEX, g2, src, sizeof src, 0, 0) == -1);
    assert(f.calls == calls);
    assert(dvr_replay_range_stage(c, DVR_RANGE_VERTEX, g2, src, sizeof src,
                                  16, 48, 0, append, &f) == -1);
    assert(f.calls == calls); /* inconsistent arena extent fails closed */

    /* Append failure must never publish an entry. Retry the exact same key. */
    f.fail_next = 1;
    assert(stage(c, &f, DVR_RANGE_VERTEX, g2, src, sizeof src, 33, 16) == -1);
    uint32_t used = c->used;
    assert(stage(c, &f, DVR_RANGE_VERTEX, g2, src, sizeof src, 33, 16) == 208);
    assert(c->used == used + 1);

    /* Arena rotation / save load: even equal generations and reused buffer
     * addresses cannot reuse offsets from the previous submission. */
    reset(c, &f);
    assert(stage(c, &f, DVR_RANGE_VERTEX, g2, src, sizeof src, 16, 48) == 0);
    assert(c->hits == 0 && f.calls == 1 && c->used == 1);

    /* Force a real hash collision between different full keys. */
    reset(c, &f);
    uint64_t a = 1, b = 2;
    uint32_t bucket = dvr_replay_range_bucket(a, DVR_RANGE_INDEX, 0, 8);
    while (dvr_replay_range_bucket(b, DVR_RANGE_INDEX, 0, 8) != bucket) b++;
    assert(stage(c, &f, DVR_RANGE_INDEX, a, src, sizeof src, 0, 8) == 0);
    assert(stage(c, &f, DVR_RANGE_INDEX, b, saved, sizeof saved, 0, 8) == 16);
    assert(stage(c, &f, DVR_RANGE_INDEX, a, src, sizeof src, 0, 8) == 0);
    assert(stage(c, &f, DVR_RANGE_INDEX, b, saved, sizeof saved, 0, 8) == 16);
    assert(c->hits == 2 && f.calls == 2);

    /* Exhaust bounded admission using distinct keys. Misses must still
     * append valid bytes; existing hits must remain usable at capacity. */
    reset(c, &f);
    for (uint64_t i = 1; i <= DVR_RANGE_CAPACITY; i++)
        assert(stage(c, &f, DVR_RANGE_VERTEX, i, src, sizeof src, 0, 1) >= 0);
    assert(c->used == DVR_RANGE_CAPACITY / 2 && c->bypasses > 0);
    calls = f.calls;
    assert(stage(c, &f, DVR_RANGE_VERTEX, 1, src, sizeof src, 0, 1) == 0);
    assert(f.calls == calls && c->hits == 1);
    assert(stage(c, &f, DVR_RANGE_VERTEX, UINT64_MAX, src, sizeof src, 0, 1) >= 0);
    assert(c->used == DVR_RANGE_CAPACITY / 2 && f.calls == calls + 1);
    /* Counter cannot wrap to a previously used generation. */
    clock = UINT64_MAX - 1;
    assert(dvr_replay_range_next_generation(&clock) == UINT64_MAX);
    assert(dvr_replay_range_next_generation(&clock) == 0);
    assert(dvr_replay_range_next_generation(&clock) == 0 && clock == UINT64_MAX);

    printf("replay_range PASS: exact span/kind/generation, stereo reuse, address reuse, frame reset, collision, capacity and invalid-span fallback; table=%zu bytes\n", sizeof *c);
    free(f.bytes[0]); free(f.bytes[1]); free(c);
    return 0;
}
