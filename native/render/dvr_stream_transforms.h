/* Consumer-side semantic matching and selective H3D substitutions. These
 * are derived from leased commands on the renderer thread, never captured
 * resolved draw state on the native producer. No sample clock or queue. */
#ifndef DVR_STREAM_TRANSFORMS_H
#define DVR_STREAM_TRANSFORMS_H
#include "dvr_rigid_correspondence.h"
#include "dvr_rigid_rt64.h"

enum { DVR_STREAM_BONES = 20, DVR_STREAM_UV = 3 };
typedef struct {
    DvrRigidId id; /* stable lifetime/pass/submesh/owner/mesh/material, eye=0 for desktop */
    uint64_t geometry; /* exact immutable geometry/layout equivalence, not a hash */
    uint64_t palette_layout; /* exact immutable bone-to-slot correspondence */
    uint64_t uv_binding[DVR_STREAM_UV]; /* proven same 2D resource/sampler/routing */
    int program, variant;
    uint16_t bools;
    int light_ct; /* actual i0.x value, not count; GL default is zero */
    unsigned palette_mask; /* exact referenced slots, from retained vertex/index data */
    unsigned eligible; /* world draw, no receiver, batch, HUD, unproven special pass */
    uint32_t known_rows[3];
    const float *vsf; /* resolved consumer-owned 96 vec4 rows, borrowed for preparation */
} DvrStreamTransformEndpoint;

typedef struct {
    unsigned palette_mask, uv_mask; /* only changed proven components */
    DvrRt64RigidPair bone[DVR_STREAM_BONES];
    float uv_previous[DVR_STREAM_UV][2], uv_current[DVR_STREAM_UV][2];
} DvrStreamTransformPair;

/* Reuse explicit-ID sorted matching. Include ineligible draws so they
 * cannot conceal duplicate identities. Unknown and duplicate IDs never
 * match; reordering distinct semantic occurrences is harmless. */
int dvr_stream_match(const DvrStreamTransformEndpoint *previous, unsigned np,
    const DvrStreamTransformEndpoint *current, unsigned nc,
    DvrRigidMatchScratch *, uint32_t *map, DvrRigidMatchReport *);

/* 'continuous' must come from the journal's adjacent tick/scene/cut and
 * proven pass continuity. Caller additionally proves this pair is unique
 * using the match map. No clock or inferred sample delay. Numerical policy
 * is explicit, measured by the integration: max turn radians, max world
 * translation. Failure leaves that component at the current endpoint. */
int dvr_stream_prepare_transforms(const DvrStreamTransformEndpoint *previous,
    const DvrStreamTransformEndpoint *current, int continuous,
    float max_turn_rad, float max_translation, DvrStreamTransformPair *);

/* Substitute only prepared rows into an otherwise current, private state.
 * No camera/projection/light/other register writes. Alpha must be in [0,1];
 * 1 is exact current, 0 exact previous for admitted rows only. Returns 0
 * without modifying output on invalid evaluation. Neither endpoint's
 * native uniforms may be the output buffer. */
int dvr_stream_apply_transforms(const DvrStreamTransformPair *, float alpha,
    float private_vsf[RENDER_VS_FLOATS * 4]);

/* Authored H3D camera math. Identities must be authoritative stable lifetime
 * identities, not command locations, addresses, or the journal's scope tags
 * alone. complete_pass means the caller proved all view-dependent consumers
 * for the pass, including lights/normals and generated texture coordinates.
 * No scheduling, live capture, or GL substitution authority is implied. */
typedef struct {
    uint64_t world, camera, pass, projection_space;
    unsigned complete_pass;
    uint32_t known_rows[3];
    const float *vsf;
} DvrStreamCameraEndpoint;

typedef struct {
    float previous_view[12], current_view[12], projection[16];
    DvrRt64RigidPair pose;
} DvrStreamCameraPair;

/* c86..89 are authored projection, c90..92 world-to-view. Initially only
 * bit-identical projection and proper rigid views are admitted. Bounds
 * measure turn and world-space camera-center motion, not view translation. */
int dvr_stream_prepare_camera(const DvrStreamCameraEndpoint *,
    const DvrStreamCameraEndpoint *, int continuous, float max_turn_rad,
    float max_translation, DvrStreamCameraPair *);
/* Evaluate into a caller-owned view matrix, preserving exact endpoint bits.
 * Failure leaves output unchanged. Caller must apply atomically across a
 * proven pass; ordinary per-draw replay deliberately does not call this. */
int dvr_stream_eval_camera(const DvrStreamCameraPair *, float alpha, float view[12]);
#endif
