/* nw::h3d model draw backend: see h3d.h.
 *
 * ---------------------------------------------------------------- RENDER_VS_H3D
 * Hand-written GLSL 330 for Shader/nwh3d_DefaultShader.bch (EU/RegionBoot.szs). The program was
 * READ (DVLE symbol tables + a disassembly listing, as a reading aid) and rewritten by hand; no
 * bytecode is translated. Interface = the game's: input registers v0..v11 (aPosition, aNormal,
 * aTangent, aColor, aTexCoord0..2, aBoneIndex, aBoneWeight, aUserAttribute0..2), float registers
 * c0..c95, bool registers b0..b15 (bit n of `b`), int register i0 (LightCt):
 *   c0-c2 WrldMtx (not read by the program)  c3-c5 NormMtx   c6 PosOffs   c7-c8 IrScale
 *   c10 TexcMap   c11-c13 TexMtx0  c14-c16 TexMtx1  c17-c18 TexMtx2  c19 TexTran  c20 MatAmbi
 *   c21 MatDiff  c22 HslGCol  c23 HslSCol  c24 HslSDir  c25-c84 UnivReg  c86-c89 ProjMtx
 *   c90-c92 ViewMtx  (c93-c95: program constants (0,1,2,3) (1/8,1/256,1/2,1/4) (3,4,5,6))
 *   b1 IsSmoSk  b2 IsRgdSk  b3 IsQuate  b5 IsHemiL  b6 IsHemiO  b7 IsVertA  b8 IsBoneW
 *   b9-b11 UvMap0-2  b12 IsVertL  b13 IsTex1  b14 IsTex2
 * What it computes (per vertex):
 *   - p = v0 * c7.x + c6 (w = 1), n = v1 * c7.y, t = v2 * c7.z; a normal / tangent exists when
 *     its scale (c7.y / c7.z) is non-zero.
 *   - skinning with the UnivReg palette (3 registers per bone, a0 = 3 * bone index):
 *       smooth: sum of w_k * (bone_k * p) over bones x, y, z (if aBoneWeight.z != 0) and
 *               w (if b8 and aBoneWeight.w != 0), w_k = aBoneWeight_k * c8.w; same for n, t;
 *       rigid (b2): bone aBoneIndex.x; neither: UnivReg[0] = the model (world) matrix.
 *     The result is world space; view space = ViewMtx * world, NormMtx * normal (both 3x4 / 3x3),
 *     clip = ProjMtx * view. The view vector output is -view position.
 *   - colour: MatDiff, or with a vertex colour (c7.w != 0): rgb = MatAmbi.w * colour * c7.w,
 *     alpha = MatDiff.a (* vertex alpha if b7); lit programs add per-vertex lights (b12, i0+1
 *     lights stored downward from c79, 6 registers each) and hemisphere lighting (b5,
 *     mix(HslGCol, HslSCol, dot(HslSDir.xyz, n) * HslSDir.w + HslSDir.w) * MatDiff).
 *   - texcoord 0..2 (programs 0..3 output 3, 2, 1, 0 of them): attribute uv (b9..b11; TexcMap
 *     selects aTexCoord0/1/2) as (u, v, 1, 1) (DVLE 316-323: `mov r6.zw, c93.xxyy`) dotted with the
 *     texture matrix rows swizzled .xywz: u m0 + v m1 + m3 + m2 (the translation is m3, written by
 *     003FA8AC; reading it as (u, v, 0, 1) dropped it: texture scroll animations stood still);
 *     otherwise generated: TexcMap 3 = cube reflection vector, 4 = sphere map (n * 0.5 + 0.5),
 *     else projection of the world position (texture 0: + TexTran.xy * q; texture 1: / q +
 *     TexTran.zw), texture 1/2 generation only when b13/b14.
 * Variants (compile-time, like the 15 DVLBs): H3D_SKIN 0 any (b1 smooth 4 bones / rigid / none),
 * 1 -rs (rigid / none only), 2 -ss (smooth 4 always), 3 -s2 (smooth 2 always), 4 -u2 (b1 smooth 2
 * / rigid / none); H3D_LIGHT 0 any (b12 vertex lights, b5 hemisphere), 1 -nl (none), 2 -hs
 * (hemisphere always); H3D_PROG 0..3 (texcoord outputs 3..0).
 * Not reproduced: the normal / tangent quaternion output (o1, consumed only by fragment
 * lighting): the view-space normal, tangent and view vector are passed instead (v_normal,
 * v_tangent, v_view; render/fraglight.c rebuilds the tangent frame per fragment).
 * PICA clip space (z in [-w, 0]) -> GL as in render.c (pica_out).
 */
#define _GNU_SOURCE
#include "h3d.h"
#include "dvr_command_native.h"
/* runtime/neighbour_terrain.c (weak: the render tests link without the runtime): 1 when the vertex
 * data at game address `a` belongs to zoom-out neighbour terrain */
__attribute__((weak)) int albw_neighbour_draw(uint32_t a) { (void)a; return 0; }
extern int albw_neighbour_full_course_active(void) __attribute__((weak));

#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "../platform/platform.h"
#include "fraglight.h"
#include "interp.h"
#include "dvr_replay_range.h"
#include "dvr_adapt.h"

const char RENDER_VS_H3D[] =
    "layout(location = 0) in vec4 v0; layout(location = 1) in vec4 v1; layout(location = 2) in vec4 v2;\n"
    "layout(location = 3) in vec4 v3; layout(location = 4) in vec4 v4; layout(location = 5) in vec4 v5;\n"
    "layout(location = 6) in vec4 v6; layout(location = 7) in vec4 v7; layout(location = 8) in vec4 v8;\n"
    "uniform vec4 c[96]; uniform int b; uniform ivec4 i0;\n"
    "out vec4 v_color; out vec4 v_tc0; out vec2 v_tc1; out vec2 v_tc2; out vec3 v_normal; out vec3 v_view;\n"
    "out vec3 v_tangent;\n"
    "bool B(int n){ return ((b >> n) & 1) != 0; }\n"
    "vec4 pica_out(vec4 p){ return vec4(p.x, p.y, -(2.0 * p.z + p.w), p.w); }\n"
    "vec4 p = vec4(0.0), r10 = vec4(0.0), r15 = vec4(0.0);\n"
    "vec3 n = vec3(0.0), t = vec3(0.0), r12 = vec3(0.0), r11 = vec3(0.0), r14 = vec3(0.0), r13 = vec3(0.0);\n"
    "bool hasN = false, hasT = false;\n"
    /* one bone of a smooth skin: a0 = idx (3 * bone), weight w */
    "void bone_add(float idx, float w){\n"
    "  int a = clamp(int(idx), 0, 57);\n"
    "  vec4 R0 = c[25 + a], R1 = c[26 + a], R2 = c[27 + a];\n"
    "  r10.xyz += w * vec3(dot(R0, p), dot(R1, p), dot(R2, p));\n"
    "  if (hasN) r12 += w * vec3(dot(R0.xyz, n), dot(R1.xyz, n), dot(R2.xyz, n));\n"
    "  if (hasN && hasT) r11 += w * vec3(dot(R0.xyz, t), dot(R1.xyz, t), dot(R2.xyz, t));\n"
    "}\n"
    "void skin_smooth(bool four){\n"
    "  r10 = vec4(0.0); r12 = vec3(0.0); r11 = vec3(0.0);\n"
    "  vec4 idx = v7 * 3.0; float s = c[8].w;\n"
    "  bone_add(idx.x, s * v8.x); bone_add(idx.y, s * v8.y);\n"
    "  if (four) {\n"
    "    if (v8.z != 0.0) bone_add(idx.z, s * v8.z);\n"
    "    if (B(8) && v8.w != 0.0) bone_add(idx.w, s * v8.w);\n"
    "  }\n"
    "  r10.w = 1.0;\n"
    "}\n"
    "void skin_rigid(){\n"
    "  int a = B(2) ? clamp(int(3.0 * v7.x), 0, 57) : 0;\n"
    "  vec4 R0 = c[25 + a], R1 = c[26 + a], R2 = c[27 + a];\n"
    "  r10 = vec4(dot(R0, p), dot(R1, p), dot(R2, p), 1.0);\n"
    "  r12 = vec3(dot(R0.xyz, n), dot(R1.xyz, n), dot(R2.xyz, n));\n"
    "  r11 = vec3(dot(R0.xyz, t), dot(R1.xyz, t), dot(R2.xyz, t));\n"
    "}\n"
    "vec3 nrm3(vec3 v){ return vec3(dot(c[3].xyz, v), dot(c[4].xyz, v), dot(c[5].xyz, v)); }\n"
    "vec4 r9 = vec4(0.0); bool lit = false;\n"
    "void hemi(){\n"
    "  float k = dot(c[24].xyz, r14) * c[24].w + c[24].w;\n"
    "  vec4 h = (c[23] - c[22]) * k + c[22];\n"
    "  if (B(6)) h *= r9.w;\n"
    "  r9.xyz = h.xyz * c[21].xyz + r9.xyz;\n"
    "  lit = true;\n"
    "}\n"
    "void vertex_lights(){\n"
    "  int a = 0;\n"
    "  for (int k = 0; k <= min(i0.x, 7); k++, a -= 6) {\n"
    "    vec4 L = c[81 + a]; float ndl, att = 1.0;\n"
    "    bool dirl = L.w == 0.0, att_on = c[83 + a].w == 1.0;\n"
    "    if (dirl && !att_on) {\n"
    "      ndl = dot(L.xyz, r14);\n"
    "    } else {\n"
    "      vec3 d = L.xyz - r15.xyz;\n"
    "      if (att_on) { float d2 = dot(d, d); att = 1.0 / dot(c[83 + a].xyz, vec3(1.0, d2 * d2, d2)); }\n"
    "      vec4 sp = c[82 + a];\n"
    "      d = normalize(d);\n"
    "      if (sp.w == 1.0) {\n"
    "        float cs = dot(sp.xyz, -d);\n"
    "        att *= cs < c[84 + a].y ? 0.0 : exp2(c[84 + a].x * log2(cs));\n"
    "      }\n"
    "      ndl = dot(r14, d);\n"
    "    }\n"
    "    if (att > 0.0) {\n"
    "      vec4 ld = c[80 + a] * c[21];\n"
    "      r9.xyz += c[20].xyz * c[79 + a].xyz + max(ndl, 0.0) * ld.xyz * att;\n"
    "      r9.w += ld.w;\n"
    "    }\n"
    "  }\n"
    "  lit = true;\n"
    "}\n"
    "vec2 uv_src(float map){\n"
    "  vec2 r = (map != 1.0 && map != 2.0) ? c[8].x * v4.xy : (map == 1.0) ? c[8].y * v5.xy : c[8].z * v6.xy;\n"
    "#ifdef H3D_FLIPV\n  r.y = 1.0 - r.y;\n#endif\n"
    "  return r;\n"
    "}\n"
    "vec4 sphere(){ return vec4(r14.xy * 0.5 + 0.5, 1.0, 1.0); }\n"
    "vec4 reflection(){ vec3 e = normalize(-r15.xyz); return vec4(2.0 * dot(e, r14) * r14 - e, 0.0); }\n"
    "layout(location = 12) in vec3 dvr_instance_offset; uniform int dvr_batch_active;\n"
    "uniform vec3 dvr_temporal_offset;\n"
    "uniform int dvr_shadow_receiver;\n"
    "void main(){\n"
    "  p = vec4(v0.xyz * c[7].x + c[6].xyz, 1.0); n = v1.xyz * c[7].y; t = v2.xyz * c[7].z;\n"
    "  hasN = c[7].y != 0.0; hasT = c[7].z != 0.0;\n"
    "#if H3D_SKIN == 0\n"
    "  if (B(1)) skin_smooth(true); else skin_rigid();\n"
    "#elif H3D_SKIN == 1\n"
    "  skin_rigid();\n"
    "#elif H3D_SKIN == 2\n"
    "  skin_smooth(true);\n"
    "#elif H3D_SKIN == 3\n"
    "  skin_smooth(false);\n"
    "#else\n"
    "  if (B(1)) skin_smooth(false); else skin_rigid();\n"
    "#endif\n"
    "  if (dvr_batch_active != 0) r10.xyz += dvr_instance_offset;\n"
    "  if (any(notEqual(dvr_temporal_offset,vec3(0.0)))) r10.xyz += dvr_temporal_offset;\n"
    "  r15 = vec4(dot(c[90], r10), dot(c[91], r10), dot(c[92], r10), 1.0);\n"
    "  r14 = hasN ? normalize(nrm3(r12)) : n;\n"
    "  r13 = (hasN && hasT) ? normalize(nrm3(r11)) : t;\n"
    "  gl_Position = pica_out(vec4(dot(c[86], r15), dot(c[87], r15), dot(c[88], r15), dot(c[89], r15)));\n"
    /* The original four vertices are exactly +/-0.5 in local XY.
       This pass only composites and clears the stencil. Retain every
       other varying and the authored fragment pipeline. */
    "  if (dvr_shadow_receiver != 0) gl_Position = vec4(2.0*p.xy, 0.0, 1.0);\n"
    "  v_view = -r15.xyz;\n"
    "  v_normal = hasN ? r14 : vec3(0.0, 0.0, 1.0);\n"
    "  v_tangent = (hasN && hasT) ? r13 : vec3(0.0);\n"
    /* colour */
    "  bool hasC = c[7].w != 0.0; vec4 vc = c[7].w * v3; lit = false;\n"
    "#if H3D_LIGHT == 1\n"
    "  r9 = c[21];\n"
    "  if (hasC) { if (B(7)) r9.w *= vc.w; r9.xyz = c[20].w * vc.xyz; }\n"
    "#else\n"
    "  r9 = vec4(0.0, 0.0, 0.0, c[21].w);\n"
    "  if (hasC) { if (B(7)) r9.w *= vc.w; r9.xyz = c[20].w * vc.xyz; lit = true; }\n"
    "#if H3D_LIGHT == 2\n"
    "  hemi();\n"
    "#else\n"
    "  if (B(12)) vertex_lights();\n"
    "  if (B(5)) hemi();\n"
    "  if (!lit) r9 = c[21];\n"
    "#endif\n"
    "#endif\n"
    "  v_color = max(r9, 0.0);\n"
    /* texture coordinates */
    "  v_tc0 = vec4(0.0); v_tc1 = vec2(0.0); v_tc2 = vec2(0.0);\n"
    "#if H3D_PROG <= 2\n"
    "  {\n"
    "    float map = c[10].x; vec4 o;\n"
    "    if (B(9)) {\n"
    "      vec4 r6 = vec4(uv_src(map), 1.0, 1.0);\n"
    "      o = vec4(dot(c[11].xywz, r6), dot(c[12].xywz, r6), 0.0, 0.0);\n"
    "    } else if (map != 3.0 && map != 4.0) {\n"
    "      vec3 q = vec3(dot(c[11], r10), dot(c[12], r10), dot(c[13], r10));\n"
    "      o = vec4(q.xy + c[19].xy * q.z, q.z, 0.0);\n"
    "    } else if (map == 3.0) {\n"
    "      vec3 r6 = reflection().xyz;\n"
    "      o = vec4(dot(c[11].xyz, r6), dot(c[12].xyz, r6), dot(c[13].xyz, r6), 0.0);\n"
    "    } else {\n"
    "      vec4 r6 = sphere();\n"
    "      o = vec4(dot(c[11], r6), dot(c[12], r6), 0.0, 0.0);\n"
    "    }\n"
    "    v_tc0 = vec4(o.xy, o.z, o.z);\n"
    "  }\n"
    "#endif\n"
    "#if H3D_PROG <= 1\n"
    "  {\n"
    "    float map = c[10].y;\n"
    "    if (B(10)) {\n"
    "      vec4 r6 = vec4(uv_src(map), 1.0, 1.0);\n"
    "      v_tc1 = vec2(dot(c[14].xywz, r6), dot(c[15].xywz, r6));\n"
    "    } else if (B(13)) {\n"
    "      if (map != 3.0 && map != 4.0) {\n"
    "        vec3 q = vec3(dot(c[14], r10), dot(c[15], r10), dot(c[16], r10));\n"
    "        v_tc1 = q.xy / q.z + c[19].zw;\n"
    "      } else {\n"
    "        vec4 r6 = sphere();\n"
    "        v_tc1 = vec2(dot(c[14], r6), dot(c[15], r6));\n"
    "      }\n"
    "    }\n"
    "  }\n"
    "#endif\n"
    "#if H3D_PROG == 0\n"
    "  {\n"
    "    float map = c[10].z;\n"
    "    if (B(11)) {\n"
    "      vec4 r6 = vec4(uv_src(map), 1.0, 1.0);\n"
    "      v_tc2 = vec2(dot(c[17].xywz, r6), dot(c[18].xywz, r6));\n"
    "    } else if (B(14)) {\n"
    "      vec4 r6 = sphere();\n"
    "      v_tc2 = vec2(dot(c[17], r6), dot(c[18], r6));\n"
    "    }\n"
    "  }\n"
    "#endif\n"
    "}\n";

void h3d_variant_defines(int variant, char *buf, size_t n) {
    static int fv = -1; /* experiment: ALBW_H3D_FLIPV=1 flips the v of the model texture coordinates */
    if (fv < 0) fv = getenv("ALBW_H3D_FLIPV") != NULL;
    snprintf(buf, n, "#define H3D_SKIN %d\n#define H3D_LIGHT %d\n#define H3D_PROG %d\n%s", variant & 7,
             (variant >> 3) & 3, (variant >> 5) & 3, fv ? "#define H3D_FLIPV 1\n" : "");
}

int h3d_variant_of_name(const char *name) {
    if (!name || name[0] < '0' || name[0] > '3' || name[1] != '@' || strncmp(name + 2, "DefaultShader", 13))
        return -1;
    int prog = name[0] - '0', skin = H3D_SKIN_ANY, light = H3D_LIGHT_ANY;
    for (const char *s = name + 15; *s == '-'; s += 3) {
        if (!strncmp(s, "-rs", 3)) skin = H3D_SKIN_RS;
        else if (!strncmp(s, "-ss", 3)) skin = H3D_SKIN_SS;
        else if (!strncmp(s, "-s2", 3)) skin = H3D_SKIN_S2;
        else if (!strncmp(s, "-u2", 3)) skin = H3D_SKIN_U2;
        else if (!strncmp(s, "-nl", 3)) light = H3D_LIGHT_NL;
        else if (!strncmp(s, "-hs", 3)) light = H3D_LIGHT_HS;
        else return -1;
    }
    return H3D_VARIANT(skin, light, prog);
}

/* ================================================================== registry */

typedef struct {
    uintptr_t addr;
    uint32_t bytes;
    int n;
    ROp *ops;
} Blob;   /* layout kept: the table lives in pmem, which save states restore by value */



typedef struct {
    uintptr_t addr;
    uint32_t count;
    uint8_t u16;
    unsigned ibo;
    uint32_t min_index,max_index;
    uint64_t generation;
    int dirty;
    uint8_t *shadow;   /* frame interpolation: the bytes of the last upload (NULL: none) */
} Ibuf;

/* Frame interpolation: immutable host copies of the bytes each canonical GL vertex / index buffer was last
 * specified with, taken at upload (ibuf_upload / vtx_upload, under g_mx) while interpolation is enabled. A
 * captured extension draw copies its vertices / indices from these - exactly what the GPU draws - never from
 * live game memory, which the CPU may rewrite without dirtying a static layout. The vertex copies live in a
 * side table keyed by the H3dVtx (its size is fixed: layouts are in pmem, restored byte for byte by save
 * states); entries are freed when the layout's memory is forgotten / re-uploaded / reset. */
typedef struct {
    const H3dVtx *v;
    uint8_t *bytes;           /* the GL buffer's contents: buffer k at off[k] */
    size_t total;
    size_t off[H3D_MAX_VBUF];
    uint32_t verts;
    uint64_t generation;
} VtxShadow;

#if !defined(PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP) && defined(PTHREAD_RECURSIVE_MUTEX_INITIALIZER)
#define PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP PTHREAD_RECURSIVE_MUTEX_INITIALIZER   /* macOS host tests */
#endif
static pthread_mutex_t g_mx = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;
static Blob *g_blob; static size_t g_nblob, g_capblob;     /* open addressing on addr */
static H3dVtx **g_vtx; static size_t g_nvtx, g_capvtx;
static Ibuf **g_ib; static size_t g_nib, g_capib;   /* all index buffers */
static Ibuf **g_ibh; static size_t g_capibh;         /* open-addressing index on (addr, count) */
static H3dVtx *g_cur;
static int g_cur_dvr_foliage; /* scoped to the currently selected vertex layout */
static int g_mat_variant = H3D_VARIANT(H3D_SKIN_ANY, H3D_LIGHT_NL, 0); /* last material's shader */
static H3dStats g_st;
static VtxShadow *g_vsh; static size_t g_capvsh, g_nvsh;   /* open addressing on the H3dVtx pointer */
static uint64_t g_upload_generation; /* process lifetime; never reset on load */

/* Host-only index of live decode keys by guest address. Hash slots move on
 * rehash/deletion and the pmem arena can be restored, so never retain Blob
 * pointers here. A conservative maximum span includes keys starting before
 * the requested interval; the original exact overlap predicate is final. */
#define BLOB_REGION_SHIFT 18u
#define BLOB_REGION_COUNT (1u << (32u - BLOB_REGION_SHIFT))
typedef struct { uintptr_t *key; size_t n, cap; } BlobRegion;
static BlobRegion g_blob_region[BLOB_REGION_COUNT];
static uint32_t g_blob_max_span;
static size_t g_blob_wide;
#ifdef ALBW_TEST_HOOKS
static size_t g_blob_forget_visits;
size_t h3d_debug_blob_forget_visits(void) { return g_blob_forget_visits; }
#define BLOB_VISIT() (++g_blob_forget_visits)
#else
#define BLOB_VISIT() ((void)0)
#endif

static void *xrealloc(void *p, size_t n) {
    void *q = realloc(p, n ? n : 1);
    if (!q) { fprintf(stderr, "h3d: out of memory\n"); abort(); }
    return q;
}

static int blob_guest_key(uintptr_t key) {
#if UINTPTR_MAX > UINT32_MAX
    return key <= UINT32_MAX;
#else
    (void)key;
    return 1;
#endif
}

static void blob_region_note_span(uint32_t bytes) {
    uint32_t n = bytes ? bytes : 1;
    if (n > g_blob_max_span) g_blob_max_span = n;
}

static void blob_region_add(uintptr_t key, uint32_t bytes) {
    blob_region_note_span(bytes);
    if (!blob_guest_key(key)) { ++g_blob_wide; return; }
    BlobRegion *r = &g_blob_region[key >> BLOB_REGION_SHIFT];
    if (r->n == r->cap) {
        r->cap = r->cap ? r->cap * 2 : 16;
        r->key = xrealloc(r->key, r->cap * sizeof *r->key);
    }
    r->key[r->n++] = key;
}

static void blob_region_remove_at(BlobRegion *r, size_t i) {
    r->key[i] = r->key[--r->n];
    if (!r->n) { free(r->key); *r = (BlobRegion){0}; }
}

static void blob_region_remove(uintptr_t key) {
    if (!blob_guest_key(key)) { --g_blob_wide; return; }
    BlobRegion *r = &g_blob_region[key >> BLOB_REGION_SHIFT];
    for (size_t i = 0; i < r->n; ++i)
        if (r->key[i] == key) { blob_region_remove_at(r, i); return; }
    fprintf(stderr, "h3d: missing live blob region key\n");
    abort();
}

static void blob_region_rebuild(void) {
    for (size_t i = 0; i < BLOB_REGION_COUNT; ++i) {
        free(g_blob_region[i].key);
        g_blob_region[i] = (BlobRegion){0};
    }
    g_blob_max_span = 0;
    g_blob_wide = 0;
    for (size_t i = 0; i < g_capblob; ++i)
        if (g_blob[i].addr) blob_region_add(g_blob[i].addr, g_blob[i].bytes);
}

/* The registry the recorded ops point into (vertex layouts, blob ops) lives in the fixed arena
 * (runtime/pmem.c, persistent save states); weak: tests and tools without it use the C heap. */
extern void *pmem_calloc(size_t a, size_t b) __attribute__((weak));
extern void *pmem_realloc(void *p, size_t n) __attribute__((weak));
extern void pmem_free(void *p) __attribute__((weak));
static void *pc(size_t a, size_t b) {
    void *p = pmem_calloc ? pmem_calloc(a ? a : 1, b) : calloc(a ? a : 1, b);
    if (!p) { fprintf(stderr, "h3d: out of memory\n"); abort(); }
    return p;
}
static void *pr(void *p, size_t n) {
    void *q = pmem_realloc ? pmem_realloc(p, n ? n : 1) : realloc(p, n ? n : 1);
    if (!q) { fprintf(stderr, "h3d: out of memory\n"); abort(); }
    return q;
}
static void pf(void *p) { if (pmem_free) pmem_free(p); else free(p); }

static size_t bhash(uintptr_t a, size_t cap) { return (size_t)((a >> 2) * 2654435761u) & (cap - 1); }

static void blob_rehash(size_t cap) {
    Blob *old = g_blob;
    size_t oldcap = g_capblob;
    g_blob = pc(cap, sizeof *g_blob);
    g_capblob = cap;
    for (size_t i = 0; i < oldcap; i++) {
        if (!old[i].addr) continue;
        size_t h = bhash(old[i].addr, cap);
        while (g_blob[h].addr) h = (h + 1) & (cap - 1);
        g_blob[h] = old[i];
    }
    pf(old);
}

static Blob *blob_find(uintptr_t addr) {
    if (!g_capblob || !addr) return NULL;
    for (size_t h = bhash(addr, g_capblob);; h = (h + 1) & (g_capblob - 1)) {
        if (!g_blob[h].addr) return NULL;
        if (g_blob[h].addr == addr) return &g_blob[h];
    }
}

/* Host-only, bounded exact registration stamps. They never enter PMEM or
 * the save format. All changes are under the original blob registry lock.
 * A direct-map collision loses reuse, not correctness. */
enum { DVR_BLOB_STAMPS=16384 };
typedef struct { uintptr_t addr; uint64_t revision; } DvrBlobStamp;
static DvrBlobStamp *g_dvr_blob_stamps;
static uint64_t g_dvr_blob_serial;
static size_t dvr_blob_slot(uintptr_t addr) { return bhash(addr,DVR_BLOB_STAMPS); }
static void dvr_blob_changed(uintptr_t addr) {
    if (g_dvr_blob_stamps) {
        DvrBlobStamp *s=&g_dvr_blob_stamps[dvr_blob_slot(addr)];
        if (s->addr==addr) *s=(DvrBlobStamp){0};
    }
}
static uint64_t dvr_blob_revision(uintptr_t addr) {
    if (!g_dvr_blob_stamps) g_dvr_blob_stamps=calloc(DVR_BLOB_STAMPS,sizeof *g_dvr_blob_stamps);
    if (!g_dvr_blob_stamps || g_dvr_blob_serial==UINT64_MAX) return 0;
    DvrBlobStamp *s=&g_dvr_blob_stamps[dvr_blob_slot(addr)];
    if (s->addr!=addr) *s=(DvrBlobStamp){addr,++g_dvr_blob_serial};
    return s->revision;
}

/* The region entry is already removed. Backward-shift deletion preserves
 * each survivor's probe chain, including wraparound, without a table rebuild. */
static void blob_erase_repair(Blob *b) {
    size_t mask = g_capblob - 1, hole = (size_t)(b - g_blob);
    dvr_blob_changed(b->addr);
    pf(b->ops);
    --g_nblob;
    for (size_t j = (hole + 1) & mask; g_blob[j].addr; j = (j + 1) & mask) {
        size_t home = bhash(g_blob[j].addr, g_capblob);
        if (((j - home) & mask) >= ((j - hole) & mask)) {
            g_blob[hole] = g_blob[j];
            hole = j;
        }
    }
    g_blob[hole] = (Blob){0};
}

void h3d_blob_drop(uintptr_t addr) {   /* remove a decode: CALLs then run the words in place */
    pthread_mutex_lock(&g_mx);
    Blob *b = blob_find(addr);
    if (b) {
        interp_notify_inval();   /* an existing decode goes (inside g_mx, before it is observable) */
        blob_region_remove(addr);
        blob_erase_repair(b);
    }
    pthread_mutex_unlock(&g_mx);
}
int h3d_blob_known(uintptr_t addr) {
    pthread_mutex_lock(&g_mx);
    int k = blob_find(addr) != NULL;
    pthread_mutex_unlock(&g_mx);
    return k;
}
/* Diagnostic only: copy the final decoded texture-address op for this unit
 * under the same lock used by CALL execution. Never retain a cache pointer. */
int dvr_tree_texture_snapshot(uintptr_t addr, unsigned unit, uint32_t out[3]) {
    int count = 0;
    out[0] = out[1] = out[2] = 0;
    pthread_mutex_lock(&g_mx);
    Blob *b = blob_find(addr);
    for (int i = 0; b && i < b->n; ++i) {
        const ROp *op = b->ops + i;
        if(op->type==ROP_CALL){count=-2;break;}
        if (op->type != ROP_EXT || op->u.ext.kind != H3D_TEXADDR || op->unit != unit) continue;
        out[0] = op->u.ext.a;
        out[1] = op->u.ext.b;
        out[2] = op->u.ext.c;
        ++count;
    }
    if (!b) count = -1;
    pthread_mutex_unlock(&g_mx);
    return count;
}
/* Match the renderer's CALL precedence: the cache wins when present;
 * otherwise only valid native marker ops execute. Do not freshly decode
 * raw words, since that would describe state the renderer may ignore. */
int dvr_tree_texture_payload(uintptr_t addr, uint32_t words, unsigned unit, uint32_t out[3], int *kind) {
    int n=dvr_tree_texture_snapshot(addr,unit,out);
    if(n!=-1){*kind=1;return n;}
    extern int dvr_tree_marker_texture_snapshot(uintptr_t,uint32_t,unsigned,uint32_t[3]);
    *kind=2;
    return dvr_tree_marker_texture_snapshot(addr,words,unit,out);
}
void h3d_blob_set(uintptr_t addr, uint32_t bytes, const ROp *ops, int n) {
    if (!addr) return;
    h3d_init();
    pthread_mutex_lock(&g_mx);
    if ((g_nblob + 1) * 2 > g_capblob) blob_rehash(g_capblob ? g_capblob * 2 : 4096);
    Blob *b = blob_find(addr);
    if (!b) {
        size_t h = bhash(addr, g_capblob);
        while (g_blob[h].addr) h = (h + 1) & (g_capblob - 1);
        b = &g_blob[h];
        b->addr = addr;
        blob_region_add(addr, bytes);
        g_nblob++;
        g_st.blobs++;
    } else {
        /* the same decode again changes nothing; a different one replaces ops retained frames may name */
        if (b->bytes == bytes && b->n == n && (!n || !memcmp(b->ops, ops, sizeof *ops * (size_t)n))) {
            pthread_mutex_unlock(&g_mx);
            return;
        }
        interp_notify_inval();   /* inside g_mx, before the new ops are observable */
        pf(b->ops);
        blob_region_note_span(bytes);
    }
    b->bytes = bytes;
    dvr_blob_changed(addr);
    b->n = n;
    b->ops = n ? pc((size_t)n, sizeof *ops) : NULL;
    if (n) memcpy(b->ops, ops, sizeof *ops * (size_t)n);
    pthread_mutex_unlock(&g_mx);
}

/* the decoded blob whose words contain game address a (linear search: rare callers cache it) */
int h3d_blob_containing(uintptr_t a, uintptr_t *start, uint32_t *bytes) {
    int found = 0;
    pthread_mutex_lock(&g_mx);
    for (size_t i = 0; i < g_capblob; i++)
        if (g_blob[i].addr && a >= g_blob[i].addr && a < g_blob[i].addr + g_blob[i].bytes) {
            *start = g_blob[i].addr; *bytes = g_blob[i].bytes; found = 1; break;
        }
    pthread_mutex_unlock(&g_mx);
    return found;
}
/* replace the texture-unit op (H3D_TEXADDR) of one unit in a decoded blob; returns ops replaced */
int h3d_blob_set_texaddr(uintptr_t blob, const ROp *texop) {
    int n = 0;
    pthread_mutex_lock(&g_mx);
    Blob *b = blob_find(blob);
    int changed = 0;
    for (int i = 0; b && i < b->n; i++)
        if (b->ops[i].type == ROP_EXT && b->ops[i].u.ext.kind == H3D_TEXADDR && b->ops[i].unit == texop->unit) {
            changed |= memcmp(&b->ops[i], texop, sizeof *texop) != 0;
            b->ops[i] = *texop;
            n++;
        }
    if (changed) {
        dvr_blob_changed(blob);
        interp_notify_inval();   /* inside g_mx: an op retained frames may name changed */
    }
    pthread_mutex_unlock(&g_mx);
    return n;
}

H3dVtx *h3d_vtx_new(void) {
    H3dVtx *v = pc(1, sizeof *v);
    pthread_mutex_lock(&g_mx);
    if (g_nvtx == g_capvtx) { g_capvtx = g_capvtx ? g_capvtx * 2 : 256; g_vtx = pr(g_vtx, g_capvtx * sizeof *g_vtx); }
    g_vtx[g_nvtx++] = v;
    pthread_mutex_unlock(&g_mx);
    return v;
}

static void vsh_drop(const H3dVtx *v);
static void ib_shadow_drop(Ibuf *b) { free(b->shadow); b->shadow = NULL; b->generation=0; }

/* [a, a + n) (n 0: the address alone) overlaps [lo, hi); overflow-safe */
static __attribute__((noinline)) int h3d_span_hits(uintptr_t a, uint64_t n, uintptr_t lo, uintptr_t hi) {
    uint64_t e = (uint64_t)a + (n ? n : 1);
    return (uint64_t)a < (uint64_t)hi && e > (uint64_t)lo;
}
/* the game memory a vertex layout's GL buffer was / will be filled from (ext_mem's extent) */
static __attribute__((noinline)) int h3d_vtx_hits(const H3dVtx *v, uintptr_t lo, uintptr_t hi) {
    if (v->addr && h3d_span_hits(v->addr, (uint64_t)v->verts * v->stride, lo, hi)) return 1;
    for (int k = 1; h3d_vtx_ext(v) && k < v->nbuffers && k < H3D_MAX_VBUF; k++)
        if (v->baddr[k] && h3d_span_hits(v->baddr[k], (uint64_t)v->verts * v->bstride[k], lo, hi)) return 1;
    return 0;
}

/* Very broad queries or non-guest-width host keys retain the bulk path. */
static int blob_forget_linear(uintptr_t lo, uintptr_t hi) {
    int hit = 0;
    for (size_t i = 0; i < g_capblob; ++i) {
        Blob *b = &g_blob[i];
        if (!b->addr) continue;
        BLOB_VISIT();
        if (!h3d_span_hits(b->addr, b->bytes, lo, hi)) continue;
        dvr_blob_changed(b->addr);
        pf(b->ops);
        *b = (Blob){0};
        --g_nblob;
        hit = 1;
    }
    if (hit) {
        blob_rehash(g_capblob);
        blob_region_rebuild();
    }
    return hit;
}

static int blob_forget(uintptr_t lo, uintptr_t hi) {
#ifdef ALBW_TEST_HOOKS
    g_blob_forget_visits = 0;
#endif
    if (!g_nblob) return 0;
    if (g_blob_wide || !blob_guest_key(lo) || !blob_guest_key(hi))
        return blob_forget_linear(lo, hi);
    uint64_t back = (uint64_t)g_blob_max_span - 1;
    size_t first = (size_t)(((uint64_t)lo > back ? (uint64_t)lo - back : 0) >> BLOB_REGION_SHIFT);
    size_t last = (hi - 1) >> BLOB_REGION_SHIFT;
    if (last - first + 1 > g_nblob) return blob_forget_linear(lo, hi);
    size_t candidates = 0;
    for (size_t i = first; i <= last; ++i) candidates += g_blob_region[i].n;
    /* One bulk rehash for dense destruction; small reloads need neither a
     * full scan nor a rehash. The candidate bound is purely a cost choice. */
    if (candidates > 512 && candidates > g_nblob / 4)
        return blob_forget_linear(lo, hi);
    int hit = 0;
    for (size_t i = first; i <= last; ++i) {
        BlobRegion *r = &g_blob_region[i];
        for (size_t j = 0; j < r->n;) {
            Blob *b = blob_find(r->key[j]);
            if (!b) { fprintf(stderr, "h3d: stale live blob region key\n"); abort(); }
            BLOB_VISIT();
            if (!h3d_span_hits(b->addr, b->bytes, lo, hi)) { ++j; continue; }
            blob_region_remove_at(r, j);
            blob_erase_repair(b);
            hit = 1;
        }
    }
    return hit;
}

/* A file unloaded / reloaded. Every entry whose memory OVERLAPS [lo, hi) goes - a blob decode, a vertex layout or
 * an index buffer that starts before the range but extends into it as well as one starting inside it - and the
 * interpolation invalidation is bumped only when one did, inside g_mx, before the change is observable (never
 * under the render lock: lock-free). */
void h3d_forget_range(uintptr_t lo, uintptr_t hi) {
    if (hi <= lo) return;
    pthread_mutex_lock(&g_mx);
    int hit = blob_forget(lo, hi);
    /* vertex layouts and GL buffers of that memory are re-uploaded on their next use (they may be
       referenced by pooled ops, so the objects themselves stay); their upload copies go */
    for (size_t i = 0; i < g_nvtx; i++)
        if (h3d_vtx_hits(g_vtx[i], lo, hi)) { g_vtx[i]->dirty = 1; vsh_drop(g_vtx[i]); hit = 1; }
    for (size_t i = 0; i < g_nib; i++)
        if (g_ib[i]->addr && h3d_span_hits(g_ib[i]->addr, (uint64_t)g_ib[i]->count << g_ib[i]->u16, lo, hi)) {
            g_ib[i]->dirty = 1; ib_shadow_drop(g_ib[i]); hit = 1;
        }
    if (hit) interp_notify_inval();
    pthread_mutex_unlock(&g_mx);
}

H3dStats h3d_stats(void) { return g_st; }

/* save states: the registry statics (the objects are in the fixed arena, saved by savestate.c) */
typedef struct {
    Blob *blob; size_t nblob, capblob;
    H3dVtx **vtx; size_t nvtx, capvtx;
    int mat_variant;
    H3dStats st;
} H3dSsState;
size_t h3d_ss_state(void *buf, size_t n, int restore) {
    if (!buf) return sizeof(H3dSsState);
    if (n != sizeof(H3dSsState)) return 0;
    H3dSsState *x = buf;
    pthread_mutex_lock(&g_mx);
    if (!restore) {
        *x = (H3dSsState){g_blob, g_nblob, g_capblob, g_vtx, g_nvtx, g_capvtx, g_mat_variant, g_st};
    } else {
        g_blob = x->blob; g_nblob = x->nblob; g_capblob = x->capblob;
        if (g_dvr_blob_stamps) memset(g_dvr_blob_stamps,0,DVR_BLOB_STAMPS*sizeof *g_dvr_blob_stamps);
        if (dvr_native_resource_observing()) dvr_native_discontinuity();
        blob_region_rebuild(); /* pmem bytes were restored before this call */
        g_vtx = x->vtx; g_nvtx = x->nvtx; g_capvtx = x->capvtx;
        g_mat_variant = x->mat_variant;
        g_st = x->st;
        g_cur = NULL;
        g_cur_dvr_foliage = 0;
        for (size_t i = 0; i < g_capvsh; i++) { free(g_vsh[i].bytes); g_vsh[i] = (VtxShadow){0}; }   /* upload copies */
        g_nvsh = 0;
        for (size_t i = 0; i < g_nib; i++) ib_shadow_drop(g_ib[i]);
        for (size_t i = 0; i < g_nvtx; i++) {   /* GL names of the saving run: made again on use */
            g_vtx[i]->vbo = g_vtx[i]->vao = 0;
            g_vtx[i]->verts = 0;
            g_vtx[i]->dirty = 1;
        }
        g_nib = 0;                                /* index buffers: GL caches, rebuilt on use */
        if (g_ibh) memset(g_ibh, 0, g_capibh * sizeof *g_ibh);
    }
    pthread_mutex_unlock(&g_mx);
    return sizeof(H3dSsState);
}

/* ================================================================== GL side */

#define GL_TRIANGLE_FAN_ 0x0006
#define GL_BYTE_ 0x1400
#define GL_SHORT_ 0x1402
static void (GLPCS *pVertexAttrib4f)(GLuint, GLfloat, GLfloat, GLfloat, GLfloat);
static void (GLPCS *pDisableVertexAttribArray)(GLuint);

static int gl_ok(void) {
    if (pVertexAttrib4f) return 1;
    pVertexAttrib4f = (void (GLPCS *)(GLuint, GLfloat, GLfloat, GLfloat, GLfloat))SDL_GL_GetProcAddress("glVertexAttrib4f");
    pDisableVertexAttribArray = (void (GLPCS *)(GLuint))SDL_GL_GetProcAddress("glDisableVertexAttribArray");
    return pVertexAttrib4f && pDisableVertexAttribArray;
}

static const GLenum ATYPE[4] = {GL_BYTE_, GL_UNSIGNED_BYTE, GL_SHORT_, GL_FLOAT};
static const GLenum PRIM[3] = {GL_TRIANGLES, GL_TRIANGLE_STRIP, GL_TRIANGLE_FAN_};

/* Sample native and extended fog GPU cost separately. The queries are
 * consumed only after GL reports availability; no synchronous readback,
 * no visual/material/projection changes, and at most two eye passes
 * sampled every 120 game frames. */
typedef struct { GLuint q[2]; long frame; unsigned pending,extended; uint64_t cpu_ns; } DvrFogTimer;
static DvrFogTimer dvr_fog_timers[8];
static SDL_GLContext dvr_fog_context;
static void (GLPCS *dvr_ft_gen)(GLsizei,GLuint*);
static void (GLPCS *dvr_ft_begin)(GLenum,GLuint);
static void (GLPCS *dvr_ft_end)(GLenum);
static void (GLPCS *dvr_ft_ready)(GLuint,GLenum,GLuint*);
static void (GLPCS *dvr_ft_result)(GLuint,GLenum,uint64_t*);
static DvrFogTimer *dvr_fog_timing_begin(unsigned flags,int probe){
    static int enabled=-1;
    if(enabled<0)enabled=getenv("ALBW_DVR_FOG_TIMING")!=NULL;
    if(!enabled||!(flags&12u)||probe)return NULL;
    SDL_GLContext ctx=SDL_GL_GetCurrentContext();
    if(!ctx)return NULL;
    if(dvr_fog_context!=ctx){
        dvr_fog_context=ctx;memset(dvr_fog_timers,0,sizeof dvr_fog_timers);
        dvr_ft_gen=(void*)SDL_GL_GetProcAddress("glGenQueries");
        dvr_ft_begin=(void*)SDL_GL_GetProcAddress("glBeginQuery");
        dvr_ft_end=(void*)SDL_GL_GetProcAddress("glEndQuery");
        dvr_ft_ready=(void*)SDL_GL_GetProcAddress("glGetQueryObjectuiv");
        dvr_ft_result=(void*)SDL_GL_GetProcAddress("glGetQueryObjectui64v");
    }
    if(!dvr_ft_gen||!dvr_ft_begin||!dvr_ft_end||!dvr_ft_ready||!dvr_ft_result)return NULL;
    DvrFogTimer *free_slot=NULL;
    for(unsigned i=0;i<8;i++){
        DvrFogTimer *t=dvr_fog_timers+i;
        if(t->pending){
            GLuint a=0,b=0;
            dvr_ft_ready(t->q[0],0x8867,&a);
            dvr_ft_ready(t->q[1],0x8867,&b);
            if(a&&b){
                uint64_t n=0,e=0;
                dvr_ft_result(t->q[0],0x8866,&n);
                dvr_ft_result(t->q[1],0x8866,&e);
                fprintf(stderr,"DVR_FOG_COST: f=%ld extended=%u native_gpu_ms=%.4f extension_gpu_ms=%.4f extension_cpu_ms=%.4f\n",
                        t->frame,t->extended,n/1e6,e/1e6,t->cpu_ns/1e6);
                t->pending=0;
            }
        }
        if(!t->pending&&!free_slot)free_slot=t;
    }
    extern long g_plat_frames;
    static long sampled_frame=-1;
    static unsigned sampled_count;
    if(sampled_frame!=g_plat_frames){sampled_frame=g_plat_frames;sampled_count=0;}
    if(g_plat_frames%120||sampled_count>=2||!free_slot)return NULL;
    if(!free_slot->q[0])dvr_ft_gen(2,free_slot->q);
    if(!free_slot->q[0]||!free_slot->q[1])return NULL;
    free_slot->frame=g_plat_frames;sampled_count++;
    dvr_ft_begin(0x88bf,free_slot->q[0]); /* GL_TIME_ELAPSED */
    return free_slot;
}


/* Extend the verified rectangular *boundary* of the original fog mesh.
 * Draw the original indices and vertices first, unchanged. The additional
 * eight cells meet its boundary exactly, without covering its interior.
 * Extrapolate the existing vertex UVs (both animated texture matrices
 * remain untouched). Clamp extension altitude to the nearest original
 * edge: the native fog is tilted ~7.5 degrees, so coplanar expansion over
 * an entire course would lift its far edge tens of world units into the sky.
 * No view/headset transform enters this construction. */
static int dvr_fog_extend(const H3dVtx *v,const Ibuf *ib,const ROp *op){
    if(!render_dvr_fog_extension_allowed(op->flags))return 0;
    const char *name=(op->flags&4u)?"PEMorningFog":"PEForestFog";
    const H3dAttr *pa=NULL,*uv=NULL;
    unsigned nv=ib->max_index+1,st=v->stride;
    if(nv<4||nv>256||st<20||st>128||v->nbuffers>1)return 0;
    for(unsigned i=0;i<v->nattr&&i<12;i++){
        const H3dAttr *a=v->attr+i;
        if(a->reg==0)pa=a;
        if(a->reg==4)uv=a;
        if(!a->fixed&&a->reg>=12)return 0;
    }
    if(!pa||!uv||pa->fixed||uv->fixed||pa->type!=RATTR_FLOAT||uv->type!=RATTR_FLOAT||
       pa->comps!=3||uv->comps!=2||pa->offset+12>st||uv->offset+8>st)return 0;
    const unsigned char *src=(const unsigned char *)(uintptr_t)v->addr;
    float xyz[256][3],tc[256][2],lo[2]={1e20f,1e20f},hi[2]={-1e20f,-1e20f};
    for(unsigned i=0;i<nv;i++){
        memcpy(xyz[i],src+i*st+pa->offset,12);
        memcpy(tc[i],src+i*st+uv->offset,8);
        for(int j=0;j<3;j++)if(!isfinite(xyz[i][j]))return 0;
        for(int j=0;j<2;j++){
            if(!isfinite(tc[i][j]))return 0;
            lo[j]=fminf(lo[j],xyz[i][j]);hi[j]=fmaxf(hi[j],xyz[i][j]);
        }
    }
    float dx=hi[0]-lo[0],dy=hi[1]-lo[1];
    if(fabsf(dx-.1f)>1e-5f||fabsf(dy-.06f)>1e-5f)return 0;
    int corners[4]={-1,-1,-1,-1};
    for(unsigned i=0;i<nv;i++){
        int x=fabsf(xyz[i][0]-lo[0])<1e-6f?0:fabsf(xyz[i][0]-hi[0])<1e-6f?1:-1;
        int y=fabsf(xyz[i][1]-lo[1])<1e-6f?0:fabsf(xyz[i][1]-hi[1])<1e-6f?1:-1;
        if(x>=0&&y>=0)corners[x+2*y]=i;
    }
    for(int i=0;i<4;i++)if(corners[i]<0)return 0;
    int ref=corners[0];float z=xyz[ref][2],du[2],dv[2];
    for(int j=0;j<2;j++){du[j]=tc[corners[1]][j]-tc[ref][j];dv[j]=tc[corners[2]][j]-tc[ref][j];}
    /* The four corners and every original edge vertex must agree with a
     * planar rectangular boundary and affine UVs. Other attributes must
     * be constant there. Forest fog's curved interior stays untouched. */
    for(unsigned i=0;i<nv;i++){
        if(fabsf(xyz[i][0]-lo[0])>1e-6f&&fabsf(xyz[i][0]-hi[0])>1e-6f&&
           fabsf(xyz[i][1]-lo[1])>1e-6f&&fabsf(xyz[i][1]-hi[1])>1e-6f)continue;
        if(fabsf(xyz[i][2]-z)>1e-6f)return 0;
        float x=(xyz[i][0]-lo[0])/dx,y=(xyz[i][1]-lo[1])/dy;
        for(int j=0;j<2;j++)if(fabsf(tc[i][j]-(tc[ref][j]+du[j]*x+dv[j]*y))>2e-5f)return 0;
        for(unsigned j=0;j<v->nattr&&j<12;j++){
            const H3dAttr *a=v->attr+j;
            if(a==pa||a==uv||a->fixed)continue;
            unsigned bytes=a->comps*(a->type==RATTR_FLOAT?4:a->type==2?2:1);
            if(a->offset+bytes>st||memcmp(src+i*st+a->offset,src+ref*st+a->offset,bytes))return 0;
        }
    }
    const float *c=render_vs_floats(NULL),*m=c+25*4;
    float pos_scale=c[7*4],offset[3]={c[6*4],c[6*4+1],c[6*4+2]};
    double inv[12];
    if(!isfinite(pos_scale)||fabsf(pos_scale)<1e-6f||!dvr_inv34(m,inv))return 0;
    float bx=hypotf(m[0],m[8])*fabsf(pos_scale),by=hypotf(m[1],m[9])*fabsf(pos_scale);
    if(!isfinite(bx)||!isfinite(by)||bx*dx<.1f||by*dy<.1f)return 0;
    /* Cover the complete course, without changing the height/UVs of any
     * original vertex. This is world geometry, not a camera-space filter. */
    float ex=fmaxf(0,384.f/bx-dx*.5f),ey=fmaxf(0,384.f/by-dy*.5f);
    if(ex>dx*64||ey>dy*64)return 0;
    float gx[4]={lo[0]-ex,lo[0],hi[0],hi[0]+ex},gy[4]={lo[1]-ey,lo[1],hi[1],hi[1]+ey};
    unsigned char verts[16*128];
    float original_min=1e20f,original_max=-1e20f,extended_min=1e20f,extended_max=-1e20f;
    for(int j=0;j<4;j++)for(int i=0;i<4;i++){
        unsigned char *dst=verts+(j*4+i)*st;
        memcpy(dst,src+ref*st,st);
        float x=gx[i],y=gy[j],clx=fminf(hi[0],fmaxf(lo[0],x)),cly=fminf(hi[1],fmaxf(lo[1],y));
        float p[3]={x,y,z},t[2],u=(x-lo[0])/dx,w=(y-lo[1])/dy;
        double hdelta=(double)pos_scale*(m[4]*(clx-x)+m[5]*(cly-y));
        for(int k=0;k<3;k++)p[k]+=(float)(inv[k*4+1]*hdelta/pos_scale);
        for(int k=0;k<2;k++)t[k]=tc[ref][k]+du[k]*u+dv[k]*w;
        memcpy(dst+pa->offset,p,12);memcpy(dst+uv->offset,t,8);
        float h=m[7];
        for(int k=0;k<3;k++)h+=m[4+k]*(pos_scale*p[k]+offset[k]);
        if(!isfinite(h))return 0;
        extended_min=fminf(extended_min,h);extended_max=fmaxf(extended_max,h);
        if(i>0&&i<3&&j>0&&j<3){original_min=fminf(original_min,h);original_max=fmaxf(original_max,h);}
    }
    if(extended_min<original_min-.001f||extended_max>original_max+.001f)return 0;
    /* Derive triangle winding from the original indexed draw. */
    unsigned count=op->u.ext.b,primitive=op->u.ext.c%3;
    int winding=0;
    const unsigned char *idx=(const unsigned char *)ib->addr;
    for(unsigned i=0;i+2<count;i+=primitive==0?3:1){
        unsigned e[3]={primitive==2?0:i,i+1,i+2},q[3];
        if(primitive==1&&(i&1)){e[0]=i+1;e[1]=i;}
        for(int k=0;k<3;k++)q[k]=ib->u16?(unsigned)idx[2*e[k]]+256u*idx[2*e[k]+1]:idx[e[k]];
        if(q[0]>=nv||q[1]>=nv||q[2]>=nv)return 0;
        float d=(xyz[q[1]][0]-xyz[q[0]][0])*(xyz[q[2]][1]-xyz[q[0]][1])-
                (xyz[q[2]][0]-xyz[q[0]][0])*(xyz[q[1]][1]-xyz[q[0]][1]);
        if(fabsf(d)>1e-9f){winding=d>0?1:-1;break;}
    }
    if(!winding)return 0;
    uint16_t ix[48];unsigned ni=0;
    for(unsigned y=0;y<3;y++)for(unsigned x=0;x<3;x++){
        if(x==1&&y==1)continue;
        unsigned a=4*y+x,b=a+1,d=a+4,e=d+1;
        unsigned q[6]={a,b,d,b,e,d};
        for(unsigned j=0;j<6;j+=3){
            ix[ni++]=(uint16_t)q[j];ix[ni++]=(uint16_t)q[j+(winding>0?1:2)];
            ix[ni++]=(uint16_t)q[j+(winding>0?2:1)];
        }
    }
    static SDL_GLContext context;
    static GLuint vao,vbo,ebo;
    SDL_GLContext current=SDL_GL_GetCurrentContext();
    if(!current)return 0;
    if(context!=current||!vao){context=current;glGenVertexArrays(1,&vao);glGenBuffers(1,&vbo);glGenBuffers(1,&ebo);}
    if(!vao||!vbo||!ebo)return 0;
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER,vbo);
    glBufferData(GL_ARRAY_BUFFER,(GLsizeiptr)(16*st),verts,GL_STREAM_DRAW);
    for(GLuint r=0;r<12;r++)pDisableVertexAttribArray(r);
    for(unsigned j=0;j<v->nattr&&j<12;j++){
        const H3dAttr *a=v->attr+j;
        if(a->fixed||a->reg>=12)continue;
        glVertexAttribPointer(a->reg,a->comps,ATYPE[a->type&3],GL_FALSE,st,(const void *)(uintptr_t)a->offset);
        glEnableVertexAttribArray(a->reg);
    }
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,ebo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER,(GLsizeiptr)sizeof ix,ix,GL_STREAM_DRAW);
    if(interp_capturing()){
        InterpVSrc src={verts,st};
        InterpAttr at[RENDER_MAX_ATTRIBS];memset(at,0,sizeof at);
        for(unsigned r=0;r<RENDER_MAX_ATTRIBS;r++)at[r].k[3]=1.f;
        for(unsigned j=0;j<v->nattr;j++){
            const H3dAttr *a=v->attr+j;
            if(a->reg>=12||a->reg>=RENDER_MAX_ATTRIBS)continue;
            InterpAttr *d=at+a->reg;
            if(a->fixed){memcpy(d->k,a->value,sizeof d->k);d->enabled=0;continue;}
            d->enabled=1;d->count=a->comps;d->type=a->type&3;d->stride=st;d->offset=a->offset;
        }
        render_cap_ext_append(GL_TRIANGLES,ni,1,ix,&src,1,at);
    }
    glDrawElements(GL_TRIANGLES,(GLsizei)ni,GL_UNSIGNED_SHORT,0);
    glBindVertexArray(v->vao);glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,ib->ibo);
    glBindBuffer(GL_ARRAY_BUFFER,v->vbo);
    extern unsigned long g_render_draws;g_render_draws++;
    static unsigned reports[2];
    if(render_env(RENV_DVR_FOG_PROBE)&&reports[(op->flags&4u)?0:1]++<8)
        fprintf(stderr,"DVR_FOG_WORLD: name=%s original_vertices=%u extension_triangles=%u original_height=%.4f..%.4f extended_height=%.4f..%.4f original_mesh=unchanged projection=unchanged view=unchanged uv_density=preserved\n",
            name,nv,ni/3,original_min,original_max,extended_min,extended_max);
    return 1;
}


static size_t ihash(uintptr_t a, uint32_t n, size_t cap) { return (size_t)(((a >> 1) ^ n * 0x9E3779B1u) * 2654435761u) & (cap - 1); }

static void ib_index(Ibuf *b) {
    size_t h = ihash(b->addr, b->count, g_capibh);
    while (g_ibh[h]) h = (h + 1) & (g_capibh - 1);
    g_ibh[h] = b;
}

static Ibuf *ibuf_get(uintptr_t addr, uint32_t count, int u16) {
    if (g_capibh)
        for (size_t h = ihash(addr, count, g_capibh); g_ibh[h]; h = (h + 1) & (g_capibh - 1))
            if (g_ibh[h]->addr == addr && g_ibh[h]->count == count && g_ibh[h]->u16 == u16) return g_ibh[h];
    if (g_nib == g_capib) { g_capib = g_capib ? g_capib * 2 : 1024; g_ib = xrealloc(g_ib, g_capib * sizeof *g_ib); }
    Ibuf *b = calloc(1, sizeof *b);
    if (!b) abort();
    b->addr = addr; b->count = count; b->u16 = (uint8_t)u16; b->dirty = 1;
    g_ib[g_nib++] = b;
    if (g_nib * 2 > g_capibh) {
        free(g_ibh);
        g_capibh = g_capibh ? g_capibh * 2 : 2048;
        g_ibh = calloc(g_capibh, sizeof *g_ibh);
        if (!g_ibh) abort();
        for (size_t i = 0; i < g_nib; i++) ib_index(g_ib[i]);
    } else {
        ib_index(b);
    }
    return b;
}

/* ---- frame interpolation upload copies (under g_mx) */
static size_t vsh_hash(const H3dVtx *v, size_t cap) { return (size_t)(((uintptr_t)v >> 3) * 2654435761u) & (cap - 1); }
static VtxShadow *vsh_find(const H3dVtx *v) {
    if (!g_capvsh) return NULL;
    for (size_t h = vsh_hash(v, g_capvsh);; h = (h + 1) & (g_capvsh - 1)) {
        if (!g_vsh[h].v) return NULL;
        if (g_vsh[h].v == v) return &g_vsh[h];
    }
}
static void vsh_drop(const H3dVtx *v) {
    VtxShadow *e = vsh_find(v);
    if (!e) return;
    free(e->bytes);
    size_t cap = g_capvsh, h = (size_t)(e - g_vsh);
    *e = (VtxShadow){0};
    g_nvsh--;
    for (size_t j = (h + 1) & (cap - 1); g_vsh[j].v; j = (j + 1) & (cap - 1)) {   /* re-insert the cluster */
        VtxShadow x = g_vsh[j];
        g_vsh[j] = (VtxShadow){0};
        size_t k = vsh_hash(x.v, cap);
        while (g_vsh[k].v) k = (k + 1) & (cap - 1);
        g_vsh[k] = x;
    }
}
static VtxShadow *vsh_get(const H3dVtx *v) {
    VtxShadow *e = vsh_find(v);
    if (e) return e;
    if ((g_nvsh + 1) * 2 > g_capvsh) {
        VtxShadow *old = g_vsh;
        size_t ocap = g_capvsh;
        g_capvsh = ocap ? ocap * 2 : 256;
        g_vsh = calloc(g_capvsh, sizeof *g_vsh);
        if (!g_vsh) abort();
        for (size_t i = 0; i < ocap; i++) {
            if (!old[i].v) continue;
            size_t k = vsh_hash(old[i].v, g_capvsh);
            while (g_vsh[k].v) k = (k + 1) & (g_capvsh - 1);
            g_vsh[k] = old[i];
        }
        free(old);
    }
    size_t k = vsh_hash(v, g_capvsh);
    while (g_vsh[k].v) k = (k + 1) & (g_capvsh - 1);
    g_vsh[k].v = v;
    g_nvsh++;
    return &g_vsh[k];
}
/* host copies only while interpolation is on (otherwise nothing is captured and nothing is kept) */
static int shadow_on(void) { return interp_enabled(); }

static DvrCmdResourceBinding dvr_index_binding(const Ibuf *b,uintptr_t layout) {
    return (DvrCmdResourceBinding){.kind=DVR_CMD_RES_INDEX,.source=b->addr,
        .bytes=(uint64_t)b->count<<b->u16,
        .u.buffer={.layout=layout,.element_count=b->count,.stride=1u<<b->u16,.index_u16=b->u16}};
}
static DvrCmdResourceBinding dvr_vertex_binding(const H3dVtx *v,int nb,int k,uint32_t verts,size_t off) {
    uint32_t stride=nb>1?v->bstride[k]:v->stride;
    return (DvrCmdResourceBinding){.kind=DVR_CMD_RES_VERTEX,.source=nb>1?v->baddr[k]:v->addr,
        .bytes=(uint64_t)verts*stride,.u.buffer={.layout=(uintptr_t)v,.buffer=k,
        .element_count=verts,.stride=stride,.dst_offset=(uint32_t)off}};
}
static const void *dvr_vertex_upload(const H3dVtx *v,int nb,int k,uint32_t verts,size_t off,const void *src) {
    if (off>UINT32_MAX) { dvr_native_unproven(); return src; }
    DvrCmdResourceBinding b=dvr_vertex_binding(v,nb,k,verts,off);
    return dvr_native_cache_upload(&b,src,(uintptr_t)v,v->vbo,0);
}
static void dvr_layout_selected(const H3dVtx *v,int upload);
static void dvr_selected_geometry(const H3dVtx *v,const Ibuf *ib) {
    /* ib is the actual selected Ibuf, including index_addr's relocation
     * fallback. Never try to reconstruct it from a PICA index word. */
    if(dvr_native_closure_tracking())dvr_layout_selected(v,0);
    DvrCmdResourceBinding index=dvr_index_binding(ib,(uintptr_t)v);
    dvr_native_select_resource(&index,(uintptr_t)ib,0);
    int nb=h3d_vtx_ext(v)&&v->nbuffers>1?(v->nbuffers<H3D_MAX_VBUF?v->nbuffers:H3D_MAX_VBUF):1;
    size_t off=0;
    for (int k=0;k<nb;k++) {
        if (off>UINT32_MAX) { dvr_native_unproven(); return; }
        DvrCmdResourceBinding b=dvr_vertex_binding(v,nb,k,v->verts,off);
        if (!b.source || !b.bytes) { dvr_native_unproven(); return; }
        dvr_native_select_resource(&b,(uintptr_t)v,v->vbo);
        off+=(size_t)b.bytes;
    }
}
static void dvr_layout_selected(const H3dVtx *v,int upload) {
    if (!v || v->nattr>12) { dvr_native_unproven(); return; }
    DvrCmdH3dLayout l={.base=v->base,.addr=v->addr,.stride=v->stride,.nattr=v->nattr,.nbuffers=1};
    memcpy(l.attr,v->attr,v->nattr*sizeof v->attr[0]);
    if (h3d_vtx_ext(v)) {
        l.nbuffers=v->nbuffers; l.dynamic=v->dynamic;
        memcpy(l.baddr,v->baddr,sizeof l.baddr); memcpy(l.bstride,v->bstride,sizeof l.bstride);
    } else { l.baddr[0]=v->addr; l.bstride[0]=v->stride; }
    DvrCmdResourceBinding b={.kind=DVR_CMD_RES_H3D_LAYOUT,.source=(uintptr_t)v,.bytes=sizeof l};
    if(dvr_native_closure_tracking()) {
        /* Establish the exact layout at its VAO upload, not by copying
         * the potentially changed guest layout at each selection. */
        if(upload)(void)dvr_native_cache_upload(&b,&l,(uintptr_t)v,v->vao,1);
        else dvr_native_select_layout(&b,&l,(uintptr_t)v,v->vao);
    } else {
        (void)dvr_native_cache_upload(&b,&l,(uintptr_t)v,0,1);
        dvr_native_select_resource(&b,(uintptr_t)v,0);
    }
}

static void ibuf_upload(Ibuf *b) {
    const uint8_t *src = (const uint8_t *)b->addr;
    size_t n = (size_t)b->count << b->u16;
    ib_shadow_drop(b);
    if (shadow_on()) {   /* the exact bytes the GL buffer gets */
        b->shadow = malloc(n ? n : 1);
        if (!b->shadow) abort();
        memcpy(b->shadow, src, n);
        src = b->shadow;
    }
    if (dvr_native_resource_observing()) {
        DvrCmdResourceBinding binding=dvr_index_binding(b,0);
        /* Ibuf is a stable host object, not a PMEM or GL name. State
         * restore withdraws all resource ownership before reuse. Both
         * extrema and GL receive this exact immutable upload source. */
        src=dvr_native_cache_upload(&binding,src,(uintptr_t)b,0,0);
    }
    /* Extrema describe the exact copied bytes passed to GL, not a separate
       scan of mutable guest memory before the snapshot. */
    uint32_t mx=0,mn=UINT32_MAX;
    for(uint32_t i=0;i<b->count;i++){
        uint32_t v=b->u16?(uint32_t)(src[2*i]|src[2*i+1]<<8):src[i];
        if(v>mx)mx=v;
        if(v<mn)mn=v;
    }
    b->min_index=mn;b->max_index=mx;
    int fresh = !b->ibo;
    if (fresh) glGenBuffers(1, &b->ibo);
    if (!b->ibo) { if(dvr_native_observing())dvr_native_unproven(); return; }   /* no name: never specify through whatever is bound (dirty: asked for again) */
    /* specified through GL_COPY_WRITE_BUFFER: GL_ELEMENT_ARRAY_BUFFER is VAO state, and binding / specifying it
       with VAO 0 is an error on desktop GL 3.3 core (draw() binds it inside the layout's VAO). GL_COPY_WRITE_BUFFER
       is not VAO state: the bound VAO is left alone, so render.c's VAO shadow stays true on every return here (a
       dropped draw never reaches render_draw_bind, which would invalidate it) */
    GLint prev_cw = 0;   /* context state: the binding found is put back (the upload leaves no trace in it) */
    glGetIntegerv(0x8F37 /* GL_COPY_WRITE_BUFFER (binding) */, &prev_cw);
    glBindBuffer(0x8F37 /* GL_COPY_WRITE_BUFFER */, b->ibo);
    if (fresh) {   /* a rejected first bind keeps prev_cw bound (another GL user's buffer): nothing is specified */
        GLint cur = 0;
        glGetIntegerv(0x8F37, &cur);
        if ((GLuint)cur != b->ibo) {
            glDeleteBuffers(1, &b->ibo);
            b->ibo = 0;
            if(dvr_native_observing())dvr_native_unproven();
            return;
        }
    }
    glBufferData(0x8F37, (GLsizeiptr)n, src, GL_STATIC_DRAW);
    if(b->shadow)b->generation=dvr_replay_range_next_generation(&g_upload_generation);
    glBindBuffer(0x8F37, (GLuint)prev_cw);
    b->dirty = 0;
    g_st.ibo_uploads++;
}

/* 0: nothing uploaded (no name, or a fresh name's first bind rejected), the draw is dropped and v stays dirty */
static int vtx_upload(H3dVtx *v, uint32_t verts) {
    int fresh_vao = !v->vao, fresh_vbo = !v->vbo;
    if (fresh_vao) glGenVertexArrays(1, &v->vao);
    if (fresh_vbo) glGenBuffers(1, &v->vbo);
    if (!v->vao || !v->vbo) { v->dirty = 1; return 0; }
    /* a fresh name's first bind is checked by a binding query before anything is written through it (GL keeps the
       previous binding when it rejects a bind: the data / attribute pointers would land in render.c's stream VBO or
       VAO). The buffer first: GL_ARRAY_BUFFER is not VAO state, so a rejected buffer leaves the bound VAO (and
       render.c's VAO shadow) as found; a rejected VAO bind leaves it too */
    glBindBuffer(GL_ARRAY_BUFFER, v->vbo);
    if (fresh_vbo) {
        GLint cur = 0;
        glGetIntegerv(0x8894 /* GL_ARRAY_BUFFER_BINDING */, &cur);
        if ((GLuint)cur != v->vbo) { glDeleteBuffers(1, &v->vbo); v->vbo = 0; v->dirty = 1; return 0; }
    }
    render_h3d_geometry_invalidate();
    glBindVertexArray(v->vao);
    if (fresh_vao) {
        GLint cur = 0;
        glGetIntegerv(0x85B5 /* GL_VERTEX_ARRAY_BINDING */, &cur);
        if ((GLuint)cur != v->vao) { v->vao = 0; v->dirty = 1; return 0; }   /* the name is dropped (gl.h has no glDeleteVertexArrays) and made again */
    }
    /* the game's vertex buffers, one after the other in the GL buffer (usually just one) */
    int nb = h3d_vtx_ext(v) && v->nbuffers > 1 ? (v->nbuffers < H3D_MAX_VBUF ? v->nbuffers : H3D_MAX_VBUF) : 1;
    int dyn = h3d_vtx_ext(v) && v->dynamic;
    size_t off[H3D_MAX_VBUF] = {0}, total = 0;
    for (int k = 0; k < nb; k++) {
        uint32_t st = nb > 1 ? v->bstride[k] : v->stride;
        off[k] = total;
        total += (size_t)verts * st;
    }
    VtxShadow *sh = NULL;
    vsh_drop(v);
    if (shadow_on()) {   /* one host copy of the whole GL buffer, uploaded from that copy */
        sh = vsh_get(v);
        sh->bytes = calloc(1, total ? total : 1);
        if (!sh->bytes) abort();
        sh->total = total;
        sh->verts = verts;
        memcpy(sh->off, off, sizeof sh->off);
        if (nb == 1) {
            memcpy(sh->bytes, (const void *)(uintptr_t)v->addr, total);
        } else {
            for (int k = 0; k < nb; k++)
                if (v->baddr[k] && v->bstride[k])
                    memcpy(sh->bytes + off[k], (const void *)(uintptr_t)v->baddr[k], (size_t)verts * v->bstride[k]);
        }
    }
    if (sh) {
        if (dvr_native_resource_observing()) for (int k=0;k<nb;k++)
            (void)dvr_vertex_upload(v,nb,k,verts,off[k],sh->bytes+off[k]);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)total, sh->bytes, dyn ? GL_STREAM_DRAW : GL_STATIC_DRAW);
        sh->generation=dvr_replay_range_next_generation(&g_upload_generation);
    } else if (nb == 1) {
        const void *src=(const void *)(uintptr_t)v->addr;
        if (dvr_native_resource_observing()) src=dvr_vertex_upload(v,nb,0,verts,0,src);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)total, src,
                     dyn ? GL_STREAM_DRAW : GL_STATIC_DRAW);
    } else {
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)total, NULL, dyn ? GL_STREAM_DRAW : GL_STATIC_DRAW);
        for (int k = 0; k < nb; k++)
            if (v->baddr[k] && v->bstride[k]) {
                const void *src=(const void *)(uintptr_t)v->baddr[k];
                if (dvr_native_resource_observing()) src=dvr_vertex_upload(v,nb,k,verts,off[k],src);
                glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)off[k], (GLsizeiptr)verts * v->bstride[k],
                                src);
            } else if (dvr_native_observing()) dvr_native_unproven();
    }
    for (GLuint r = 0; r < 12; r++) pDisableVertexAttribArray(r);
    for (int i = 0; i < v->nattr; i++) {
        const H3dAttr *a = &v->attr[i];
        if (a->fixed || a->reg >= 12) continue;
        int k = nb > 1 && a->buf < nb ? a->buf : 0;
        uint32_t st = nb > 1 ? v->bstride[k] : v->stride;
        /* PICA attributes are converted to float without normalisation; the program applies the
           IrScale factors (c7 / c8) itself */
        glVertexAttribPointer(a->reg, a->comps, ATYPE[a->type & 3], GL_FALSE, st,
                              (const void *)(uintptr_t)(off[k] + a->offset));
        glEnableVertexAttribArray(a->reg);
    }
    glBindVertexArray(0);
    v->verts = verts;
    v->dirty = 0;
    if(dvr_native_resource_observing()&&dvr_native_closure_tracking())dvr_layout_selected(v,1);
    g_st.vbo_uploads++;
    return 1;
}

/* Index buffer address of a draw: the PICA index word (0x227) holds a 28-bit offset from the
 * attribute base (0x200, here the VRAM start 0x1F000000) and the 16-bit flag in bit 31. On the 3DS
 * every buffer lies within 256 MB of that base; in the port the game heap can be anywhere in the
 * 32-bit space (0xD... on i386), so the relocated offset's top bits do not fit and only its low
 * 28 bits are kept. The full address is the one with those low 28 bits that is nearest the
 * mesh's vertex buffer (same file, same heap block; its address register 0x203 is a full word).
 * Pure address arithmetic, decided once per draw op. */
uint32_t albw_vram_base(void);   /* sdk/gfx.c: 0x1F000000, or elsewhere when that range was taken */
static int index_region_ok(uint32_t a) {
    /* VRAM, or the fixed game memory areas (runtime/pmem.c: heap, device, arena 0x40000000..) */
    return a - albw_vram_base() < 0x600000u || (a >= 0x40000000u && a < 0x58000000u);
}
static uintptr_t index_addr(const H3dVtx *v, uint32_t word) {
    /* the game memory areas now sit at fixed addresses below 0x5C000000, so the whole 31-bit
     * offset is right: vertices copied to VRAM, indices left in device memory (Hyrule Castle
     * entrance: base 0x1F000000 + 0x268C433C = 0x458C433C; the 28-bit form gave 0x258C433C,
     * unmapped -> crash) */
    uint32_t full = v->base + (word & 0x7FFFFFFFu);
    if (index_region_ok(full)) {
        static int tr = -1; static unsigned n;
        if (tr < 0) tr = getenv("ALBW_IDX_TRACE") != NULL;
        if (tr) {
            uint32_t lo = (v->base + (word & 0x0FFFFFFFu)) & 0x0FFFFFFFu, b = (v->addr & 0xF0000000u) | lo;
            for (int k = -1; k <= 1; k += 2) {
                uint32_t c = (uint32_t)((v->addr & 0xF0000000u) + (uint32_t)k * 0x10000000u) | lo;
                if (llabs((int64_t)c - (int64_t)v->addr) < llabs((int64_t)b - (int64_t)v->addr)) b = c;
            }
            if (b != full && n++ < 20) fprintf(stderr, "idx-diff: full %#x old %#x vtx %#x\n", full, b, (unsigned)v->addr);
        }
        return (uintptr_t)full;
    }
    /* an offset of 2 GiB or more lost its bit 31 to the flag (VRAM relocated high, GitHub #31) */
    if (index_region_ok(full + 0x80000000u)) return (uintptr_t)(full + 0x80000000u);
    uint32_t low = (v->base + (word & 0x0FFFFFFFu)) & 0x0FFFFFFFu;
    uint32_t best = (v->addr & 0xF0000000u) | low;
    int64_t bd = (int64_t)best - (int64_t)v->addr;
    for (int k = -1; k <= 1; k += 2) {
        uint32_t c = (uint32_t)((v->addr & 0xF0000000u) + (uint32_t)k * 0x10000000u) | low;
        int64_t d = (int64_t)c - (int64_t)v->addr;
        if ((d < 0 ? -d : d) < (bd < 0 ? -bd : bd)) { best = c; bd = d; }
    }
    return (uintptr_t)best;
}

/* ALBW_H3D_DUMP=<n>: log the first n draws of frame ALBW_H3D_DUMP_AT (default: any) with the
 * uniforms that place them and their first vertices (debug only) */
static void dump_draw(const H3dVtx *v, const Ibuf *ib, const ROp *op, const uint8_t *idx) {
    static long left = -2;
    if (left == -2) { const char *e = getenv("ALBW_H3D_DUMP"); left = e ? atol(e) : -1; }
    if (left <= 0) return;
    { /* ALBW_H3D_DUMP_FROM=<presented frame>: only dump from that frame on */
        static long from = -2;
        extern long g_plat_frames;
        if (from == -2) { const char *e = getenv("ALBW_H3D_DUMP_FROM"); from = e ? atol(e) : -1; }
        if (from > 0 && g_plat_frames < from) return;
    }
    uint16_t b;
    const float *c = render_vs_floats(&b);
    int var = 0, prog = render_current_program(&var);
    static int only = -2;
    if (only == -2) { const char *e = getenv("ALBW_H3D_DUMP_VAR"); only = e ? atoi(e) : -1; }
    if (only >= 0 && var != only) return;
    static long only_tex = -2; /* ALBW_H3D_DUMP_TEX=<hex>: only draws sampling that texture on unit 0 */
    if (only_tex == -2) { const char *e = getenv("ALBW_H3D_DUMP_TEX"); only_tex = e ? (long)strtoul(e, NULL, 16) : -1; }
    if (only_tex >= 0 && render_texunit(0)->addr != (uintptr_t)only_tex) return;
    left--;
    { /* ALBW_H3D_DUMP_BIN=<dir>: raw vertices / indices / uniforms of the dumped draw */
        const char *dir = getenv("ALBW_H3D_DUMP_BIN");
        if (dir) {
            char path[512];
            snprintf(path, sizeof path, "%s/draw%ld.bin", dir, left);
            FILE *f = fopen(path, "wb");
            if (f) {
                uint32_t hdr[8] = {op->u.ext.c, op->u.ext.b, (uint32_t)ib->u16, ib->max_index, v->stride, b, (uint32_t)var,
                                   (uint32_t)v->nattr};
                fwrite(hdr, 4, 8, f);
                for (int i = 0; i < v->nattr; i++) {
                    uint32_t a[4] = {v->attr[i].reg, v->attr[i].type | (uint32_t)v->attr[i].fixed << 8, v->attr[i].comps,
                                     v->attr[i].offset};
                    fwrite(a, 4, 4, f);
                }
                fwrite(c, 4, 96 * 4, f);
                fwrite(idx, ib->u16 ? 2 : 1, op->u.ext.b, f);
                fwrite((const void *)(uintptr_t)v->addr, v->stride, ib->max_index + 1, f);
                fclose(f);
                fprintf(stderr, "h3d-dump: wrote %s\n", path);
            }
        }
    }
    fprintf(stderr, "h3d-dump: draw prim %u count %u u16 %d idx %p max %u vtx %#x stride %u base %#x prog %d/%d b %#x\n",
            op->u.ext.c, op->u.ext.b, ib->u16, (const void *)idx, ib->max_index, v->addr, v->stride, v->base, prog, var, b);
    for (int i = 0; i < v->nattr; i++)
        fprintf(stderr, "h3d-dump:   attr %d reg v%u type %u comps %u fixed %u off %u val %g %g %g %g\n", i, v->attr[i].reg,
                v->attr[i].type, v->attr[i].comps, v->attr[i].fixed, v->attr[i].offset, v->attr[i].value[0],
                v->attr[i].value[1], v->attr[i].value[2], v->attr[i].value[3]);
    const RTev *t = render_tev_state();
    for (int k = 0; k < 6; k++) {
        const RTevStage *g = &t->stage[k];
        fprintf(stderr, "h3d-dump:   tev%d rgb src %u %u %u op %u %u %u cmb %u x%u | a src %u %u %u op %u %u %u cmb %u x%u | k %u %u %u %u\n",
                k, g->src_rgb[0], g->src_rgb[1], g->src_rgb[2], g->op_rgb[0], g->op_rgb[1], g->op_rgb[2], g->combine_rgb,
                g->scale_rgb, g->src_a[0], g->src_a[1], g->src_a[2], g->op_a[0], g->op_a[1], g->op_a[2], g->combine_a,
                g->scale_a, g->konst[0], g->konst[1], g->konst[2], g->konst[3]);
    }
    fprintf(stderr, "h3d-dump:   tevbuf upd %#x/%#x col %u %u %u %u\n", t->buf_update_rgb, t->buf_update_a,
            t->buf_color[0], t->buf_color[1], t->buf_color[2], t->buf_color[3]);
    for (int u = 0; u < 3; u++) {
        const RTexUnit *x = render_texunit(u);
        fprintf(stderr, "h3d-dump:   tex%d addr %#lx %ux%u fmt %u type %u\n", u, (unsigned long)x->addr, x->w, x->h, x->fmt, x->type);
    }
    const FLEnv *fe = fraglight_env();
    fprintf(stderr, "h3d-dump:   fraglight enable %u n %u amb %u %u %u config %u lut_off %#x\n", fe->enable, fe->nlights,
            fe->ambient[0], fe->ambient[1], fe->ambient[2], fe->config, fe->lut_off);
    fraglight_debug_print(stderr);
    if (getenv("ALBW_H3D_DUMP_ALL")) {
        for (int r = 0; r < 96; r++)
            fprintf(stderr, "h3d-dump:   C%d = %g %g %g %g\n", r, c[4 * r], c[4 * r + 1], c[4 * r + 2], c[4 * r + 3]);
        const RFragState *f = render_frag_state_read();
        fprintf(stderr, "h3d-dump:   frag blend %u logic %u/%u atest %u/%u/%u depth %u/%u/%u cmask %x stencil %u cull %u range %g %g poly %u %g\n",
                f->blend_enable, f->logic_enable, f->logic_op, f->alpha_test, f->alpha_func, f->alpha_ref, f->depth_test,
                f->depth_func, f->depth_write, f->color_mask, f->stencil_test, f->cull, f->depth_near, f->depth_far,
                f->poly_offset_enable, f->poly_offset_units);
    }
    static const int regs[] = {3, 6, 7, 8, 10, 11, 20, 21, 25, 26, 27, 86, 87, 88, 89, 90, 91, 92};
    for (unsigned k = 0; k < sizeof regs / sizeof *regs; k++) {
        const float *r = c + 4 * regs[k];
        fprintf(stderr, "h3d-dump:   c%d = %g %g %g %g\n", regs[k], r[0], r[1], r[2], r[3]);
    }
    for (int k = 0; k < 3; k++) {
        uint32_t i = ib->u16 ? (uint32_t)(idx[2 * k] | idx[2 * k + 1] << 8) : idx[k];
        const uint8_t *vp = (const uint8_t *)(uintptr_t)v->addr + (size_t)i * v->stride;
        for (int a = 0; a < v->nattr; a++) {
            const H3dAttr *at = &v->attr[a];
            if (at->fixed) continue;
            float f[4] = {0};
            for (int j = 0; j < at->comps; j++) {
                const uint8_t *q = vp + at->offset;
                switch (at->type & 3) {
                case 0: f[j] = (float)((const int8_t *)q)[j]; break;
                case 1: f[j] = (float)q[j]; break;
                case 2: { int16_t t; memcpy(&t, q + 2 * j, 2); f[j] = t; break; }
                default: memcpy(&f[j], q + 4 * j, 4); break;
                }
            }
            fprintf(stderr, "h3d-dump:   vert %u v%u = %g %g %g %g\n", i, at->reg, f[0], f[1], f[2], f[3]);
        }
    }
}

/* ALBW_H3D_SNAP=<k>[,<k>...]: after the k-th h3d draw, write the colour target (the shared render
 * buffer 0x1F000080) as ALBW_SHOT_DIR/h3d_<k>.ppm, i.e. what the 3D pass drew before any transfer
 * or later pass (debug only) */
static void snap_maybe_write(const char *tag, int var) {
    int w = 0, h = 0;
    if (!render_read_surface(0x1F000080u, NULL, &w, &h) || w <= 0 || h <= 0) return;
    uint8_t *px = malloc((size_t)w * h * 4);
    if (!px || !render_read_surface(0x1F000080u, px, &w, &h)) { free(px); return; }
    const char *dir = getenv("ALBW_SHOT_DIR");
    char path[512];
    snprintf(path, sizeof path, "%s/h3dv_%s_v%d.ppm", dir ? dir : ".", tag, var);
    FILE *f = fopen(path, "wb");
    if (f) {
        fprintf(f, "P6\n%d %d\n255\n", w, h);
        for (int y = h - 1; y >= 0; y--)
            for (int x = 0; x < w; x++) fwrite(px + ((size_t)y * w + x) * 4, 1, 3, f);
        fclose(f);
    }
    free(px);
}

static void snap_maybe(void) {
    static const char *spec;
    static int init;
    if (!init) { init = 1; spec = getenv("ALBW_H3D_SNAP"); }
    static long from = -2;
    static int last_var = -1, nsaved;
    if (from == -2) { const char *e = getenv("ALBW_H3D_SNAPFROM"); from = e ? atol(e) : -1; }
    static int every = -1;
    if (every < 0) every = getenv("ALBW_H3D_SNAPEVERY") != NULL;
    if (from >= 0 && (long)g_st.draws >= from && nsaved < (every ? 200 : 24)) { /* save at every variant change */
        int wv = 0;
        render_current_program(&wv);
        if (wv != last_var || every) {
            last_var = wv;
            nsaved++;
            char buf[32];
            snprintf(buf, sizeof buf, "%u", g_st.draws);
            static char spec2[64];
            snprintf(spec2, sizeof spec2, "%s", buf);
            const char *keep = spec;
            spec = spec2;
            snap_maybe_write(buf, wv);
            spec = keep;
        }
    }
    if (!spec) return;
    char want[32];
    snprintf(want, sizeof want, "%u", g_st.draws);
    const char *q = spec;
    int hit = 0;
    size_t n = strlen(want);
    while (*q) {
        if (!strncmp(q, want, n) && (q[n] == ',' || q[n] == 0)) { hit = 1; break; }
        while (*q && *q != ',') q++;
        if (*q) q++;
    }
    if (!hit) return;
    int w = 0, h = 0;
    if (!render_read_surface(0x1F000080u, NULL, &w, &h) || w <= 0 || h <= 0) return;
    uint8_t *px = malloc((size_t)w * h * 4);
    if (!px || !render_read_surface(0x1F000080u, px, &w, &h)) { free(px); return; }
    const char *dir = getenv("ALBW_SHOT_DIR");
    char path[512];
    snprintf(path, sizeof path, "%s/h3d_%s.ppm", dir ? dir : ".", want);
    FILE *f = fopen(path, "wb");
    if (f) {
        fprintf(f, "P6\n%d %d\n255\n", w, h);
        for (int y = h - 1; y >= 0; y--)
            for (int x = 0; x < w; x++) fwrite(px + ((size_t)y * w + x) * 4, 1, 3, f);
        fclose(f);
        fprintf(stderr, "h3d: wrote %s (%dx%d)\n", path, w, h);
    }
    free(px);
}

/* frame interpolation capture of an extension draw (g_mx held): the resolved layout over the immutable copies of
 * the bytes the canonical GL buffers were specified with (vtx_upload / ibuf_upload) - exactly what the GPU draws,
 * whatever the CPU has written to game memory since. No copy, or one that does not cover the draw: the frame is
 * ineligible (never live memory). Debug probes that change GL state behind the renderer's back make the frame
 * ineligible too. The canonical VBO / IBO are never used by a replay (it draws from the frame's own staging), so
 * re-uploading or deleting them never races a retained frame. */
static __attribute__((noinline)) void h3d_interp_capture(const H3dVtx *v, const Ibuf *ib, const ROp *op, int u16, int dbg,
                                                        const float *instances,unsigned instance_count,int receiver) {
    if (dbg) { interp_cap_fail(INTERP_FB_UNCAPTURED_DRAW); return; }
    const VtxShadow *sh = vsh_find(v);
    if (!sh || !sh->bytes || !ib->shadow || ib->u16 != u16 || op->u.ext.b != ib->count || ib->max_index >= sh->verts) {
        interp_cap_fail(INTERP_FB_UNCAPTURED_DRAW);
        return;
    }
    int nb = h3d_vtx_ext(v) && v->nbuffers > 1 ? (v->nbuffers < H3D_MAX_VBUF ? v->nbuffers : H3D_MAX_VBUF) : 1;
    InterpVSrc bufs[H3D_MAX_VBUF];
    for (int k = 0; k < nb; k++) {
        uint32_t st = nb > 1 ? v->bstride[k] : v->stride;
        bool have = nb > 1 ? v->baddr[k] && v->bstride[k] : 1;
        bufs[k].src = have ? sh->bytes + sh->off[k] : NULL;
        bufs[k].bytes = st;   /* stride: the vertex range is the caller's */
    }
    InterpAttr at[RENDER_MAX_ATTRIBS];
    memset(at, 0, sizeof at);
    for (int r = 0; r < 12 && r < RENDER_MAX_ATTRIBS; r++) { at[r].k[3] = 1.0f; }
    for (int i = 0; i < v->nattr; i++) {
        const H3dAttr *a = &v->attr[i];
        if (a->reg >= 12 || a->reg >= RENDER_MAX_ATTRIBS) continue;
        InterpAttr *d = &at[a->reg];
        if (a->fixed) { memcpy(d->k, a->value, sizeof d->k); d->enabled = 0; continue; }
        int k = nb > 1 && a->buf < nb ? a->buf : 0;
        if (!bufs[k].src || !bufs[k].bytes) { interp_cap_fail(INTERP_FB_UNCAPTURED_DRAW); return; }
        d->enabled = 1;
        d->count = a->comps;
        d->type = (uint8_t)(a->type & 3);
        d->buf = (uint8_t)k;
        d->stride = bufs[k].bytes;
        d->offset = a->offset;
    }
    InterpGeometryUpload upload={.vertices=sh->bytes,.vertex_bytes=sh->total,
        .vertex_generation=sh->generation,.index_generation=ib->generation,
        .vertex_count=sh->verts,.index_count=ib->count,.index_min=ib->min_index,.index_max=ib->max_index};
    for(int k=0;k<nb;k++)upload.buffer_off[k]=sh->off[k];
    render_cap_ext_draw_owned(PRIM[op->u.ext.c % 3],op->u.ext.b,u16,ib->shadow,bufs,nb,at,
                              instances,instance_count,receiver,&upload);
}

static const float *g_dvr_batch_offsets;
static unsigned g_dvr_batch_count;
static unsigned dvr_draw_batch(GLenum prim,GLsizei count,GLenum type,const H3dVtx *v,DvrCmdDrawIssued *issued){
    extern long g_plat_frames;
    if(!g_dvr_batch_offsets||g_dvr_batch_count<2){
        if(issued)dvr_native_root_draw_submit(issued);
        glDrawElements(prim,count,type,0);return 0;
    }
    typedef void (GLPCS *Instanced)(GLenum,GLsizei,GLenum,const void *,GLsizei);
    typedef void (GLPCS *Divisor)(GLuint,GLuint);
    typedef GLint (GLPCS *GetUniform)(GLuint,const char *);
    typedef void (GLPCS *Uniform1i)(GLint,GLint);
    static Instanced drawi;
    static Divisor divisor;
    static GetUniform getuniform;
    static Uniform1i uniform1i;
    static SDL_GLContext context;
    static GLuint buffer;
    SDL_GLContext current=SDL_GL_GetCurrentContext();
    if(context!=current||!buffer){
        context=current;glGenBuffers(1,&buffer);
        drawi=(Instanced)SDL_GL_GetProcAddress("glDrawElementsInstanced");
        divisor=(Divisor)SDL_GL_GetProcAddress("glVertexAttribDivisor");
        getuniform=(GetUniform)SDL_GL_GetProcAddress("glGetUniformLocation");
        uniform1i=(Uniform1i)SDL_GL_GetProcAddress("glUniform1i");
    }
    GLint program=0;glGetIntegerv(0x8B8D,&program);
    GLint loc=getuniform&&uniform1i?getuniform((GLuint)program,"dvr_batch_active"):-1;
    if(loc<0){
        if(dvr_native_observing())dvr_native_unproven();
        dvr_native_root_unsupported(DVR_NATIVE_ROOT_OVERRIDE);
        fprintf(stderr,"DVR_H3D_BATCH_REJECT: shader=%d count=%u\n",program,g_dvr_batch_count);
        glDrawElements(prim,count,type,0);return 0;
    }
    uniform1i(loc,1);
    DvrNativeUpload u={.bytes=g_dvr_batch_offsets};
    const int observe=dvr_native_observing();
    if(observe) {
        DvrCmdResourceBinding b={.kind=DVR_CMD_RES_INSTANCE,.source=(uintptr_t)g_dvr_batch_offsets,
            .bytes=(uint64_t)g_dvr_batch_count*3*sizeof(float),
            .u.buffer={.element_count=g_dvr_batch_count,.stride=3*sizeof(float)}};
        u=dvr_native_upload(&b,g_dvr_batch_offsets);
    }
    if(issued){
        issued->instances=g_dvr_batch_count;
        issued->instance_key=(uintptr_t)g_dvr_batch_offsets;
        issued->instance_generation=u.ref.generation;
        dvr_native_root_draw_submit(issued);
    }
    if(drawi&&divisor){
        glBindBuffer(GL_ARRAY_BUFFER,buffer);
        glBufferData(GL_ARRAY_BUFFER,(GLsizeiptr)(g_dvr_batch_count*3*sizeof(float)),u.bytes,GL_STREAM_DRAW);
        glEnableVertexAttribArray(12);
        glVertexAttribPointer(12,3,GL_FLOAT,GL_FALSE,3*sizeof(float),(void *)0);
        divisor(12,1);
        drawi(prim,count,type,0,(GLsizei)g_dvr_batch_count);
        divisor(12,0);pDisableVertexAttribArray(12);
        glBindBuffer(GL_ARRAY_BUFFER,v->vbo);
    }else{
        pDisableVertexAttribArray(12);
        for(unsigned i=0;i<g_dvr_batch_count;i++){
            const float *d=(const float *)u.bytes+i*3;
            pVertexAttrib4f(12,d[0],d[1],d[2],1);
            glDrawElements(prim,count,type,0);
        }
    }
    if(observe)dvr_native_upload_done(&u);
    pVertexAttrib4f(12,0,0,0,1);
    uniform1i(loc,0);
    if(g_plat_frames%600==0)fprintf(stderr,"DVR_H3D_BATCH: f=%ld instances=%u indices=%d hardware=%d\n",g_plat_frames,g_dvr_batch_count,count,drawi&&divisor);
    return g_dvr_batch_count;
}
/* The native material already implements the exact stencil compositing
 * semantics. Only its old camera-facing receiver geometry needs optical
 * coverage. Keep the original six indices, shader varyings and state.
 * No per-draw uniform lookup on ordinary meshes. */
static int dvr_shadow_receiver_draw(const ROp *op,GLenum prim,GLenum type,int *capture_corrected){
    if(!(op->flags&H3D_DRAW_DVR_SHADOW_RECEIVER))return 0;
    extern long g_plat_frames;
    static int enabled=-1,reported;
    static long probe_at=-2,probe_last=-1;
    static unsigned probe_count;
    if(enabled<0){const char *e=getenv("ALBW_DVR_SHADOW_RECEIVER");enabled=!e||strcmp(e,"0");}
    if(probe_at==-2){const char *e=getenv("ALBW_DVR_SHADOW_PROBE_AT");probe_at=e?atol(e):-1;}
    if(probe_last!=g_plat_frames){probe_last=g_plat_frames;probe_count=0;}
    int probe=probe_at==g_plat_frames&&probe_count<4;
    if(prim!=GL_TRIANGLES||op->u.ext.b!=6||g_dvr_batch_count>=2||
       !render_dvr_shadow_receiver_allowed()){
        if(probe){
            const RFragState *f=render_frag_state_read();
            int variant;int program=render_current_program(&variant);
            fprintf(stderr,"DVR_SHADOW_RECEIVER_REJECT: f=%ld ordinal=%u prog=%d/%d indices=%u stencil=%u/%u/%u/%u/%u/%u depth=%u/%u blend=%u/%u/%u cull=%u\n",
                g_plat_frames,probe_count++,program,variant,op->u.ext.b,
                f->stencil_test,f->stencil_func,f->stencil_ref,f->stencil_mask,f->stencil_write,f->stencil_zpass,
                f->depth_test,f->depth_write,f->blend_enable,f->src_rgb,f->dst_rgb,f->cull);
        }
        return 0;
    }
    typedef GLint (GLPCS *GetUniform)(GLuint,const char *);
    typedef void (GLPCS *Uniform1i)(GLint,GLint);
    typedef void (GLPCS *ReadPixels)(GLint,GLint,GLsizei,GLsizei,GLenum,GLenum,void*);
    typedef void (GLPCS *BindFramebuffer)(GLenum,GLuint);
    typedef void (GLPCS *GetAttachment)(GLenum,GLenum,GLenum,GLint*);
    static GetUniform getuniform;
    static Uniform1i uniform1i;
    static ReadPixels read_pixels;
    static BindFramebuffer bind_fbo;
    static GetAttachment get_attachment;
    if(!getuniform)getuniform=(GetUniform)SDL_GL_GetProcAddress("glGetUniformLocation");
    if(!uniform1i)uniform1i=(Uniform1i)SDL_GL_GetProcAddress("glUniform1i");
    GLint program=0,loc=-1;
    if(enabled&&getuniform&&uniform1i){
        glGetIntegerv(0x8B8D,&program);
        loc=getuniform((GLuint)program,"dvr_shadow_receiver");
    }
    int corrected=enabled&&loc>=0;
    if(capture_corrected)*capture_corrected=corrected;
    if(!reported){reported=1;fprintf(stderr,"DVR_SHADOW_RECEIVER: f=%ld corrected=%d indices=6\n",g_plat_frames,corrected);}
    /* Only a nominated diagnostic frame reads GPU buffers. Count actual
     * nonzero shadow-mask pixels before and after the receiver, and
     * changed RGB within that mask. Eye ordinal is draw execution order,
     * not inferred from the single shared command producer. */
    GLint vp[4]={0},read=0,draw=0,pbo=0,align=0,row=0,skipx=0,skipy=0,bits=0;
    GLint attachment_type=0,attachment_name=0;
    GLenum probe_error=0;
    size_t pixels=0;
    unsigned char *buf=NULL;
    if(probe){
        if(!read_pixels)read_pixels=(ReadPixels)SDL_GL_GetProcAddress("glReadPixels");
        if(!bind_fbo)bind_fbo=(BindFramebuffer)SDL_GL_GetProcAddress("glBindFramebuffer");
        if(!get_attachment)get_attachment=(GetAttachment)SDL_GL_GetProcAddress("glGetFramebufferAttachmentParameteriv");
        glGetIntegerv(0x0BA2,vp);glGetIntegerv(0x8CAA,&read);glGetIntegerv(0x8CA6,&draw);
        glGetIntegerv(0x88ED,&pbo);glGetIntegerv(GL_PACK_ALIGNMENT,&align);
        glGetIntegerv(0x0D02,&row);glGetIntegerv(0x0D04,&skipx);glGetIntegerv(0x0D03,&skipy);
        /* GL_STENCIL_BITS is not a valid core-profile state query. The
         * receiver already requires a D24S8 target, so query the actual
         * bound draw framebuffer's stencil attachment instead. */
        if(draw&&get_attachment){
            get_attachment(0x8CA9,0x8D20,0x8CD0,&attachment_type);
            if(attachment_type){
                get_attachment(0x8CA9,0x8D20,0x8CD1,&attachment_name);
                get_attachment(0x8CA9,0x8D20,0x8217,&bits);
            }
        }
        probe_error=glGetError();
        if(!probe_error&&read_pixels&&bind_fbo&&draw&&!pbo&&!row&&!skipx&&!skipy&&bits>=8&&align>0&&
           vp[2]>0&&vp[3]>0&&vp[2]<=4096&&vp[3]<=4096){
            pixels=(size_t)vp[2]*vp[3];
            if(pixels<=4000000u)buf=malloc(pixels*10);
        }
        if(buf){
            bind_fbo(0x8CA8,(GLuint)draw);
            glPixelStorei(GL_PACK_ALIGNMENT,1);
            read_pixels(vp[0],vp[1],vp[2],vp[3],0x1901,GL_UNSIGNED_BYTE,buf);
            read_pixels(vp[0],vp[1],vp[2],vp[3],GL_RGBA,GL_UNSIGNED_BYTE,buf+pixels*2);
            glPixelStorei(GL_PACK_ALIGNMENT,align);
            bind_fbo(0x8CA8,(GLuint)read);
            probe_error=glGetError();
            if(probe_error){free(buf);buf=NULL;}
        }
    }
    if(corrected)uniform1i(loc,1);
    glDrawElements(prim,6,type,0);
    if(corrected)uniform1i(loc,0);
    if(probe){
        unsigned ordinal=probe_count++;
        if(buf){
            bind_fbo(0x8CA8,(GLuint)draw);
            glPixelStorei(GL_PACK_ALIGNMENT,1);
            read_pixels(vp[0],vp[1],vp[2],vp[3],0x1901,GL_UNSIGNED_BYTE,buf+pixels);
            read_pixels(vp[0],vp[1],vp[2],vp[3],GL_RGBA,GL_UNSIGNED_BYTE,buf+pixels*6);
            glPixelStorei(GL_PACK_ALIGNMENT,align);
            bind_fbo(0x8CA8,(GLuint)read);
            GLenum err=glGetError();
            if(err==0){
                size_t before=0,after=0,missed=0,darkened=0,other=0;
                for(size_t i=0;i<pixels;i++){
                    int a=buf[i]&0x3f,b=buf[pixels+i]&0x3f;
                    int changed=memcmp(buf+pixels*2+4*i,buf+pixels*6+4*i,3)!=0;
                    before+=a!=0;after+=b!=0;missed+=a&&b;
                    darkened+=a&&changed;other+=!a&&changed;
                }
                fprintf(stderr,"DVR_SHADOW_RASTER: f=%ld ordinal=%u corrected=%d fbo=%d stencil_attachment=%d stencil_bits=%d pixels=%zu stencil_before=%zu stencil_after=%zu missed=%zu shadow_rgb_changed=%zu outside_rgb_changed=%zu\n",
                    g_plat_frames,ordinal,corrected,draw,attachment_name,bits,pixels,before,after,missed,darkened,other);
            }else fprintf(stderr,"DVR_SHADOW_RASTER_UNAVAILABLE: f=%ld ordinal=%u gl_error=%x\n",g_plat_frames,ordinal,(unsigned)err);
            free(buf);
        }else fprintf(stderr,"DVR_SHADOW_RASTER_UNAVAILABLE: f=%ld ordinal=%u fbo=%d stencil_type=%x stencil_attachment=%d stencil_bits=%d gl_error=%x viewport=%d,%d,%d,%d pack=%d/%d/%d/%d pbo=%d\n",g_plat_frames,ordinal,draw,(unsigned)attachment_type,attachment_name,bits,(unsigned)probe_error,vp[0],vp[1],vp[2],vp[3],align,row,skipx,skipy,pbo);
    }
    return 1;
}
static void draw(const ROp *op) {
    { /* debug (ALBW_H3D_VTXTRACE): draws whose layout has a colour attribute but colour scale c7.w = 0 */
        static int vt = -1; static unsigned with_col, zero_scale, total;
        if (vt < 0) vt = getenv("ALBW_H3D_VTXTRACE") != NULL;
        { /* ALBW_VTX_FOR_TEX=<hex>: layout + bools of the draws sampling that texture on unit 0 */
            static long want = -2;
            if (want == -2) { const char *e = getenv("ALBW_VTX_FOR_TEX"); want = e ? (long)strtoul(e, NULL, 16) : -1; }
            const RTexUnit *u0 = render_texunit(0);
            static unsigned shown;
            if (want >= 0 && g_cur && u0->addr == (uintptr_t)want && shown++ < 8) {
                uint16_t bools = 0; render_vs_floats(&bools);
                char line[512]; int o = 0;
                for (int i = 0; i < g_cur->nattr && i < 12; i++) {
                    const H3dAttr *a = &g_cur->attr[i];
                    o += snprintf(line + o, sizeof line - (size_t)o, a->fixed ? " v%u=const" : " v%u:t%u x%u@%u", a->reg, a->type, a->comps, a->offset);
                }
                fprintf(stderr, "vtx-for-tex: draw count %u stride %u bools %#x prog variant %d:%s\n", (unsigned)op->u.ext.b, g_cur->stride, bools,
                        g_mat_variant, line);
            }
        }
        if (vt && g_cur) {
            int col = 0;
            for (int i = 0; i < g_cur->nattr && i < 12; i++) if (g_cur->attr[i].reg == 3 && !g_cur->attr[i].fixed) col = 1;
            const float *c = render_vs_floats(NULL);
            total++;
            if (col) { with_col++; if (c[7 * 4 + 3] == 0.0f) zero_scale++; }
            if (total % 20000 == 0)
                fprintf(stderr, "h3d-vtx: draws %u, with a colour attribute %u, of those colour scale 0: %u\n", total, with_col, zero_scale);
        }
    }
    {   /* debug: ALBW_SKIP_TEX=<hex>: drop draws sampling that texture on unit 0 (find a draw on screen) */
        static long skip = -2;
        if (skip == -2) { const char *e = getenv("ALBW_SKIP_TEX"); skip = e ? (long)strtoul(e, NULL, 16) : -1; }
        if (skip >= 0 && render_texunit(0)->addr == (uintptr_t)skip) return;
        static int skeft = -1;   /* ALBW_SKIP_EFT=1: drop the draws of live (nw::eft) blocks */
        if (skeft < 0) skeft = getenv("ALBW_SKIP_EFT") != NULL;
        if (skeft && (op->flags & 2)) return;
    }
    H3dVtx *v = g_cur;
    if (!v || !v->addr || !v->stride || !op->u.ext.b) {
        if (getenv("ALBW_H3D_DROPTRACE")) fprintf(stderr, "h3d-drop: no vertex buffer (v %p addr %#lx stride %u count %u)\n", (void *)v, v ? (unsigned long)v->addr : 0ul, v ? (unsigned)v->stride : 0u, (unsigned)op->u.ext.b);
        g_st.dropped++; return; }
    uintptr_t ia = op->flags & 1 ? (uintptr_t)op->u.ext.a : index_addr(v, op->u.ext.a);
    int u16 = op->flags & 1 ? op->unit : (int)(op->u.ext.a >> 31);
    /* an index buffer outside VRAM and the game memory areas is a bad address: drop the draw,
     * never read it (was a SIGSEGV in ibuf_upload, Hyrule Castle entrance) */
    if (!(op->flags & 1)) {
        if (!index_region_ok((uint32_t)ia)) {
            static unsigned told;
            if (told++ < 5)
                fprintf(stderr, "h3d: draw dropped: index buffer %#lx outside game memory (vertices %#lx, index word %#x)\n",
                        (unsigned long)ia, (unsigned long)v->addr, (unsigned)op->u.ext.a);
            g_st.dropped++;
            return;
        }
    }
    pthread_mutex_lock(&g_mx);
    Ibuf *ib = ibuf_get(ia, op->u.ext.b, u16);
    int dyn = h3d_vtx_ext(v) && v->dynamic;   /* the CPU rewrites its buffers every frame */
    /* frame interpolation on: a buffer uploaded before it has no host copy yet - upload it once more */
    int need_sh = shadow_on();
    if (ib->dirty || dyn || (need_sh && !ib->shadow)) ibuf_upload(ib);
    if (!ib->ibo) { pthread_mutex_unlock(&g_mx); g_st.dropped++; return; }   /* no index buffer object (ibuf_upload) */
    if ((v->dirty || dyn || v->verts < ib->max_index + 1 || (need_sh && !vsh_find(v))) &&
        !vtx_upload(v, v->verts > ib->max_index + 1 && !v->dirty && !dyn ? v->verts : ib->max_index + 1)) {
        pthread_mutex_unlock(&g_mx); g_st.dropped++; return; }   /* no vertex buffer / VAO (vtx_upload) */
    if (dvr_native_observing()) dvr_selected_geometry(v,ib);
    /* the model's own program: the material's DefaultShader variant, unless a shader bind of an
       h3d program (ROP_PROGRAM with a registered DVLE) selected one since */
    /* flag 2: a draw of a live-translated block (nw::eft, sdk/h3d.c h3d_translate_live) keeps the
       program its block bound (RPROG_EFT) */
    if (!(op->flags & 2) && render_current_program(NULL) != RPROG_H3D_DEFAULT)
        render_set_program_variant(RPROG_H3D_DEFAULT, g_mat_variant);
    static int noat = -2;
    if (noat == -2) { const char *e = getenv("ALBW_H3D_NOATEST"); noat = e ? atoi(e) : -1; }
    if (noat >= 0) { /* debug: alpha test off for one variant */
        int wv = 0;
        int pr = render_current_program(&wv);
        if (pr == RPROG_H3D_DEFAULT && wv == noat) { dvr_native_root_unsupported(DVR_NATIVE_ROOT_OVERRIDE);render_frag_set_alpha_test(0); }
        (void)pr;
    }
    /* eft non-instanced programs (Fire / Tornado Rod rings and cones, BOOT_LOG 162 / 202): since 162 their meshes
     * come here (flag 2, base-0 layout), not through render_draw_indexed, which is where b bit 32 was set. Without it
     * effects.c ran the quad path: z dropped, texture coordinate from the corner, no vertex colour - the Tornado Rod's
     * swirl rings became dark striped spikes. JackAll's non-instanced programs (1, 3, 7, 12, 13, 16, 18, 21, 22,
     * disassembled) all read v0.xyz / v1 / v2, so every non-instanced eft draw takes that path; the instanced ones
     * (bit 16) keep the quad path. Set before render_draw_bind (it uploads b), restored right after.
     * ALBW_EFT_PRIM_TRACE=1 prints every live eft draw with its layout. */
    uint16_t eft_vsb = 0;
    int eft_prim = 0;
    if ((op->flags & 2) && render_current_program(NULL) == RPROG_EFT) {
        render_vs_floats(&eft_vsb);
        if (!(eft_vsb & 16)) { render_set_vs_bool((uint16_t)(eft_vsb | 32)); eft_prim = 1; }
        static int tr = -1;
        if (tr < 0) tr = getenv("ALBW_EFT_PRIM_TRACE") != NULL;
        if (tr) {
            fprintf(stderr, "eft-prim: count %u base %#x nbuf %u stride %u nattr %u bools %#x -> %s\n", (unsigned)op->u.ext.b,
                    (unsigned)v->base, (unsigned)v->nbuffers, (unsigned)v->stride, (unsigned)v->nattr, eft_vsb, eft_prim ? "mesh" : "quads");
            static int detail;   /* ALBW_EFT_PRIM_TRACE=2: the layout of the first 3 mesh draws, with their first vertex */
            if (eft_prim && detail < 3 && !strcmp(getenv("ALBW_EFT_PRIM_TRACE"), "2")) {
                detail++;
                for (int i = 0; i < v->nattr; i++) {
                    const H3dAttr *a = &v->attr[i];
                    uint32_t ba = h3d_vtx_ext(v) && a->buf < H3D_MAX_VBUF ? v->baddr[a->buf] : v->addr;
                    fprintf(stderr, "eft-prim:   v%u type %u comps %u fixed %u buf %u off %u (buffer %#x stride %u)", a->reg, a->type,
                            a->comps, a->fixed, a->buf, a->offset, (unsigned)ba, h3d_vtx_ext(v) ? v->bstride[a->buf & 3] : v->stride);
                    if (!a->fixed && a->type == RATTR_FLOAT && ba) {
                        const float *f = (const float *)(uintptr_t)(ba + a->offset);
                        fprintf(stderr, " vertex 0: %g %g %g %g", f[0], a->comps > 1 ? f[1] : 0.0f, a->comps > 2 ? f[2] : 0.0f, a->comps > 3 ? f[3] : 0.0f);
                    }
                    fputc('\n', stderr);
                }
            }
        }
    }
    /* All 41 audited field-tree meshes use the visible-index-list route,
     * so the load-time vertex-layout tag also covers those direct draws.
     * Capture the actual two-sided state in render_draw_bind; restore the
     * authored state immediately afterwards, including on failed binding.
     * The next draw re-applies it through the ordinary dirty-state path. */
    int two_sided=g_cur_dvr_foliage&&!(op->flags&2u)&&
        op->u.ext.c==RPRIM_TRIANGLES&&albw_neighbour_full_course_active&&
        albw_neighbour_full_course_active()&&render_dvr_tree_twosided_allowed();
    if(two_sided){dvr_native_root_unsupported(DVR_NATIVE_ROOT_OVERRIDE);render_frag_set_cull(0);}
    /* Ordinary H3D draws use only the model VAO's declared arrays (the
     * instanced path additionally uses register 12, outside the PICA
     * shadow). Keep the conservative external interface for live effects
     * and fog extensions, which may use a separate layout. */
    int tracked_attrs=!(op->flags&14u);
    int bound=tracked_attrs?render_draw_bind_h3d():render_draw_bind();
    if(two_sided){render_frag_set_cull(2);}
    if (!bound) {
        if (eft_prim) render_set_vs_bool(eft_vsb);
        if (getenv("ALBW_H3D_DROPTRACE")) fprintf(stderr, "h3d-drop: render_draw_bind failed\n");
        pthread_mutex_unlock(&g_mx); g_st.dropped++; return; }
    if (eft_prim) render_set_vs_bool(eft_vsb);
    {   /* zoom-out neighbour terrain (runtime/neighbour_terrain.c): its vertices lie in a neighbour's
         * BCH bytes; drawn behind, so the game's own area wins wherever both draw (the current
         * area's model reaches a few units past its square, e.g. FieldLight24's southern trees,
         * which the higher desert plateau next to it covered) */
        static float units; static int configured=-1; /* ALBW_NEIGHBOUR_DEPTH: polygon offset units (0: off) */
        if (configured < 0) { const char *e = render_env(RENV_NEIGHBOUR_DEPTH); configured=e!=NULL; units = e && *e ? (float)atof(e) : 20000.f; }
        uint32_t va = h3d_vtx_ext(v) && v->nbuffers ? v->baddr[0] : v->addr;
        float bias=units;
        if(albw_neighbour_full_course_active&&albw_neighbour_full_course_active()&&!configured)
            bias=32.f; /* don't shift far geometry beyond the optical far plane */
        if (bias > 0 && albw_neighbour_draw(va)) render_draw_behind(bias);
    }
    if (tracked_attrs) render_draw_h3d_geometry(v->vao, ib->ibo);
    else {
        glBindVertexArray(v->vao);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ib->ibo);
    }
    /* constant attributes, and (0, 0, 0, 1) for inputs the mesh does not provide */
    uint16_t have = 0, fixed = 0;
    for (int i = 0; i < v->nattr; i++) {
        const H3dAttr *a = &v->attr[i];
        if (a->reg >= 12) continue;
        if (a->fixed) fixed |= (uint16_t)(1u << a->reg);
        else have |= (uint16_t)(1u << a->reg);
    }
    static const float default_attr[4] = {0, 0, 0, 1};
    for (GLuint r = 0; r < 12; r++) {
        if (have >> r & 1) continue;
        if (tracked_attrs) {
            if (!(fixed >> r & 1)) render_draw_h3d_constant(r, default_attr);
        } else pVertexAttrib4f(r, 0, 0, 0, 1);
    }
    for (int i = 0; i < v->nattr; i++) {
        const H3dAttr *a = &v->attr[i];
        if (a->fixed && a->reg < 12) {
            if (tracked_attrs) render_draw_h3d_constant(a->reg, a->value);
            else pVertexAttrib4f(a->reg, a->value[0], a->value[1], a->value[2], a->value[3]);
        }
    }
    dump_draw(v, ib, op, (const uint8_t *)ia);
    static int white = -1, white_var = -1;
    int white_now = 1;
    if (white < 0) {
        const char *e = getenv("ALBW_H3D_WHITE");
        white = e != NULL;
        if (e && strcmp(e, "1")) white_var = atoi(e); /* =<variant>: only that variant, white */
    }
    if (white && white_var >= 0) {
        int wv = 0;
        render_current_program(&wv);
        if (wv != white_var) {
            if (!getenv("ALBW_H3D_WHITE_KEEP")) { render_draw_done(); pthread_mutex_unlock(&g_mx); return; }
            white_now = 0;
        }
    }
    static int skipv = -2;
    if (skipv == -2) { const char *e = getenv("ALBW_H3D_SKIPVAR"); skipv = e ? atoi(e) : -1; }
    if (skipv >= 0) {
        int wv = 0;
        render_current_program(&wv);
        int sk = wv == skipv;
        const RFragState *ff = render_frag_state_read();
        const char *only = getenv("ALBW_H3D_SKIPKIND"); /* dome: depth always+write; stencil: stencil test; fade: blend 6/7 no depth */
        if (sk && only) {
            if (!strcmp(only, "dome")) sk = ff->depth_test && ff->depth_func == 1 && ff->depth_write;
            else if (!strcmp(only, "stencil")) sk = ff->stencil_test && !(ff->depth_test && ff->depth_func == 1);
            else if (!strcmp(only, "fade")) sk = !ff->depth_test && !ff->stencil_test;
        }
        if (sk) { render_draw_done(); pthread_mutex_unlock(&g_mx); return; }
    }
    static int nod = -2, noa = -2;
    if (nod == -2) { const char *e = getenv("ALBW_H3D_NODEPTH"); nod = e ? atoi(e) : -1; }
    if (noa == -2) { const char *e = getenv("ALBW_H3D_NOBLENDVAR"); noa = e ? atoi(e) : -1; }
    {
        static int nc = -2;
        if (nc == -2) { const char *e = getenv("ALBW_H3D_NOCULL"); nc = e && strcmp(e, "1") ? atoi(e) : -1; }
        if (nc >= 0) {
            int wv = 0;
            render_current_program(&wv);
            if (wv == nc) { dvr_native_root_unsupported(DVR_NATIVE_ROOT_OVERRIDE);glDisable(GL_CULL_FACE); render_frag_dirty(); }
        }
    }
    {
        static int dv = -2; static unsigned df;
        if (dv == -2) { const char *e = getenv("ALBW_H3D_DFUNC_VAR"); dv = e ? atoi(e) : -1; const char *f = getenv("ALBW_H3D_DFUNC"); df = f ? (unsigned)strtoul(f, NULL, 0) : 0x0204; }
        if (dv >= 0) {
            int wv = 0;
            render_current_program(&wv);
            if (wv == dv) {
                dvr_native_root_unsupported(DVR_NATIVE_ROOT_OVERRIDE);
                static void (GLPCS *dfn)(GLenum);
                if (!dfn) dfn = (void (GLPCS *)(GLenum))SDL_GL_GetProcAddress("glDepthFunc");
                dfn(df); render_frag_dirty();
            }
        }
    }
    if (nod >= 0 || noa >= 0) { /* debug: no depth test / no blending for one variant */
        int wv = 0;
        render_current_program(&wv);
        if(wv==nod||wv==noa)dvr_native_root_unsupported(DVR_NATIVE_ROOT_OVERRIDE);
        if (wv == nod) glDisable(GL_DEPTH_TEST);
        if (wv == noa) glDisable(GL_BLEND);
        if (wv == nod && getenv("ALBW_H3D_NOCULL") && !strcmp(getenv("ALBW_H3D_NOCULL"), "1")) glDisable(GL_CULL_FACE);
        if (wv == nod && getenv("ALBW_H3D_NOSTENCIL")) glDisable(0x0B90 /* GL_STENCIL_TEST */);
        if (wv == nod && getenv("ALBW_H3D_NOLOGIC")) glDisable(0x0BF2);
        if (wv == nod && getenv("ALBW_H3D_FULLMASK")) {
            static void (GLPCS *cm)(GLboolean, GLboolean, GLboolean, GLboolean);
            if (!cm) cm = (void (GLPCS *)(GLboolean, GLboolean, GLboolean, GLboolean))SDL_GL_GetProcAddress("glColorMask");
            if (cm) cm(1, 1, 1, 1);
        }
    }
    if (white && white_now) { /* debug: geometry coverage only (logic op SET, no depth test / culling) */
        dvr_native_root_unsupported(DVR_NATIVE_ROOT_OVERRIDE);
        static void (GLPCS *logic)(GLenum);
        if (!logic) logic = (void (GLPCS *)(GLenum))SDL_GL_GetProcAddress("glLogicOp");
        glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE);
        glEnable(0x0BF2 /* GL_COLOR_LOGIC_OP */); if (logic) logic(getenv("ALBW_H3D_LOGICCOPY") ? 0x1503 /* GL_COPY */ : 0x150F /* GL_SET */);
    }
    static int qvar = -2;
    static unsigned qn;
    static GLuint qid;
    static void (GLPCS *pGenQ)(GLsizei, GLuint *), (GLPCS *pBeginQ)(GLenum, GLuint), (GLPCS *pEndQ)(GLenum), (GLPCS *pGetQ)(GLuint, GLenum, GLuint *);
    int qon = 0;
    const uint8_t *q_before = NULL;
    if (qvar == -2) { const char *e = getenv("ALBW_H3D_QUERY"); qvar = e ? atoi(e) : -1; }
    if (qvar >= 0 && qn < 4000) {
        int wv = 0;
        render_current_program(&wv);
        if (wv == qvar) {
            if (!pGenQ) {
                pGenQ = (void (GLPCS *)(GLsizei, GLuint *))SDL_GL_GetProcAddress("glGenQueries");
                pBeginQ = (void (GLPCS *)(GLenum, GLuint))SDL_GL_GetProcAddress("glBeginQuery");
                pEndQ = (void (GLPCS *)(GLenum))SDL_GL_GetProcAddress("glEndQuery");
                pGetQ = (void (GLPCS *)(GLuint, GLenum, GLuint *))SDL_GL_GetProcAddress("glGetQueryObjectuiv");
                pGenQ(1, &qid);
            }
            pBeginQ(0x8914 /* GL_SAMPLES_PASSED */, qid);
            qon = 1;
            static void (GLPCS *rp)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *);
            if (!rp) rp = (void (GLPCS *)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *))SDL_GL_GetProcAddress("glReadPixels");
            static uint8_t before[240 * 400 * 4];
            rp(0, 0, 240, 400, 0x1908, 0x1401, before);
            q_before = before;
        }
    }
    { extern unsigned long g_render_draws; g_render_draws++; }
    int fog=0;
    /* One bounded actual rasterization query per named fog asset. */
    static unsigned fog_sampled[2];
    static GLuint fog_q;
    static void (GLPCS *fqgen)(GLsizei,GLuint*), (GLPCS *fqbegin)(GLenum,GLuint),
        (GLPCS *fqend)(GLenum), (GLPCS *fqget)(GLuint,GLenum,GLuint*);
    int fi=(op->flags&4u)?0:1, fq=0;
    if((op->flags&12u)&&!qon&&render_env(RENV_DVR_FOG_PROBE)&&fog_sampled[fi]<2){
        if(!fqgen){
            fqgen=(void*)SDL_GL_GetProcAddress("glGenQueries");
            fqbegin=(void*)SDL_GL_GetProcAddress("glBeginQuery");
            fqend=(void*)SDL_GL_GetProcAddress("glEndQuery");
            fqget=(void*)SDL_GL_GetProcAddress("glGetQueryObjectuiv");
        }
        if(fqgen&&fqbegin&&fqend&&fqget){
            if(!fog_q)fqgen(1,&fog_q);
            fqbegin(0x8914,fog_q);fq=1;
        }
    }
    /* Actual colour contribution, not an occlusion-query surrogate.
     * Scoped to at most two named fog draws at each requested frame.
     * Read from the framebuffer which the draw actually modifies. */
    static long fog_at=-2,fog_last=-1;
    static unsigned fog_color_samples;
    if(fog_at==-2){const char *e=getenv("ALBW_DVR_FOG_COLOR_AT");fog_at=e?atol(e):-1;}
    extern long g_plat_frames;
    if(fog_last!=g_plat_frames){fog_last=g_plat_frames;fog_color_samples=0;}
    GLint fog_vp[4]={0},fog_read=0,fog_draw=0,fog_pbo=0;
    unsigned char *fog_before=NULL,*fog_native=NULL,*fog_after=NULL;
    size_t fog_pixels=0;
    static void (GLPCS *fog_bind)(GLenum,GLuint);
    static void (GLPCS *fog_read_pixels)(GLint,GLint,GLsizei,GLsizei,GLenum,GLenum,void*);
    if((op->flags&12u)&&fog_at>=0&&g_plat_frames==fog_at&&fog_color_samples<2){
        if(!fog_read_pixels)fog_read_pixels=(void*)SDL_GL_GetProcAddress("glReadPixels");
        if(!fog_bind)fog_bind=(void*)SDL_GL_GetProcAddress("glBindFramebuffer");
        glGetIntegerv(0x0BA2 /* GL_VIEWPORT */,fog_vp);
        glGetIntegerv(0x8CAA,&fog_read);glGetIntegerv(0x8CA6,&fog_draw);
        glGetIntegerv(0x88ED,&fog_pbo); /* GL_PIXEL_PACK_BUFFER_BINDING */
        if(fog_read_pixels&&fog_bind&&!fog_pbo&&fog_vp[2]>0&&fog_vp[3]>0&&
           fog_vp[2]<=4096&&fog_vp[3]<=4096){
            fog_pixels=(size_t)fog_vp[2]*fog_vp[3];
            fog_before=malloc(fog_pixels*4);fog_native=malloc(fog_pixels*4);fog_after=malloc(fog_pixels*4);
            if(fog_before&&fog_native&&fog_after){
                fog_bind(0x8CA8,(GLuint)fog_draw);
                fog_read_pixels(fog_vp[0],fog_vp[1],fog_vp[2],fog_vp[3],GL_RGBA,GL_UNSIGNED_BYTE,fog_before);
                fog_bind(0x8CA8,(GLuint)fog_read);
            }else{free(fog_before);free(fog_native);free(fog_after);fog_before=fog_native=fog_after=NULL;}
        }
    }
    DvrFogTimer *ft=dvr_fog_timing_begin(op->flags,fog_before!=NULL||fq||qon);
    unsigned instances=0;int receiver=0;
    int watching=dvr_native_root_watching();
    DvrCmdDrawIssued issued;
    if(watching)issued=(DvrCmdDrawIssued){.count=op->u.ext.b,.primitive=op->u.ext.c%3,.indexed=1,.index_u16=!!u16,.ext=1};
    int corrected=dvr_shadow_receiver_draw(op,PRIM[op->u.ext.c % 3],u16?GL_UNSIGNED_SHORT:GL_UNSIGNED_BYTE,&receiver);
    if(watching&&(corrected||receiver))dvr_native_root_block(DVR_NATIVE_ROOT_OVERRIDE);
    if(!corrected)
        instances=dvr_draw_batch(PRIM[op->u.ext.c % 3], (GLsizei)op->u.ext.b, u16 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_BYTE, v,watching?&issued:NULL);
    if(watching) {
        if(corrected||receiver)dvr_native_root_block(DVR_NATIVE_ROOT_OVERRIDE);
        dvr_native_root_draw_issued(&issued);
    }
    if (interp_capturing())
        h3d_interp_capture(v,ib,op,u16,white||skipv>=0||nod>=0||noa>=0||qon||noat>=0||
                           getenv("ALBW_H3D_NOCULL")||getenv("ALBW_H3D_DFUNC_VAR"),
                           g_dvr_batch_offsets,instances,receiver);
    if(two_sided){
        /* Report actual issued draws, not merely a loaded model or a
         * successful binding. One initial receipt and one at the requested
         * test frame; do not flood the ordinary runtime log. */
        static int reported;
        static long at=-2,last=-1;
        if(at==-2){const char *e=getenv("ALBW_DVR_TREE_TWOSIDED_AT");at=e?atol(e):-1;}
        int probe=at>=0&&g_plat_frames==at;
        if(!reported||(probe&&last!=g_plat_frames)){
            fprintf(stderr,"DVR_TREE_TWOSIDED: f=%ld capture_probe=%d indices=%u\n",
                g_plat_frames,probe,(unsigned)op->u.ext.b);
            reported=1;last=g_plat_frames;
        }
    }
    if(ft){dvr_ft_end(0x88bf);dvr_ft_begin(0x88bf,ft->q[1]);ft->cpu_ns=SDL_GetTicksNS();}
    if(fog_before){
        fog_bind(0x8CA8,(GLuint)fog_draw);
        fog_read_pixels(fog_vp[0],fog_vp[1],fog_vp[2],fog_vp[3],GL_RGBA,GL_UNSIGNED_BYTE,fog_native);
        fog_bind(0x8CA8,(GLuint)fog_read);
    }
    if(op->flags&12u)fog=dvr_fog_extend(v,ib,op);
    if(fog)dvr_native_root_unsupported(DVR_NATIVE_ROOT_OVERRIDE);
    if(ft){ft->cpu_ns=SDL_GetTicksNS()-ft->cpu_ns;dvr_ft_end(0x88bf);ft->extended=fog;ft->pending=1;}
    if(fog_before){
        fog_bind(0x8CA8,(GLuint)fog_draw);
        fog_read_pixels(fog_vp[0],fog_vp[1],fog_vp[2],fog_vp[3],GL_RGBA,GL_UNSIGNED_BYTE,fog_after);
        fog_bind(0x8CA8,(GLuint)fog_read);
        size_t changed=0,positive=0,native_changed=0,extension_changed=0,overlap=0;
        uint64_t sum=0,bright=0,native_sum=0,extension_sum=0;
        unsigned max_delta=0,cells[16]={0};
        for(size_t i=0;i<fog_pixels;i++){
            int dm=0,pm=0,nm=0,em=0;
            for(int c=0;c<3;c++){
                int nd=abs((int)fog_native[i*4+c]-(int)fog_before[i*4+c]);
                int ed=abs((int)fog_after[i*4+c]-(int)fog_native[i*4+c]);
                native_sum+=nd;extension_sum+=ed;
                if(nd>nm)nm=nd;
                if(ed>em)em=ed;
                int d=(int)fog_after[i*4+c]-(int)fog_before[i*4+c];
                int ad=abs(d);sum+=(unsigned)ad;
                if(d>0)bright+=(unsigned)d;
                if(ad>dm)dm=ad;
                if(d>pm)pm=d;
            }
            if(nm>1)native_changed++;
            if(em>1)extension_changed++;
            if(nm>1&&em>1)overlap++;
            if(dm>1)changed++;
            if(pm>1){positive++;cells[(i/(size_t)fog_vp[2])*4/fog_vp[3]*4+(i%(size_t)fog_vp[2])*4/fog_vp[2]]++;}
            if((unsigned)dm>max_delta)max_delta=dm;
        }
        unsigned occupied=0;for(int k=0;k<16;k++)occupied+=cells[k]>0;
        uint16_t b;
        const float *u=render_vs_floats(&b);
        fprintf(stderr,"DVR_FOG_COLOR: f=%ld name=%s expanded=%d pixels=%zu changed=%zu positive=%zu mean_abs=%.5f mean_positive=%.5f max=%u cells=%u/16 c21=%.5f,%.5f,%.5f,%.5f vsb=%x\n",
            g_plat_frames,fi?"PEForestFog":"PEMorningFog",fog,fog_pixels,changed,positive,
            (double)sum/(3*fog_pixels),(double)bright/(3*fog_pixels),max_delta,occupied,
            u[84],u[85],u[86],u[87],b);
        fprintf(stderr,"DVR_FOG_EXTENSION_COLOR: f=%ld name=%s original_pixels=%zu extension_pixels=%zu overlap=%zu original_mean=%.5f extension_mean=%.5f\n",
            g_plat_frames,fi?"PEForestFog":"PEMorningFog",native_changed,extension_changed,overlap,
            (double)native_sum/(3*fog_pixels),(double)extension_sum/(3*fog_pixels));
        free(fog_before);free(fog_native);free(fog_after);fog_color_samples++;
    }
    if(fq){
        GLuint samples=0;fqend(0x8914);fqget(fog_q,0x8866,&samples);
        fprintf(stderr,"DVR_FOG_RASTER: name=%s samples=%u\n",fi?"PEForestFog":"PEMorningFog",samples);
        ++fog_sampled[fi];
    }

    if (qon) {
        pEndQ(0x8914);
        GLuint r = 0;
        pGetQ(qid, 0x8866 /* GL_QUERY_RESULT */, &r);
        uint16_t bb;
        const float *cc = render_vs_floats(&bb);
        const RFragState *ff = render_frag_state_read();
        fprintf(stderr, "h3d-query: draw %u count %u samples %u atest %u/%u/%u depth %u/%u stencil %u cull %u blend %u logic %u cmask %x\n",
                g_st.draws, op->u.ext.b, r, ff->alpha_test, ff->alpha_func, ff->alpha_ref, ff->depth_test, ff->depth_func,
                ff->stencil_test, ff->cull, ff->blend_enable, ff->logic_enable, ff->color_mask);
        (void)cc;
        {
            static void (GLPCS *rpd)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *);
            if (!rpd) rpd = (void (GLPCS *)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *))SDL_GL_GetProcAddress("glReadPixels");
            float dz[5];
            static const int px[5][2] = {{120, 200}, {60, 100}, {180, 300}, {60, 300}, {180, 100}};
            for (int k = 0; k < 5; k++) rpd(px[k][0], px[k][1], 1, 1, 0x1902 /* DEPTH_COMPONENT */, 0x1406, &dz[k]);
            fprintf(stderr, "h3d-query:   depth %.6f %.6f %.6f %.6f %.6f\n", dz[0], dz[1], dz[2], dz[3], dz[4]);
        }
        if (q_before) {
            const uint8_t *before = q_before;
            static void (GLPCS *rp)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *);
            if (!rp) rp = (void (GLPCS *)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *))SDL_GL_GetProcAddress("glReadPixels");
            static uint8_t after[240 * 400 * 4];
            rp(0, 0, 240, 400, 0x1908, 0x1401, after);
            unsigned ch = 0, fx = 0, fy = 0;
            for (unsigned i = 0; i < 240 * 400; i++)
                if (memcmp(before + 4 * i, after + 4 * i, 4)) { if (!ch) { fx = i % 240; fy = i / 240; } ch++; }
            float fd = -1;
            if (ch) {
                static void (GLPCS *rpd2)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *);
                if (!rpd2) rpd2 = (void (GLPCS *)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *))SDL_GL_GetProcAddress("glReadPixels");
                rpd2((GLint)fx, (GLint)fy, 1, 1, 0x1902, 0x1406, &fd);
            }
            fprintf(stderr, "h3d-query:   depth-at-first %.6f\n", fd);
            fprintf(stderr, "h3d-query:   readback changed %u first (%u,%u) before %u %u %u %u after %u %u %u %u\n", ch, fx, fy,
                    before[4 * (fy * 240 + fx)], before[4 * (fy * 240 + fx) + 1], before[4 * (fy * 240 + fx) + 2], before[4 * (fy * 240 + fx) + 3],
                    after[4 * (fy * 240 + fx)], after[4 * (fy * 240 + fx) + 1], after[4 * (fy * 240 + fx) + 2], after[4 * (fy * 240 + fx) + 3]);
        }
        {
            static void (GLPCS *gb)(GLenum, GLboolean *), (GLPCS *gi)(GLenum, GLint *);
            if (!gb) { gb = (void (GLPCS *)(GLenum, GLboolean *))SDL_GL_GetProcAddress("glGetBooleanv"); gi = (void (GLPCS *)(GLenum, GLint *))SDL_GL_GetProcAddress("glGetIntegerv"); }
            GLboolean m[4] = {0}; GLint fbo = 0, bl = 0, bs = 0, bd = 0, lo = 0, dt = 0, st = 0, prog = 0, db = 0;
            gb(0x0C23 /* COLOR_WRITEMASK */, m); gi(0x8CA6 /* DRAW_FRAMEBUFFER_BINDING */, &fbo);
            gi(0x0BE2, &bl); gi(0x80C9 /* BLEND_SRC_RGB */, &bs); gi(0x80C8 /* BLEND_DST_RGB */, &bd); gi(0x0BF2, &lo);
            gi(0x0B71, &dt); gi(0x0B90, &st); gi(0x8B8D /* CURRENT_PROGRAM */, &prog); gi(0x0C01 /* DRAW_BUFFER */, &db);
            fprintf(stderr, "h3d-query:   gl mask %d%d%d%d fbo %d blend %d %x/%x logic %d depth %d stencil %d prog %d drawbuf %x\n",
                    m[0], m[1], m[2], m[3], fbo, bl, bs, bd, lo, dt, st, prog, db);
        }
        qn++;
    }
    if (white && white_now) glDisable(0x0BF2);
    if (white || nod >= 0 || noa >= 0) render_frag_dirty();
    if (tracked_attrs) render_draw_done_h3d(have);
    else render_draw_done();
    pthread_mutex_unlock(&g_mx);
    g_st.draws++;
    snap_maybe();
}

static void ext_op(const ROp *op) {
    if (!gl_ok()) {dvr_native_root_unsupported(DVR_NATIVE_ROOT_OVERRIDE);return;}
    const uint32_t a = op->u.ext.a, b = op->u.ext.b, c = op->u.ext.c;
    switch (op->u.ext.kind) {
    case H3D_VTX:
        g_cur = (H3dVtx *)op->u.ext.ptr;
        if (dvr_native_observing()&&!dvr_native_closure_tracking()) dvr_layout_selected(g_cur,0);
        g_cur_dvr_foliage = g_cur && (op->flags & H3D_VTX_DVR_FOLIAGE);
        { /* debug: ALBW_H3D_VTXTRACE=1: each vertex layout once (buffers, attributes, constants) */
            static int vt = -1;
            static const void *seen[4096]; static unsigned nseen;
            if (vt < 0) vt = getenv("ALBW_H3D_VTXTRACE") != NULL;
            int known = 0;
            for (unsigned i = 0; vt && i < nseen; i++) if (seen[i] == g_cur) { known = 1; break; }
            if (vt && !known && g_cur && nseen < 4096) {
                seen[nseen++] = g_cur;
                char line[512]; int o = 0;
                for (int i = 0; i < g_cur->nattr && i < 12; i++) {
                    const H3dAttr *a = &g_cur->attr[i];
                    if (a->fixed)
                        o += snprintf(line + o, sizeof line - (size_t)o, " v%u=const(%g %g %g %g)", a->reg, (double)a->value[0],
                                      (double)a->value[1], (double)a->value[2], (double)a->value[3]);
                    else
                        o += snprintf(line + o, sizeof line - (size_t)o, " v%u:t%u x%u@%u", a->reg, a->type, a->comps, a->offset);
                }
                fprintf(stderr, "h3d-vtx: %p buffers %u stride %u attrs %u:%s\n", (void *)g_cur, g_cur->nbuffers, g_cur->stride, g_cur->nattr, line);
            }
        }
        break;
    case H3D_DRAW: draw(op); break;
    case H3D_DVR_BATCH: g_dvr_batch_offsets=(const float *)op->u.ext.ptr;g_dvr_batch_count=op->u.ext.a;break;
    case H3D_TEXADDR: {
        RTexUnit *u = render_texunit(op->unit);
        u->addr = (uintptr_t)a;
        u->w = (uint16_t)(b & 0xFFFF);
        u->h = (uint16_t)(b >> 16);
        u->fmt = (uint8_t)(c & 0xFF);
        u->max_level = (uint8_t)((c >> 8) & 0xF);
        u->min_level = (uint8_t)((c >> 12) & 0xF);
        break;
    }
    case H3D_TEXPARAM: {
        RTexUnit *u = render_texunit(op->unit);
        u->wrap_s = a & 3;
        u->wrap_t = (a >> 4) & 3;
        u->mag = (a >> 8) & 1;
        u->min = (a >> 12) & 7;
        u->type = (a >> 16) & 7;
        memcpy(u->border, &b, 4);
        u->lod_bias = op->u.ext.f[0];
        break;
    }
    case H3D_TEXCFG: render_set_texconfig((int)a, (int)b); break;
    case H3D_PROGRAM:
        g_mat_variant = (int)a;
        render_set_program_variant(RPROG_H3D_DEFAULT, (int)a);
        break;
    case H3D_BLENDCOLOR: render_frag_set_blend_color(&a); break;
    case H3D_TEXBORDER: memcpy(render_texunit(op->unit)->border, &a, 4); break;
    case H3D_FRAGLIGHT_UNUSED: case H3D_DVR_FOG_TAG: break;
    default: dvr_native_root_unsupported(DVR_NATIVE_ROOT_OVERRIDE);break;
    }
}

int h3d_translate_call(uint32_t addr, uint32_t bytes, ROp **out) __attribute__((weak));
static int ext_call(uintptr_t addr, uint32_t size) {
    {   /* debug: ALBW_H3D_CALL_TRACE=<lo>-<hi> (hex addresses): log every executed blob CALL in range */
        static uintptr_t lo = 1, hi = 0;
        if (lo == 1) { const char *e = getenv("ALBW_H3D_CALL_TRACE"); lo = 0; if (e) { char *x; lo = strtoul(e, &x, 16); hi = *x == '-' ? strtoul(x + 1, NULL, 16) : lo; } }
        if (hi && addr >= lo && addr <= hi) { extern long g_plat_frames __attribute__((weak));
            fprintf(stderr, "h3d-call: f=%ld blob %#lx size %u %s\n", &g_plat_frames ? g_plat_frames : 0L, (unsigned long)addr, size, blob_find(addr) ? "" : "(never decoded)"); }
    }
    pthread_mutex_lock(&g_mx);
    Blob *b = blob_find(addr);
    if (!b) {
        pthread_mutex_unlock(&g_mx);
        {   /* a command block the game built at run time (the wall painting strip): translated
               now, at every CALL (sdk/h3d.c h3d_translate_call) */
            ROp *tops = NULL;
            int tn = h3d_translate_call ? h3d_translate_call((uint32_t)addr, size, &tops) : 0;
            if (tn > 0) {
                if (dvr_native_observing()) {
                    dvr_native_blob_enter(addr,tops,(uint32_t)tn,0);
                    for (int i=0;i<tn;i++) { dvr_native_blob_op((uint32_t)i); dvr_native_recorded_op(&tops[i]); }
                    dvr_native_blob_leave();
                } else for (int i=0;i<tn;i++) render_exec_op(&tops[i]);
                free(tops);
                return 1;
            }
            free(tops);
        }
        static int mt = -1;   /* ALBW_H3D_MISS_TRACE=1: CALLs of blobs that were never decoded */
        if (mt < 0) mt = getenv("ALBW_H3D_MISS_TRACE") != NULL;
        if (mt) { extern long g_plat_frames __attribute__((weak));
                  fprintf(stderr, "h3d-miss: f=%ld blob %#lx size %u\n", &g_plat_frames ? g_plat_frames : 0L, (unsigned long)addr, size); }
        return 0;
    }
    int n = b->n;
    const int observe=dvr_native_observing();
    uint64_t revision=0;
    if(observe) { uint64_t p=dvr_native_profile_begin(); revision=dvr_blob_revision(addr); dvr_native_profile_end(p); }
    ROp stack_ops[64];
    ROp *ops = n <= 64 ? stack_ops : xrealloc(NULL, sizeof *ops * (size_t)n); /* the table may change while running */
    if (n) memcpy(ops, b->ops, sizeof *ops * (size_t)n);
    pthread_mutex_unlock(&g_mx);
    g_st.blob_calls++;
    if (observe) {
        dvr_native_blob_enter(addr,ops,(uint32_t)n,revision);
        for (int i=0;i<n;i++) { dvr_native_blob_op((uint32_t)i); dvr_native_recorded_op(&ops[i]); }
        dvr_native_blob_leave();
    } else for (int i=0;i<n;i++) render_exec_op(&ops[i]);
    if (ops != stack_ops) free(ops);
    (void)size;
    return 1;
}

void h3d_mem_written(uintptr_t addr, size_t size) __attribute__((weak)); /* sdk/h3d.c: pending LUTs */
static void ext_mem(uintptr_t addr, size_t size) {
    if (h3d_mem_written) h3d_mem_written(addr, size);
    uintptr_t e = addr + size;
    pthread_mutex_lock(&g_mx);
    for (size_t i = 0; i < g_nvtx; i++) {
        H3dVtx *v = g_vtx[i];
        if (v->addr < e && (uintptr_t)v->addr + (uintptr_t)v->verts * v->stride > addr) v->dirty = 1;
        for (int k = 1; h3d_vtx_ext(v) && k < v->nbuffers && k < H3D_MAX_VBUF; k++)   /* the other vertex buffers */
            if (v->baddr[k] < e && (uintptr_t)v->baddr[k] + (uintptr_t)v->verts * v->bstride[k] > addr) v->dirty = 1;
    }
    for (size_t i = 0; i < g_nib; i++)
        if (g_ib[i]->addr < e && g_ib[i]->addr + ((uintptr_t)g_ib[i]->count << g_ib[i]->u16) > addr) g_ib[i]->dirty = 1;
    pthread_mutex_unlock(&g_mx);
}

/* frame interpolation entry state: the bound layout (by value) and material shader */
static size_t ext_entry(void *out, size_t cap) {
    struct { uintptr_t cur; int32_t mat_variant, has; H3dVtx v; } e;
    if (cap < sizeof e) return 0;
    memset(&e, 0, sizeof e);
    pthread_mutex_lock(&g_mx);
    e.cur = (uintptr_t)g_cur;
    e.mat_variant = g_mat_variant;
    if (g_cur) { e.has = 1; memcpy(&e.v, g_cur, sizeof e.v); }
    pthread_mutex_unlock(&g_mx);
    memcpy(out, &e, sizeof e);
    return sizeof e;
}

static void init_once(void) {
    RenderExt e = {ext_op, ext_call, ext_mem, RENDER_VS_H3D, h3d_variant_defines, ext_entry};
    render_set_ext(&e);
}

void h3d_init(void) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, init_once);
}
