#include "dvr_stream_transforms.h"

static unsigned map_ids(const DvrStreamTransformEndpoint *e, unsigned n, DvrRigidIdEntry *out) {
    unsigned used = 0;
    for (unsigned i = 0; i < n; ++i)
        if (dvr_rigid_id_valid(e[i].id)) out[used++] = (DvrRigidIdEntry){e[i].id, i};
    qsort(out, used, sizeof *out, dvr_rigid_entry_compare);
    return used;
}

int dvr_stream_match(const DvrStreamTransformEndpoint *p, unsigned np,
        const DvrStreamTransformEndpoint *c, unsigned nc, DvrRigidMatchScratch *scratch,
        uint32_t *map, DvrRigidMatchReport *report) {
    DvrRigidMatchReport r = {0};
    if (report) *report = r;
    if (np > DVR_RIGID_MATCH_MAX || nc > DVR_RIGID_MATCH_MAX || !scratch ||
        (np && !p) || (nc && (!c || !map))) return 0;
    for (unsigned i = 0; i < nc; ++i) map[i] = DVR_RIGID_NO_MATCH;
    unsigned pn = map_ids(p, np, scratch->previous), cn = map_ids(c, nc, scratch->current);
    r.invalid = nc - cn;
    unsigned pi = 0, ci = 0;
    while (pi < pn && ci < cn) {
        const DvrRigidIdEntry *a = scratch->previous, *b = scratch->current;
        int cmp = dvr_rigid_id_compare(&a[pi].id, &b[ci].id);
        if (cmp < 0) pi = dvr_rigid_id_run(a, pn, pi);
        else if (cmp > 0) {
            unsigned end = dvr_rigid_id_run(b, cn, ci);
            r.missing += end - ci; ci = end;
        } else {
            unsigned pe = dvr_rigid_id_run(a, pn, pi), ce = dvr_rigid_id_run(b, cn, ci);
            if (pe - pi == 1 && ce - ci == 1) { map[b[ci].index] = a[pi].index; ++r.matched; }
            else r.ambiguous += ce - ci;
            pi = pe; ci = ce;
        }
    }
    r.missing += cn - ci;
    if (report) *report = r;
    return 1;
}

static int rows(const DvrStreamTransformEndpoint *e, unsigned start, unsigned count) {
    if (!e->vsf || start >= RENDER_VS_FLOATS || count > RENDER_VS_FLOATS - start) return 0;
    for (unsigned i = start; i < start + count; ++i)
        if (!(e->known_rows[i / 32] & (1u << (i % 32)))) return 0;
    return dvr_rt64_finite(e->vsf + start * 4, count * 4);
}

static int equal_rows(const DvrStreamTransformEndpoint *p, const DvrStreamTransformEndpoint *c,
        unsigned start, unsigned count) {
    return rows(p,start,count) && rows(c,start,count) &&
        !memcmp(p->vsf + start * 4, c->vsf + start * 4, count * 4 * sizeof(float));
}

static int valid_h3d(const DvrStreamTransformEndpoint *e) {
    return e->program == RPROG_H3D_DEFAULT && e->variant >= 0 && e->variant < RENDER_PROG_VARIANTS &&
        (e->variant & 7) <= H3D_SKIN_U2 && ((e->variant >> 3) & 3) <= H3D_LIGHT_HS;
}

/* RENDER_VS_H3D: variant controls the actual branch, not just b1.
 * RS ignores b1, SS/S2 always skin, ANY/U2 conditionally skin. The rigid
 * branch still reads an indexed bone if b2. Non-indexed reads only slot0. */
static unsigned palette(const DvrStreamTransformEndpoint *e) {
    unsigned skin = (unsigned)e->variant & 7u;
    int smooth = skin == H3D_SKIN_SS || skin == H3D_SKIN_S2 ||
        ((skin == H3D_SKIN_ANY || skin == H3D_SKIN_U2) && (e->bools & 2u));
    if (!smooth && !(e->bools & 4u)) return 1u;
    if (!e->palette_layout || !e->palette_mask || e->palette_mask >> DVR_STREAM_BONES) return 0;
    return e->palette_mask;
}

static int light_first_row(const DvrStreamTransformEndpoint *e) {
    /* Vertex-light loop in h3d.c reads c79..84 then descends six rows per
     * light. The shared palette must never substitute those registers. */
    if (((e->variant >> 3) & 3) != H3D_LIGHT_ANY || !(e->bools & (1u << 12)) || e->light_ct < 0)
        return 85;
    int last = e->light_ct < 7 ? e->light_ct : 7;
    return 79 - 6 * last;
}

static int matrix_pair(const float *p, const float *c, float turn, float translation, DvrRt64RigidPair *out) {
    /* A finite float limit is valid even when its square is not a float.
     * Desktop uses FLT_MAX; perform this distance comparison in double,
     * including the subtraction, so neither limit nor difference overflows. */
    double sq = 0.0, limit = (double)translation * translation;
    for (unsigned i = 3; i < 12; i += 4) { double d = (double)p[i] - c[i]; sq += d * d; }
    if (!isfinite(sq) || sq > limit) return 0;
    return dvr_rt64_prepare_matrix_pair(p, c, turn, out) == DVR_RIGID_OK;
}

static void prepare_palette(const DvrStreamTransformEndpoint *p, const DvrStreamTransformEndpoint *c,
        float turn, float translation, DvrStreamTransformPair *out) {
    unsigned mask = palette(c);
    if (!mask || mask != palette(p) || p->palette_layout != c->palette_layout ||
        !equal_rows(p,c,6,3)) return;
    unsigned changed = 0;
    for (unsigned i = 0; i < DVR_STREAM_BONES; ++i) if (mask & (1u << i)) {
        unsigned row = 25 + 3 * i;
        if (!rows(p,row,3) || !rows(c,row,3)) return;
        const float *a = p->vsf + row * 4, *b = c->vsf + row * 4;
        if (!memcmp(a,b,12*sizeof(float))) continue;
        if ((int)row + 2 >= light_first_row(p) || (int)row + 2 >= light_first_row(c) ||
            !matrix_pair(a,b,turn,translation,&out->bone[i])) return;
        changed |= 1u << i;
    }
    /* A skinned palette is admitted atomically. No mixed endpoint pose if
     * a referenced bone fails decomposition or overlaps lighting. */
    out->palette_mask = changed;
}

static void prepare_uv(const DvrStreamTransformEndpoint *p, const DvrStreamTransformEndpoint *c,
        DvrStreamTransformPair *out) {
    /* The three direct-UV paths use c11/12, c14/15 and c17/18 .xywz
     * with (u,v,1,1); generated/projective/reflection paths are distinct.
     * Interpolate only translation with fixed basis and proven identical
     * texture/sampler routing. Reject likely wrap discontinuities rather
     * than invent a phase or silently interpolate a different texture. */
    const unsigned first[DVR_STREAM_UV] = {11,14,17};
    unsigned prog = (unsigned)c->variant >> 5;
    if (!equal_rows(p,c,8,1) || !equal_rows(p,c,10,1)) return;
    for (unsigned unit = 0; unit < DVR_STREAM_UV && unit + prog < 3; ++unit) {
        if (!(c->bools & (1u << (9 + unit))) || !c->uv_binding[unit] ||
            p->uv_binding[unit] != c->uv_binding[unit]) continue;
        unsigned row = first[unit];
        if (!rows(p,row,2) || !rows(c,row,2)) continue;
        int valid = 1, changed = 0;
        for (unsigned axis = 0; axis < 2; ++axis) {
            const float *a = p->vsf + (row + axis) * 4, *b = c->vsf + (row + axis) * 4;
            if (memcmp(a,b,3*sizeof(float)) || fabsf(a[3] - b[3]) > .5f) { valid = 0; break; }
            out->uv_previous[unit][axis] = a[3]; out->uv_current[unit][axis] = b[3];
            changed |= memcmp(a+3,b+3,sizeof(float)) != 0;
        }
        if (valid && changed) out->uv_mask |= 1u << unit;
    }
}

int dvr_stream_prepare_transforms(const DvrStreamTransformEndpoint *p,
        const DvrStreamTransformEndpoint *c, int continuous, float turn, float translation,
        DvrStreamTransformPair *out) {
    if (!out) return 0;
    memset(out,0,sizeof *out);
    if (!p || !c || !continuous || !p->eligible || !c->eligible ||
        !dvr_rigid_id_valid(c->id) || dvr_rigid_id_compare(&p->id,&c->id) ||
        !p->geometry || p->geometry != c->geometry || !valid_h3d(p) || !valid_h3d(c) ||
        p->variant != c->variant || p->bools != c->bools || p->light_ct != c->light_ct ||
        !isfinite(turn) || turn < 0.f || turn > 3.14159265358979323846f ||
        !isfinite(translation) || translation < 0.f) return 0;
    prepare_palette(p,c,turn,translation,out);
    prepare_uv(p,c,out);
    return out->palette_mask || out->uv_mask;
}

int dvr_stream_apply_transforms(const DvrStreamTransformPair *pair, float alpha, float vsf[RENDER_VS_FLOATS * 4]) {
    if (!pair || !vsf || !isfinite(alpha) || alpha < 0.f || alpha > 1.f ||
        pair->palette_mask >> DVR_STREAM_BONES || pair->uv_mask >> DVR_STREAM_UV) return 0;
    if (alpha == 1.f) return 1; /* current endpoint already installed */
    float bone[DVR_STREAM_BONES][12], uv[DVR_STREAM_UV][2];
    for (unsigned i = 0; i < DVR_STREAM_BONES; ++i)
        if ((pair->palette_mask & (1u << i)) && !dvr_rigid_eval_rt64(&pair->bone[i],alpha,bone[i])) return 0;
    for (unsigned i = 0; i < DVR_STREAM_UV; ++i) if (pair->uv_mask & (1u << i))
        for (unsigned j = 0; j < 2; ++j) {
            float a = pair->uv_previous[i][j], b = pair->uv_current[i][j];
            uv[i][j] = alpha == 0.f ? a : (1.f-alpha)*a + alpha*b;
            if (!isfinite(uv[i][j])) return 0;
        }
    for (unsigned i = 0; i < DVR_STREAM_BONES; ++i)
        if (pair->palette_mask & (1u << i)) memcpy(vsf+(25+3*i)*4,bone[i],sizeof bone[i]);
    const unsigned first[DVR_STREAM_UV] = {11,14,17};
    for (unsigned i = 0; i < DVR_STREAM_UV; ++i) if (pair->uv_mask & (1u << i))
        for (unsigned j = 0; j < 2; ++j) vsf[(first[i]+j)*4+3] = uv[i][j];
    return 1;
}

static int camera_rows(const DvrStreamCameraEndpoint *e) {
    if (!e || !e->vsf || !e->complete_pass || !e->world || !e->camera ||
        !e->pass || !e->projection_space) return 0;
    for (unsigned i = 86; i <= 92; ++i)
        if (!(e->known_rows[i/32] & (1u << (i%32)))) return 0;
    return dvr_rt64_finite(e->vsf+86*4,28);
}

/* Rigid row-major 3x4 inverse: R^T and -R^T t. Do not transpose a
 * scaled, reflected, or sheared basis and pretend it is a camera pose. */
static int rigid_inverse(const float m[12], float out[12]) {
    if (!dvr_rt64_finite(m,12)) return 0;
    for (unsigned i=0;i<3;++i)
        for (unsigned j=i;j<3;++j) {
            float dot=dvr_rt64_dot(m+4*i,m+4*j,3);
            if (!isfinite(dot) || fabsf(dot-(i==j?1.f:0.f))>3e-5f) return 0;
        }
    float det=m[0]*(m[5]*m[10]-m[6]*m[9])-
        m[1]*(m[4]*m[10]-m[6]*m[8])+m[2]*(m[4]*m[9]-m[5]*m[8]);
    if (!isfinite(det) || fabsf(det-1.f)>5e-5f) return 0;
    float inv[12];
    for (unsigned i=0;i<3;++i) {
        for (unsigned j=0;j<3;++j) inv[4*i+j]=m[4*j+i];
        inv[4*i+3]=-(inv[4*i]*m[3]+inv[4*i+1]*m[7]+inv[4*i+2]*m[11]);
    }
    if (!dvr_rt64_finite(inv,12)) return 0;
    memcpy(out,inv,sizeof inv); return 1;
}

int dvr_stream_prepare_camera(const DvrStreamCameraEndpoint *p,
        const DvrStreamCameraEndpoint *c, int continuous, float turn,
        float translation, DvrStreamCameraPair *out) {
    if (!out) return 0;
    memset(out,0,sizeof *out);
    if (!continuous || !camera_rows(p) || !camera_rows(c) ||
        p->world!=c->world || p->camera!=c->camera || p->pass!=c->pass ||
        p->projection_space!=c->projection_space ||
        memcmp(p->vsf+86*4,c->vsf+86*4,16*sizeof(float)) ||
        !isfinite(translation) || translation<0.f) return 0;
    float a[12],b[12];
    if (!rigid_inverse(p->vsf+90*4,a) || !rigid_inverse(c->vsf+90*4,b)) return 0;
    DvrStreamCameraPair pair={0};
    if (!matrix_pair(a,b,turn,translation,&pair.pose)) return 0;
    memcpy(pair.previous_view,p->vsf+90*4,sizeof pair.previous_view);
    memcpy(pair.current_view,c->vsf+90*4,sizeof pair.current_view);
    memcpy(pair.projection,c->vsf+86*4,sizeof pair.projection);
    /* Admitted bases are rigid within floating-point tolerance. Keep the
     * intermediate orientation strictly rigid rather than lerping roundoff
     * in scale/skew; exact endpoint matrices are retained separately. */
    for (unsigned i=0;i<3;++i) {
        pair.pose.prev_decomp.scale[i]=pair.pose.cur_decomp.scale[i]=1.f;
        pair.pose.prev_decomp.skew[i]=pair.pose.cur_decomp.skew[i]=0.f;
    }
    *out=pair; return 1;
}

int dvr_stream_eval_camera(const DvrStreamCameraPair *pair, float alpha, float view[12]) {
    if (!pair || !pair->pose.valid || !view || !isfinite(alpha) || alpha<0.f || alpha>1.f) return 0;
    if (alpha==0.f || alpha==1.f) {
        memcpy(view,alpha==0.f?pair->previous_view:pair->current_view,12*sizeof(float));
        return 1;
    }
    float pose[12];
    return dvr_rigid_eval_rt64(&pair->pose,alpha,pose) && rigid_inverse(pose,view);
}
