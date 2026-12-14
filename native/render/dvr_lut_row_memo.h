/* Capture-local memo of the exact FL LUT row offsets. No logical-lighting
 * state, source pointers or GPU objects retained. Caller holds the existing
 * fragment-light registry mutex and owns an append-only building arena. */
#ifndef ALBW_DVR_LUT_ROW_MEMO_H
#define ALBW_DVR_LUT_ROW_MEMO_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum { DVR_LUT_ROWS=24, DVR_LUT_ROW_BYTES=256*2*sizeof(float) };
typedef struct {
    uint64_t capture_epoch, next_version;
    uint32_t count, max_end;
    uint32_t bound[DVR_LUT_ROWS], offset[DVR_LUT_ROWS];
} DvrLutRowMemo;

static inline void dvr_lut_row_memo_reset(DvrLutRowMemo *m) { memset(m,0,sizeof *m); }

/* Current fraglight.c uses a 56-bit namespace for actual content versions.
 * Re-registration of equal bytes does not advance next_version; changed or
 * added rows and nonempty import do. Empty import may change count without
 * advancing it, so count is also part of the key. Do not memoize a saturated
 * version namespace or an unknown capture identity. */
static inline int dvr_lut_row_stamp_valid(uint64_t epoch,uint64_t next_version) {
    return epoch && next_version && next_version<(UINT64_C(1)<<56);
}

/* A hit returns offsets into this exact append-only capture. Always
 * reconstruct FLSnap's logical env/light/in/bound independently; these
 * fields can change while the LUT rows remain identical. */
static inline int dvr_lut_row_memo_get(const DvrLutRowMemo *m,uint64_t epoch,
        uint64_t next_version,uint32_t count,const uint32_t bound[DVR_LUT_ROWS],
        size_t arena_size,uint32_t out[DVR_LUT_ROWS]) {
    if (!dvr_lut_row_stamp_valid(epoch,next_version) || m->capture_epoch!=epoch ||
        m->next_version!=next_version || m->count!=count || m->max_end>arena_size ||
        memcmp(m->bound,bound,sizeof m->bound)) return 0;
    memcpy(out,m->offset,sizeof m->offset);return 1;
}

/* Publish only after the existing keyed path succeeds for every live row.
 * Invalid/unbound handles have zero offsets; a valid handle's zero offset
 * is a capture failure and must never become a cached zero row. */
static inline int dvr_lut_row_memo_put(DvrLutRowMemo *m,uint64_t epoch,
        uint64_t next_version,uint32_t count,const uint32_t bound[DVR_LUT_ROWS],
        const uint32_t offset[DVR_LUT_ROWS],size_t arena_size) {
    dvr_lut_row_memo_reset(m);
    if (!dvr_lut_row_stamp_valid(epoch,next_version)) return 0;
    uint32_t max_end=0;
    for (unsigned i=0;i<DVR_LUT_ROWS;i++) {
        uint32_t off=offset[i];
        if (!bound[i] || bound[i]>count) { if (off) return 0; continue; }
        if (!off || (off&7u) || off>arena_size || DVR_LUT_ROW_BYTES>arena_size-off ||
            off>UINT32_MAX-DVR_LUT_ROW_BYTES) return 0;
        uint32_t end=off+DVR_LUT_ROW_BYTES;
        if (end>max_end) max_end=end;
    }
    m->capture_epoch=epoch;m->next_version=next_version;m->count=count;m->max_end=max_end;
    memcpy(m->bound,bound,sizeof m->bound);memcpy(m->offset,offset,sizeof m->offset);
    return 1;
}
#endif
