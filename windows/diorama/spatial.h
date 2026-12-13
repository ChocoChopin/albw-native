/* Spatial camera/HUD contract for ALBW's native OpenGL renderer.
   Camera placement and HUD geometry are separate. Raw native render targets
   are rotated: +raw X is display up, +raw Y is display left. */
#ifndef ALBW_DVR_SPATIAL_H
#define ALBW_DVR_SPATIAL_H
#include "bridge.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    uint32_t abi,size;
    float world_distance_m,world_pitch_rad;
    float hud_position[3],hud_orientation[4];
    float hud_width_m,hud_aspect;
} DvrGlSpatial;
typedef struct {
    DvrGlFrame world;
    /* Apply ONLY to the quad that samples a separately rendered HUD surface.
       Input = raw native homogeneous screen coordinates, NOT a world vertex.
       Ignore native clip Z; all HUD pixels lie on the same physical plane. */
    float hud_raw_clip_to_eye_clip[2][16];
} DvrGlSpatialFrame;
DVR_BRIDGE_API void dvr_gl_spatial_defaults(DvrGlSpatial *);
/* x: distance, y: pitch, normalized stick axes. dt in seconds.
   Caller gates on gameplay, so menus retain their normal input handling. */
DVR_BRIDGE_API int dvr_gl_spatial_update(DvrGlSpatial *,float x,float y,float dt);
DVR_BRIDGE_API int dvr_gl_xr_begin_spatial(const DvrGlPlacement *,const DvrGlSpatial *,DvrGlSpatialFrame *);
/* ALBW camera_rec uses row-major Mtx34 and Mtx44. Native GL pica_out()
   preserves X,Y and changes Z to -(2Z+W). The result is column-major.
   No LCD rotation has occurred here. */
DVR_BRIDGE_API int dvr_gl_native_camera_clip(const float view_rows[12],
                                      const float proj_rows[16],float out[16]);
/* Maps final upright GL clip to the native rotated framebuffer.
   Use only when the destination will undergo the native LCD scanout. */
DVR_BRIDGE_API void dvr_gl_upright_to_raw(const float in[16],float out[16]);
#ifdef __cplusplus
}
#include "diorama.h"
#include "seated_origin.h"
namespace albw_dvr {
bool valid(const DvrGlSpatial &s);
bool apply_world(const DvrGlSpatial &,dvr_placement &);
bool hud_matrices(const DvrGlSpatial &,const dvr::SeatedOrigin &,const dvr_eye (&)[2],
                  float near_m,float far_m,uint64_t time,float (&out)[2][16]);
}
static_assert(sizeof(DvrGlSpatial)==52,"spatial ABI");
static_assert(sizeof(DvrGlSpatialFrame)==432,"spatial frame ABI");
#else
_Static_assert(sizeof(DvrGlSpatial)==52,"spatial ABI");
_Static_assert(sizeof(DvrGlSpatialFrame)==432,"spatial frame ABI");
#endif
#endif
