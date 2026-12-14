/* Private C ABI between the Windows guest and the WGL transport DLL.
 * Capture only the share-group identity on the canonical GL owner; open
 * and destroy the new context exclusively on its independent render
 * thread. Neither context is made current on the other thread. */
#ifndef DVR_WIN32_GL_CONTEXT_H
#define DVR_WIN32_GL_CONTEXT_H
#include "gl_ring.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct DvrGlContextSeed DvrGlContextSeed;
typedef struct DvrGlContext DvrGlContext;
DVR_GL_RING_API DvrGlContextSeed *dvr_gl_context_capture(void);
DVR_GL_RING_API void dvr_gl_context_seed_free(DvrGlContextSeed *);
DVR_GL_RING_API DvrGlContext *dvr_gl_context_open(const DvrGlContextSeed *);
/* Returns 1 only on the independent context's current owner thread. */
DVR_GL_RING_API int dvr_gl_context_current(const DvrGlContext *);
/* Context owner must retire its own work and transport before close. */
DVR_GL_RING_API int dvr_gl_context_close(DvrGlContext *);
#ifdef __cplusplus
}
#endif
#endif
