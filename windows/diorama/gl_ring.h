/* C ABI for an existing Win32 WGL renderer. The API is deliberately
   transport-only; it neither changes game state nor binds the FBO.
   Attach and all operations must run on the same GL context owner.
   Caller must stop issuing work and close before host destroys exports. */
#ifndef DVR_GL_RING_H
#define DVR_GL_RING_H
#include "frame_wire.h"
#ifdef __cplusplus
extern "C" {
#endif
#ifdef DVR_GL_RING_BUILD
#define DVR_GL_RING_API __declspec(dllexport)
#else
#define DVR_GL_RING_API
#endif
typedef struct DvrGlRing DvrGlRing;
typedef struct {
    uint32_t slot, texture[3], width[3], height[3];
    DvrWireRequest request;
} DvrGlRingFrame;
DVR_GL_RING_API DvrGlRing *dvr_gl_ring_attach(uint32_t host_pid,uint32_t mapping_handle);
/* 1 = new request, 0 = nothing available, -1 = stopped/fault.
   Queue-side wait acquires three textures as a pair, not CPU-side wait.
   Host has already completed its preceding release before publishing. */
DVR_GL_RING_API int dvr_gl_ring_try_begin(DvrGlRing *,DvrGlRingFrame *);
/* Called once after begin even on aborted render. Never publish a
   partially rendered pair as complete. No glFinish in steady state. */
DVR_GL_RING_API int dvr_gl_ring_finish(DvrGlRing *,uint32_t scene_lo,uint32_t scene_hi,uint32_t flags);
DVR_GL_RING_API int dvr_gl_ring_finish_sample(DvrGlRing *,uint32_t scene_lo,uint32_t scene_hi,uint32_t flags,const DvrWireSample *);
/* Same raw Windows counter domain as OpenXR's optional QPC conversion. */
DVR_GL_RING_API int dvr_gl_ring_qpc(uint64_t *counter,uint64_t *frequency);
/* Nonblocking liveness poll, also called by try_begin. READY means
   GL release semaphore is queued; consumer must GPU-wait on it.
   -1 fault/stopped, otherwise number of newly published results. */
DVR_GL_RING_API int dvr_gl_ring_poll(DvrGlRing *);
DVR_GL_RING_API void dvr_gl_ring_close(DvrGlRing *);
DVR_GL_RING_API int dvr_gl_ring_controls(DvrGlRing *,uint32_t panel,uint32_t reset);
#ifdef __cplusplus
}
static_assert(sizeof(DvrGlRingFrame)==(DVR_WIRE_VERSION>=4u?552:528),"GL adapter ABI");
#else
_Static_assert(sizeof(DvrGlRingFrame)==(DVR_WIRE_VERSION>=4u?552:528),"GL adapter ABI");
#endif
#endif
