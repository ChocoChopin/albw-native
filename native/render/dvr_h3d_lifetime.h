#ifndef DVR_H3D_LIFETIME_H
#define DVR_H3D_LIFETIME_H
#include <stdint.h>

/* Host-only original H3D lifecycle evidence. All four generations derive
 * from constructor/reset/retirement events, never from matrix values,
 * pointer hashes, command occurrence or draw order. They do not certify
 * world membership, projection equivalence or whole-pass closure. */
typedef struct {
    uint64_t renderer,pass,camera,projection;
} DvrH3dLifetimeProof;

uint64_t dvr_h3d_lifetime_construct_begin(uint32_t renderer);
void dvr_h3d_lifetime_construct_end(uint64_t token,uint32_t renderer,const uint32_t camera[6]);
void dvr_h3d_lifetime_retire_renderer(uint32_t renderer);
void dvr_h3d_lifetime_retire_camera(uint32_t camera);
void dvr_h3d_lifetime_reconstruct_camera(uint32_t camera);
uint64_t dvr_h3d_lifetime_camera_reset_begin(uint32_t camera);
void dvr_h3d_lifetime_camera_reset_end(uint32_t camera,uint64_t token);
void dvr_h3d_pass_lifetime_reset(void); /* memory replaced, no rehydration */

/* Select only at the original selector's completed return. At recorded
 * writer and execution use the non-mutating current check instead. */
int dvr_h3d_lifetime_select(uint32_t renderer,unsigned role,unsigned eye,
    uint32_t camera,uint32_t view,uint32_t projection,DvrH3dLifetimeProof *);
int dvr_h3d_lifetime_current(uint32_t renderer,unsigned role,unsigned eye,
    uint32_t camera,uint32_t view,uint32_t projection,const DvrH3dLifetimeProof *);
#endif
