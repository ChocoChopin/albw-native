/* C ABI shared by the 32-bit Windows loader and the ELF renderer.
   No Windows handles, C++ objects, pointers inside packets, or implicit
   64-bit alignment cross the boundary. All matrix storage is column-major.
   The thread owning the WGL context owns the entire XR session. */
#ifndef ALBW_DVR_BRIDGE_H
#define ALBW_DVR_BRIDGE_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#if defined(_WIN32) && defined(DVR_BRIDGE_BUILD)
#define DVR_BRIDGE_API __declspec(dllexport)
#elif defined(_WIN32) && defined(DVR_BRIDGE_DLL)
#define DVR_BRIDGE_API __declspec(dllimport)
#else
#define DVR_BRIDGE_API
#endif
#define DVR_GL_ABI 1u
typedef struct {
    uint32_t abi, size;
    float world_anchor[3], stage_position[3], stage_orientation[4];
    float metres_per_world_unit, near_metres, far_metres;
} DvrGlPlacement;
typedef struct {
    uint32_t texture, width, height, srgb;
    float world_to_eye[16], projection[16];
} DvrGlEye;
typedef struct {
    uint32_t abi, size, display_time_lo, display_time_hi;
    DvrGlEye eyes[2];
} DvrGlFrame;
/* Probe requires no context; open uses the current native WGL context.
   All other calls must occur on the owner thread with that context current.
   begin: 1 both eye images acquired; 0 inactive/no render; -1 fatal.
   Every successful begin requires exactly one end (submit=0 discards).
   The adapter attaches the images to its OWN framebuffer objects.
   No implicit GL bindings, copies, or game ticks are performed here. */
DVR_BRIDGE_API int dvr_gl_xr_probe(void);
DVR_BRIDGE_API int dvr_gl_xr_open(void);
DVR_BRIDGE_API int dvr_gl_xr_begin(const DvrGlPlacement *, DvrGlFrame *);
DVR_BRIDGE_API int dvr_gl_xr_end(int submit);
DVR_BRIDGE_API void dvr_gl_xr_recenter(void);
DVR_BRIDGE_API void dvr_gl_xr_close(void);
/* Renderer-side geometry contract: source matrix and target eye must
   refer to the SAME world coordinates. Result = new world->clip times
   inverse of original world->clip. Never reprojects a finished image. */
DVR_BRIDGE_API int dvr_gl_xr_rebase(const float source_world_to_clip[16],
                                   const DvrGlEye *, float result[16]);
#ifdef __cplusplus
}
static_assert(sizeof(DvrGlPlacement)==60, "placement ABI");
static_assert(sizeof(DvrGlEye)==144, "eye ABI");
static_assert(sizeof(DvrGlFrame)==304, "frame ABI");
#else
_Static_assert(sizeof(DvrGlPlacement)==60, "placement ABI");
_Static_assert(sizeof(DvrGlEye)==144, "eye ABI");
_Static_assert(sizeof(DvrGlFrame)==304, "frame ABI");
#endif
#endif
