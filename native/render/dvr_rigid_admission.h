/* Conservative proof for the post-skinning world-space translation used
 * by the native H3D replay shader. Host-side only; never serialize or
 * retain the uniform pointer beyond the synchronous proof call.
 *
 * This proves a rigid draw's WORLD geometry at the requested alpha, using
 * the current endpoint's camera/lighting. It does not prove temporal
 * consistency of the complete scene, shadows, pose, or display schedule.
 * Missing producer/lifetime/pass evidence rejects. */
#ifndef ALBW_DVR_RIGID_ADMISSION_H
#define ALBW_DVR_RIGID_ADMISSION_H

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "dvr_temporal.h"
#include "h3d.h"

enum {
    DVR_RIGID_UNSKINNED = 1u << 0,
    DVR_RIGID_NATIVE_WORLD = 1u << 1, /* no gateway/correction or inherited unproven matrix */
    DVR_RIGID_SINGLE_DRAW = 1u << 2, /* not instanced, receiver, HUD, or special pass */
    DVR_RIGID_REQUIRED = DVR_RIGID_UNSKINNED | DVR_RIGID_NATIVE_WORLD | DVR_RIGID_SINGLE_DRAW
};
typedef struct {
    DvrTemporalTag tag;
    /* Authoritative live instance generation, stable semantic pass and
     * submesh identity. Nonzero opaque IDs; raw pointers and guessed draw
     * order are not adequate. Eye 0/1 is separate from pass identity. */
    uint64_t lifetime, pass, submesh;
    uint32_t submission, cfg_gen, inval_gen;
    int32_t area;
    unsigned eye, proof;
    int sealed, eligible, prog_id, variant;
    uint32_t vsb;
    const float *vsf;
    size_t vsf_count;
} DvrRigidEndpoint;

typedef enum {
    DVR_RIGID_OK = 0,
    DVR_RIGID_FRAME, DVR_RIGID_IDENTITY, DVR_RIGID_PRODUCER,
    DVR_RIGID_SHADER, DVR_RIGID_GEOMETRY, DVR_RIGID_UNIFORM,
    DVR_RIGID_TRANSFORM, DVR_RIGID_MOTION
} DvrRigidAdmission;

/* Rigid branch of the actual RENDER_VS_H3D shader (h3d.c):
 * skin_rigid uses c25..27 when B(2) is false. ANY and U2 may select
 * smooth skinning with B(1); RS always executes the rigid branch.
 * Conservatively require B(1)==B(2)==0 even for RS. */
static inline int dvr_rigid_shader(int variant, uint32_t vsb) {
    if (variant < 0 || variant >= RENDER_PROG_VARIANTS || (vsb & 6u)) return 0;
    int skin = variant & 7;
    return skin == H3D_SKIN_ANY || skin == H3D_SKIN_RS || skin == H3D_SKIN_U2;
}

/* The caller already compared normalized vertex/index bytes, layouts and
 * constants, including actual draw counts/basevertex. Pass geometry_equal
 * only for that proof, not for a hash/actor/model match. Current cfg/inval
 * generations are sampled under the existing capture/replay contract;
 * the caller must still recheck after replay before publishing the pair. */
static inline DvrRigidAdmission dvr_rigid_validate_endpoints(const DvrRigidEndpoint *p,
        const DvrRigidEndpoint *c, uint32_t cfg_now, uint32_t inval_now,
        int geometry_equal) {
    if (!p || !c || !p->sealed || !c->sealed || !p->eligible || !c->eligible ||
        !cfg_now || !inval_now || p->cfg_gen != cfg_now || c->cfg_gen != cfg_now ||
        p->inval_gen != inval_now || c->inval_gen != inval_now ||
        !p->submission || !c->submission || c->submission-1 != p->submission ||
        c->tag.frame <= 0 || p->tag.frame != c->tag.frame-1 ||
        c->area < 0 || p->area != c->area) return DVR_RIGID_FRAME;
    if (!p->lifetime || p->lifetime != c->lifetime || !p->pass || p->pass != c->pass ||
        !p->submesh || p->submesh != c->submesh || p->eye > 1 || p->eye != c->eye ||
        !dvr_temporal_same(&p->tag,&c->tag)) return DVR_RIGID_IDENTITY;
    if (p->proof != DVR_RIGID_REQUIRED || c->proof != DVR_RIGID_REQUIRED)
        return DVR_RIGID_PRODUCER;
    if (p->prog_id != RPROG_H3D_DEFAULT || c->prog_id != RPROG_H3D_DEFAULT ||
        p->variant != c->variant || p->vsb != c->vsb ||
        !dvr_rigid_shader(p->variant,p->vsb)) return DVR_RIGID_SHADER;
    if (!geometry_equal) return DVR_RIGID_GEOMETRY;
    if (!p->vsf || !c->vsf || p->vsf_count < 28u*4u || c->vsf_count < 28u*4u)
        return DVR_RIGID_UNIFORM;
    /* The local vertex decode (c6.xyz, c7.x; include the entire two
     * registers conservatively) must match in addition to raw geometry. */
    for (unsigned i=6u*4u;i<8u*4u;i++) {
        if (!isfinite(p->vsf[i]) || !isfinite(c->vsf[i])) return DVR_RIGID_UNIFORM;
        if (memcmp(p->vsf+i,c->vsf+i,sizeof(float))) return DVR_RIGID_TRANSFORM;
    }
    for (unsigned row=0;row<3;row++) {
        unsigned off=(25+row)*4;
        for (unsigned col=0;col<4;col++)
            if (!isfinite(p->vsf[off+col]) || !isfinite(c->vsf[off+col]))
                return DVR_RIGID_UNIFORM;
        /* The captured translation must agree with producer provenance;
         * stale inherited/corrected uniforms must never be guessed. */
        if (p->vsf[off+3] != p->tag.xyz[row] || c->vsf[off+3] != c->tag.xyz[row])
            return DVR_RIGID_TRANSFORM;
    }
    return DVR_RIGID_OK;
}

static inline DvrRigidAdmission dvr_rigid_admit(const DvrRigidEndpoint *p,
        const DvrRigidEndpoint *c, uint32_t cfg_now, uint32_t inval_now,
        int geometry_equal, float alpha, float out[3]) {
    if (!out) return DVR_RIGID_FRAME;
    memset(out,0,3*sizeof *out);
    DvrRigidAdmission reason=dvr_rigid_validate_endpoints(p,c,cfg_now,inval_now,geometry_equal);
    if (reason!=DVR_RIGID_OK)return reason;
    /* Original translation-only diagnostic retains its stricter
     * equal-linear-transform requirement. The RT64 adapter separately
     * validates and interpolates the complete admitted affine basis. */
    for(unsigned row=0;row<3;row++){
        unsigned off=(25+row)*4;
        if(memcmp(p->vsf+off,c->vsf+off,3*sizeof(float)))return DVR_RIGID_TRANSFORM;
    }
    return dvr_temporal_delta(&p->tag,&c->tag,alpha,out) ? DVR_RIGID_OK : DVR_RIGID_MOTION;
}
#endif
