#ifndef DVR_H3D_LAYER_AUTHOR_H
#define DVR_H3D_LAYER_AUTHOR_H
#include <stdint.h>
#include "../render/dvr_h3d_lifetime.h"

/* One original selector-to-writer association, within the observer's current
 * owner epoch. These addresses are only equality witnesses for that attempt;
 * none is a cross-tick pass, camera, world or projection-space identity. */
typedef struct {
    uint32_t renderer,role,eye,camera,view_object,projection_object;
    DvrH3dLifetimeProof lifetime; /* optional host-only evidence, not emitted yet */
} DvrH3dLayerEvidence;
typedef struct {
    uint64_t epoch;
    unsigned depth,ready,ambiguous;
    DvrH3dLayerEvidence selected;
} DvrH3dLayerSelection;

static inline void dvr_h3d_layer_begin(DvrH3dLayerSelection *s,uint64_t epoch) {
    if(!epoch)return;
    if(s->epoch!=epoch)*s=(DvrH3dLayerSelection){.epoch=epoch};
    if(s->ready||s->depth)s->ambiguous=1;
    if(s->depth!=UINT32_MAX)++s->depth;
    else s->ambiguous=1;
}
static inline void dvr_h3d_layer_finish(DvrH3dLayerSelection *s,uint64_t epoch,
        DvrH3dLayerEvidence e,int exact) {
    if(!epoch||s->epoch!=epoch||!s->depth)return;
    if(--s->depth)return;
    s->ready=0;
    if(s->ambiguous||!exact||!e.renderer||e.role>2||e.eye>2||!e.camera||
       !e.view_object||e.view_object>UINT32_MAX-4u||!e.projection_object||
       e.projection_object>UINT32_MAX-0x48u){s->ambiguous=1;return;}
    s->selected=e;s->ready=1;
}
/* Consume on EVERY camera writer. A direct writer, stale epoch, mismatched
 * object or intervening selection cannot borrow the previous role. */
static inline int dvr_h3d_layer_take(DvrH3dLayerSelection *s,uint64_t epoch,
        uint32_t renderer,uint32_t camera,uint32_t view_object,uint32_t projection_object,
        uintptr_t view,uintptr_t projection,int layer_writer,DvrH3dLayerEvidence *out) {
    if(!epoch||s->epoch!=epoch)return 0;
    DvrH3dLayerEvidence e=s->selected;
    int ok=layer_writer&&s->ready&&!s->ambiguous&&!s->depth&&
        renderer==e.renderer&&camera==e.camera&&view_object==e.view_object&&
        projection_object==e.projection_object&&view==(uintptr_t)e.view_object+4u&&
        projection==(uintptr_t)e.projection_object+0x48u;
    s->ready=0;s->ambiguous=s->depth!=0;
    if(ok)*out=e;
    return ok;
}
#endif
