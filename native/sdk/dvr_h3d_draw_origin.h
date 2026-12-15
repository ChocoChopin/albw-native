#ifndef DVR_H3D_DRAW_ORIGIN_H
#define DVR_H3D_DRAW_ORIGIN_H
#include <stdint.h>

/* Actual branch taken by the original model draw-item callers. This
 * describes the authoring path, not render-pass membership or eligibility.
 * Layer 0 uses the original sorted submission list and bypasses the layer
 * guard. Its actual material/alpha branch can still author its role, but
 * visibility and independent-use authority are separate contracts. */
enum DvrH3dDrawOrigin {
    DVR_H3D_DRAW_UNKNOWN=0,
    DVR_H3D_DRAW_OPAQUE,
    DVR_H3D_DRAW_ZSURFACE,
    DVR_H3D_DRAW_DEPTH_ONLY,
    DVR_H3D_DRAW_FADE_COLOR,
    DVR_H3D_DRAW_TRANSLUCENT,
    /* Original plain-material draw item (00170328), not an opaque claim. */
    DVR_H3D_DRAW_OTHER_WORLD
};

void dvr_h3d_draw_item(uint32_t elem,uint32_t *ctx,uint32_t x,uint32_t y,
                      enum DvrH3dDrawOrigin origin);
#endif
