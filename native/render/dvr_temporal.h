/* Sparse native temporal replay proof. These values are copied from the
 * actual draw producer; addresses are opaque identities, never pointers
 * to dereference after recording. Full instance lifetime and skeletal
 * pose interpolation remain prerequisites for live admission. */
#ifndef ALBW_DVR_TEMPORAL_H
#define ALBW_DVR_TEMPORAL_H
#include <math.h>
#include <stdint.h>

typedef struct {
    uint32_t owner, mesh, material, kind;
    long frame;
    float xyz[3];
    uint64_t lifetime;
    uint32_t proof;
    /* A native marker was observed, not necessarily every raw overwrite. */
    uint32_t command_proven;
} DvrTemporalTag;

static inline int dvr_temporal_same(const DvrTemporalTag *a,const DvrTemporalTag *b) {
    return a->owner && a->mesh && a->kind && a->owner==b->owner &&
        a->mesh==b->mesh && a->material==b->material && a->kind==b->kind;
}

/* Translation of the actual world geometry at alpha between two native
 * simulation endpoints, relative to the current endpoint. A large jump
 * is deliberately ineligible in this first sparse diagnostic. */
static inline int dvr_temporal_delta(const DvrTemporalTag *prev,const DvrTemporalTag *curr,
                                     float alpha,float out[3]) {
    if (!dvr_temporal_same(prev,curr) || curr->frame<=0 || prev->frame!=curr->frame-1 ||
        !isfinite(alpha) || alpha<0.f || alpha>1.f) return 0;
    float d[3],sq=0.f;
    for (unsigned k=0;k<3;k++) {
        if (!isfinite(prev->xyz[k]) || !isfinite(curr->xyz[k])) return 0;
        d[k]=prev->xyz[k]-curr->xyz[k]; sq+=d[k]*d[k];
    }
    if (!isfinite(sq) || sq>16.f) return 0;
    for (unsigned k=0;k<3;k++) out[k]=(1.f-alpha)*d[k];
    return 1;
}
#endif
