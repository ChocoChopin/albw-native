#ifndef DVR_SCENE_GL_H
#define DVR_SCENE_GL_H
#include "dvr_scene_executor.h"

typedef struct DvrSceneGl DvrSceneGl;
typedef struct {
    float polyofs_unit_scale,polyofs_user_scale,texture_lod_bias;
    unsigned eft_frag_mask,force_linear,cull_flip;
} DvrSceneGlOptions;
/* All entry points are resolved on the independent current context. The
 * canonical GL dispatch, renderer state and program objects are not used. */
DvrSceneGl *dvr_scene_gl_create(void *(*get_proc)(const char *),const DvrSceneGlOptions *);
const DvrSceneRenderOps *dvr_scene_gl_ops(void);
/* Only after retirement of all commands referencing the backend. */
void dvr_scene_gl_destroy(DvrSceneGl *);
/* Called once on the canonical GL owner, after its original renderer init.
 * Immutable initialization values only; no render lock or GL calls. */
int render_dvr_independent_options(DvrSceneGlOptions *);
#endif
