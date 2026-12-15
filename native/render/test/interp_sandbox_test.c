/* Headless sandbox-leak gate for the frame-interpolation replay (render/interp.c, render.c render_replay_*):
 * frame A is captured, B replays it (identity, alpha 1), C is the next canonical frame. The whole suite runs
 * twice (fork): against a strict desktop GL 3.3 core mock and against a GLES 3.2 mock (g_gl_es = 1).
 *
 * The mock GL is a small symbolic rasteriser: every texture / renderbuffer-like attachment has a content value
 * (real bytes for uploads, a hash of what was written for render targets), every draw has a digest of what it
 * would read (program + its uniform values, fixed-function state, bound textures' contents + parameters, the
 * vertices / indices it fetches through the bound VAO), and a blit / clear / draw updates its destination
 * content from those. GL object names never enter a content value, so runs that allocate different names
 * (B makes twins) still compare equal when they rendered the same thing.
 *
 *   1. B never writes (draw / clear / blit / upload) an object that exists outside the replay: live
 *      attachments are never writable in B; B draws only into twins, and its twin of the top display ends with
 *      exactly the canonical frame A's display content.
 *   2. B's fog / fragment-lighting LUTs and its presentation target are dedicated objects; every canonical
 *      texture (screens, surfaces, LUTs) has the same content after B as before.
 *   3. R.vbo_off / R.ibo_off, R.st, the deferred fills and the spec generations are unperturbed by B, and frame
 *      C after B is identical (every draw digest, every surface / display content) to C without B (fork).
 *   4. the exact closure prunes the bottom-screen-only pass; without seeding, a frame reading attachments from
 *      before the capture is rejected (UNCAPTURED_DEP); with seeding it replays exactly.
 *   5. invalidation / configuration generation bumps from another thread - during the capture, after the seal,
 *      in the middle of the replay - make the whole frame fall back (nothing partial is presented).
 *   6. canonical re-uploads / replaces a texture in its own object (never a new one); a retained frame sampling it
 *      becomes ineligible (TEX_MUTATED); replay-owned objects retire behind independent fences / the no-sync grace.
 *   7. ALBW_INTERP_PERF=1 telemetry counters and percentiles.
 *   8. the strict mock: GL_ELEMENT_ARRAY_BUFFER bound / specified with VAO 0 (desktop core), an FBO left with a
 *      read / draw buffer naming a missing attachment (incomplete), GL_COLOR_LOGIC_OP on GLES - all counted
 *      as violations that must stay 0; staging upload / FBO completeness failures fall back cleanly.
 *   9. C right after B with no render_frame_end and no state re-emitted; shared-depth row-offset transfers with
 *      their separate post-transfer clear node; read-only depth pruning; RTT self-feedback rejection.
 *  10. invalidation only when needed: in-submission DMAs / unchanged fog keys / identical LUT and blob
 *      registrations never reject a capture; a changed fog key / LUT / blob, an overlapping H3D forget do.
 *  11. texture pack: an oversized replacement keeps the entry's GL object; a same-content re-upload keeps
 *      the shown replacement (and the retained frame eligible); the post-scan-out race.
 *  12. a cube unit keeps its paired 2D binding; H3D draws replay the uploaded bytes (not mutated guest RAM);
 *      fragment-lighting rows replay from immutable copies.
 *  13. H3D model draws go through the real render/h3d.c extension (a decoded blob CALL in every game_frame, A, B
 *      and C alike): captured, in the closure and replayed (counted) - a rejected H3D capture fails the suite.
 *      Needs guest addresses below 4 GiB: always on Linux (64 / 32-bit), skipped on arm64 macOS.
 *  14. GL errors never produce INTERP_REPLAYED: a failed seed copy (capture or replay) or replayed blit falls
 *      back; a failed texture-pack upload keeps the entry's object and rejects a capture in progress.
 *  15. the graph: no depth dependency for a draw with depth and stencil tests off; sampling the attached depth
 *      texture is rejected even with depth writes masked; a frame's first cube draw captures the inherited 2D
 *      binding explicitly (or is rejected); H3D forgets overlap entries that start before the range; a LUT
 *      replacement racing the row upload; render_display_register bumps inside the render lock.
 *  16. a GL error of a captured CANONICAL command (the top transfer, a draw) fails the capture whoever drains it
 *      (another component through gl_err_drain, a seed copy's drain, the seal's): the window's sticky flag.
 *  17. a rejected texture bind (tp_drain, a new entry's first bind in tex_upload) or no texture name at all: the
 *      upload never lands in the unit's previous binding; inside a capture the error fails it.
 *  18. an enabled zero-size cube unit (samples an inherited cube map) is never captured.
 *  19. the physical GL state canonical commands inherit (every unit's bindings, framebuffers, masks, scissor...) is
 *      exactly restored after a seed snapshot and after a replay: the next canonical frame is identical (fork).
 *  20. a cube draw's paired render-target binding is a graph read (its twin is made) and never its own attachment.
 *  21. each replay-side GL error check on its own (seed copy, replayed blit, the end-of-replay check).
 *  22. every replay (run_b): no parameter of a non-replay texture written, no sampler left bound, the current generic
 *      vertex attribute values and every VAO the replay did not create (VAO 0 included) exactly as found.
 *  23. reviewer probes, each as a differential run (fork) where canonical output matters - draw trace, display /
 *      surface content, every texture entry's content + raw parameters and the name-normalised GL context state
 *      must be identical with and without the capture / replay: a program-binary save draining a rejected draw's
 *      error; glUnmapBuffer GL_FALSE (GLES: re-specified, capture failed); a rejected tp_drain bind after the seal;
 *      one texture on two units with different mip / filter requests; replay sampler state vs a canonical cube draw;
 *      no framebuffer name for the seeds (default framebuffer never touched); an inherited binding whose texture
 *      is re-uploaded (nothing bound is deleted); the cube-pair query's active-unit restore; a rejected block copy.
 *      The mock samples with the bound sampler object's state when there is one, else the texture's (effective
 *      level range, border colour only with CLAMP_TO_BORDER), cube maps included.
 *  24. closure re-check: a rejected first bind of every fresh name the interpolation paths bind (scan-out texture /
 *      framebuffer, staging buffer, replay VAO or no VAO name, H3D index buffer, combined framebuffer) writes
 *      nothing through what stays bound; a surface without a framebuffer never touches framebuffer 0 and is never
 *      captured; a foreign sampler bound at capture open or inside the capture: not captured; generic attribute
 *      values put back. No FBO attachment is ever re-pointed (g_reattach).
 *  25. closure re-check #2: an H3D draw dropped by a rejected first bind (index buffer, model VAO, vertex buffer) leaves
 *      the bound VAO as found (regular -> dropped H3D -> regular draw); a foreign sampler on the LUT units (4, 6);
 *      another GL user's timer query across a replay; every generic attribute value snapshotted before the replay's
 *      first draw (desktop: an enabled array's value is undefined after a draw); the canonical fog LUT's first bind;
 *      an incomplete combined framebuffer is never cached; a transfer to a display image without a framebuffer clears
 *      nothing, marks nothing shown and is made again; no write through texture 0 for an RTT surface without its
 *      texture; the ALBW_RENDER_DUMP readers never read framebuffer 0.
 */
#define _GNU_SOURCE
#include "../render.h"
#include "../texpack.h"
#include "../texdecode.h"
#include "../fraglight.h"
#include "../h3d.h"
#include "../dvr_command_native.h"
#ifdef DVR_NATIVE_STRICT_EGL
#include "../dvr_stream_gl.h"
#include <EGL/egl.h>
#endif
#include "../interp.h"
#include "../prog_cache.h"
#include "../../platform/gl.h"

#include <limits.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef DVR_H3D_REAL_PMEM_TEST
#include "../../runtime/runtime.h"
#include <stdarg.h>
#endif

static int g_failures;
#define CHECK(cond)                                                                           \
    do {                                                                                      \
        if (!(cond)) {                                                                        \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                   \
            g_failures++;                                                                     \
        }                                                                                     \
    } while (0)

/* ================================================================== hashing */

static uint64_t h_mix(uint64_t h, uint64_t v) {
    h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    h *= 0xFF51AFD7ED558CCDull;
    return h ^ (h >> 29);
}
static uint64_t h_bytes(uint64_t h, const void *p, size_t n) {
    const uint8_t *b = p;
    uint64_t f = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < n; i++) f = (f ^ b[i]) * 0x100000001b3ull;
    return h_mix(h_mix(h, f), n);
}
static uint64_t h_f(uint64_t h, float f) { uint32_t u; memcpy(&u, &f, 4); return h_mix(h, u); }

/* ================================================================== mock GL objects */

#define MAXN 65536
/* sampler state, raw (texture objects and sampler objects alike), GL defaults from mpar_init */
typedef struct { GLint min, mag, ws, wt; float minlod, maxlod, lb, bc[4]; } MPar;
static void mpar_init(MPar *p) {
    memset(p, 0, sizeof *p);
    p->min = 0x2702; p->mag = 0x2601; p->ws = p->wt = 0x2901; p->minlod = -1000; p->maxlod = 1000;
}
typedef struct {
    int alive, replay;       /* created while render_replaying() */
    int w, h;
    uint8_t *px; size_t pxn; /* real level-0 bytes (uploads), else NULL */
    uint64_t sym;            /* symbolic content when px == NULL */
    uint64_t mip;            /* other levels / faces */
    MPar p;                  /* sampler parameters */
    GLint base, maxlev, swz; /* texture-only state: BASE_LEVEL, MAX_LEVEL, SWIZZLE_A */
    int deleted;
    int bound_once;          /* bound at least once (a fresh name's first bind is the rejectable one) */
} MTex;
typedef struct { int alive, replay; GLuint color, depth; int draw_none, read_none; int bound_once; } MFbo;
typedef struct {
    int alive, replay; uint8_t *b; size_t n; int bound_once;
    int immutable;   /* glBufferStorageEXT: the store cannot be re-specified (glBufferData: GL_INVALID_OPERATION) */
    int pmap;        /* mapped persistently: the pointer handed out is b itself */
} MBuf;
typedef struct {
    int en[16]; GLuint buf[16]; size_t off[16]; GLsizei stride[16]; GLint cnt[16]; GLenum type[16];
    GLuint ebo;
    int alive, replay, bound_once;   /* (not part of what a draw fetches: vao_hash covers en..ebo) */
} MVao;
typedef struct { uint64_t u[32]; int set[32]; GLint fog0; GLint tc[4]; } MProg;   /* tc: texcfg as uploaded */

static MTex *g_tex;
static MFbo *g_fbo;
static MBuf *g_buf;
static MVao *g_vao;
static MProg *g_prog;    /* by program id - 50000 */
static GLuint g_next_id = 10, g_next_prog = 50000;
static int g_fence_signaled = 1;
static uintptr_t g_fence_upto;     /* fences with id <= this have signalled (independent signalling) */
static unsigned g_fences;
/* strict-profile accounting: every one of these must stay 0 */
static unsigned g_core_violations; /* GL_ELEMENT_ARRAY_BUFFER bound / specified with VAO 0 (desktop core) */
static unsigned g_es_violations;   /* GL_COLOR_LOGIC_OP on OpenGL ES */
static unsigned g_incomplete;      /* glCheckFramebufferStatus that is not COMPLETE */
/* fault injection */
static int g_inject_upload_oom;    /* next glBuffer(Sub)Data on GL_COPY_WRITE_BUFFER: GL_OUT_OF_MEMORY */
static int g_inject_fbo_incomplete;   /* FBOs created while replaying report incomplete */
static int g_inject_teximage_oom;  /* next level-0 glTexImage2D with data: GL_OUT_OF_MEMORY, nothing specified */
/* Test-local byte receipt for the 16x16 + 8x8 RGBA native upload fixture.
 * The ordinary mock stores only a digest of lower mip levels. */
static int g_reuse_probe_on;
static GLuint g_reuse_probe_tex;
static uint8_t g_reuse_probe_bytes[16*16*4 + 8*8*4];
static unsigned g_reuse_probe_levels;
static int g_inject_blit_err;      /* next glBlitFramebuffer: GL_INVALID_OPERATION, nothing copied */
static int g_inject_draw_err;      /* n: the n-th glDraw* from now: GL_INVALID_OPERATION, nothing drawn */
static int g_inject_gentex_zero;   /* n: the next n glGenTextures: no names (0) and GL_OUT_OF_MEMORY */
static GLuint g_inject_bind_reject;   /* next glBindTexture of this name: GL_INVALID_OPERATION, binding unchanged */
static int g_inject_genfbo_zero;   /* while set: glGenFramebuffers gives no names (0) and GL_OUT_OF_MEMORY */
static unsigned g_genfbo_zero_hits;
static unsigned g_default_fb_touch;   /* read / draw buffer / clear state of the default framebuffer touched */
static uint64_t g_last_eff0;   /* the last draw: what unit 0 sampled with (texture parameters or sampler) */
static unsigned g_canon_bound_deletes;   /* a non-replay texture deleted while still bound on some unit */
static GLenum g_gl_error;
/* review #4 injections */
static int g_inject_bind_reject_next;   /* the next generated texture name: its first bind is rejected */
static int g_inject_fresh_bind_unit;    /* u + 1: the next first bind of a fresh texture name on unit u is rejected */
static int g_inject_fresh_fbo_bind = -1;   /* k >= 0: skip k first binds of fresh FBO names, reject the next one */
static int g_inject_genbuf_zero;        /* next glGenBuffers: no name (0) and GL_OUT_OF_MEMORY */
static int g_inject_fence_err;          /* next glFenceSync: no sync object and GL_OUT_OF_MEMORY */
static int g_inject_gensamp_err;        /* next glGenSamplers: names given, GL_OUT_OF_MEMORY raised */
static unsigned g_copy_write_specs;   /* glBuffer(Sub)Data through GL_COPY_WRITE_BUFFER (not VAO state) */
/* closure re-check injections */
static int g_inject_fresh_cw_bind;      /* the next first bind of a fresh buffer name to GL_COPY_WRITE_BUFFER: rejected */
static int g_inject_genvao_zero;        /* next glGenVertexArrays: no name (0) and GL_OUT_OF_MEMORY */
static int g_inject_fresh_vao_bind;     /* the next first bind of a fresh VAO name: GL_INVALID_OPERATION, unchanged */
/* closure re-check #2 injections */
static int g_inject_fresh_ab_bind;      /* the next first bind of a fresh buffer name to GL_ARRAY_BUFFER: rejected */
static int g_inject_canon_incomplete = -1;   /* k >= 0: skip k status checks of non-replay FBOs, report the next incomplete */
static GLuint g_injected_incomplete;   /* ... the FBO it was reported for */
static unsigned g_tex0_writes;   /* parameter / image writes through texture 0 (the default texture) */
static unsigned g_reattach;   /* an FBO attachment re-pointed at another texture (the renderer attaches once per FBO) */
static GLint g_max_tex = 64;       /* GL_MAX_TEXTURE_SIZE */

static struct {
    GLuint draw_fbo, read_fbo, prog, vao, array_buf, copy_write_buf;
    int unit;
    GLuint t2d[8], tcube[8], samp[8];
    float ga[16][4];
    int cap_blend, cap_logic, cap_depth, cap_stencil, cap_cull, cap_po, cap_scissor;
    GLint vp[4], sc[4];
    GLenum depth_func; int depth_mask; int cmask;
    GLenum bf[4], beq[2]; float bcol[4]; GLenum logic;
    GLenum sfunc; GLint sref; GLuint smask, swrite; GLenum sop[3];
    GLenum cull, front; float po_factor, po_units; double dr[2];
} G;

/* the mock's GL context state, the current generic attribute values (ga) included: the replay puts back the ones it
   set (render_replay_end), as it does every binding */
typedef __typeof__(G) GState;
static void gstate_get(GState *out) { memcpy(out, &G, sizeof G); }
static int gstate_eq(const GState *a, const GState *b) { return !memcmp(a, b, sizeof *a); }

/* B accounting */
static unsigned g_live_writes, g_replay_writes, g_b_draws, g_draws;
static uint64_t g_draw_trace;    /* sequence hash of every draw (digest + destination) */
static uint64_t g_canon_trace;   /* the same, canonical draws only (not render_replaying) */
static unsigned g_canon_draws;

static int in_replay(void) { return render_replaying(); }

static GLuint new_name(void) {
    GLuint n = g_next_id++;
    if (n >= MAXN) { fprintf(stderr, "mock: out of names\n"); abort(); }
    return n;
}
static uint64_t tex_content(GLuint t) {
    if (!t || t >= MAXN || !g_tex[t].alive) return 0x5EED;
    const MTex *m = &g_tex[t];
    uint64_t base = m->px ? h_bytes(1, m->px, m->pxn) : m->sym;
    return h_mix(h_mix(base, m->mip), (uint64_t)m->w << 32 | (uint32_t)m->h);
}
typedef struct { int alive, replay; MPar p; } MSamp;
static MSamp g_samp[256];
static unsigned g_nsamp = 1;
static uint64_t par_hash(uint64_t h, const MPar *p) { return h_bytes(h, p, sizeof *p); }
static uint64_t tex_obj_params(GLuint t) {   /* raw object state: what a later canonical draw inherits */
    if (!t || t >= MAXN || !g_tex[t].alive) return 0;
    const MTex *m = &g_tex[t];
    return h_mix(h_mix(h_mix(par_hash(7, &m->p), (uint64_t)m->base), (uint64_t)m->maxlev), (uint64_t)m->swz);
}
/* what a draw sampling texture t on `unit` really samples with (GL 3.3 / ES 3.0 §8.14-8.17): the unit's sampler
   object's state when one is bound, else the texture's; base / max level and swizzle always the texture's. The sampled
   level range is [base, min(MAX_LEVEL, base + ceil(MAX_LOD))] for a mipmapped min filter (a linear blend at an integral
   LOD gives the level above weight 0), the base level alone otherwise; border colour only with CLAMP_TO_BORDER */
static uint64_t tex_eff_params(GLuint t, int unit) {
    if (!t || t >= MAXN || !g_tex[t].alive) return 0;
    const MTex *m = &g_tex[t];
    GLuint sm = unit >= 0 && unit < 8 ? G.samp[unit] : 0;
    const MPar *p = sm && sm < 256 && g_samp[sm].alive ? &g_samp[sm].p : &m->p;
    uint64_t h = h_mix(h_mix(h_mix(h_mix(11, (uint64_t)p->min), (uint64_t)p->mag), (uint64_t)p->ws), (uint64_t)p->wt);
    if (p->ws == 0x812D || p->wt == 0x812D) h = h_bytes(h, p->bc, sizeof p->bc);
    h = h_mix(h_f(h, g_gl_es ? 0.0f : p->lb), (uint64_t)m->swz);
    int mip = p->min != 0x2600 && p->min != 0x2601;
    if (mip) {
        int ml = (int)(p->maxlod >= 1000 ? 1000 : (p->maxlod < 0 ? 0 : p->maxlod + 0.999f));
        int top = m->base + ml < m->maxlev ? m->base + ml : m->maxlev;
        h = h_f(h_mix(h_mix(h, (uint64_t)m->base), (uint64_t)top), p->minlod);
    } else {
        h = h_mix(h, (uint64_t)m->base);
    }
    return h;
}
static void note_write_tex(GLuint t) {
    if (!t || t >= MAXN) return;
    if (in_replay()) {
        if (g_tex[t].replay) g_replay_writes++;
        else g_live_writes++;
    }
}
static void tex_set_sym(GLuint t, uint64_t v) {
    if (!t || t >= MAXN || !g_tex[t].alive) return;
    note_write_tex(t);
    free(g_tex[t].px);
    g_tex[t].px = NULL;
    g_tex[t].pxn = 0;
    g_tex[t].sym = v;
    g_tex[t].mip = 0;
}
static void tex_copy(GLuint dst, GLuint src) {
    if (!dst || dst >= MAXN || !g_tex[dst].alive) return;
    note_write_tex(dst);
    MTex *d = &g_tex[dst];
    const MTex *s = &g_tex[src];
    free(d->px);
    d->px = NULL; d->pxn = 0;
    if (s->px) { d->px = malloc(s->pxn); memcpy(d->px, s->px, s->pxn); d->pxn = s->pxn; }
    d->sym = s->sym;
    d->mip = s->mip;
}
static GLuint bound_tex(GLenum target) {
    if (target == 0x8513 || (target >= 0x8515 && target <= 0x851A)) return G.tcube[G.unit & 7];
    return G.t2d[G.unit & 7];
}

/* ================================================================== mock GL entry points */

int g_gl_es = 0;
int g_gl_err_window;
unsigned g_gl_err_seen;
#define U(x) (void)(x)

static void mk_glClear(GLbitfield m) { U(m); }
static void mk_glFlush(void) {}
static void mk_glReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum t, void *p) {
    U(x); U(y); U(w); U(h); U(f); U(t); U(p);
    if (!G.read_fbo) g_default_fb_touch++;   /* the window's framebuffer read */
}
static void mk_glClearColor(GLclampf r, GLclampf g, GLclampf b, GLclampf a) { U(r); U(g); U(b); U(a); }
static void mk_glViewport(GLint x, GLint y, GLsizei w, GLsizei h) { G.vp[0] = x; G.vp[1] = y; G.vp[2] = w; G.vp[3] = h; }
static void mk_glScissor(GLint x, GLint y, GLsizei w, GLsizei h) { G.sc[0] = x; G.sc[1] = y; G.sc[2] = w; G.sc[3] = h; }
static void set_cap(GLenum cap, int on) {
    switch (cap) {
    case 0x0BE2: G.cap_blend = on; break;
    case 0x0BF2: G.cap_logic = on; break;
    case 0x0B71: G.cap_depth = on; break;
    case 0x0B90: G.cap_stencil = on; break;
    case 0x0B44: G.cap_cull = on; break;
    case 0x8037: G.cap_po = on; break;
    case 0x0C11: G.cap_scissor = on; break;
    default: break;
    }
}
static void es_cap_check(GLenum c) { if (g_gl_es && c == 0x0BF2) g_es_violations++; }   /* no logic op in ES */
static void mk_glEnable(GLenum c) { es_cap_check(c); set_cap(c, 1); }
static void mk_glDisable(GLenum c) { es_cap_check(c); set_cap(c, 0); }
static void mk_glBlendFunc(GLenum s, GLenum d) { G.bf[0] = G.bf[2] = s; G.bf[1] = G.bf[3] = d; }
static void mk_glDepthFunc(GLenum f) { G.depth_func = f; }
static void mk_glDepthMask(GLboolean m) { G.depth_mask = m; }
static const GLubyte *mk_glGetString(GLenum n) { U(n); return (const GLubyte *)"3.3.0 Mock"; }
static GLenum mk_glGetError(void) { GLenum e = g_gl_error; g_gl_error = 0; return e; }
static int g_mock_buffer_storage;   /* the mock exports GL_EXT_buffer_storage (glBufferStorageEXT, persistent maps) */
static const GLubyte *mk_GetStringi(GLenum n, GLuint i) {
    return g_mock_buffer_storage && n == 0x1F03 && i == 0 ? (const GLubyte *)"GL_EXT_buffer_storage" : NULL;
}
static int g_force_tex2d_query_zero;   /* revert probe: GL_TEXTURE_BINDING_2D always answers 0 */
static void mk_glGetIntegerv(GLenum p, GLint *v) {
    if (!v) return;
    switch (p) {
    case 0x0D33: *v = g_max_tex; break;
    case 0x821D: *v = g_mock_buffer_storage ? 1 : 0; break;   /* GL_NUM_EXTENSIONS */
    case 0x84E0: *v = (GLint)(0x84C0 + G.unit); break;
    case 0x8069: *v = g_force_tex2d_query_zero ? 0 : (GLint)G.t2d[G.unit & 7]; break;
    case 0x8514: *v = (GLint)G.tcube[G.unit & 7]; break;
    case 0x8919: *v = (GLint)G.samp[G.unit & 7]; break;
    case 0x8CA6: *v = (GLint)G.draw_fbo; break;
    case 0x8CAA: *v = (GLint)G.read_fbo; break;
    case 0x85B5: *v = (GLint)G.vao; break;
    case 0x8894: *v = (GLint)G.array_buf; break;
    case 0x8F37: *v = (GLint)G.copy_write_buf; break;
    case 0x8B8D: *v = (GLint)G.prog; break;
    case 0x0BA2: memcpy(v, G.vp, sizeof G.vp); break;
    case 0x0C10: memcpy(v, G.sc, sizeof G.sc); break;
    case 0x0B98: *v = (GLint)G.swrite; break;
    case 0x0B92: *v = (GLint)G.sfunc; break;
    case 0x0B97: *v = G.sref; break;
    case 0x0B93: *v = (GLint)G.smask; break;
    case 0x0B94: case 0x0B95: case 0x0B96: *v = (GLint)G.sop[p - 0x0B94]; break;
    case 0x80C9: *v = (GLint)G.bf[0]; break;
    case 0x80C8: *v = (GLint)G.bf[1]; break;
    case 0x80CB: *v = (GLint)G.bf[2]; break;
    case 0x80CA: *v = (GLint)G.bf[3]; break;
    case 0x8009: *v = (GLint)G.beq[0]; break;
    case 0x883D: *v = (GLint)G.beq[1]; break;
    case 0x0B74: *v = (GLint)G.depth_func; break;
    case 0x0B45: *v = (GLint)G.cull; break;
    case 0x0B46: *v = (GLint)G.front; break;
    case 0x0BF0: *v = (GLint)G.logic; break;
    default: *v = 0; break;
    }
}
static void mk_glPixelStorei(GLenum p, GLint v) { U(p); U(v); }
static void mk_glGenTextures(GLsizei n, GLuint *ids) {
    if (g_inject_gentex_zero) {
        g_inject_gentex_zero--;
        for (GLsizei i = 0; i < n; i++) ids[i] = 0;
        g_gl_error = 0x0505;
        return;
    }
    for (GLsizei i = 0; i < n; i++) {
        GLuint t = new_name();
        memset(&g_tex[t], 0, sizeof g_tex[t]);
        g_tex[t].alive = 1;
        g_tex[t].replay = in_replay();
        g_tex[t].sym = 0xDEAD0000;   /* undefined storage: the same in every run */
        mpar_init(&g_tex[t].p);
        g_tex[t].maxlev = 1000;
        g_tex[t].swz = 0x1906;
        ids[i] = t;
        if (g_inject_bind_reject_next) { g_inject_bind_reject_next = 0; g_inject_bind_reject = t; }
    }
}
static void mk_glDeleteTextures(GLsizei n, const GLuint *ids) {
    for (GLsizei i = 0; i < n; i++) {
        GLuint t = ids[i];
        if (!t || t >= MAXN) continue;
        for (int u = 0; u < 8; u++)
            if (g_tex[t].alive && !g_tex[t].replay && (G.t2d[u] == t || G.tcube[u] == t)) g_canon_bound_deletes++;
        free(g_tex[t].px);
        g_tex[t].px = NULL;
        g_tex[t].alive = 0;
        g_tex[t].deleted = 1;
        for (int u = 0; u < 8; u++) { if (G.t2d[u] == t) G.t2d[u] = 0; if (G.tcube[u] == t) G.tcube[u] = 0; }
    }
}
static void mk_glBindTexture(GLenum target, GLuint t) {
    if (g_inject_bind_reject && t == g_inject_bind_reject) { g_inject_bind_reject = 0; g_gl_error = 0x0502; return; }
    if (g_inject_fresh_bind_unit && t && t < MAXN && !g_tex[t].bound_once && G.unit == g_inject_fresh_bind_unit - 1) {
        g_inject_fresh_bind_unit = 0;
        g_gl_error = 0x0502;
        return;
    }
    if (t && t < MAXN) g_tex[t].bound_once = 1;
    if (target == 0x0DE1) G.t2d[G.unit & 7] = t;
    else if (target == 0x8513) G.tcube[G.unit & 7] = t;
}
static void mk_glActiveTexture(GLenum u) { G.unit = (int)(u - 0x84C0); }
static int fmt_bpp(GLenum fmt, GLenum ty) {
    if (ty == GL_UNSIGNED_BYTE && fmt == 0x1908) return 4;
    if (ty == GL_FLOAT && fmt == 0x8227) return 8;    /* RG */
    if (ty == GL_FLOAT && fmt == 0x1908) return 16;
    return 0;
}
static void mk_glTexImage2D(GLenum t, GLint l, GLint ifmt, GLsizei w, GLsizei h, GLint b, GLenum fmt, GLenum ty, const void *p) {
    U(b);
    GLuint tex = bound_tex(t);
    if (!tex) g_tex0_writes++;
    if (!tex || tex >= MAXN || !g_tex[tex].alive) return;
    if (g_inject_teximage_oom && l == 0 && p) { g_inject_teximage_oom = 0; g_gl_error = 0x0505; return; }
    note_write_tex(tex);
    MTex *m = &g_tex[tex];
    int bpp = fmt_bpp(fmt, ty);
    if (g_reuse_probe_on && t == 0x0DE1 && p && bpp == 4) {
        if (!g_reuse_probe_tex && l == 0 && w == 16 && h == 16) g_reuse_probe_tex = tex;
        if (g_reuse_probe_tex == tex && ((l == 0 && w == 16 && h == 16) || (l == 1 && w == 8 && h == 8))) {
            memcpy(g_reuse_probe_bytes + (l ? 16*16*4 : 0), p, (size_t)w*h*4);
            ++g_reuse_probe_levels;
        }
    }
    if (l == 0 && (t == 0x0DE1 || t == 0x8515)) {
        m->w = w; m->h = h;
        free(m->px); m->px = NULL; m->pxn = 0;
        m->mip = 0;
        if (p && bpp) {
            m->pxn = (size_t)w * (size_t)h * (size_t)bpp;
            m->px = malloc(m->pxn);
            memcpy(m->px, p, m->pxn);
        } else {
            m->sym = h_mix(h_mix(0xA110C, (uint64_t)ifmt), p ? 1 : 0);
        }
    } else {
        uint64_t d = p && bpp ? h_bytes(0, p, (size_t)w * (size_t)h * (size_t)bpp) : 0;
        m->mip = h_mix(h_mix(h_mix(m->mip, (uint64_t)t), (uint64_t)l), d);
    }
}
static void mk_glTexSubImage2D(GLenum t, GLint l, GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum ty, const void *p) {
    GLuint tex = bound_tex(t);
    if (!tex || tex >= MAXN || !g_tex[tex].alive || !p) return;
    note_write_tex(tex);
    MTex *m = &g_tex[tex];
    int bpp = fmt_bpp(fmt, ty);
    if (l == 0 && m->px && bpp && x >= 0 && y >= 0 && x + w <= m->w && y + h <= m->h &&
        m->pxn == (size_t)m->w * (size_t)m->h * (size_t)bpp) {
        for (int r = 0; r < h; r++)
            memcpy(m->px + ((size_t)(y + r) * (size_t)m->w + (size_t)x) * (size_t)bpp,
                   (const uint8_t *)p + (size_t)r * (size_t)w * (size_t)bpp, (size_t)w * (size_t)bpp);
    } else if (l == 0 && !m->px && bpp && x == 0 && y >= 0 && w == m->w && y + h <= m->h) {
        /* rows into undefined storage (LUT textures): become real bytes, zero elsewhere */
        m->pxn = (size_t)m->w * (size_t)m->h * (size_t)bpp;
        m->px = calloc(1, m->pxn);
        memcpy(m->px + (size_t)y * (size_t)m->w * (size_t)bpp, p, (size_t)w * (size_t)h * (size_t)bpp);
    } else {
        m->sym = h_mix(h_mix(m->sym, (uint64_t)x << 32 | (uint32_t)y), h_bytes(0, p, bpp ? (size_t)w * (size_t)h * (size_t)bpp : 4));
    }
}
static void par_set(MPar *p, GLint *base, GLint *maxlev, GLint *swz, GLenum pn, const GLfloat *f, GLint iv) {
    float v = f ? f[0] : (float)iv;
    switch (pn) {
    case 0x2801: p->min = (GLint)v; break;
    case 0x2800: p->mag = (GLint)v; break;
    case 0x2802: p->ws = (GLint)v; break;
    case 0x2803: p->wt = (GLint)v; break;
    case 0x813A: p->minlod = v; break;
    case 0x813B: p->maxlod = v; break;
    case 0x8501: p->lb = v; break;
    case 0x1004: if (f) memcpy(p->bc, f, sizeof p->bc); break;
    case 0x813C: if (base) *base = (GLint)v; break;
    case 0x813D: if (maxlev) *maxlev = (GLint)v; break;
    case 0x8E45: if (swz) *swz = (GLint)v; break;
    default: break;
    }
}
static unsigned g_live_param_writes;   /* texture parameters written while replaying (render_replaying) */
static void tex_param(GLenum t, GLenum pn, const GLfloat *f, GLint iv) {
    GLuint tex = bound_tex(t);
    if (!tex) g_tex0_writes++;
    if (!tex || tex >= MAXN || !g_tex[tex].alive) return;
    if (in_replay() && !g_tex[tex].replay) g_live_param_writes++;
    MTex *m = &g_tex[tex];
    par_set(&m->p, &m->base, &m->maxlev, &m->swz, pn, f, iv);
}
static void mk_glTexParameteri(GLenum t, GLenum p, GLint v) { tex_param(t, p, NULL, v); }
static void mk_glTexParameterf(GLenum t, GLenum p, GLfloat v) { tex_param(t, p, &v, 0); }
static void mk_glTexParameterfv(GLenum t, GLenum p, const GLfloat *v) { tex_param(t, p, v, 0); }
static void mk_GetTexParameteriv(GLenum t, GLenum pn, GLint *v) {
    GLuint tex = bound_tex(t);
    if (!v || !tex || tex >= MAXN || !g_tex[tex].alive) return;
    if (pn == 0x813C) *v = g_tex[tex].base;
    else if (pn == 0x813D) *v = g_tex[tex].maxlev;
}
/* sampler objects (GL 3.3 / ES 3.0) */
static void mk_GenSamplers(GLsizei n, GLuint *ids) {
    if (g_inject_gensamp_err) { g_inject_gensamp_err = 0; g_gl_error = 0x0505; }
    for (GLsizei i = 0; i < n; i++) {
        GLuint sm = g_nsamp < 256 ? g_nsamp++ : 0;
        if (sm) { g_samp[sm].alive = 1; g_samp[sm].replay = in_replay(); mpar_init(&g_samp[sm].p); }
        ids[i] = sm;
    }
}
static void mk_BindSampler(GLuint unit, GLuint sm) { if (unit < 8) G.samp[unit] = sm; }
static void mk_SamplerParameteri(GLuint sm, GLenum pn, GLint v) { if (sm && sm < 256) par_set(&g_samp[sm].p, NULL, NULL, NULL, pn, NULL, v); }
static void mk_SamplerParameterf(GLuint sm, GLenum pn, GLfloat v) { if (sm && sm < 256) par_set(&g_samp[sm].p, NULL, NULL, NULL, pn, &v, 0); }
static void mk_SamplerParameterfv(GLuint sm, GLenum pn, const GLfloat *v) { if (sm && sm < 256) par_set(&g_samp[sm].p, NULL, NULL, NULL, pn, v, 0); }
static void mk_glGenBuffers(GLsizei n, GLuint *ids) {
    if (g_inject_genbuf_zero) {
        g_inject_genbuf_zero = 0;
        for (GLsizei i = 0; i < n; i++) ids[i] = 0;
        g_gl_error = 0x0505;
        return;
    }
    for (GLsizei i = 0; i < n; i++) {
        GLuint b = new_name();
        memset(&g_buf[b], 0, sizeof g_buf[b]);
        g_buf[b].alive = 1;
        g_buf[b].replay = in_replay();
        ids[i] = b;
    }
}
static void ps_forget_buf(GLuint b);
static void mk_glDeleteBuffers(GLsizei n, const GLuint *ids) {
    for (GLsizei i = 0; i < n; i++)
        if (ids[i] && ids[i] < MAXN) {
            ps_forget_buf(ids[i]);   /* GL keeps a deleted buffer's store until the draws reading it are done */
            free(g_buf[ids[i]].b); g_buf[ids[i]].b = NULL; g_buf[ids[i]].alive = 0; g_buf[ids[i]].immutable = g_buf[ids[i]].pmap = 0;
        }
}
/* GL_ELEMENT_ARRAY_BUFFER is VAO state: desktop GL 3.3 core has no default VAO (an error with VAO 0); GLES has
   one (VAO 0 is a real object there) */
static GLuint *buf_binding(GLenum t) {
    if (t == 0x8892) return &G.array_buf;
    if (t == 0x8F37) return &G.copy_write_buf;
    if (t == GL_ELEMENT_ARRAY_BUFFER) {
        if (!G.vao && !g_gl_es) { g_core_violations++; return NULL; }
        return &g_vao[G.vao].ebo;
    }
    return NULL;
}
static unsigned g_ebo_binds, g_vao_binds;
static void mk_glBindBuffer(GLenum t, GLuint b) {
    if (t == GL_ELEMENT_ARRAY_BUFFER) g_ebo_binds++;
    if (g_inject_fresh_cw_bind && t == 0x8F37 && b && b < MAXN && !g_buf[b].bound_once) { g_inject_fresh_cw_bind = 0; g_gl_error = 0x0502; return; }
    if (g_inject_fresh_ab_bind && t == 0x8892 && b && b < MAXN && !g_buf[b].bound_once) { g_inject_fresh_ab_bind = 0; g_gl_error = 0x0502; return; }
    if (b && b < MAXN) g_buf[b].bound_once = 1;
    GLuint *p = buf_binding(t);
    if (p) *p = b;
}
static void note_write_buf(GLuint b) {
    if (in_replay()) { if (g_buf[b].replay) g_replay_writes++; else g_live_writes++; }
}
static unsigned g_immutable_respecs;   /* glBufferData on an immutable store (must stay 0) */
static void mk_glBufferData(GLenum t, GLsizeiptr s, const void *d, GLenum u) {
    U(u);
    GLuint *p = buf_binding(t);
    if (!p || !*p || *p >= MAXN) return;
    if (t == 0x8F37 && g_inject_upload_oom) { g_inject_upload_oom = 0; g_gl_error = 0x0505; return; }
    if (t == 0x8F37) g_copy_write_specs++;
    MBuf *m = &g_buf[*p];
    if (m->immutable) { g_immutable_respecs++; g_gl_error = 0x0502; return; }
    note_write_buf(*p);
    free(m->b);
    m->n = (size_t)s;
    m->b = calloc(1, m->n ? m->n : 1);
    if (d) memcpy(m->b, d, m->n);
}
/* GL_EXT_buffer_storage: an immutable store */
static void mk_BufferStorageEXT(GLenum t, GLsizeiptr s, const void *d, GLbitfield fl) {
    U(fl);
    GLuint *p = buf_binding(t);
    if (!p || !*p || *p >= MAXN || g_buf[*p].immutable) { g_gl_error = 0x0502; return; }
    MBuf *m = &g_buf[*p];
    free(m->b);
    m->n = (size_t)s;
    m->b = calloc(1, m->n ? m->n : 1);
    if (d) memcpy(m->b, d, m->n);
    m->immutable = 1;
}
static void mk_glBufferSubData(GLenum t, GLintptr o, GLsizeiptr s, const void *d) {
    GLuint *p = buf_binding(t);
    if (!p || !*p || *p >= MAXN || !d) return;
    if (t == 0x8F37 && g_inject_upload_oom) { g_inject_upload_oom = 0; g_gl_error = 0x0505; return; }
    if (t == 0x8F37) g_copy_write_specs++;
    MBuf *m = &g_buf[*p];
    note_write_buf(*p);
    if ((size_t)o + (size_t)s <= m->n) memcpy(m->b + o, d, (size_t)s);
}
/* buffer mapping (the GLES stream path). Fault injection: the next glUnmapBuffer reports GL_FALSE (the data store
   became undefined while mapped: OpenGL ES 3.2 §6.3.1) - the store's whole content is garbage afterwards */
static int g_inject_unmap_false;   /* n: the n-th glUnmapBuffer from now (1 = the next) */
static struct { GLenum target; GLuint buf; size_t off, n; uint8_t *p; } g_map;
static unsigned g_unmaps;
static void *mk_MapBufferRange(GLenum t, GLintptr o, GLsizeiptr n, GLbitfield a) {
    GLuint *b = buf_binding(t);
    if (!b || !*b || *b >= MAXN || g_map.p || (size_t)o + (size_t)n > g_buf[*b].n) { g_gl_error = 0x0502; return NULL; }
    if (a & 0x0040) {   /* MAP_PERSISTENT: immutable stores only; the client writes the store itself until it unmaps */
        if (!g_buf[*b].immutable || g_buf[*b].pmap) { g_gl_error = 0x0502; return NULL; }
        g_buf[*b].pmap = 1;
        return g_buf[*b].b + o;
    }
    if (a & 0x0008) memset(g_buf[*b].b, 0xCD, g_buf[*b].n);   /* INVALIDATE_BUFFER: undefined */
    g_map.target = t; g_map.buf = *b; g_map.off = (size_t)o; g_map.n = (size_t)n;
    g_map.p = malloc((size_t)n ? (size_t)n : 1);
    return g_map.p;
}
static GLboolean mk_UnmapBuffer(GLenum t) {
    GLuint *pb = buf_binding(t);
    if (pb && *pb && *pb < MAXN && g_buf[*pb].pmap) {
        g_buf[*pb].pmap = 0;
        if (g_inject_unmap_false && !--g_inject_unmap_false) return 0;   /* the store was lost while mapped */
        return 1;
    }
    if (!g_map.p) { g_gl_error = 0x0502; return 0; }
    MBuf *m = &g_buf[g_map.buf];
    note_write_buf(g_map.buf);
    g_unmaps++;
    GLboolean ok = 1;
    if (g_inject_unmap_false && !--g_inject_unmap_false) { memset(m->b, 0xEE, m->n); ok = 0; }
    else memcpy(m->b + g_map.off, g_map.p, g_map.n);
    free(g_map.p);
    g_map.p = NULL;
    return ok;
}
static void mk_glGenVertexArrays(GLsizei n, GLuint *ids) {
    if (g_inject_genvao_zero) {
        g_inject_genvao_zero = 0;
        for (GLsizei i = 0; i < n; i++) ids[i] = 0;
        g_gl_error = 0x0505;
        return;
    }
    for (GLsizei i = 0; i < n; i++) {
        GLuint v = new_name();
        memset(&g_vao[v], 0, sizeof g_vao[v]);
        g_vao[v].alive = 1;
        g_vao[v].replay = in_replay();
        ids[i] = v;
    }
}
static void mk_glBindVertexArray(GLuint v) {
    g_vao_binds++;
    if (g_inject_fresh_vao_bind && v && v < MAXN && !g_vao[v].bound_once) { g_inject_fresh_vao_bind = 0; g_gl_error = 0x0502; return; }
    if (v && v < MAXN) g_vao[v].bound_once = 1;
    G.vao = v < MAXN ? v : 0;
}
/* every VAO the replay did not create (VAO 0 - a real object on GLES - included): what it holds */
static uint64_t vao_hash(void) {
    uint64_t h = 23;
    for (GLuint v = 0; v < g_next_id && v < MAXN; v++)
        if (!v || (g_vao[v].alive && !g_vao[v].replay)) h = h_mix(h_bytes(h, &g_vao[v], offsetof(MVao, alive)), v);
    return h;
}
static void mk_glVertexAttribPointer(GLuint i, GLint s, GLenum t, GLboolean n, GLsizei st, const void *p) {
    U(n);
    if (i >= 16) return;
    MVao *v = &g_vao[G.vao];
    v->buf[i] = G.array_buf; v->off[i] = (size_t)(uintptr_t)p; v->stride[i] = st; v->cnt[i] = s; v->type[i] = t;
}
static void mk_glEnableVertexAttribArray(GLuint i) { if (i < 16) g_vao[G.vao].en[i] = 1; }
static void mk_glDisableVertexAttribArray(GLuint i) { if (i < 16) g_vao[G.vao].en[i] = 0; }
static unsigned g_attrib_constant_calls;
static int g_poison_canonical_arrays;
static void mk_glVertexAttrib4f(GLuint i, GLfloat a, GLfloat b, GLfloat c, GLfloat d) {
    g_attrib_constant_calls++;
    if (i < 16) { G.ga[i][0] = a; G.ga[i][1] = b; G.ga[i][2] = c; G.ga[i][3] = d; }
}
static void mk_GetVertexAttribfv(GLuint i, GLenum pn, GLfloat *v) {
    if (i < 16 && pn == 0x8626 /* GL_CURRENT_VERTEX_ATTRIB */) memcpy(v, G.ga[i], sizeof G.ga[i]);
}
static GLuint mk_glCreateShader(GLenum t) { U(t); return new_name(); }
static void mk_glShaderSource(GLuint s, GLsizei c, const GLchar *const *str, const GLint *l) { U(s); U(c); U(str); U(l); }
static void mk_glCompileShader(GLuint s) { U(s); }
static void mk_glGetShaderiv(GLuint s, GLenum p, GLint *v) { U(s); U(p); if (v) *v = 1; }
static void mk_glGetShaderInfoLog(GLuint s, GLsizei m, GLsizei *l, GLchar *b) { U(s); if (l) *l = 0; if (b && m > 0) b[0] = 0; }
static void mk_glDeleteShader(GLuint s) { U(s); }
static GLuint new_prog(void) {
    GLuint p = g_next_prog++;
    if (p - 50000 >= 4096) abort();
    memset(&g_prog[p - 50000], 0, sizeof g_prog[0]);
    return p;
}
static GLuint mk_glCreateProgram(void) { return new_prog(); }
static void mk_glAttachShader(GLuint p, GLuint s) { U(p); U(s); }
static void mk_glLinkProgram(GLuint p) { U(p); }
static void mk_glGetProgramiv(GLuint p, GLenum pn, GLint *v) { U(p); U(pn); if (v) *v = 1; }
static void mk_glGetProgramInfoLog(GLuint p, GLsizei m, GLsizei *l, GLchar *b) { U(p); if (l) *l = 0; if (b && m > 0) b[0] = 0; }
static void mk_glUseProgram(GLuint p) { G.prog = p; }
static int g_native_instance_test;
static GLint mk_glGetUniformLocation(GLuint p, const GLchar *name) {
    U(p);
    if(g_native_instance_test && !strcmp(name,"dvr_batch_active"))return 28;
    static const char *names[] = {"c", "b", "tev_src", "tev_cmb", "tev_const", "tev_buf", "tev_bufcol", "alpha_test",
                                  "texcfg", "tex0", "tex1", "tex2", "texcube0", "res_scale", "u_ws", "fog", "fog_color",
                                  "fog_lut", "fl_cfg", "fl_in", "fl_scale", "fl_amb", "fl_l", "fl_lut", "scan_rot", "rot", "dvr_temporal_offset"};
    for (unsigned i = 0; i < sizeof names / sizeof names[0]; i++)
        if (!strcmp(name, names[i])) return (GLint)i + 1;
    return -1;
}
#define LOC_FOG 16
#define LOC_FL_L 23
static void uni_set(GLint l, uint64_t v) {
    if (G.prog < 50000 || G.prog - 50000 >= 4096 || l < 0 || l >= 32) return;
    MProg *p = &g_prog[G.prog - 50000];
    p->u[l] = v;
    p->set[l] = 1;
}
static void mk_glUniform2f(GLint l, GLfloat a, GLfloat b) { uni_set(l, h_f(h_f(2, a), b)); }
static void mk_glUniform3f(GLint l, GLfloat a, GLfloat b, GLfloat c) {
    /* GL's initially zero temporal offset and an explicitly restored zero
       are the same shader input. The symbolic rasterizer normalizes them. */
    if(l==27 && a==0 && b==0 && c==0 && G.prog>=50000 && G.prog-50000<4096){
        g_prog[G.prog-50000].u[l]=0;g_prog[G.prog-50000].set[l]=0;return;
    }
    uni_set(l, h_f(h_f(h_f(3, a), b), c));
}
static void mk_glUniform1i(GLint l, GLint a) { uni_set(l, h_mix(1, (uint32_t)a)); }
static void mk_glUniform1f(GLint l, GLfloat a) { uni_set(l, h_f(11, a)); }
static void mk_glUniform4fv(GLint l, GLsizei c, const GLfloat *v) { uni_set(l, h_bytes(4, v, (size_t)c * 16)); }
static void mk_glUniformMatrix4fv(GLint l, GLsizei c, GLboolean t, const GLfloat *v) { uni_set(l, h_bytes(t, v, (size_t)c * 64)); }
static void mk_glUniform1iv(GLint l, GLsizei c, const GLint *v) { uni_set(l, h_bytes(5, v, (size_t)c * 4)); }
#define LOC_TEXCFG 9
static void mk_glUniform4iv(GLint l, GLsizei c, const GLint *v) {
    uni_set(l, h_bytes(6, v, (size_t)c * 16));
    if (l == LOC_TEXCFG && c >= 1 && G.prog >= 50000 && G.prog - 50000 < 4096) memcpy(g_prog[G.prog - 50000].tc, v, sizeof g_prog[0].tc);
}
static void mk_glUniform2i(GLint l, GLint a, GLint b) {
    uni_set(l, h_mix(h_mix(7, (uint32_t)a), (uint32_t)b));
    if (l == LOC_FOG && G.prog >= 50000) g_prog[G.prog - 50000].fog0 = a;
}
static void mk_glUniform4f(GLint l, GLfloat a, GLfloat b, GLfloat c, GLfloat d) { uni_set(l, h_f(h_f(h_f(h_f(8, a), b), c), d)); }
static void mk_glGenFramebuffers(GLsizei n, GLuint *ids) {
    if (g_inject_genfbo_zero) {
        for (GLsizei i = 0; i < n; i++) ids[i] = 0;
        g_genfbo_zero_hits++;
        g_gl_error = 0x0505;
        return;
    }
    for (GLsizei i = 0; i < n; i++) {
        GLuint f = new_name();
        memset(&g_fbo[f], 0, sizeof g_fbo[f]);
        g_fbo[f].alive = 1;
        g_fbo[f].replay = in_replay();
        ids[i] = f;
    }
}
static void mk_ReadBuffer(GLenum b) {
    GLuint f = G.read_fbo;
    if (!f) g_default_fb_touch++;
    if (f && f < MAXN) g_fbo[f].read_none = b == 0;
}
static void mk_DepthRangef(GLfloat n, GLfloat f) { G.dr[0] = n; G.dr[1] = f; }
static void mk_glBindFramebuffer(GLenum t, GLuint f) {
    if (g_inject_fresh_fbo_bind >= 0 && f && f < MAXN && !g_fbo[f].bound_once) {
        if (g_inject_fresh_fbo_bind-- == 0) { g_gl_error = 0x0502; return; }
    }
    if (f && f < MAXN) g_fbo[f].bound_once = 1;
    if (t == 0x8D40) G.draw_fbo = G.read_fbo = f;
    else if (t == 0x8CA8) G.read_fbo = f;
    else if (t == 0x8CA9) G.draw_fbo = f;
}
static void mk_glFramebufferTexture2D(GLenum t, GLenum a, GLenum tt, GLuint tex, GLint l) {
    U(tt); U(l);
    GLuint f = t == 0x8CA8 ? G.read_fbo : G.draw_fbo;
    if (!f || f >= MAXN) return;
    GLuint *att = a == 0x8CE0 ? &g_fbo[f].color : &g_fbo[f].depth;   /* else DEPTH_STENCIL / DEPTH */
    if (*att && *att != tex) g_reattach++;
    *att = tex;
}
/* desktop GL 3.3 core rules the renderer meets: no attachment at all -> INCOMPLETE_MISSING_ATTACHMENT; no colour
   attachment while the draw / read buffer still names COLOR_ATTACHMENT0 -> INCOMPLETE_DRAW / READ_BUFFER (GLES 3
   has neither rule). Fault injection: FBOs made while replaying */
static GLenum mk_glCheckFramebufferStatus(GLenum t) {
    GLuint f = t == 0x8CA8 ? G.read_fbo : G.draw_fbo;
    GLenum st = 0x8CD5;
    if (f && f < MAXN) {
        const MFbo *m = &g_fbo[f];
        if (g_inject_fbo_incomplete && m->replay) st = 0x8CD6;
        else if (!m->color && !m->depth) st = 0x8CD7;
        else if (!m->color && !g_gl_es && !m->draw_none) st = 0x8CDB;
        else if (!m->color && !g_gl_es && !m->read_none) st = 0x8CDC;
    }
    if (g_inject_canon_incomplete >= 0 && f && f < MAXN && !g_fbo[f].replay && g_inject_canon_incomplete-- == 0) {
        g_injected_incomplete = f;
        return 0x8CD6;   /* GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT (injected: not a violation) */
    }
    if (st != 0x8CD5 && !(g_inject_fbo_incomplete && f && f < MAXN && g_fbo[f].replay)) g_incomplete++;
    return st;
}
static void mk_glGenRenderbuffers(GLsizei n, GLuint *ids) { for (GLsizei i = 0; i < n; i++) ids[i] = new_name(); }
static void mk_glBindRenderbuffer(GLenum t, GLuint r) { U(t); U(r); }
static void mk_glRenderbufferStorage(GLenum t, GLenum f, GLsizei w, GLsizei h) { U(t); U(f); U(w); U(h); }
static void mk_glFramebufferRenderbuffer(GLenum t, GLenum a, GLenum rt, GLuint r) { U(t); U(a); U(rt); U(r); }
static void mk_glDeleteFramebuffers(GLsizei n, const GLuint *ids) {
    for (GLsizei i = 0; i < n; i++) if (ids[i] && ids[i] < MAXN) g_fbo[ids[i]].alive = 0;
}
static void mk_glDeleteRenderbuffers(GLsizei n, const GLuint *ids) { U(n); U(ids); }

/* ---- writes: clears, blits, draws */

static uint64_t ff_state(void) {
    uint64_t h = 0xF00D;
    int caps = G.cap_blend | G.cap_logic << 1 | G.cap_depth << 2 | G.cap_stencil << 3 | G.cap_cull << 4 | G.cap_po << 5 |
               G.cap_scissor << 6;
    h = h_mix(h, (uint64_t)caps);
    h = h_bytes(h, G.vp, sizeof G.vp);
    if (G.cap_scissor) h = h_bytes(h, G.sc, sizeof G.sc);
    h = h_mix(h_mix(h_mix(h, G.depth_func), (uint64_t)G.depth_mask), (uint64_t)G.cmask);
    if (G.cap_blend) { h = h_bytes(h, G.bf, sizeof G.bf); h = h_bytes(h, G.beq, sizeof G.beq); h = h_bytes(h, G.bcol, sizeof G.bcol); }
    if (G.cap_logic) h = h_mix(h, G.logic);
    if (G.cap_stencil) {
        h = h_mix(h_mix(h_mix(h_mix(h, G.sfunc), (uint64_t)G.sref), G.smask), G.swrite);
        h = h_bytes(h, G.sop, sizeof G.sop);
    }
    if (G.cap_cull) h = h_mix(h_mix(h, G.cull), G.front);
    if (G.cap_po) h = h_f(h, G.po_units);
    h = h_bytes(h, G.dr, sizeof G.dr);
    return h;
}
static void mk_ClearBufferfv(GLenum b, GLint i, const GLfloat *v) {
    U(i);
    GLuint f = G.draw_fbo;
    if (!f) g_default_fb_touch++;
    if (!f || f >= MAXN || b != 0x1800) return;
    GLuint t = g_fbo[f].color;
    if (!t) return;
    uint64_t c = h_bytes(0xC1EA, v, 16);
    if (G.cmask != 15) c = h_mix(c, (uint64_t)G.cmask);
    if (G.cap_scissor) tex_set_sym(t, h_mix(h_bytes(tex_content(t), G.sc, sizeof G.sc), c));
    else if (G.cmask != 15) tex_set_sym(t, h_mix(tex_content(t), c));
    else tex_set_sym(t, c);
}
static void mk_ClearBufferfi(GLenum b, GLint i, GLfloat d, GLint s) {
    U(b); U(i);
    GLuint f = G.draw_fbo;
    if (!f) g_default_fb_touch++;
    if (!f || f >= MAXN) return;
    GLuint t = g_fbo[f].depth;
    if (!t) return;
    uint64_t c = h_mix(h_f(0xDE77, d), (uint64_t)(uint32_t)s);
    if (G.cap_scissor) tex_set_sym(t, h_mix(h_bytes(tex_content(t), G.sc, sizeof G.sc), c));
    else tex_set_sym(t, c);
}
static void blit_one(GLuint src, GLuint dst, const GLint r[8], GLenum filter) {
    if (!src || !dst || !g_tex[src].alive || !g_tex[dst].alive) return;
    const MTex *s = &g_tex[src], *d = &g_tex[dst];
    int full = r[4] == 0 && r[5] == 0 && r[6] == d->w && r[7] == d->h && !G.cap_scissor;
    if (full && r[0] == 0 && r[1] == 0 && r[2] == s->w && r[3] == s->h && s->w == d->w && s->h == d->h && filter == 0x2600) {
        tex_copy(dst, src);   /* an exact copy */
        return;
    }
    uint64_t v = h_bytes(h_mix(tex_content(src), filter), r, 8 * sizeof(GLint));
    if (G.cap_scissor) v = h_bytes(v, G.sc, sizeof G.sc);
    tex_set_sym(dst, full ? v : h_mix(tex_content(dst), v));
}
static void mk_BlitFramebuffer(GLint a, GLint b, GLint c, GLint d, GLint e, GLint f, GLint g, GLint h, GLbitfield m, GLenum fl) {
    GLint r[8] = {a, b, c, d, e, f, g, h};
    if (g_inject_blit_err) { g_inject_blit_err = 0; g_gl_error = 0x0502; return; }
    GLuint rf = G.read_fbo, df = G.draw_fbo;
    if (!rf || !df) g_default_fb_touch++;   /* the window's framebuffer read or written */
    if (!rf || !df || rf >= MAXN || df >= MAXN) return;
    if (m & 0x4000) blit_one(g_fbo[rf].color, g_fbo[df].color, r, fl);
    if (m & 0x0100) blit_one(g_fbo[rf].depth, g_fbo[df].depth, r, fl);
}
static uint64_t fetch_attr(uint64_t h, const MVao *v, int i, int64_t vtx) {
    static const int tsz[] = {1, 1, 2, 2, 4, 4, 4};   /* BYTE UBYTE SHORT USHORT INT UINT FLOAT */
    GLenum t = v->type[i];
    int es = (t >= 0x1400 && t <= 0x1406 ? tsz[t - 0x1400] : 4) * v->cnt[i];
    size_t st = v->stride[i] ? (size_t)v->stride[i] : (size_t)es;
    const MBuf *b = &g_buf[v->buf[i]];
    size_t o = v->off[i] + (size_t)vtx * st;
    if (vtx < 0 || !b->b || o + (size_t)es > b->n) return h_mix(h, 0xBAD);
    return h_bytes(h_mix(h, t), b->b + o, (size_t)es);
}
static uint64_t draw_digest(GLenum mode, GLsizei count, int indexed, GLenum itype, size_t ioff, GLint base, GLint first) {
    uint64_t h = h_mix(h_mix(0xD7A3, mode), (uint64_t)count);
    h = h_mix(h, G.prog);
    if (G.prog >= 50000) {
        const MProg *p = &g_prog[G.prog - 50000];
        for (int l = 0; l < 32; l++) if (p->set[l]) h = h_mix(h_mix(h, (uint64_t)l), p->u[l]);
    }
    h = h_mix(h, ff_state());
    for (int u = 0; u < 3; u++) h = h_mix(h_mix(h, tex_content(G.t2d[u])), tex_eff_params(G.t2d[u], u));
    for (int u = 0; u < 3; u++) if (G.tcube[u]) h = h_mix(h_mix(h, 0xC0BE), tex_content(G.tcube[u]));
    const MProg *p = G.prog >= 50000 ? &g_prog[G.prog - 50000] : NULL;
    /* the shader's texcube0 (unit 3): sampled when texture 0 is on with a cube type (texcfg.x & 1, texcfg.z == 1) */
    if (p && (p->tc[0] & 1) && p->tc[2] == 1)
        h = h_mix(h_mix(h_mix(h, 0xC0B3), tex_content(G.tcube[3])), tex_eff_params(G.tcube[3], 3));
    /* the LUTs, sampled with the bound sampler's state when there is one (a mipmapped one: incomplete) */
    if (p && p->fog0 == 5) h = h_mix(h_mix(h, tex_content(G.t2d[6])), tex_eff_params(G.t2d[6], 6));
    if (p && p->set[LOC_FL_L]) h = h_mix(h_mix(h, tex_content(G.t2d[4])), tex_eff_params(G.t2d[4], 4));
    const MVao *v = &g_vao[G.vao];
    for (GLsizei k = 0; k < count; k++) {
        int64_t vtx = first + k;
        if (indexed) {
            const MBuf *eb = &g_buf[v->ebo];
            size_t isz = itype == GL_UNSIGNED_SHORT ? 2 : 1, o = ioff + (size_t)k * isz;
            if (!eb->b || o + isz > eb->n) { h = h_mix(h, 0xBADE); break; }
            uint32_t ix = isz == 2 ? (uint32_t)(eb->b[o] | eb->b[o + 1] << 8) : eb->b[o];
            vtx = (int64_t)ix + base;
        }
        for (int i = 0; i < 12; i++) {
            if (v->en[i]) h = fetch_attr(h, v, i, vtx);
            else if (k == 0) h = h_bytes(h, G.ga[i], 16);
        }
    }
    return h;
}
static uint64_t g_last_dg;   /* the last draw's digest (what it read: state, textures, vertices, indices) */
typedef struct { uint64_t digest; GLuint vao, ebo; } PairDraw;
static PairDraw g_pair_draws[256];
static unsigned g_pair_draw_count;
static int g_pair_draw_record;
static void do_draw(uint64_t dg) {
    GLuint f = G.draw_fbo;
    g_last_dg = dg;
    if (g_pair_draw_record && g_pair_draw_count < sizeof g_pair_draws / sizeof g_pair_draws[0])
        g_pair_draws[g_pair_draw_count++] = (PairDraw){dg, G.vao, g_vao[G.vao].ebo};
    /* desktop core: an enabled array's current generic value is undefined after the draw. Modelled for replay draws
       only (what the replay saves must not depend on it); canonical's attribute-value shadow is outside this gate */
    if ((in_replay() && !g_gl_es) || g_poison_canonical_arrays)
        for (int i = 0; i < 16; i++)
            if (g_vao[G.vao].en[i]) { G.ga[i][0] = G.ga[i][1] = G.ga[i][2] = G.ga[i][3] = -7.0f; }
    g_draws++;
    if (in_replay()) g_b_draws++;
    g_last_eff0 = tex_eff_params(G.t2d[0], 0);
    if (!f || f >= MAXN) return;
    if (g_fbo[f].color && G.cmask) tex_set_sym(g_fbo[f].color, h_mix(tex_content(g_fbo[f].color), dg));
    if (g_fbo[f].depth && G.cap_depth && G.depth_mask) tex_set_sym(g_fbo[f].depth, h_mix(tex_content(g_fbo[f].depth), dg));
    g_draw_trace = h_mix(h_mix(g_draw_trace, dg), g_fbo[f].color ? tex_content(g_fbo[f].color) : 0);
    if (!in_replay()) { g_canon_trace = h_mix(h_mix(g_canon_trace, dg), g_fbo[f].color ? tex_content(g_fbo[f].color) : 0); g_canon_draws++; }
}
/* ---- persistent stream ring oracle (GL_EXT_buffer_storage; render.c PStream). The GPU reads a draw's vertex and
   index bytes some time after the draw is issued, so a persistently mapped range must stay as it was at the draw
   until a fence created AFTER that draw has been waited for successfully. Every draw from an immutable buffer
   records the ranges it fetches (with a hash); a successful glClientWaitSync completes the draws issued before its
   fence; a recorded range found changed while its draw is still pending is a race (g_ps_races). */
static int g_ps_lag;                /* a slow GPU: fences signal on a blocking wait that flushes, never on a poll */
static int g_ps_stuck;              /* fences never signal: every wait is TIMEOUT_EXPIRED */
static int g_inject_wait_failed;    /* the next glClientWaitSync: GL_WAIT_FAILED (and GL_INVALID_VALUE) */
static unsigned g_ps_races, g_ps_seq, g_ps_timeouts, g_ps_runaway, g_ps_blocking_waits;
typedef struct { GLuint buf; size_t off, n; uint64_t h; unsigned seq; } PsRead;
static PsRead *g_ps_rd;
static size_t g_ps_nrd, g_ps_caprd;
static unsigned *g_fence_seq;       /* by fence id: the draws issued when it was created */
static size_t g_fence_seq_cap;
static void ps_check(void) {
    for (size_t i = 0; i < g_ps_nrd;) {
        const PsRead *r = &g_ps_rd[i];
        const MBuf *b = &g_buf[r->buf];
        if (b->alive && b->b && r->off + r->n <= b->n && h_bytes(1, b->b + r->off, r->n) == r->h) { i++; continue; }
        g_ps_races++;
        g_ps_rd[i] = g_ps_rd[--g_ps_nrd];
    }
}
static void ps_forget_buf(GLuint b) {
    ps_check();
    for (size_t i = 0; i < g_ps_nrd;)
        if (g_ps_rd[i].buf == b) g_ps_rd[i] = g_ps_rd[--g_ps_nrd];
        else i++;
}
static void ps_complete(uintptr_t fence) {   /* the fence signalled: every draw issued before it is done */
    if (!fence || fence >= g_fence_seq_cap) return;
    ps_check();
    unsigned upto = g_fence_seq[fence];
    for (size_t i = 0; i < g_ps_nrd;)
        if (g_ps_rd[i].seq <= upto) g_ps_rd[i] = g_ps_rd[--g_ps_nrd];
        else i++;
}
static void ps_note(GLuint buf, size_t off, size_t n) {
    if (!buf || buf >= MAXN || !g_buf[buf].immutable || !g_buf[buf].b || !n || off + n > g_buf[buf].n) return;
    if (g_ps_nrd == g_ps_caprd) {
        g_ps_caprd = g_ps_caprd ? 2 * g_ps_caprd : 64;
        g_ps_rd = realloc(g_ps_rd, g_ps_caprd * sizeof *g_ps_rd);
        if (!g_ps_rd) abort();
    }
    g_ps_rd[g_ps_nrd++] = (PsRead){buf, off, n, h_bytes(1, g_buf[buf].b + off, n), g_ps_seq};
}
static void ps_note_draw(GLsizei count, int indexed, GLenum itype, size_t ioff, GLint base, GLint first) {
    static const int tsz[] = {1, 1, 2, 2, 4, 4, 4};
    if (!g_mock_buffer_storage || count <= 0) return;
    ps_check();
    g_ps_seq++;
    const MVao *v = &g_vao[G.vao];
    int64_t lo = first, hi = (int64_t)first + count - 1;
    if (indexed) {
        const MBuf *eb = &g_buf[v->ebo];
        size_t isz = itype == GL_UNSIGNED_SHORT ? 2 : 1;
        if (!eb->b || ioff + (size_t)count * isz > eb->n) return;
        ps_note(v->ebo, ioff, (size_t)count * isz);
        lo = INT64_MAX; hi = INT64_MIN;
        for (GLsizei k = 0; k < count; k++) {
            size_t o = ioff + (size_t)k * isz;
            int64_t ix = (int64_t)(isz == 2 ? (uint32_t)(eb->b[o] | eb->b[o + 1] << 8) : eb->b[o]) + base;
            if (ix < lo) lo = ix;
            if (ix > hi) hi = ix;
        }
    }
    if (lo < 0) return;
    for (int i = 0; i < 12; i++) {
        if (!v->en[i]) continue;
        GLenum t = v->type[i];
        size_t es = (size_t)((t >= 0x1400 && t <= 0x1406 ? tsz[t - 0x1400] : 4) * v->cnt[i]);
        size_t st = v->stride[i] ? (size_t)v->stride[i] : es;
        ps_note(v->buf[i], v->off[i] + (size_t)lo * st, (size_t)(hi - lo) * st + es);
    }
}
static int draw_rejected(void) {   /* g_inject_draw_err = n: the n-th draw from now is rejected */
    if (!g_inject_draw_err || --g_inject_draw_err) return 0;
    g_gl_error = 0x0502;
    return 1;
}
static void mk_glDrawArrays(GLenum m, GLint first, GLsizei c) {
    if (draw_rejected()) return;
    if (c > (1 << 26)) { g_draws++; return; }   /* an absurd count: issued (counted), not worth digesting */
    ps_note_draw(c, 0, 0, 0, 0, first);
    do_draw(draw_digest(m, c, 0, 0, 0, 0, first));
}
static void mk_glDrawElements(GLenum m, GLsizei c, GLenum t, const void *i) {
    if (draw_rejected()) return;
    ps_note_draw(c, 1, t, (size_t)(uintptr_t)i, 0, 0);
    do_draw(draw_digest(m, c, 1, t, (size_t)(uintptr_t)i, 0, 0));
}
static void mk_DrawElementsBaseVertex(GLenum m, GLsizei c, GLenum t, const void *i, GLint b) {
    if (draw_rejected()) return;
    ps_note_draw(c, 1, t, (size_t)(uintptr_t)i, b, 0);
    do_draw(draw_digest(m, c, 1, t, (size_t)(uintptr_t)i, b, 0));
}

/* ---- the rest of the fixed-function state */
static void mk_ColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) { G.cmask = (r ? 1 : 0) | (g ? 2 : 0) | (b ? 4 : 0) | (a ? 8 : 0); }
static void mk_ColorMaski(GLuint i, GLboolean r, GLboolean g, GLboolean b, GLboolean a) { if (!i) mk_ColorMask(r, g, b, a); }
static void mk_StencilFunc(GLenum f, GLint r, GLuint m) { G.sfunc = f; G.sref = r; G.smask = m; }
static void mk_StencilOp(GLenum a, GLenum b, GLenum c) { G.sop[0] = a; G.sop[1] = b; G.sop[2] = c; }
static void mk_StencilMask(GLuint m) { G.swrite = m; }
static void mk_BlendFuncSeparate(GLenum a, GLenum b, GLenum c, GLenum d) { G.bf[0] = a; G.bf[1] = b; G.bf[2] = c; G.bf[3] = d; }
static void mk_BlendEquationSeparate(GLenum a, GLenum b) { G.beq[0] = a; G.beq[1] = b; }
static void mk_BlendColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) { G.bcol[0] = r; G.bcol[1] = g; G.bcol[2] = b; G.bcol[3] = a; }
static void mk_CullFace(GLenum m) { G.cull = m; }
static void mk_FrontFace(GLenum m) { G.front = m; }
static void mk_PolygonOffset(GLfloat f, GLfloat u) { G.po_factor = f; G.po_units = u; }
static void mk_DepthRange(double n, double f) { G.dr[0] = n; G.dr[1] = f; }
static void mk_LogicOp(GLenum o) { G.logic = o; }
static void mk_BindAttribLocation(GLuint p, GLuint i, const GLchar *n) { U(p); U(i); U(n); }
static void mk_BindFragDataLocation(GLuint p, GLuint i, const GLchar *n) { U(p); U(i); U(n); }
static void mk_DrawBuffers(GLsizei n, const GLenum *b) {
    GLuint f = G.draw_fbo;
    if (!f) g_default_fb_touch++;
    if (f && f < MAXN && n == 1 && b) g_fbo[f].draw_none = b[0] == 0;
}
static void mk_GetBooleanv(GLenum p, GLboolean *v) {
    if (!v) return;
    if (p == 0x0C23) for (int i = 0; i < 4; i++) v[i] = (GLboolean)(G.cmask >> i & 1);
    else if (p == 0x0B72) *v = (GLboolean)(G.depth_mask != 0);
    else *v = 0;
}
static void mk_GetFloatv(GLenum p, GLfloat *v) {
    if (!v) return;
    if (p == 0x8005) memcpy(v, G.bcol, sizeof G.bcol);
    else if (p == 0x8038) *v = G.po_factor;
    else if (p == 0x2A00) *v = G.po_units;
    else if (p == 0x0B70) { v[0] = (GLfloat)G.dr[0]; v[1] = (GLfloat)G.dr[1]; }
    else *v = 0;
}
static GLboolean mk_IsEnabled(GLenum c) {
    switch (c) {
    case 0x0BE2: return (GLboolean)G.cap_blend;
    case 0x0BF2: es_cap_check(c); return (GLboolean)G.cap_logic;
    case 0x0B71: return (GLboolean)G.cap_depth;
    case 0x0B90: return (GLboolean)G.cap_stencil;
    case 0x0B44: return (GLboolean)G.cap_cull;
    case 0x8037: return (GLboolean)G.cap_po;
    case 0x0C11: return (GLboolean)G.cap_scissor;
    default: return 0;
    }
}
static void mk_ReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum t, void *p) { mk_glReadPixels(x, y, w, h, f, t, p); }
static void mk_DeleteFramebuffers(GLsizei n, const GLuint *ids) { mk_glDeleteFramebuffers(n, ids); }
static void mk_DeleteVertexArrays(GLsizei n, const GLuint *ids) { U(n); U(ids); }
static void mk_GenerateMipmap(GLenum t) { U(t); }
/* fences / timer queries (interp.c) */
static void *mk_FenceSync(GLenum c, GLbitfield f) {
    U(c); U(f);
    if (g_inject_fence_err) { g_inject_fence_err = 0; g_gl_error = 0x0505; return NULL; }
    g_fences++;
    if (g_fences >= g_fence_seq_cap) {
        g_fence_seq_cap = g_fence_seq_cap ? 2 * g_fence_seq_cap : 256;
        g_fence_seq = realloc(g_fence_seq, g_fence_seq_cap * sizeof *g_fence_seq);
        if (!g_fence_seq) abort();
    }
    g_fence_seq[g_fences] = g_ps_seq;
    return (void *)(uintptr_t)g_fences;
}
static GLenum mk_ClientWaitSync(void *s, GLbitfield f, uint64_t t) {
    if (g_inject_wait_failed) { g_inject_wait_failed = 0; g_gl_error = 0x0501; return 0x911D; }
    if (t) g_ps_blocking_waits++;
    if (g_ps_stuck) {
        /* a caller that waits for ever is stopped here (reported: g_ps_runaway) so the test ends */
        if (++g_ps_timeouts > 64) { g_ps_runaway = 1; return 0x911C; }
        return 0x911B;
    }
    if (g_ps_lag) {
        /* the fence is still in the client's command queue: only a wait that flushes (GL_SYNC_FLUSH_COMMANDS_BIT)
           gets it to the GPU - a blocking wait without the bit times out (Codex round 2, finding 6) */
        if (!t || !(f & 0x00000001)) return 0x911B;
        ps_complete((uintptr_t)s);
        return 0x911C;
    }
    if (!g_fence_signaled && (uintptr_t)s > g_fence_upto) return 0x911B;
    ps_complete((uintptr_t)s);
    return 0x911A;
}
static void mk_DeleteSync(void *s) { U(s); }
static void mk_GenQueries(GLsizei n, GLuint *ids) { for (GLsizei i = 0; i < n; i++) ids[i] = new_name(); }
static GLuint g_active_tq;   /* the GL_TIME_ELAPSED query in progress (one per target) */
static void mk_BeginQuery(GLenum t, GLuint q) {
    if (t != 0x88BF) return;
    if (g_active_tq || !q) { g_gl_error = 0x0502; return; }   /* GL_INVALID_OPERATION: one already active */
    g_active_tq = q;
}
static void mk_EndQuery(GLenum t) {
    if (t != 0x88BF) return;
    if (!g_active_tq) { g_gl_error = 0x0502; return; }
    g_active_tq = 0;
}
static void mk_GetQueryiv(GLenum t, GLenum p, GLint *v) {
    if (v) *v = t == 0x88BF && p == 0x8865 /* GL_CURRENT_QUERY */ ? (GLint)g_active_tq : 0;
}
static void mk_GetQueryObjectuiv(GLuint q, GLenum p, GLuint *v) { U(q); U(p); if (v) *v = 1; }
static void mk_GetQueryObjectui64v(GLuint q, GLenum p, uint64_t *v) { U(q); U(p); if (v) *v = 250000; }

#define GL_DEF(ret, name, args) ret (GLPCS *name) args = NULL;
GL_FUNCS(GL_DEF)
#undef GL_DEF

typedef void (*VoidFn)(void);
VoidFn SDL_GL_GetProcAddress(const char *name);
VoidFn SDL_GL_GetProcAddress(const char *name) {
#define PROC(n) if (!strcmp(name, "gl" #n)) return (VoidFn)mk_##n;
    PROC(BlitFramebuffer) PROC(ColorMask) PROC(ColorMaski) PROC(StencilFunc) PROC(StencilOp)
    PROC(StencilMask) PROC(BlendFuncSeparate) PROC(BlendEquationSeparate) PROC(BlendColor)
    PROC(CullFace) PROC(FrontFace) PROC(PolygonOffset) PROC(DepthRange) PROC(LogicOp)
    PROC(ClearBufferfv) PROC(ClearBufferfi) PROC(DeleteFramebuffers) PROC(ReadPixels)
    PROC(DrawElementsBaseVertex) PROC(BindAttribLocation) PROC(BindFragDataLocation)
    PROC(DrawBuffers) PROC(GetBooleanv) PROC(GetFloatv) PROC(IsEnabled) PROC(DeleteVertexArrays)
    PROC(GenerateMipmap) PROC(FenceSync) PROC(ClientWaitSync) PROC(DeleteSync) PROC(GenQueries)
    PROC(BeginQuery) PROC(EndQuery) PROC(GetQueryiv) PROC(GetQueryObjectuiv) PROC(GetQueryObjectui64v) PROC(ReadBuffer)
    PROC(DepthRangef) PROC(GenSamplers) PROC(BindSampler) PROC(SamplerParameteri) PROC(SamplerParameterf)
    PROC(SamplerParameterfv) PROC(GetTexParameteriv) PROC(MapBufferRange) PROC(UnmapBuffer)
    PROC(GetVertexAttribfv) PROC(GetStringi) PROC(BufferStorageEXT)
#undef PROC
#define PROC2(n) if (!strcmp(name, #n)) return (VoidFn)mk_##n;
    if (g_native_instance_test) { PROC2(glGetUniformLocation) PROC2(glUniform1i) }
    PROC2(glUniform1iv) PROC2(glUniform4iv) PROC2(glUniform2i) PROC2(glUniform3f) PROC2(glUniform4f)
    PROC2(glVertexAttrib4f) PROC2(glDisableVertexAttribArray) PROC2(glTexParameterfv) PROC2(glTexParameterf)
#undef PROC2
    return NULL;
}
static void init_mock_gl(void) {
    g_tex = calloc(MAXN, sizeof *g_tex);
    g_fbo = calloc(MAXN, sizeof *g_fbo);
    g_buf = calloc(MAXN, sizeof *g_buf);
    g_vao = calloc(MAXN, sizeof *g_vao);
    g_prog = calloc(4096, sizeof *g_prog);
    if (!g_tex || !g_fbo || !g_buf || !g_vao || !g_prog) abort();
    G.cmask = 15;
    G.depth_mask = 1;
#define ASSIGN(ret, name, args) name = mk_##name;
    GL_FUNCS(ASSIGN)
#undef ASSIGN
}

/* ================================================================== SDL / platform / texpack / weak-symbol stubs */

void *SDL_GL_GetCurrentContext(void);
static uintptr_t g_mock_context = 1;
void *SDL_GL_GetCurrentContext(void) { return (void *)g_mock_context; }
uint64_t SDL_GetTicksNS(void) { static uint64_t t = 1000000; t += 1000; return t; }
uint64_t plat_ticks_ns(void);
uint64_t plat_ticks_ns(void) { return SDL_GetTicksNS(); }
int plat_prewarm_progress(int done, int total);
int plat_prewarm_progress(int done, int total) { U(done); U(total); return 0; }
void plat_screen_size(int screen, int *w, int *h);
void plat_screen_size(int screen, int *w, int *h) { *w = screen == 0 ? 400 : 320; *h = 240; }
const char *layout_default_path(void);
const char *layout_default_path(void) { return "/tmp/interp_sandbox_mock_layout.cfg"; }
/* weak references of render.c (strong here: Mach-O cannot leave them undefined) */
int g_dbg_fog_off = 0;
long g_plat_frames = 0;
void albw_view_refresh(void);
void albw_view_refresh(void) {}
void plat_frame_end_hook(void);
void plat_frame_end_hook(void) {}
/* render/h3d.c is linked: its (weak) platform hooks */
uint32_t albw_vram_base(void);
uint32_t albw_vram_base(void) { return 0x1F000000u; }
void h3d_mem_written(uintptr_t addr, size_t size);
void h3d_mem_written(uintptr_t addr, size_t size) { U(addr); U(size); }
int h3d_translate_call(uint32_t addr, uint32_t bytes, ROp **out);
int h3d_translate_call(uint32_t addr, uint32_t bytes, ROp **out) { U(addr); U(bytes); U(out); return 0; }
#ifdef DVR_H3D_REAL_PMEM_TEST
_Noreturn void runtime_fatal(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    abort();
}
#else
void *pmem_calloc(size_t a, size_t b);
void *pmem_calloc(size_t a, size_t b) { return calloc(a, b); }
void *pmem_realloc(void *p, size_t n);
void *pmem_realloc(void *p, size_t n) { return realloc(p, n); }
void pmem_free(void *p);
void pmem_free(void *p) { free(p); }
#endif

static struct {
    int active, async;
    int nreq;
    struct { uint64_t tag; uint32_t seq; } req[64];
    int nready;
    TexpackResult ready[8];
    int load_w, load_h;   /* texpack_load (the synchronous path): a load_w x load_h replacement when set */
} g_tp;
int texpack_active(void) { return g_tp.active; }
uint8_t *texpack_load(int fmt, int w, int h, const void *src, size_t bytes, int *out_w, int *out_h) {
    U(fmt); U(w); U(h); U(src); U(bytes);
    if (!g_tp.load_w || !g_tp.load_h) return NULL;
    *out_w = g_tp.load_w;
    *out_h = g_tp.load_h;
    uint8_t *p = malloc((size_t)g_tp.load_w * (size_t)g_tp.load_h * 4);
    if (p) memset(p, 0x6B, (size_t)g_tp.load_w * (size_t)g_tp.load_h * 4);
    return p;
}
int texpack_async_enabled(void) { return g_tp.active && g_tp.async; }
int texpack_request(int fmt, int w, int h, const void *raw, size_t rawsize, uint64_t tag, uint32_t seq) {
    U(fmt); U(w); U(h); U(raw); U(rawsize);
    if (g_tp.nreq >= 64) return TEXPACK_SYNC;
    g_tp.req[g_tp.nreq].tag = tag;
    g_tp.req[g_tp.nreq].seq = seq;
    g_tp.nreq++;
    return TEXPACK_QUEUED;
}
int texpack_poll(TexpackResult *out) {
    if (!g_tp.nready) return 0;
    *out = g_tp.ready[0];
    memmove(g_tp.ready, g_tp.ready + 1, (size_t)(--g_tp.nready) * sizeof g_tp.ready[0]);
    return 1;
}

GLuint gl_program(const char *vs, const char *fs);
GLuint gl_program(const char *vs, const char *fs) { U(vs); U(fs); return new_prog(); }
int gl_program_binary_supported(void);
int gl_program_binary_supported(void) { return 1; }
int gl_load_program_binary(GLuint p, GLenum f, const void *d, GLsizei l);
int gl_load_program_binary(GLuint p, GLenum f, const void *d, GLsizei l) { U(p); U(f); U(d); U(l); return 0; }
int gl_get_program_binary(GLuint p, GLsizei cap, GLsizei *len, GLenum *fmt, void *out);
static unsigned g_binary_gets;
/* the PRODUCTION gl_get_program_binary (platform.c ALBW_PROGBIN_BLOCK, extracted by build.sh / run_host_tests.sh into
   progbin_block.inc): its error bracket is what the shader-cache drain probe exercises. The driver entry point gives
   nothing retrievable (got 0: not saved) */
static int g_gl_program_binary = 1;
static void gl_ext_init(void) {}
static void GLPCS mk_GetProgramBinary(GLuint p, GLsizei cap, GLsizei *len, GLenum *fmt, void *out) {
    U(p); U(cap); U(out);
    g_binary_gets++;
    if (len) *len = 0;
    if (fmt) *fmt = 0;
}
static void (GLPCS *p_glGetProgramBinary)(GLuint, GLsizei, GLsizei *, GLenum *, void *) = mk_GetProgramBinary;
#include "progbin_block.inc"
void gl_delete_program(GLuint p);
void gl_delete_program(GLuint p) { U(p); }
int gl_has_parallel_compile(void);
int gl_has_parallel_compile(void) { return 0; }
GLuint gl_shader_start(GLenum type, const char *src);
GLuint gl_shader_start(GLenum type, const char *src) { U(type); U(src); return new_name(); }
int gl_shader_finish(GLuint s, const char *src, int fatal);
int gl_shader_finish(GLuint s, const char *src, int fatal) { U(s); U(src); U(fatal); return 1; }
GLuint gl_program_start(GLuint vs, GLuint fs, int retrievable);
GLuint gl_program_start(GLuint vs, GLuint fs, int retrievable) { U(vs); U(fs); U(retrievable); return new_prog(); }
int gl_program_poll_ready(GLuint p);
int gl_program_poll_ready(GLuint p) { U(p); return 1; }
int gl_program_finish(GLuint p, GLuint vs, GLuint fs, int fatal);
int gl_program_finish(GLuint p, GLuint vs, GLuint fs, int fatal) { U(p); U(vs); U(fs); U(fatal); return 1; }

size_t render_debug_tex_count(void);
int render_debug_tex_info(size_t i, uintptr_t *addr, int *w, int *h, int *fmt, int *cube, int *dirty);

/* ================================================================== the game's frame */

#define TOP_W 240
#define TOP_H 400
static uint8_t g_main[TOP_W * TOP_H * 4], g_depth[TOP_W * TOP_H * 4];
static uint8_t g_bot[TOP_W * 320 * 4], g_rtt[64 * 64 * 4];
static uint8_t g_disp_top[TOP_W * TOP_H * 4], g_disp_bot[TOP_W * 320 * 4];
static uint8_t g_tex1[16 * 16 * 4], g_tex2[32 * 32 * 4], g_tex3[64 * 64 * 4];
static uint8_t g_aux[TOP_W * TOP_H * 4], g_aux2[TOP_W * TOP_H * 4], g_cube[6][16 * 16 * 4];
static float g_fog_lut[128][2], g_fl_lut[256][2];
static float g_pos[4 * 3] = {0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 1, 0};
static float g_col[4 * 4] = {1, 0, 0, 1, 0, 1, 0, 1, 0, 0, 1, 1, 1, 1, 1, 1};
static float g_uv[4 * 2] = {0, 0, 1, 0, 0, 1, 1, 1};
static uint16_t g_idx[6] = {0, 1, 2, 2, 1, 3};

/* H3D through the real extension (render/h3d.c): a model mesh drawn by a decoded blob CALL, as the game's model
   files are. Its vertex / index buffers and the blob live in a guest-addressed arena below 4 GiB (H3dVtx and the
   draw op hold 32-bit addresses). Linux (64- and 32-bit) always has one; arm64 macOS cannot map one (4 GiB
   __PAGEZERO): the H3D cases are skipped there, never on Linux */
#define LOW_SIZE 0x10000u
static uint8_t *g_low;
static H3dVtx *g_h3d_vtx;
static uint32_t g_h3d_blob;
static float *g_h3d_pos;   /* 4 vertices: x y z, r g b a */
static int g_h3d_on;
static void h3d_fixture_init(void) {
    /* below 4 GiB and clear of the addresses test_invalidation / test_h3d_forget_overlap use (0x2000xxxx,
       0x30000000..): a few hints, then (x86-64 Linux) MAP_32BIT */
    static const uintptr_t hints[] = {0x3C000000u, 0x50000000u, 0x68000000u, 0x7C000000u};
    void *p = MAP_FAILED;
    for (int k = 0; k < (int)(sizeof hints / sizeof hints[0]) + 1 && p == MAP_FAILED; k++) {
        int fl = MAP_PRIVATE | MAP_ANONYMOUS;
        void *want = k < (int)(sizeof hints / sizeof hints[0]) ? (void *)hints[k] : NULL;
#ifdef MAP_32BIT
        if (!want) fl |= MAP_32BIT;
#else
        if (!want) break;
#endif
        p = mmap(want, LOW_SIZE, PROT_READ | PROT_WRITE, fl, -1, 0);
        uint64_t a = p == MAP_FAILED ? 0 : (uint64_t)(uintptr_t)p;
        if (p != MAP_FAILED && (a + LOW_SIZE > 0x100000000ull || (a < 0x31000000u && a + LOW_SIZE > 0x20000000u))) {
            munmap(p, LOW_SIZE);
            p = MAP_FAILED;
        }
    }
#ifdef __linux__
    CHECK(p != MAP_FAILED);   /* never skipped on Linux */
#endif
    if (p == MAP_FAILED) {
        printf("interp_sandbox_test: no guest address below 4 GiB on this host: H3D cases skipped\n");
        return;
    }
    g_low = p;
    g_h3d_pos = (float *)(void *)(g_low + 0x100);
    static const float v[4][7] = {{0, 0, 0, 1, 1, 0, 1}, {1, 0, 0, 0, 1, 1, 1}, {0, 1, 0, 1, 0, 1, 1}, {1, 1, 0.5f, 1, 1, 1, 1}};
    memcpy(g_h3d_pos, v, sizeof v);
    uint16_t *ix = (uint16_t *)(void *)(g_low + 0x400);
    static const uint16_t idx[6] = {0, 1, 2, 2, 1, 3};
    memcpy(ix, idx, sizeof idx);
    g_h3d_vtx = h3d_vtx_new();
    g_h3d_vtx->addr = (uint32_t)(uintptr_t)g_h3d_pos;
    g_h3d_vtx->stride = 28;
    g_h3d_vtx->nattr = 2;
    g_h3d_vtx->attr[0].reg = 0; g_h3d_vtx->attr[0].type = RATTR_FLOAT; g_h3d_vtx->attr[0].comps = 3; g_h3d_vtx->attr[0].offset = 0;
    g_h3d_vtx->attr[1].reg = 3; g_h3d_vtx->attr[1].type = RATTR_FLOAT; g_h3d_vtx->attr[1].comps = 4; g_h3d_vtx->attr[1].offset = 12;
    ROp ops[2];
    memset(ops, 0, sizeof ops);
    ops[0].type = ROP_EXT; ops[0].u.ext.kind = H3D_VTX; ops[0].u.ext.ptr = (uintptr_t)g_h3d_vtx;
    ops[1].type = ROP_EXT; ops[1].u.ext.kind = H3D_DRAW; ops[1].flags = 1; ops[1].unit = 1;   /* absolute u16 index buffer */
    ops[1].u.ext.a = (uint32_t)(uintptr_t)ix; ops[1].u.ext.b = 6; ops[1].u.ext.c = RPRIM_TRIANGLES;
    g_h3d_blob = (uint32_t)(uintptr_t)(g_low + 0x800);
    h3d_blob_set(g_h3d_blob, 64, ops, 2);
    g_h3d_on = 1;
}
static void h3d_call(void) {
    if (!g_h3d_on) return;
    ROp call;
    memset(&call, 0, sizeof call);
    call.type = ROP_CALL;
    call.u.call.addr = g_h3d_blob;
    call.u.call.size = 64;
    render_exec_op(&call);
}

/* Exercise the actual observer window and stderr sink in a fresh process.
 * Snapshot identities must survive both an abandoned tick and a source cut;
 * exceeding the bounded report inventory must never yield a valid end. */
static void test_native_deferred_receipts(void) {
    for(int mode=0;mode<3;mode++) {
        pid_t pid=fork();CHECK(pid>=0);
        if(pid==0) {
            int failures=g_failures;
            FILE *capture=tmpfile();int saved=dup(STDERR_FILENO);
            if(!capture||saved<0||dup2(fileno(capture),STDERR_FILENO)<0)_exit(1);
            setenv("ALBW_DVR_COMMAND_OBSERVE","1",1);
            setenv("ALBW_DVR_COMMAND_RESOURCE_BOOTSTRAP",mode==1?"1":"0",1);
            setenv("ALBW_DVR_COMMAND_OBSERVE_RANGE","20-24",1);
            setenv("ALBW_DVR_COMMAND_OBSERVE_PROFILE","1",1);
            unsetenv("ALBW_DVR_COMMAND_CLOSURE");
            dvr_native_resource_bootstrap();
            DvrCmdPresent p={0};
            CHECK(dvr_native_window(20));dvr_native_tick_begin(20000,7);
            dvr_native_present(&p,20100);dvr_native_tick_end();
            CHECK(dvr_native_window(21));dvr_native_tick_begin(21000,7);
            dvr_native_tick_end(); /* discarded at the next actual begin */
            CHECK(dvr_native_window(22));dvr_native_tick_begin(22000,7);
            dvr_native_present(&p,22100);dvr_native_tick_end();
            CHECK(dvr_native_window(23));dvr_native_tick_begin(23000,7);
            dvr_native_discontinuity();CHECK(!dvr_native_source());
            dvr_native_present(&p,23100);dvr_native_tick_end();
            CHECK(dvr_native_window(24));
            for(unsigned n=0;n<(mode==2?65u:1u);n++) {
                dvr_native_tick_begin(24000+1000*n,7);
                dvr_native_present(&p,24100+1000*n);dvr_native_tick_end();
            }
            fflush(stderr);
            CHECK(lseek(fileno(capture),0,SEEK_CUR)==0);
            CHECK(!dvr_native_window(25));
            CHECK(!dvr_native_window(26)); /* flush exactly once */
            fflush(stderr);CHECK(dup2(saved,STDERR_FILENO)>=0);close(saved);
            CHECK(fseek(capture,0,SEEK_END)==0);long size=ftell(capture);
            if(size<0||size>512*1024)_exit(1);
            char *log=calloc((size_t)size+1,1);if(!log)_exit(1);
            rewind(capture);CHECK(fread(log,1,(size_t)size,capture)==(size_t)size);fclose(capture);
            CHECK(strstr(log,"DVR_COMMAND: source observer enabled range=20-24 profile_every=1 "));
            CHECK(!!strstr(log,"DVR_COMMAND_BOOTSTRAP: enabled ")== (mode==1));
            CHECK(strstr(log,"DVR_COMMAND: kind=sample frame=20 tick=1 "));
            CHECK(strstr(log,"DVR_COMMAND_PROFILE: frame=20 tick=1 "));
            CHECK(strstr(log,"DVR_COMMAND_PROFILE: frame=22 tick=3 "));
            CHECK(strstr(log,"DVR_COMMAND_PROFILE: frame=24 tick=5 "));
            CHECK(!strstr(log,"DVR_COMMAND_PROFILE: frame=21 ")&&!strstr(log,"DVR_COMMAND_PHASE: frame=21 "));
            CHECK(!strstr(log,"DVR_COMMAND_PROFILE: frame=23 ")&&!strstr(log,"DVR_COMMAND_PHASE: frame=23 "));
            CHECK(strstr(log,"discarded_profiles=2 "));
            if(mode==2) {
                CHECK(!strstr(log,"DVR_COMMAND: kind=end "));
                CHECK(strstr(log,"dropped_reports=3 dropped_profiles=0 "));
            }else{
                CHECK(strstr(log,"DVR_COMMAND: kind=end frame=24 tick=5 "));
                CHECK(strstr(log,"DVR_COMMAND_PHASE_END: receipts=3 "));
                CHECK(strstr(log,"dropped_reports=0 dropped_profiles=0 "));
            }
            free(log);
            if(g_failures==failures&&mode==2)printf("native deferred receipts: window silence, exact sealed sample identity, discarded ticks, bounded overflow PASS\n");
            fflush(stdout);_exit(g_failures!=failures);
        }
        if(pid>0){int st=0;waitpid(pid,&st,0);CHECK(WIFEXITED(st)&&WEXITSTATUS(st)==0);}
    }
}

/* Real logical state writers, not a fabricated initial register image. */
static void test_native_range_writer(void) {
    pid_t pid=fork();CHECK(pid>=0);
    if(pid==0) {
        int failures=g_failures;
        setenv("ALBW_DVR_COMMAND_OBSERVE","1",1);
        setenv("ALBW_DVR_COMMAND_RESOURCE_BOOTSTRAP","1",1);
        setenv("ALBW_DVR_COMMAND_CLOSURE","1",1);
        setenv("ALBW_DVR_COMMAND_OBSERVE_RANGE","20-21",1);
        setenv("ALBW_NO_PROGRAM_CACHE","1",1);setenv("ALBW_NO_PROGRAM_BIN","1",1);
        unsetenv("ALBW_KEEP_AFTER_SCANOUT");
        CHECK(render_ready());
        /* Actual pre-window allocation/clear and mutation boundaries, with
         * no source journal publication or guessed initial surface pixels. */
        const uintptr_t a=0x35500000u,d=a+0x800,display=a+0x1000;
        DvrNativeSurfaceClearProof color={0},depth={0},previous={0};
        render_set_target(a,RFMT_RGBA8,d,RDEPTH_D24S8,8,8);
        CHECK(render_dvr_test_surface_clear(a,0,&color)&&color.writer==DVR_NATIVE_CLEAR_FILL&&color.value==0x000000ff);
        CHECK(render_dvr_test_surface_clear(d,1,&depth)&&depth.writer==DVR_NATIVE_CLEAR_FILL&&depth.value==0x00ffffff);
        CHECK(render_fill((void*)a,256,0x12345678,32));
        CHECK(render_dvr_test_surface_clear(a,0,&color)&&color.value==0x12345678&&color.bits==32);
        previous=color;
        render_display_register((void*)display,256,8,8,RFMT_RGBA8);
        CHECK(render_transfer((void*)a,8,8,RFMT_RGBA8,(void*)display,8,8,RFMT_RGBA8,0,0));
        CHECK(render_dvr_test_surface_clear(a,0,&color)&&color.writer==DVR_NATIVE_CLEAR_POST_TRANSFER&&color.value==0&&color.generation==previous.generation);
        CHECK(render_dvr_test_surface_clear(d,1,&depth)&&depth.writer==DVR_NATIVE_CLEAR_FILL&&depth.value==0x00ffffff);
        render_display_register((void*)(display+0x800),64,4,4,RFMT_RGBA8);
        CHECK(render_transfer((void*)a,8,8,RFMT_RGBA8,(void*)(display+0x800),4,4,RFMT_RGBA8,0,0));
        CHECK(render_dvr_test_surface_clear(a,0,&color)&&color.writer==DVR_NATIVE_CLEAR_POST_TRANSFER_COMPOSED); /* unchanged complement */
        CHECK(render_fill((void*)a,256,0x12345678,32));
        CHECK(render_dvr_test_surface_clear(a,0,&color));
        CHECK(render_draw_bind());render_draw_done(); /* may issue a partial draw: withdraw both witnesses */
        CHECK(!render_dvr_test_surface_clear(a,0,&color)&&!render_dvr_test_surface_clear(d,1,&depth));
        CHECK(render_fill((void*)a,256,0xaabbccdd,32));
        CHECK(render_dvr_test_surface_clear(a,0,&color));previous=color;
        render_set_target(a,RFMT_RGBA8,d,RDEPTH_D24S8,16,8);
        CHECK(!render_dvr_test_surface_clear(a,0,&color)); /* recreated storage is not cleared */
        CHECK(render_fill((void*)a,512,0x11223344,32));
        CHECK(render_dvr_test_surface_clear(a,0,&color)&&color.generation!=previous.generation);
        g_gl_error=0x0502;CHECK(gl_err_take()==0x0502);
        CHECK(!render_dvr_test_surface_clear(a,0,&color));
        CHECK(render_fill((void*)a,512,0x55667788,32));
        CHECK(render_dvr_test_surface_clear(a,0,&color));
        DvrNativeRangeProof reset={0},current={0};
        CHECK(dvr_native_range_proof(render_frag_state_read(),&reset));
        CHECK(reset.generation&&reset.writer==DVR_NATIVE_RANGE_RESET&&reset.near_value==0.f&&reset.far_value==1.f&&!reset.wbuffer);
        ROp op={.type=ROP_DEPTHMAP,.u.frag={.depth_near=.2f,.depth_far=.8f,.wbuffer=1}};
        render_exec_op(&op);
        CHECK(dvr_native_range_proof(render_frag_state_read(),&current));
        CHECK(current.generation>reset.generation&&current.writer==DVR_NATIVE_RANGE_DEPTHMAP&&current.near_value==.2f&&current.far_value==.8f&&current.wbuffer==1);
        uint64_t generation=current.generation;
        const uint8_t rgba[4]={1,2,3,4};
        render_frag_set_alpha_test(1);render_frag_set_cull(2);render_frag_set_blend_color(rgba);render_frag_set_poly_offset(1,3.f);
        CHECK(dvr_native_range_proof(render_frag_state_read(),&current)&&current.generation==generation);
        RFragState *escaped=render_frag_state();
        CHECK(!dvr_native_range_proof(render_frag_state_read(),&current));
        escaped->depth_near=.1f;render_frag_dirty();
        render_exec_op(&op);
        CHECK(dvr_native_range_proof(render_frag_state_read(),&current)&&current.generation>generation);
        escaped->depth_far=.9f;render_frag_dirty(); /* a previously escaped pointer */
        CHECK(!dvr_native_range_proof(render_frag_state_read(),&current));
        op=(ROp){.type=ROP_FRAG,.u.frag={.depth_near=.3f,.depth_far=.7f}};
        render_exec_op(&op);
        CHECK(dvr_native_range_proof(render_frag_state_read(),&current)&&current.writer==DVR_NATIVE_RANGE_FRAG&&current.near_value==.3f&&current.far_value==.7f);
        generation=current.generation;
        CHECK(dvr_native_window(20));dvr_native_tick_begin(20000,7);
        CHECK(render_dvr_test_surface_clear(a,0,&color)); /* first scene identity is not a storage mutation */
        render_ss_loaded(); /* actual memory-only cut; logical R.frag survives */
        CHECK(dvr_native_range_proof(render_frag_state_read(),&current)&&current.generation==generation);
        CHECK(!render_dvr_test_surface_clear(a,0,&color));
        CHECK(!dvr_native_source());
        CHECK(dvr_native_range_proof(render_frag_state_read(),&current)&&current.generation==generation);
        dvr_native_tick_end();dvr_native_test_stop();
        CHECK(!dvr_native_range_proof(render_frag_state_read(),&current));
        if(g_failures==failures)printf("native retained writers: actual reset/range/typed writes, raw escape, whole/partial surface writes, allocation, fault and cut PASS\n");
        fflush(stdout);fflush(stderr);_exit(g_failures!=failures);
    }
    if(pid>0){int st=0;waitpid(pid,&st,0);CHECK(WIFEXITED(st)&&WEXITSTATUS(st)==0);}
}

/* Actual renderer initialization and actual persistent GL uploads before the
 * inclusive command window. No synthetic resource definitions or forced
 * uploads: a save/load-style cut discards old ownership, and later natural
 * uploads survive entry into the window. The native guest bytes may change
 * without changing the already selected GL storage. */
static void test_native_resource_bootstrap(void) {
    for(int mode=0;mode<3;mode++) {
        pid_t pid=fork(); CHECK(pid>=0);
        if(pid==0) {
            int failures=g_failures;
            setenv("ALBW_DVR_COMMAND_OBSERVE",mode?"1":"0",1);
            setenv("ALBW_DVR_COMMAND_RESOURCE_BOOTSTRAP",mode==1?"0":"1",1);
            setenv("ALBW_DVR_COMMAND_OBSERVE_RANGE","20-21",1);
            setenv("ALBW_NO_PROGRAM_CACHE","1",1);setenv("ALBW_NO_PROGRAM_BIN","1",1);
            CHECK(render_ready());interp_set_enabled(0);h3d_init();h3d_fixture_init();
            if(!g_h3d_on)_exit(1);
            CHECK(!dvr_native_observing()&&!dvr_native_candidate_journal());
            CHECK(dvr_native_resource_observing()==(mode==2));
            CHECK(!dvr_native_window(19));
            render_set_target((uintptr_t)g_main,RFMT_RGBA8,(uintptr_t)g_depth,RDEPTH_D24S8,TOP_W,TOP_H);
            render_set_viewport(0,0,TOP_W,TOP_H);render_set_program_variant(RPROG_H3D_DEFAULT,0);
            RTexUnit t1={.addr=(uintptr_t)g_tex1,.w=16,.h=16,.min=3,.mag=1};
            RTexUnit t2={.addr=(uintptr_t)g_tex2,.w=32,.h=32,.min=3,.mag=1};
            memset(g_tex1,17,sizeof g_tex1);memset(g_tex2,31,sizeof g_tex2);
            render_set_texunit(0,&t1);render_set_texconfig(1,0);
            uint32_t *raw=(uint32_t *)(void *)(g_low+0x1a00);
            ROp call={.type=ROP_CALL,.u.call={.addr=g_h3d_blob,.size=64}};
            render_rec(raw,&call);raw[2]=raw[3]=0;
            unsigned draws=g_draws;CHECK(render_exec_cmds(raw,16)==1&&g_draws==draws+1);
            unsigned old_tex=G.t2d[0];CHECK(old_tex);
            CHECK(!dvr_native_candidate_journal());
            if(!mode) {
                CHECK(!dvr_native_resource_observing());
                fflush(stdout);fflush(stderr);_exit(g_failures!=failures);
            }
            dvr_native_discontinuity(); /* old texture must not survive the cut */
            g_h3d_pos[0]=.125f;((uint16_t *)(void *)(g_low+0x400))[0]=1;
            h3d_forget_range((uintptr_t)g_h3d_pos,(uintptr_t)(g_low+0x40c));
            render_set_texunit(0,&t2);
            const uint32_t fk=0x442211,lk=0x556677;
            g_fog_lut[3][0]=.375f;g_fl_lut[5][0]=.625f;
            render_fog_lut_set(fk,g_fog_lut);fraglight_lut_set(lk,g_fl_lut);
            ROp fog={.type=ROP_FOG,.u.fog={.mode=5,.key=fk}};
            FLEnv env={.enable=1,.nlights=1};FLLutBind lb={0,{0},fraglight_lut_find(lk)};
            ROp fl=fraglight_op(FL_ENV,&env,sizeof env),bind=fraglight_op(FL_LUT,&lb,sizeof lb);
            render_rec(raw,&fog);render_rec(raw+2,&fl);render_rec(raw+4,&bind);render_rec(raw+6,&call);raw[8]=raw[9]=0;
            CHECK(render_exec_cmds(raw,32)==4&&g_draws==draws+2);
            unsigned new_tex=G.t2d[0];CHECK(new_tex&&new_tex!=old_tex);
            CHECK(!dvr_native_observing()&&!dvr_native_candidate_journal());
            g_h3d_pos[0]=.5f;((uint16_t *)(void *)(g_low+0x400))[0]=2; /* no upload */
            unsigned uploads=render_stats().tex_uploads;
            CHECK(dvr_native_window(20));dvr_native_tick_begin(20000,7);
            CHECK(dvr_native_observing()&&dvr_native_resource_observing());
            CHECK(render_exec_cmds(raw,32)==4&&g_draws==draws+3&&render_stats().tex_uploads==uploads);
            DvrCmdPresent p={0};dvr_native_present(&p,20100);dvr_native_tick_end();
            DvrCmdJournal *j=dvr_native_candidate_journal();DvrCmdLease l=DVR_CMD_LEASE_INIT;
            CHECK(j&&!dvr_cmd_acquire(j,&l));if(!dvr_cmd_acquire_candidate(j,&l))_exit(1);
            unsigned seen=0,misses=0;
            for(uint32_t i=0;i<l.current->event_count;i++) {
                const DvrCmdEvent *e=&l.current->events[i];
                if(e->location.kind==DVR_CMD_OBSERVATION) {
                    DvrCmdObservation o;memcpy(&o,l.current->bytes+e->offset,sizeof o);
                    if(o.kind==DVR_CMD_OBS_MISSING)++misses;
                }
                if(e->location.kind!=DVR_CMD_RESOURCE)continue;
                DvrCmdResourceBinding b;memcpy(&b,l.current->bytes+e->offset,sizeof b);
                const DvrCmdVersion *v=dvr_cmd_event_version(j,e);CHECK(v&&dvr_cmd_resource_size_valid(&b,v));if(!v)continue;
                if(b.kind==DVR_CMD_RES_VERTEX){CHECK(((const float *)v->data)[0]==.125f);seen|=1;}
                if(b.kind==DVR_CMD_RES_INDEX){CHECK(((const uint16_t *)v->data)[0]==1);seen|=2;}
                if(b.kind==DVR_CMD_RES_TEXTURE_LEVEL){CHECK(b.source==(uintptr_t)g_tex2&&g_tex[new_tex].pxn==v->size&&!memcmp(g_tex[new_tex].px,v->data,v->size));seen|=4;}
                if(b.kind==DVR_CMD_RES_FOG_LUT){CHECK(b.source==fk&&!memcmp(v->data,g_fog_lut,sizeof g_fog_lut));seen|=8;}
                if(b.kind==DVR_CMD_RES_LIGHT_LUT){CHECK(b.source==lb.lut&&!memcmp(v->data,g_fl_lut,sizeof g_fl_lut));seen|=16;}
            }
            CHECK(l.current->tick.tick==1&&l.current->flags==DVR_CMD_FRAME_CANDIDATE&&!l.previous);
            CHECK(mode==2?(seen==31&&!misses):(!seen&&misses==1));
            dvr_cmd_release(j,&l);
            /* Native still has the pre-cut texture, but no post-cut upload
             * established its ownership. It must be an exact typed miss. */
            render_set_texunit(0,&t1);
            CHECK(dvr_native_window(21));dvr_native_tick_begin(21000,7);
            CHECK(render_exec_cmds(raw,32)==4&&G.t2d[0]==old_tex&&render_stats().tex_uploads==uploads);
            dvr_native_present(&p,21100);dvr_native_tick_end();
            if(!dvr_cmd_acquire_candidate(j,&l))_exit(1);
            unsigned old_missing=0;
            for(uint32_t i=0;i<l.current->event_count;i++) {
                const DvrCmdEvent *e=&l.current->events[i];if(e->location.kind!=DVR_CMD_OBSERVATION)continue;
                DvrCmdObservation o;memcpy(&o,l.current->bytes+e->offset,sizeof o);
                if(o.kind==DVR_CMD_OBS_MISSING&&o.u.missing.binding.kind==DVR_CMD_RES_TEXTURE_LEVEL&&o.u.missing.binding.source==(uintptr_t)g_tex1)++old_missing;
            }
            if(mode==2)CHECK(old_missing==1);
            dvr_cmd_release(j,&l);dvr_native_test_stop();
            CHECK(!dvr_native_observing()&&!dvr_native_resource_observing());
            if(g_failures==failures&&mode==2)printf("native resource bootstrap: actual pre-window geometry/texture/LUT uploads, post-cut ownership, no forced upload, candidate only PASS\n");
            fflush(stdout);fflush(stderr);_exit(g_failures!=failures);
        }
        if(pid>0){int st=0;waitpid(pid,&st,0);CHECK(WIFEXITED(st)&&WEXITSTATUS(st)==0);}
    }
}

/* Force all owners into a single four-way set, independent of host address
 * layout. Eviction and replacement must not mutate a leased generation. */
static void test_native_resource_collision(void) {
    pid_t pid=fork();CHECK(pid>=0);
    if(pid==0) {
        int failures=g_failures;
        DvrCmdLimits limits={64,32768,16,4096};
        DvrCmdResourceBinding b[5];DvrCmdProgramAlias bytes[5];
        CHECK(dvr_native_test_begin(limits,1));
        for(unsigned i=0;i<5;i++) {
            b[i]=(DvrCmdResourceBinding){.kind=DVR_CMD_RES_PROGRAM_ALIAS,.source=0x1000u+16*i,.bytes=sizeof bytes[i]};
            bytes[i]=(DvrCmdProgramAlias){RPROG_H3D_DEFAULT,i};
            if(i<4)CHECK(dvr_native_cache_upload(&b[i],&bytes[i],b[i].source,0,1)!=&bytes[i]);
        }
        for(unsigned i=0;i<4;i++)dvr_native_select_resource(&b[i],b[i].source,0);
        DvrCmdPresent p={0};dvr_native_present(&p,1100);
        DvrCmdJournal *j=dvr_native_test_journal();DvrCmdLease old=DVR_CMD_LEASE_INIT;
        if(!dvr_cmd_acquire_candidate(j,&old))_exit(1);
        const DvrCmdVersion *v0[4]={0};
        for(uint32_t i=0;i<old.current->event_count;i++) {
            const DvrCmdEvent *e=&old.current->events[i];if(e->location.kind!=DVR_CMD_RESOURCE)continue;
            unsigned k=(unsigned)((e->location.source-b[0].source)/16);
            CHECK(k<4);if(k<4)v0[k]=dvr_cmd_event_version(j,e);
        }
        for(unsigned i=0;i<4;i++)CHECK(v0[i]&&!memcmp(v0[i]->data,&bytes[i],sizeof bytes[i]));
        CHECK(dvr_native_test_begin(limits,2));
        CHECK(dvr_native_cache_upload(&b[4],&bytes[4],b[4].source,0,1)!=&bytes[4]);
        for(unsigned i=0;i<5;i++)dvr_native_select_resource(&b[i],b[i].source,0);
        dvr_native_present(&p,2100);
        DvrCmdLease now=DVR_CMD_LEASE_INIT;if(!dvr_cmd_acquire_candidate(j,&now))_exit(1);
        unsigned seen=0,misses=0,survivor=4;
        for(uint32_t i=0;i<now.current->event_count;i++) {
            const DvrCmdEvent *e=&now.current->events[i];
            if(e->location.kind==DVR_CMD_RESOURCE) {
                unsigned k=(unsigned)((e->location.source-b[0].source)/16);
                const DvrCmdVersion *v=dvr_cmd_event_version(j,e);
                CHECK(k<5&&v);if(k>=5||!v)continue;
                CHECK(!memcmp(v->data,&bytes[k],sizeof bytes[k]));seen|=1u<<k;
                if(k<4){CHECK(v0[k]&&v->generation==v0[k]->generation);survivor=k;}
            } else if(e->location.kind==DVR_CMD_OBSERVATION) {
                DvrCmdObservation o;memcpy(&o,now.current->bytes+e->offset,sizeof o);
                if(o.kind==DVR_CMD_OBS_MISSING)++misses;
            }
        }
        CHECK((seen&16)&&__builtin_popcount(seen)==4&&misses==1&&survivor<4);
        if(survivor>=4)_exit(1);
        dvr_cmd_release(j,&now);
        CHECK(dvr_native_test_begin(limits,3));bytes[survivor].variant+=10;
        CHECK(dvr_native_cache_upload(&b[survivor],&bytes[survivor],b[survivor].source,0,1)!=&bytes[survivor]);
        dvr_native_select_resource(&b[survivor],b[survivor].source,0);dvr_native_present(&p,3100);
        if(!dvr_cmd_acquire_candidate(j,&now))_exit(1);
        unsigned replacement=0;
        for(uint32_t i=0;i<now.current->event_count;i++) {
            const DvrCmdEvent *e=&now.current->events[i];if(e->location.kind!=DVR_CMD_RESOURCE)continue;
            const DvrCmdVersion *v=dvr_cmd_event_version(j,e);
            CHECK(e->location.source==b[survivor].source&&v&&v0[survivor]&&v->generation!=v0[survivor]->generation);
            if(v)CHECK(!memcmp(v->data,&bytes[survivor],sizeof bytes[survivor]));++replacement;
        }
        CHECK(replacement==1);
        for(unsigned i=0;i<4;i++)if(v0[i])CHECK(((const DvrCmdProgramAlias *)v0[i]->data)->variant==i);
        DvrCmdStats st=dvr_cmd_stats(j);CHECK(st.version_bytes_copied==6*sizeof bytes[0]&&st.peak_version_bytes<=6*sizeof bytes[0]);
        dvr_cmd_release(j,&now);dvr_cmd_release(j,&old);dvr_native_test_stop();
        if(g_failures==failures)printf("native resource cache: four exact colliding owners, bounded eviction, mutation and immutable leases PASS\n");
        fflush(stdout);fflush(stderr);_exit(g_failures!=failures);
    }
    if(pid>0){int st=0;waitpid(pid,&st,0);CHECK(WIFEXITED(st)&&WEXITSTATUS(st)==0);}
}

/* A native owner is not the consumer dictionary key. Two owners can emit
 * the same descriptor with different immutable bytes; A/B/A must publish
 * all three generations. Direct uploads and a fresh candidate also reset
 * the witness for the relevant key. */
static void test_native_definition_alias(void) {
    pid_t pid=fork();CHECK(pid>=0);
    if(pid==0) {
        int failures=g_failures;
        DvrCmdLimits limits={256,32768,256,1u<<20};
        DvrCmdResourceBinding b={.kind=DVR_CMD_RES_VERTEX,.source=0x5000,.bytes=12,
            .u.buffer={.layout=0x6000,.element_count=1,.stride=12}};
        float a[3]={1,0,0},v[3]={2,0,0},direct[3]={3,0,0};
        CHECK(dvr_native_test_begin(limits,1));
        CHECK(dvr_native_cache_upload(&b,a,0x1000,7,1)!=a);
        CHECK(dvr_native_cache_upload(&b,v,0x2000,8,1)!=v);
        for(unsigned i=0;i<2;i++)dvr_native_select_resource(&b,0x1000,7);
        for(unsigned i=0;i<2;i++)dvr_native_select_resource(&b,0x2000,8);
        for(unsigned i=0;i<2;i++)dvr_native_select_resource(&b,0x1000,7);
        DvrNativeUpload u=dvr_native_upload(&b,direct);CHECK(u.ref.generation);
        dvr_native_upload_done(&u);
        for(unsigned i=0;i<2;i++)dvr_native_select_resource(&b,0x1000,7);
        a[0]=4;
        CHECK(dvr_native_cache_upload(&b,a,0x1000,7,1)!=a);
        for(unsigned i=0;i<2;i++)dvr_native_select_resource(&b,0x1000,7);
        DvrCmdPresent p={0};dvr_native_present(&p,1100);
        DvrCmdJournal *j=dvr_native_test_journal();DvrCmdLease old=DVR_CMD_LEASE_INIT;
        if(!dvr_cmd_acquire_candidate(j,&old))_exit(1);
        static const float expected[]={1,2,1,3,1,4};
        uint64_t gen[6]={0};unsigned n=0;
        for(uint32_t i=0;i<old.current->event_count;i++) {
            const DvrCmdEvent *e=&old.current->events[i];if(e->location.kind!=DVR_CMD_RESOURCE)continue;
            const DvrCmdVersion *q=dvr_cmd_event_version(j,e);CHECK(q&&n<6);
            if(q&&n<6){CHECK(((const float *)q->data)[0]==expected[n]);gen[n]=q->generation;}
            ++n;
        }
        CHECK(n==6&&gen[0]&&gen[0]==gen[2]&&gen[0]==gen[4]&&gen[0]!=gen[1]&&gen[0]!=gen[3]&&gen[0]!=gen[5]);
        CHECK(dvr_native_test_begin(limits,2));
        for(unsigned i=0;i<3;i++)dvr_native_select_resource(&b,0x1000,7);
        dvr_native_present(&p,2100);
        DvrCmdLease now=DVR_CMD_LEASE_INIT;if(!dvr_cmd_acquire_candidate(j,&now))_exit(1);
        n=0;
        for(uint32_t i=0;i<now.current->event_count;i++) {
            const DvrCmdEvent *e=&now.current->events[i];if(e->location.kind!=DVR_CMD_RESOURCE)continue;
            const DvrCmdVersion *q=dvr_cmd_event_version(j,e);CHECK(q&&q->generation==gen[5]);++n;
        }
        CHECK(n==1);dvr_cmd_release(j,&now);
        /* A changed descriptor is not interchangeable even at the same
         * consumer lookup key. Emit it, and retain the old leased bytes. */
        CHECK(dvr_native_test_begin(limits,3));
        dvr_native_select_resource(&b,0x1000,7);
        DvrCmdResourceBinding bigger=b;bigger.bytes=24;bigger.u.buffer.element_count=2;
        float span[6]={5,0,0,6,0,0};
        CHECK(dvr_native_cache_upload(&bigger,span,0x1000,7,1)!=span);
        dvr_native_select_resource(&bigger,0x1000,7);dvr_native_select_resource(&bigger,0x1000,7);
        dvr_native_present(&p,3100);
        if(!dvr_cmd_acquire_candidate(j,&now))_exit(1);
        n=0;
        for(uint32_t i=0;i<now.current->event_count;i++) {
            const DvrCmdEvent *e=&now.current->events[i];if(e->location.kind!=DVR_CMD_RESOURCE)continue;
            DvrCmdResourceBinding got;memcpy(&got,now.current->bytes+e->offset,sizeof got);
            const DvrCmdVersion *q=dvr_cmd_event_version(j,e);CHECK(q&&got.bytes==(n?24:12));++n;
        }
        CHECK(n==2);dvr_cmd_release(j,&now);
        dvr_native_discontinuity();CHECK(dvr_native_test_begin(limits,4));
        dvr_native_select_resource(&bigger,0x1000,7); /* pre-cut owner is gone */
        CHECK(dvr_native_cache_upload(&bigger,span,0x1000,7,1)!=span);
        dvr_native_select_resource(&bigger,0x1000,7);dvr_native_present(&p,4100);
        if(!dvr_cmd_acquire_candidate(j,&now))_exit(1);
        n=0;unsigned miss=0;
        for(uint32_t i=0;i<now.current->event_count;i++) {
            const DvrCmdEvent *e=&now.current->events[i];
            if(e->location.kind==DVR_CMD_RESOURCE)++n;
            if(e->location.kind==DVR_CMD_OBSERVATION){DvrCmdObservation o;memcpy(&o,now.current->bytes+e->offset,sizeof o);if(o.kind==DVR_CMD_OBS_MISSING&&o.u.missing.binding.kind==DVR_CMD_RES_VERTEX)++miss;}
        }
        CHECK(n==1&&miss==1&&!dvr_cmd_can_apply(now.current,NULL));
        dvr_cmd_release(j,&now);
        /* The definition append itself rejects an unpositioned invocation.
         * Its attempted witness must not suppress the next candidate's
         * definition, even though the actual immutable upload survives. */
        CHECK(dvr_native_test_begin(limits,5));
        DvrCmdSource *s=dvr_native_source();uint32_t raw[2]={0,0};
        dvr_cmd_source_raw(s,0x9000,raw,sizeof raw);
        DvrCmdSourceStats before=dvr_native_test_stats();
        dvr_native_select_resource(&bigger,0x1000,7);
        CHECK(dvr_native_test_stats().rejected==before.rejected+1);
        DvrCmdStats rejected=dvr_cmd_stats(j);
        dvr_native_present(&p,5100);
        CHECK(dvr_cmd_stats(j).candidates==rejected.candidates);
        CHECK(dvr_native_test_begin(limits,6));
        dvr_native_select_resource(&bigger,0x1000,7);dvr_native_select_resource(&bigger,0x1000,7);
        dvr_native_present(&p,6100);
        if(!dvr_cmd_acquire_candidate(j,&now))_exit(1);
        n=0;
        for(uint32_t i=0;i<now.current->event_count;i++) {
            const DvrCmdEvent *e=&now.current->events[i];if(e->location.kind!=DVR_CMD_RESOURCE)continue;
            const DvrCmdVersion *q=dvr_cmd_event_version(j,e);CHECK(q&&q->size==sizeof span&&!memcmp(q->data,span,sizeof span));++n;
        }
        CHECK(now.current->tick.tick==6&&n==1&&!dvr_cmd_can_apply(now.current,NULL));
        for(uint32_t i=0,k=0;i<old.current->event_count;i++)if(old.current->events[i].location.kind==DVR_CMD_RESOURCE){const DvrCmdVersion *q=dvr_cmd_event_version(j,&old.current->events[i]);CHECK(q&&k<6);if(q&&k<6)CHECK(((const float *)q->data)[0]==expected[k]);++k;}
        dvr_cmd_release(j,&now);dvr_cmd_release(j,&old);dvr_native_test_stop();
        if(g_failures==failures)printf("native definition reuse: exact A/B/A alias replacement, direct upload, descriptor change, rejected append, new candidate, cut and immutable lease PASS\n");
        fflush(stdout);fflush(stderr);_exit(g_failures!=failures);
    }
    if(pid>0){int st=0;waitpid(pid,&st,0);CHECK(WIFEXITED(st)&&WEXITSTATUS(st)==0);}
}

/* Exercise the real gap boundaries, not a synthetic dirty-bit setter. A
 * clean gap after full registry/scanout structure still supplies no proof
 * of pixels or initial pipeline state, so it must remain candidate-only. */
static void *native_gap_foreign_display(void *p) {
    render_display_register(p,8*8*4,8,8,RFMT_RGBA8);return NULL;
}
static void test_native_mutation_gap(void) {
    pid_t pid=fork();CHECK(pid>=0);
    if(pid==0) {
        int failures=g_failures;
        interp_set_enabled(0);
        const uintptr_t a=0x35200000u,d=a+0x400,b=a+0x1000,disp=a+0x2000;
        DvrCmdLimits limits={512,131072,256,1u<<20};
        render_set_target(a,RFMT_RGBA8,d,RDEPTH_D24S8,8,8);
        render_display_register((void *)disp,8*8*4,8,8,RFMT_RGBA8);
        uint32_t *raw=(uint32_t *)(void *)(g_low+0x1c00);
        ROp op={.type=ROP_VS_BOOL,.u.vsb.mask=17};render_rec(raw,&op);
        DvrCmdPresent p={.display={disp,0},.valid_mask=1};
        DvrCmdJournal *j=NULL;uint64_t prior_epoch=0;
        const unsigned expect[]={0,0,DVR_NATIVE_GAP_FILL,DVR_NATIVE_GAP_TRANSFER,
            DVR_NATIVE_GAP_COPY,DVR_NATIVE_GAP_DISPLAY,DVR_NATIVE_GAP_TARGET,
            DVR_NATIVE_GAP_STATE,DVR_NATIVE_GAP_COMMAND,DVR_NATIVE_GAP_MUTABLE_ACCESS,
            DVR_NATIVE_GAP_DRAW,DVR_NATIVE_GAP_STATE,DVR_NATIVE_GAP_CUT|DVR_NATIVE_GAP_LINEAGE,
            DVR_NATIVE_GAP_PRESENT,0,DVR_NATIVE_GAP_CUT|DVR_NATIVE_GAP_LINEAGE};
        for(unsigned i=0;i<sizeof expect/sizeof *expect;i++) {
            uint64_t t=i+1;
            CHECK(dvr_native_test_begin(limits,t));
            CHECK(!__atomic_load_n(&dvr_native_gap_watch,__ATOMIC_RELAXED));
            DvrNativeGapAudit audit=dvr_native_test_gap();
            if(i) {
                CHECK(audit.previous.tick==t-1&&audit.current.tick==t&&audit.previous_seal_ns==(t-1)*1000+100);
                CHECK((audit.mutations&expect[i])==expect[i]);
                if(!expect[i]&&i!=14) {CHECK(audit.clean&&audit.previous_structure&&!audit.mutations);if(prior_epoch)CHECK(audit.epoch==prior_epoch);}
                else {CHECK(!audit.clean&&audit.epoch>prior_epoch);if(i==14)CHECK(!audit.previous_structure&&!audit.mutations);}
                prior_epoch=audit.epoch;
            }
            render_set_target(a,RFMT_RGBA8,d,RDEPTH_D24S8,8,8);
            CHECK(render_fill((void *)a,8*8*4,0x123456ff,32));
            CHECK(render_transfer((void *)a,8,8,RFMT_RGBA8,(void *)disp,8,8,RFMT_RGBA8,0,0));
            CHECK(render_scanout(0,(void *)disp));
            if(i!=13)CHECK(!render_scanout(1,NULL)); /* incomplete prior structure at i=14 */
            dvr_native_present(&p,t*1000+100);
            if(!j)j=dvr_native_test_journal();
            DvrCmdLease lease=DVR_CMD_LEASE_INIT;
            CHECK(!dvr_cmd_acquire(j,&lease));if(!dvr_cmd_acquire_candidate(j,&lease))_exit(1);
            CHECK(lease.current->tick.tick==t&&!lease.previous&&!dvr_cmd_can_apply(lease.current,NULL));
            for(uint32_t k=0;k<lease.current->event_count;k++) {
                const DvrCmdEvent *e=&lease.current->events[k];if(e->location.kind!=DVR_CMD_OBSERVATION)continue;
                DvrCmdObservation o;memcpy(&o,lease.current->bytes+e->offset,sizeof o);CHECK(o.kind!=DVR_CMD_OBS_CONTINUITY);
            }
            dvr_cmd_release(j,&lease);
            CHECK(__atomic_load_n(&dvr_native_gap_watch,__ATOMIC_RELAXED));
            switch(i) {
            case 0:render_frame_end();break; /* real housekeeping is not a logical mutation */
            case 1:CHECK(render_fill((void *)a,8*8*4,0x112233ff,32));break;
            case 2:CHECK(render_transfer((void *)a,8,8,RFMT_RGBA8,(void *)disp,8,8,RFMT_RGBA8,0,0));break;
            case 3:render_block_copy((void *)a,(void *)b,8*8*4);break;
            case 4:render_display_unregister((void *)disp);render_display_register((void *)disp,8*8*4,8,8,RFMT_RGBA8);break;
            case 5:render_set_target(b,RFMT_RGBA8,0,0,8,8);break;
            case 6:render_set_vs_bool(31);break;
            case 7:CHECK(render_exec_cmds(raw,8)==1);break;
            case 8:render_texunit(0)->border[0]=9;break;
            case 9:render_draw(0,0,3);break;
            case 10:{FLEnv e={.enable=1};ROp f=fraglight_op(FL_ENV,&e,sizeof e);fraglight_exec(&f);break;}
            case 11:render_set_widescreen(427);break;
            case 12:dvr_native_present(&p,t*1000+200);break;
            case 14:{pthread_t thread;int ok=pthread_create(&thread,NULL,native_gap_foreign_display,(void *)disp);CHECK(!ok);if(!ok)CHECK(!pthread_join(thread,NULL));break;}
            default:break;
            }
        }
        dvr_native_test_stop();CHECK(!__atomic_load_n(&dvr_native_gap_watch,__ATOMIC_RELAXED));
        if(g_failures==failures)printf("native mutation gap: real housekeeping, fill/transfer/copy/display/target/state/raw/draw/cut/extra present/foreign mutations, incomplete scanout, diagnostic only PASS\n");
        fflush(stdout);fflush(stderr);_exit(g_failures!=failures);
    }
    if(pid>0){int st=0;waitpid(pid,&st,0);CHECK(WIFEXITED(st)&&WEXITSTATUS(st)==0);}
}

/* The first actual renderer reset and a completely authored root sequence,
 * including the original draw and both real display transfers. No inherited
 * pixel or pipeline value is required by this fixture. Root coverage is
 * still not an assertion that the independent GL consumer passed. */
static void test_native_root_coverage(void) {
    pid_t pid=fork();CHECK(pid>=0);
    if(pid==0) {
        int failures=g_failures;
        interp_set_enabled(0);
        const uintptr_t a=0x35300000u,d=a+0x400,top=a+0x1000,bot=a+0x2000;
        DvrCmdLimits limits={1024,262144,512,2u<<20};
        CHECK(dvr_native_test_begin(limits,1));dvr_native_test_root_watch();
        CHECK(render_ready());h3d_fixture_init();if(!g_h3d_on)_exit(1);
        uint32_t *raw=(uint32_t *)(void *)(g_low+0x2000),*p=raw;
        ROp op={.type=ROP_TARGET,.u.target={.color=a,.depth=d,.w=8,.h=8,
            .cfmt=RFMT_RGBA8,.dfmt=RDEPTH_D24S8,.has_color=1,.has_depth=1}};
        p=render_rec(p,&op);
        op=(ROp){.type=ROP_VIEWPORT,.u.rect={.w=8,.h=8}};p=render_rec(p,&op);
        op=(ROp){.type=ROP_SCISSOR,.u.rect={.w=8,.h=8}};p=render_rec(p,&op);
        op=(ROp){.type=ROP_FRAG,.u.frag={.color_mask=15,.depth_func=1,.alpha_func=1,
            .stencil_func=1,.src_rgb=1,.src_a=1,.depth_far=1.f}};p=render_rec(p,&op);
        op=(ROp){.type=ROP_TEXCONFIG};p=render_rec(p,&op);
        op=(ROp){.type=ROP_TEV};for(unsigned i=0;i<6;i++)op.u.tev.stage[i].src_rgb[0]=op.u.tev.stage[i].src_a[0]=i?15:0;
        p=render_rec(p,&op);
        op=(ROp){.type=ROP_PROGRAM,.u.program.id=RPROG_CLIP};p=render_rec(p,&op);
        op=(ROp){.type=ROP_VS_BOOL};p=render_rec(p,&op);
        op=(ROp){.type=ROP_FOG};p=render_rec(p,&op);
        FLEnv fl={0};op=fraglight_op(FL_ENV,&fl,sizeof fl);p=render_rec(p,&op);
        for(unsigned i=0;i<12;i++) {
            op=(ROp){.type=ROP_ATTRIB,.unit=i,.u.attrib.konst={0,0,0,1}};
            if(i==0){op.u.attrib.ptr=(uintptr_t)g_pos;op.u.attrib.type=RATTR_FLOAT;op.u.attrib.count=3;op.u.attrib.stride=12;}
            p=render_rec(p,&op);
        }
        uint32_t state_bytes=(uint32_t)((uint8_t *)p-(uint8_t *)raw),*draw=p;
        op=(ROp){.type=ROP_DRAW,.u.draw={.count=3,.prim=RPRIM_TRIANGLES}};p=render_rec(p,&op);
        uint32_t *dropped=p;
        op=(ROp){.type=ROP_DRAW,.u.draw={.count=0,.prim=RPRIM_TRIANGLES}};p=render_rec(p,&op);
        uint32_t *decoded=p;uintptr_t bad_blob=(uintptr_t)(g_low+0x2800);
        op=(ROp){.type=ROP_EXT,.u.ext.kind=H3D_DRAW};h3d_blob_set((uint32_t)bad_blob,64,&op,1);
        op=(ROp){.type=ROP_CALL,.u.call={.addr=bad_blob,.size=64}};p=render_rec(p,&op);p[0]=p[1]=0;
        for(unsigned i=0;i<5;i++) {
            uint64_t t=i+1;
            if(i){CHECK(dvr_native_test_begin(limits,t));dvr_native_test_root_watch();}
            if(!i){render_display_register((void *)top,8*8*4,8,8,RFMT_RGBA8);render_display_register((void *)bot,8*8*4,8,8,RFMT_RGBA8);}
            DvrCmdGraphicsRequest rq={.kind=DVR_CMD_REQ_COMMAND,.u.command={(uintptr_t)raw,state_bytes}};
            uint64_t q=dvr_native_request(&rq);CHECK(q&&render_exec_cmds(raw,state_bytes)==(int)(state_bytes/8));dvr_native_request_end(q);
            rq=(DvrCmdGraphicsRequest){.kind=DVR_CMD_REQ_FILL,.u.fill={.start={a,d},.size={256,256},.value={0x123456ff,0xffffff00},.bits={32,32}}};
            q=dvr_native_request(&rq);CHECK(q);CHECK(render_fill((void *)a,256,0x123456ff,32));CHECK(render_fill((void *)d,256,0xffffff00,32));dvr_native_request_end(q);
            if(i==1)render_set_vs_bool(7); /* direct unrecorded state write */
            rq=(DvrCmdGraphicsRequest){.kind=DVR_CMD_REQ_COMMAND,.u.command={(uintptr_t)draw,8}};
            q=dvr_native_request(&rq);CHECK(q&&render_exec_cmds(draw,8)==1);dvr_native_request_end(q);
            if(i==2){rq.u.command.addr=(uintptr_t)dropped;q=dvr_native_request(&rq);CHECK(q&&render_exec_cmds(dropped,8)==1);dvr_native_request_end(q);}
            if(i==3){rq.u.command.addr=(uintptr_t)decoded;rq.u.command.size=16;q=dvr_native_request(&rq);CHECK(q&&render_exec_cmds(decoded,16)==1);dvr_native_request_end(q);}
            rq=(DvrCmdGraphicsRequest){.kind=DVR_CMD_REQ_TRANSFER,.u.transfer={.src=a,.dst=top,
                .sw=8,.sh=8,.dw=8,.dh=8,.sfmt=RFMT_RGBA8,.dfmt=RFMT_RGBA8}};
            q=dvr_native_request(&rq);CHECK(q);CHECK(render_transfer((void *)a,8,8,RFMT_RGBA8,(void *)top,8,8,RFMT_RGBA8,0,0));dvr_native_request_end(q);
            rq.u.transfer.dst=bot;q=dvr_native_request(&rq);CHECK(q);CHECK(render_transfer((void *)a,8,8,RFMT_RGBA8,(void *)bot,8,8,RFMT_RGBA8,0,0));dvr_native_request_end(q);
            CHECK(render_scanout(0,(void *)top));
            CHECK(i==4?!render_scanout(1,NULL):render_scanout(1,(void *)bot));
            DvrCmdPresent present={.display={top,i==4?0:bot},.valid_mask=i==4?1:3};
            dvr_native_present(&present,t*1000+100);
            DvrNativeRootAudit audit=dvr_native_test_root();
            CHECK(audit.draw_operations==((i==2||i==3)?2:1)&&audit.draws_issued==1);
            CHECK(audit.reset_seen==!i&&audit.source_complete==!i);
            if(i==1)CHECK(audit.blockers&DVR_NATIVE_ROOT_UNSCOPED);
            if(i==2||i==3)CHECK(audit.blockers&DVR_NATIVE_ROOT_DRAW_DROPPED);
            DvrCmdJournal *j=dvr_native_test_journal();DvrCmdLease l=DVR_CMD_LEASE_INIT;
            CHECK(!dvr_cmd_acquire(j,&l));if(!dvr_cmd_acquire_candidate(j,&l))_exit(1);
            unsigned misses=0,scan=0,clears=0,transfers=0;
            for(uint32_t k=0;k<l.current->event_count;k++) {
                const DvrCmdEvent *e=&l.current->events[k];if(e->location.kind!=DVR_CMD_OBSERVATION)continue;
                DvrCmdObservation o;memcpy(&o,l.current->bytes+e->offset,sizeof o);
                if(o.kind==DVR_CMD_OBS_MISSING){++misses;CHECK(o.u.missing.reason==DVR_CMD_MISSING_OTHER);
                    if(i==1)CHECK(e->location.at.kind==DVR_CMD_CURSOR_NONE);
                    if(i==2)CHECK(e->location.at.kind==DVR_CMD_CURSOR_RAW&&e->location.at.offset==0);
                    if(i==3)CHECK(e->location.at.kind==DVR_CMD_CURSOR_DECODED&&e->location.at.offset==0);}
                if(o.kind==DVR_CMD_OBS_SCANOUT&&(o.flags&DVR_CMD_OBS_EXECUTED))++scan;
                if(o.kind==DVR_CMD_OBS_CLEAR&&(o.flags&DVR_CMD_OBS_CLEAR_RANGE))++clears;
                if(o.kind==DVR_CMD_OBS_TRANSFER&&(o.flags&DVR_CMD_OBS_FULL_DST))++transfers;
            }
            CHECK(misses==(i>=1&&i<=3?1u:0u)&&scan==(i==4?1u:2u)&&clears==2&&transfers==2);
            CHECK(l.current->flags==DVR_CMD_FRAME_CANDIDATE&&!dvr_cmd_can_apply(l.current,NULL));dvr_cmd_release(j,&l);
        }
        dvr_native_test_stop();
        if(g_failures==failures)puts("native root coverage: actual reset, explicit original state, full clears, issued draw and dual scanout; unscoped/raw/decoded dropped and missing scanout rejected; consumer read proof required PASS");
        fflush(stdout);fflush(stderr);_exit(g_failures!=failures);
    }
    if(pid>0){int st=0;waitpid(pid,&st,0);CHECK(WIFEXITED(st)&&WEXITSTATUS(st)==0);}
}

/* Exercise the production executor's actual marker/return/decoded upload
 * hooks, not a synthetic replacement dispatcher. The test-only closure
 * switch permits inspection of ownership, not an assertion of a full
 * independent renderer state. Ordinary production observation never seals
 * an unproven source window. Isolate all mutations from the legacy suite. */
/* Actual native source execution and normal journal admission. All values
 * below enter through ordinary recorded state, gfx request, draw, transfer
 * and scanout boundaries. No test-only closure assertion is used. */
static void native_closure_command_pass(uint32_t *raw,uint32_t bytes,unsigned ops,uint64_t pass) {
    DvrCmdGraphicsRequest q={.kind=DVR_CMD_REQ_COMMAND,.u.command={(uintptr_t)raw,bytes}};
    dvr_native_pass_request_begin(pass);
    uint64_t id=dvr_native_request(&q);
    CHECK(id&&render_exec_cmds(raw,bytes)==(int)ops);
    dvr_native_request_end(id);
    dvr_native_pass_request_end(pass);
}
static void native_closure_command(uint32_t *raw,uint32_t bytes,unsigned ops) {
    native_closure_command_pass(raw,bytes,ops,dvr_native_pass_record_request());
}
static void native_closure_fill(uintptr_t a,uintptr_t d,unsigned w) {
    unsigned bytes=w*8*4;
    DvrCmdGraphicsRequest q={.kind=DVR_CMD_REQ_FILL,.u.fill={.start={a,d},.size={bytes,bytes},
        .value={0x123456ff,0x00ffffff},.bits={32,32}}};
    uint64_t id=dvr_native_request(&q);CHECK(id);
    CHECK(render_fill((void*)a,bytes,0x123456ff,32));
    CHECK(render_fill((void*)d,bytes,0x00ffffff,32));
    dvr_native_request_end(id);
}
static void native_closure_transfer(uintptr_t a,uintptr_t dst,unsigned w) {
    DvrCmdGraphicsRequest q={.kind=DVR_CMD_REQ_TRANSFER,.u.transfer={
        .src=a,.dst=dst,.sw=w,.sh=8,.dw=8,.dh=8,.sfmt=RFMT_RGBA8,.dfmt=RFMT_RGBA8}};
    uint64_t id=dvr_native_request(&q);CHECK(id);
    CHECK(render_transfer((void*)a,w,8,RFMT_RGBA8,(void*)dst,8,8,RFMT_RGBA8,0,0));
    dvr_native_request_end(id);
}
static unsigned native_closure_state_ex(uint32_t *raw,uintptr_t a,uintptr_t d,unsigned w,int retained_range) {
    uint32_t *p=raw;
    ROp op={.type=ROP_TARGET,.u.target={.color=a,.depth=d,.w=w,.h=8,
        .cfmt=RFMT_RGBA8,.dfmt=RDEPTH_D24S8,.has_color=1,.has_depth=1}};p=render_rec(p,&op);
    op=(ROp){.type=ROP_VIEWPORT,.u.rect={.w=w,.h=8}};p=render_rec(p,&op);
    op=(ROp){.type=ROP_SCISSOR,.u.rect={.w=w,.h=8}};p=render_rec(p,&op);
    op=(ROp){.type=ROP_FRAG,.u.frag={.color_mask=15,.depth_test=1,.depth_write=1,.depth_func=1,.alpha_func=1,
        .stencil_func=1,.src_rgb=1,.src_a=1,.depth_far=1.f}};
    if(!retained_range)p=render_rec(p,&op);
    else {
        const unsigned fields[]={ROP_BLEND,ROP_LOGICOP,ROP_ALPHATEST,ROP_STENCIL,ROP_DEPTH,ROP_COLORMASK,ROP_CULL};
        for(unsigned i=0;i<sizeof fields/sizeof *fields;i++){op.type=fields[i];p=render_rec(p,&op);}
        FLPoly poly={0};op=fraglight_op(FL_POLYOFFSET,&poly,sizeof poly);p=render_rec(p,&op);
    }
    op=(ROp){.type=ROP_TEXCONFIG};p=render_rec(p,&op);
    op=(ROp){.type=ROP_TEV};for(unsigned i=0;i<6;i++)op.u.tev.stage[i].src_rgb[0]=op.u.tev.stage[i].src_a[0]=i?15:0;
    p=render_rec(p,&op);
    op=(ROp){.type=ROP_PROGRAM,.u.program.id=RPROG_CLIP};p=render_rec(p,&op);
    op=(ROp){.type=ROP_VS_BOOL};p=render_rec(p,&op);
    op=(ROp){.type=ROP_FOG};p=render_rec(p,&op);
    FLEnv fl={0};op=fraglight_op(FL_ENV,&fl,sizeof fl);p=render_rec(p,&op);
    for(unsigned i=0;i<12;i++){
        op=(ROp){.type=ROP_ATTRIB,.unit=i,.u.attrib.konst={0,0,0,1}};
        if(i==0){op.u.attrib.ptr=(uintptr_t)g_pos;op.u.attrib.type=RATTR_FLOAT;op.u.attrib.count=3;op.u.attrib.stride=12;}
        if(i==1){op.u.attrib.konst[0]=1;op.u.attrib.konst[1]=.25f;}
        p=render_rec(p,&op);
    }
    return (unsigned)((uint8_t*)p-(uint8_t*)raw);
}
static unsigned native_closure_state(uint32_t *raw,uintptr_t a,uintptr_t d,unsigned w) {
    return native_closure_state_ex(raw,a,d,w,0);
}
typedef struct {
    DvrCmdJournal *journal;
    DvrCmdTick tick;
    uint64_t seal;
    int got,owner_ticket,request,requested;
} NativeTicketProbe;
static void *native_ticket_reader(void *arg){
    NativeTicketProbe *p=arg;
    DvrCmdTick ignored;uint64_t seal;
    p->journal=dvr_native_normal_journal();
    p->got=dvr_native_normal_ticket(p->journal,&p->tick,&p->seal);
    p->owner_ticket=dvr_native_normal_present_ticket(20,&ignored,&seal);
    if(p->request)p->requested=dvr_native_request_root(p->journal);
    return NULL;
}
#ifdef DVR_NATIVE_STRICT_EGL
static DvrStreamGl *closure_egl_open(void);
static void closure_egl_pixel(unsigned tex,int x,int y,unsigned r,unsigned g,unsigned b);
static void closure_egl_close(DvrStreamGl *c);
#endif
/* A real pre-window writer and full clears are the only missing dependencies
 * in this root. The recorded fragment operations deliberately omit RANGE;
 * no fill or clear operation in the observed root supplies its initial pixels. */
static void test_native_retained_root(void) {
    for(unsigned mode=0;mode<10;mode++){
        pid_t pid=fork();CHECK(pid>=0);
        if(pid==0){
            int failures=g_failures;interp_set_enabled(0);
            int composed=mode>=7,bad=mode==1||mode==2||mode==8||mode==9;
            const uintptr_t a=0x35700000u,d=a+0x800,top=a+0x1000,bot=a+0x2000;
            setenv("ALBW_DVR_COMMAND_OBSERVE","1",1);
            setenv("ALBW_DVR_COMMAND_RESOURCE_BOOTSTRAP","1",1);
            setenv("ALBW_DVR_COMMAND_CLOSURE","1",1);
            setenv("ALBW_DVR_COMMAND_OBSERVE_RANGE","20-21",1);
            unsetenv("ALBW_KEEP_AFTER_SCANOUT");
            CHECK(!dvr_native_normal_journal());
            CHECK(render_ready());h3d_fixture_init();if(!g_h3d_on)_exit(1);
            CHECK(!dvr_native_normal_journal());
            render_set_target(a,RFMT_RGBA8,d,RDEPTH_D24S8,8,8);
            CHECK(render_fill((void*)a,256,0x123456ff,32));
            CHECK(render_fill((void*)d,256,0x00ffffff,32));
            render_display_register((void*)top,256,8,8,RFMT_RGBA8);
            render_display_register((void*)bot,256,8,8,RFMT_RGBA8);
            ROp range={.type=ROP_DEPTHMAP,.u.frag={.depth_near=.2f,.depth_far=.8f}};render_exec_op(&range);
            uint32_t *raw=(uint32_t*)(void*)(g_low+0x2000),*draw=raw+128;
            unsigned bytes=native_closure_state_ex(raw,a,d,8,1);
            ROp op={.type=ROP_DRAW,.u.draw={.count=3,.prim=RPRIM_TRIANGLES}};render_rec(draw,&op);
            if(mode==1)(void)render_frag_state(); /* unknown mutable writer */
            if(mode==2){ /* actual prior partial draw, not an allocation guess */
                CHECK(render_exec_cmds(raw,bytes)==(int)(bytes/8));
                unsigned before=g_draws;CHECK(render_exec_cmds(draw,8)==1);CHECK(g_draws==before+1);
            }
            if(composed){
                /* Same shared-allocation pattern as the LCD passes: full
                 * post-transfer writer, bounded ordinary draw, and a transfer
                 * from an interior memory row. Do not infer a depth clear. */
                const uintptr_t partial=a+0x3000;
                DvrNativeSurfaceClearProof color={0},depth={0};
                CHECK(render_exec_cmds(raw,bytes)==(int)(bytes/8));
                CHECK(render_transfer((void*)a,8,8,RFMT_RGBA8,(void*)top,8,8,RFMT_RGBA8,0,0));
                CHECK(render_dvr_test_surface_clear(a,0,&color)&&color.writer==DVR_NATIVE_CLEAR_POST_TRANSFER);
                ROp dep={.type=ROP_DEPTH,.u.frag={.depth_test=0,.depth_write=mode==9,.depth_func=1,.color_mask=15}};
                render_exec_op(&dep);
                render_set_viewport(0,0,8,mode==8?8:4);
                render_set_scissor(1,0,0,8,mode==8?8:4);
                unsigned before=g_draws;CHECK(render_exec_cmds(draw,8)==1);CHECK(g_draws==before+1);
                CHECK(!render_dvr_test_surface_clear(a,0,&color));
                CHECK(!!render_dvr_test_surface_clear(d,1,&depth)==(mode!=9));
                render_display_register((void*)partial,128,8,4,RFMT_RGBA8);
                CHECK(render_transfer((void*)(a+128),8,4,RFMT_RGBA8,(void*)partial,8,4,RFMT_RGBA8,0,0));
                CHECK(!!render_dvr_test_surface_clear(a,0,&color)==(mode!=8));
                if(mode!=8)CHECK(color.writer==DVR_NATIVE_CLEAR_POST_TRANSFER_COMPOSED&&color.value==0);
                CHECK(!!render_dvr_test_surface_clear(d,1,&depth)==(mode!=9));
            }
            CHECK(dvr_native_window(20));dvr_native_tick_begin(20000,7);
            CHECK(!dvr_native_normal_journal());
            native_closure_command(raw,bytes,bytes/8);native_closure_command(draw,8,1);
            native_closure_transfer(a,top,8);native_closure_transfer(a,bot,8);
            CHECK(render_scanout(0,(void*)top)&&render_scanout(1,(void*)bot));
            DvrCmdPresent p={.display={top,bot},.valid_mask=3};dvr_native_present(&p,20100);dvr_native_tick_end();
            DvrNativeRootAudit audit=dvr_native_test_root();DvrCmdJournal *j=dvr_native_test_journal();DvrCmdLease l=DVR_CMD_LEASE_INIT;
            DvrCmdTick ticket={0};uint64_t seal=0;
            CHECK(!!audit.source_complete==!bad);
            CHECK(dvr_native_normal_journal()==(bad?NULL:j));
            if(bad)CHECK(!dvr_native_request_root(j));
            CHECK(dvr_native_normal_ticket(j,&ticket,&seal)==!bad);
            if(!bad)CHECK(ticket.tick==1&&ticket.scene&&ticket.cut&&!ticket.base_tick&&ticket.time_ns==20000&&seal==20100);
            else CHECK(!ticket.tick&&!seal);
            CHECK(!dvr_native_normal_present_ticket(19,&ticket,&seal)&&!ticket.tick&&!seal);
            CHECK(dvr_native_normal_present_ticket(20,&ticket,&seal)==!bad);
            if(!bad)CHECK(ticket.tick==1&&ticket.time_ns==20000&&seal==20100);
            else CHECK(!ticket.tick&&!seal);
            if(bad){
                CHECK(!dvr_cmd_acquire(j,&l));CHECK(dvr_cmd_acquire_candidate(j,&l));
                if(mode==1)CHECK(audit.first_blocker==DVR_NATIVE_ROOT_UNKNOWN_STATE&&audit.first_state==DVR_NATIVE_READ_FRAGMENT&&(audit.first_detail&0x80));
                else CHECK(audit.first_blocker==DVR_NATIVE_ROOT_UNKNOWN_SURFACE&&
                    audit.surface.reason==(mode==9?DVR_NATIVE_SURFACE_DRAW_DEPTH:DVR_NATIVE_SURFACE_DRAW_COLOR)&&audit.surface.key==(mode==9?d:a));
            }else CHECK(dvr_cmd_acquire(j,&l));
            if(l.current){
                unsigned nr=0,nc=0,request=0;
                for(unsigned i=0;i<l.current->event_count;i++){
                    const DvrCmdEvent *e=l.current->events+i;
                    if(e->location.kind==DVR_CMD_REQUEST){request=1;continue;}
                    if(e->location.kind!=DVR_CMD_OBSERVATION)continue;
                    DvrCmdObservation o;memcpy(&o,l.current->bytes+e->offset,sizeof o);
                    if(o.kind==DVR_CMD_OBS_RETAINED_RANGE){
                        CHECK(!request&&!o.request&&o.u.range.writer==DVR_CMD_RANGE_DEPTHMAP&&o.u.range.generation&&o.u.range.near_value==.2f&&o.u.range.far_value==.8f);++nr;
                    }else if(o.kind==DVR_CMD_OBS_RETAINED_CLEAR){
                        const DvrCmdRetainedClear *r=&o.u.retained_clear;
                        CHECK(!request&&!o.request&&r->epoch==l.current->tick.cut&&r->writer_generation);
                        CHECK((r->surface.key==a&&r->writer==(composed?DVR_CMD_CLEAR_POST_TRANSFER_COMPOSED:DVR_CMD_CLEAR_FILL)&&r->value==(composed?0u:0x123456ffu))||
                            (r->surface.key==d&&r->writer==DVR_CMD_CLEAR_FILL&&r->value==0x00ffffff));++nc;
                    }
                }
                CHECK(nr==(mode==1?0u:1u)&&nc==(mode==2?0u:mode==8||mode==9?1u:2u));
#ifdef DVR_NATIVE_STRICT_EGL
                if(mode==0||mode==7){
                    DvrStreamGl *egl=closure_egl_open();CHECK(egl!=NULL);
                    if(egl){
                        DvrStreamGlOutput out={0};DvrStreamWalkStats walk={0};
                        DvrStreamFrameResult result=dvr_stream_gl_endpoint(egl,j,l.current,&out,1024,&walk);
                        if(result!=DVR_STREAM_FRAME_OK)fprintf(stderr,"native retained strict endpoint result=%d: %s\n",result,dvr_stream_gl_error(egl));
                        CHECK(result==DVR_STREAM_FRAME_OK);
                        if(result==DVR_STREAM_FRAME_OK){
                            closure_egl_pixel(out.texture[0],25,15,composed?0:0x12,composed?0:0x34,composed?0:0x56);
                            closure_egl_pixel(out.texture[1],25,15,0,0,0);
                            dvr_stream_gl_output_release(egl,&out);
                        }
                        closure_egl_close(egl);
                    }
                }
#endif
                dvr_cmd_release(j,&l);
            }
            if(mode==0){
                NativeTicketProbe probe={0};pthread_t thread;
                int err=pthread_create(&thread,NULL,native_ticket_reader,&probe);CHECK(!err);
                if(!err){CHECK(!pthread_join(thread,NULL));CHECK(probe.journal==j&&probe.got&&!probe.owner_ticket&&probe.tick.tick==1&&probe.tick.time_ns==20000&&probe.seal==20100);}
                DvrCmdLease alease=DVR_CMD_LEASE_INIT,blease=DVR_CMD_LEASE_INIT;
                CHECK(dvr_cmd_acquire(j,&alease)&&dvr_cmd_acquire(j,&blease));
                CHECK(!dvr_native_normal_ticket(j,&ticket,&seal)&&!ticket.tick&&!seal);
                CHECK(dvr_native_normal_present_ticket(20,&ticket,&seal)&&ticket.tick==1&&seal==20100);
                dvr_cmd_release(j,&blease);
                CHECK(dvr_native_window(21));dvr_native_tick_begin(21000,7);
                CHECK(!dvr_native_normal_present_ticket(20,&ticket,&seal)&&!ticket.tick&&!seal);
                CHECK(dvr_native_normal_ticket(j,&ticket,&seal)&&ticket.tick==1&&seal==20100);
                dvr_native_discontinuity();
                CHECK(!dvr_native_normal_journal()&&!dvr_native_normal_ticket(j,&ticket,&seal));
                CHECK(!dvr_native_source()); /* owner consumes the cut */
                CHECK(!dvr_cmd_acquire(j,&blease)&&alease.current&&alease.current->tick.tick==1);
                dvr_cmd_release(j,&alease);
                dvr_native_present(&p,21100);dvr_native_tick_end();
                CHECK(!dvr_native_normal_present_ticket(21,&ticket,&seal));
            }else if(mode==3){
                CHECK(!dvr_native_window(22));
                CHECK(!dvr_native_normal_journal()&&!dvr_native_normal_ticket(j,&ticket,&seal));
                CHECK(!dvr_native_normal_present_ticket(20,&ticket,&seal)&&!dvr_cmd_acquire(j,&l));
            }else if(mode==4){
                dvr_native_present(&p,20200); /* no corresponding source tick */
                CHECK(!dvr_native_normal_journal()&&!dvr_native_normal_ticket(j,&ticket,&seal));
                CHECK(!dvr_native_normal_present_ticket(20,&ticket,&seal)&&!dvr_cmd_acquire(j,&l));
            }else if(mode==5||mode==6){
                NativeTicketProbe probe={.request=1};pthread_t thread;
                int err=pthread_create(&thread,NULL,native_ticket_reader,&probe);CHECK(!err);
                if(!err){CHECK(!pthread_join(thread,NULL));CHECK(probe.journal==j&&probe.got&&probe.requested&&!probe.owner_ticket);}
                CHECK(dvr_native_window(21));dvr_native_tick_begin(21000,7);
                if(mode==5){
                    native_closure_command(raw,bytes,bytes/8);native_closure_fill(a,d,8);
                }
                /* mode6 deliberately omits the original writers/fill: a
                 * recovery request must not confer closure on that root. */
                native_closure_command(draw,8,1);
                native_closure_transfer(a,top,8);native_closure_transfer(a,bot,8);
                CHECK(render_scanout(0,(void*)top)&&render_scanout(1,(void*)bot));
                dvr_native_present(&p,21100);dvr_native_tick_end();
                CHECK(dvr_native_test_gap().clean);
                CHECK(dvr_native_normal_present_ticket(21,&ticket,&seal)==(mode==5));
                if(mode==5){
                    CHECK(ticket.tick==2&&!ticket.base_tick&&ticket.time_ns==21000&&seal==21100);
                    CHECK(dvr_native_normal_ticket(j,&ticket,&seal)&&ticket.tick==2&&!ticket.base_tick);
                    CHECK(dvr_cmd_acquire(j,&l));
                    if(l.current){CHECK(l.current->tick.tick==2&&!l.current->tick.base_tick&&l.previous&&l.previous->tick.tick==1);dvr_cmd_release(j,&l);}
                }else{
                    CHECK(!dvr_native_normal_journal()&&!dvr_native_normal_ticket(j,&ticket,&seal));
                    CHECK(!dvr_cmd_acquire(j,&l)&&dvr_cmd_acquire_candidate(j,&l));
                    if(l.current){CHECK(l.current->tick.tick==2&&!l.current->tick.base_tick);dvr_cmd_release(j,&l);}
                }
            }
            dvr_native_test_stop();CHECK(!dvr_native_normal_journal());
            if(g_failures==failures&&mode==9)puts("native retained root: actual pre-window range and clear receipts admit root; composed post-clear admits only contained writes; depth writes not inferred clear; exact normal ticket, foreign reader, pressure, cut, window end, extra present and independently proved requested root PASS");
            fflush(stdout);fflush(stderr);_exit(g_failures!=failures);
        }
        if(pid>0){int st=0;waitpid(pid,&st,0);CHECK(WIFEXITED(st)&&WEXITSTATUS(st)==0);}
    }
}
#ifdef DVR_NATIVE_STRICT_EGL
/* The original native executor above remains the mock. This independent
 * context receives only its immutable production journal and renders real
 * pixels using llvmpipe, never borrowing a native GL handle. */
static void *native_egl_proc(const char *name){return (void*)eglGetProcAddress(name);}
static EGLDisplay closure_egl_display;
static EGLSurface closure_egl_surface;
static EGLContext closure_egl_context;
static DvrStreamGl *closure_egl_open(void){
    EGLDisplay d=closure_egl_display=eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if(d==EGL_NO_DISPLAY||!eglInitialize(d,NULL,NULL)||!eglBindAPI(EGL_OPENGL_API))return NULL;
    EGLint a[]={EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_BIT,EGL_NONE},n=0;
    EGLConfig cfg;
    if(!eglChooseConfig(d,a,&cfg,1,&n)||n!=1)return NULL;
    EGLint p[]={EGL_WIDTH,8,EGL_HEIGHT,8,EGL_NONE};
    EGLint c[]={EGL_CONTEXT_MAJOR_VERSION,3,EGL_CONTEXT_MINOR_VERSION,3,EGL_CONTEXT_OPENGL_PROFILE_MASK,EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,EGL_NONE};
    closure_egl_surface=eglCreatePbufferSurface(d,cfg,p);closure_egl_context=eglCreateContext(d,cfg,EGL_NO_CONTEXT,c);
    if(closure_egl_surface==EGL_NO_SURFACE||closure_egl_context==EGL_NO_CONTEXT||!eglMakeCurrent(d,closure_egl_surface,closure_egl_surface,closure_egl_context))return NULL;
    DvrStreamGlOptions opt={.scale=1,.wide_rows=400,.max_resources=256,.max_surfaces=64,.max_resource_bytes=4u<<20,.polyofs_scale=1,.require_observed=1};
    return dvr_stream_gl_create(native_egl_proc,&opt);
}
static void closure_egl_pixel(unsigned tex,int x,int y,unsigned r,unsigned g,unsigned b){
    void (*gen)(GLsizei,GLuint*)=native_egl_proc("glGenFramebuffers");
    void (*bind)(GLenum,GLuint)=native_egl_proc("glBindFramebuffer");
    void (*attach)(GLenum,GLenum,GLenum,GLuint,GLint)=native_egl_proc("glFramebufferTexture2D");
    GLenum (*status)(GLenum)=native_egl_proc("glCheckFramebufferStatus");
    void (*read)(GLint,GLint,GLsizei,GLsizei,GLenum,GLenum,void*)=native_egl_proc("glReadPixels");
    void (*del)(GLsizei,const GLuint*)=native_egl_proc("glDeleteFramebuffers");
    GLuint fb=0;unsigned char p[4]={0};gen(1,&fb);bind(GL_FRAMEBUFFER,fb);
    attach(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,tex,0);CHECK(status(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE);
    read(x,y,1,1,GL_RGBA,GL_UNSIGNED_BYTE,p);bind(GL_FRAMEBUFFER,0);del(1,&fb);
    if(p[0]!=r||p[1]!=g||p[2]!=b||p[3]!=255)fprintf(stderr,"native strict pixel (%d,%d): %u %u %u %u expected %u %u %u 255\n",x,y,p[0],p[1],p[2],p[3],r,g,b);
    CHECK(p[0]==r&&p[1]==g&&p[2]==b&&p[3]==255);
}
static void closure_egl_close(DvrStreamGl *c){
    dvr_stream_gl_destroy(c);eglMakeCurrent(closure_egl_display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
    eglDestroyContext(closure_egl_display,closure_egl_context);eglDestroySurface(closure_egl_display,closure_egl_surface);eglTerminate(closure_egl_display);
}
#endif
static void test_native_closure_lineage(void) {
    pid_t pid=fork();CHECK(pid>=0);
    if(pid==0){
        int failures=g_failures;
        interp_set_enabled(0);
        const uintptr_t a=0x35400000u,d=a+0x800,top=a+0x1000,bot=a+0x2000;
        DvrCmdLimits limits={2048,262144,1024,4u<<20};
        dvr_native_test_enable_closure();
#ifdef DVR_NATIVE_STRICT_EGL
        DvrStreamGl *egl=closure_egl_open();CHECK(egl!=NULL);if(!egl)_exit(1);
#endif
        uint32_t *raw=NULL,*draw=NULL;
        for(unsigned t=1;t<=13;t++){
            if(t==7)render_set_vs_bool(7); /* dirty gap, prior normal root cannot be reused */
            if(t==13)render_set_target(a,RFMT_RGBA8,d,RDEPTH_D24S8,8,8);
            CHECK(dvr_native_test_begin(limits,t));
            if(t==1){CHECK(render_ready());h3d_fixture_init();if(!g_h3d_on)_exit(1);
                raw=(uint32_t *)(void *)(g_low+0x2000);draw=raw+128;}
            unsigned w=t==9?16:8;
            unsigned root=t==1||t==6||t==8||t==10||t==12;
            if(root||t==9){
                unsigned bytes=native_closure_state(raw,a,d,w);
                /* The first original request precedes the native locked
                 * registry. The published registry must precede that request. */
                native_closure_command(raw,bytes,bytes/8);
            }
            if(t==1){
                render_display_register((void*)top,256,8,8,RFMT_RGBA8);
                render_display_register((void*)bot,256,8,8,RFMT_RGBA8);
                ROp op={.type=ROP_DRAW,.u.draw={.count=3,.prim=RPRIM_TRIANGLES}};
                render_rec(draw,&op);
                op.u.draw.indexed=1;op.u.draw.index_u16=1;op.u.draw.indices=(uintptr_t)g_idx;
                render_rec(draw+2,&op);
            }
            if(root)native_closure_fill(a,d,w);
            if(t==4)render_set_target(a,RFMT_RGBA8,d,RDEPTH_D24S8,w,8); /* unrecorded TARGET */
            native_closure_command(t==2?draw+2:draw,8,1);
            native_closure_transfer(a,top,w);
            if(root)native_closure_transfer(a,bot,w);
            CHECK(render_scanout(0,(void*)top));CHECK(render_scanout(1,(void*)bot));
            if(t==11){g_gl_error=0x0502;CHECK(gl_err_take()==0x0502);} /* already consumed native GL fault */
            DvrCmdPresent p={.display={top,bot},.valid_mask=3};
            dvr_native_present(&p,t*1000+100);
            DvrNativeRootAudit audit=dvr_native_test_root();
            DvrCmdJournal *j=dvr_native_test_journal();
            DvrCmdLease l=DVR_CMD_LEASE_INIT;
            int normal=root||t==2||t==3;
            int aborted=t==4||t==9||t==11;
            CHECK(!!audit.source_complete==normal);
            DvrCmdTick ticket={0};uint64_t seal=0;
            CHECK(dvr_native_normal_journal()==(normal?j:NULL));
            CHECK(dvr_native_normal_ticket(j,&ticket,&seal)==normal);
            CHECK(normal?(ticket.tick==t&&ticket.time_ns==t*1000&&seal==t*1000+100):(!ticket.tick&&!seal));
            if(normal){
                CHECK(!dvr_cmd_acquire_candidate(j,&l));CHECK(dvr_cmd_acquire(j,&l));
                if(l.current){
                    CHECK(!l.current->flags&&l.current->tick.tick==t&&!l.held_after_loss);
                    CHECK(l.current->tick.base_tick==((t==2||t==3)?t-1:0));
                    unsigned first=t==2||t==3?1:0;
                    CHECK(l.current->event_count>first+1);
                    DvrCmdObservation o;const DvrCmdEvent *e=l.current->events+first;
                    memcpy(&o,l.current->bytes+e->offset,sizeof o);
                    CHECK(e->location.kind==DVR_CMD_OBSERVATION&&o.kind==DVR_CMD_OBS_REGISTRY_BEGIN&&!o.request);
                    if(first){e=l.current->events;memcpy(&o,l.current->bytes+e->offset,sizeof o);
                        CHECK(o.kind==DVR_CMD_OBS_CONTINUITY&&o.u.continuity.previous.tick==t-1&&
                            o.u.continuity.current.base_tick==t-1&&o.u.continuity.previous_seal_ns==(t-1)*1000+100&&
                            o.u.continuity.mutation_epoch);
                        CHECK(l.previous&&dvr_cmd_can_apply(l.current,&l.previous->tick));}
                    unsigned issued=0;
                    for(unsigned i=0;i<l.current->event_count;i++){
                        e=l.current->events+i;if(e->location.kind!=DVR_CMD_OBSERVATION)continue;
                        memcpy(&o,l.current->bytes+e->offset,sizeof o);
                        if(o.kind!=DVR_CMD_OBS_DRAW_ISSUED)continue;
                        CHECK(o.flags==DVR_CMD_OBS_EXECUTED&&o.request&&e->location.source==(uintptr_t)(t==2?draw+2:draw));
                        CHECK(e->location.at.kind==DVR_CMD_CURSOR_RAW&&!e->location.at.offset&&o.u.draw.count==3&&
                            o.u.draw.primitive==RPRIM_TRIANGLES&&o.u.draw.indexed==(t==2)&&o.u.draw.index_u16==(t==2)&&
                            !o.u.draw.ext&&!o.u.draw.instances&&!o.u.draw.instance_key&&!o.u.draw.instance_generation);
                        ++issued;
                    }
                    CHECK(issued==1);
#ifdef DVR_NATIVE_STRICT_EGL
                    DvrStreamGlOutput out={0};DvrStreamWalkStats walk={0};
                    DvrStreamFrameResult result=dvr_stream_gl_endpoint(egl,j,l.current,&out,1024,&walk);
                    if(result!=DVR_STREAM_FRAME_OK)fprintf(stderr,"native strict endpoint t=%u result=%d: %s\n",t,result,dvr_stream_gl_error(egl));
                    CHECK(result==DVR_STREAM_FRAME_OK);
                    if(result==DVR_STREAM_FRAME_OK){
                        closure_egl_pixel(out.texture[0],25,15,root?0x12:0,root?0x34:0,root?0x56:0);
                        closure_egl_pixel(out.texture[1],25,15,0,0,0);
                        dvr_stream_gl_output_release(egl,&out);
                    }
#endif
                    dvr_cmd_release(j,&l);
                }
            }else if(aborted){
                CHECK(!dvr_cmd_acquire_candidate(j,&l));
                if(dvr_cmd_acquire(j,&l)){CHECK(l.held_after_loss&&l.current->tick.tick<t);dvr_cmd_release(j,&l);}
                unsigned why=t==4?DVR_NATIVE_ROOT_UNSCOPED:t==9?DVR_NATIVE_ROOT_UNKNOWN_SURFACE:DVR_NATIVE_ROOT_GL_FAULT;
                CHECK(audit.blockers&why);
                if(t==9)CHECK(audit.surface.reason==DVR_NATIVE_SURFACE_DRAW_COLOR&&audit.surface.generation&&
                    audit.surface.key==a&&audit.surface.request&&audit.surface.source==(uintptr_t)draw&&
                    audit.surface.occurrence&&audit.surface.at.kind==DVR_CMD_CURSOR_RAW&&!audit.surface.at.offset&&
                    audit.surface.observation==DVR_CMD_OBS_DRAW_ISSUED);
            }else{
                CHECK(!dvr_cmd_acquire(j,&l));CHECK(dvr_cmd_acquire_candidate(j,&l));
                if(l.current){CHECK(l.current->tick.tick==t&&!l.current->tick.base_tick&&l.current->flags==DVR_CMD_FRAME_CANDIDATE);dvr_cmd_release(j,&l);}
                CHECK(audit.blockers&DVR_NATIVE_ROOT_UNKNOWN_STATE);
                if(t==7)CHECK(dvr_native_test_gap().mutations&DVR_NATIVE_GAP_STATE);
                if(t==13)CHECK(dvr_native_test_gap().mutations&DVR_NATIVE_GAP_TARGET);
            }
        }
        DvrCmdStats s=dvr_cmd_stats(dvr_native_test_journal());
        CHECK(s.published==7&&s.candidates==3&&s.lost>=3);
#ifdef DVR_NATIVE_STRICT_EGL
        closure_egl_close(egl);
#endif
        dvr_native_test_stop();
        if(g_failures==failures)puts("native strict closure: original root/delta/delta, actual arrays/indexed issue, deferred registry, retained bottom, dirty gap, unknown state/shape, direct target and consumed GL fault PASS");
        fflush(stdout);fflush(stderr);_exit(g_failures!=failures);
    }
    if(pid>0){int st=0;waitpid(pid,&st,0);CHECK(WIFEXITED(st)&&WEXITSTATUS(st)==0);}
}

/* Ordinary and instanced H3D branches execute the actual decoded blob.
 * The first frame never writes H3D_DVR_BATCH: only the actual issued
 * ordinary branch proves that selection. The next frames use and mutate
 * the same offset address; only the selected generation is authority. */
static void test_native_h3d_issue(void){
    pid_t pid=fork();CHECK(pid>=0);
    if(pid==0){
        int failures=g_failures;
        interp_set_enabled(0);g_native_instance_test=1;
        const uintptr_t a=0x35500000u,d=a+0x800,top=a+0x1000,bot=a+0x2000;
        DvrCmdLimits limits={2048,262144,1024,4u<<20};
        float offsets[2][3]={{0,0,0},{.5f,0,0}};
        uint32_t *raw=NULL,*draw=NULL;
        uint64_t last_instance=0;
        DvrCmdAuthoredCall author={.owner=0x1000,.node=0x2000,.mesh=0x3000,.material=0x4000,
            .kind=1,.submesh=1,.submesh_key=0x5000,.bytes=64,.branch=DVR_CMD_BRANCH_OPAQUE};
        dvr_native_test_enable_closure();
        for(unsigned t=1;t<=9;t++){
            CHECK(dvr_native_test_begin(limits,t));
            if(t==1){
                h3d_init();CHECK(render_ready());h3d_fixture_init();if(!g_h3d_on)_exit(1);
                raw=(uint32_t*)(void*)(g_low+0x2000);draw=raw+128;
                unsigned bytes=native_closure_state(raw,a,d,8);
                uint32_t *p=raw+bytes/4;
                ROp op={.type=ROP_EXT,.u.ext={.kind=H3D_PROGRAM,.a=H3D_VARIANT(H3D_SKIN_RS,H3D_LIGHT_NL,3)}};
                p=render_rec(p,&op);
                float vs[96*4]={0};vs[7*4]=1;vs[21*4+1]=vs[21*4+3]=1;
                vs[25*4]=vs[26*4+1]=vs[27*4+2]=1;vs[90*4]=vs[91*4+1]=vs[92*4+2]=1;
                vs[86*4]=vs[87*4+1]=vs[88*4+2]=vs[89*4+3]=1;
                const unsigned start[]={6,21,25,86},count[]={3,1,3,7};
                for(unsigned i=0;i<4;i++){
                    op=(ROp){.type=ROP_VS_FLOAT,.unit=count[i],.u.vsf.reg=start[i]};
                    memcpy(op.u.vsf.v,vs+start[i]*4,count[i]*4*sizeof(float));p=render_rec(p,&op);
                }
                bytes=(unsigned)((uint8_t*)p-(uint8_t*)raw);
                native_closure_command(raw,bytes,bytes/8);
                render_display_register((void*)top,256,8,8,RFMT_RGBA8);
                render_display_register((void*)bot,256,8,8,RFMT_RGBA8);
                native_closure_fill(a,d,8);
                op=(ROp){.type=ROP_CALL,.u.call={.addr=g_h3d_blob,.size=64}};
                author.blob=g_h3d_blob;interp_model_register(author.node,author.owner);
                author.lifetime=interp_model_lifetime(author.node,author.owner);CHECK(author.lifetime);
                render_rec_authored(draw,&op,&author);
            }else{
                ROp batch={.type=ROP_EXT,.u.ext={.kind=H3D_DVR_BATCH,.ptr=t>=4?0:(uintptr_t)offsets,.a=t>=4?0:2}};
                if(t==3)offsets[1][0]=.75f;
                render_rec(draw+4,&batch);native_closure_command(draw+4,8,1);
            }
            uint64_t pass=dvr_native_pass_begin(0x6000,1,2);CHECK(pass);
            uint64_t generation=dvr_native_camera_generation();CHECK(generation==pass);
            uint32_t *camera=draw+16;
            DvrCmdCameraWriter writer={.generation=generation,.renderer=0x6000,.camera=0x7000,
                .view_object=0x8000,.projection_object=0x9000,.role=1,.eye=2,
                .part=DVR_CMD_CAMERA_PROJECTION,.reg=86,.count=4};
            ROp proj={.type=ROP_VS_FLOAT,.unit=4,.u.vsf={.reg=86,.v={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1}}};
            ROp view={.type=ROP_VS_FLOAT,.unit=3,.u.vsf={.reg=90,.v={1,0,0,0,0,1,0,0,0,0,1,0}}};
            CHECK(render_rec_camera(camera,&proj,&writer)==camera+2);
            writer.part=DVR_CMD_CAMERA_VIEW;writer.reg=90;writer.count=3;
            CHECK(render_rec_camera(camera+2,&view,&writer)==camera+4);
            if(t==4)dvr_native_pass_end(pass); /* asynchronous execution */
            if(t==5)render_rec(camera,&proj); /* equal pooled token, untagged rewrite */
            if(t==6)CHECK(!dvr_native_pass_begin(0x6000,1,2)); /* nested original scope */
            if(t==7){ /* model retired before its actual recorded CALL executes */
                ROp op={.type=ROP_CALL,.u.call={.addr=g_h3d_blob,.size=64}};
                render_rec_authored(draw,&op,&author);interp_model_retire(author.node);
                interp_model_register(author.node,author.owner);
                CHECK(interp_model_lifetime(author.node,author.owner)!=author.lifetime);
            }
            uint64_t delayed_camera=0,delayed_draw=0;
            if(t==9){
                delayed_camera=dvr_native_pass_record_request();delayed_draw=dvr_native_pass_record_request();
                CHECK(delayed_camera==pass&&delayed_draw==pass);dvr_native_pass_end(pass);
            }
            if(t==9)native_closure_command_pass(camera,16,2,delayed_camera);
            else if(t!=8)native_closure_command(camera,16,2);
            if(t==3){ /* unknown overlapping camera writer, same matrix bytes */
                ROp overwrite={.type=ROP_VS_FLOAT,.unit=1,.u.vsf={.reg=88,.v={0,0,1,0}}};
                render_rec(camera+4,&overwrite);native_closure_command(camera+4,8,1);
            }
            unsigned before=g_draws;
            if(t==9)native_closure_command_pass(draw,8,1,delayed_draw);
            else native_closure_command(draw,8,1);
            CHECK(g_draws==before+((t==2||t==3)?2u:1u));
            if(t==8)native_closure_command(camera,16,2); /* draw before group */
            if(t!=4&&t!=9)dvr_native_pass_end(pass);
            native_closure_transfer(a,top,8);
            if(t==1)native_closure_transfer(a,bot,8);
            CHECK(render_scanout(0,(void*)top)&&render_scanout(1,(void*)bot));
            DvrCmdPresent p={.display={top,bot},.valid_mask=3};dvr_native_present(&p,t*1000+100);
            DvrNativeRootAudit audit=dvr_native_test_root();
            CHECK(audit.source_complete&&audit.draws_issued==1);
            DvrCmdJournal *j=dvr_native_test_journal();DvrCmdLease l=DVR_CMD_LEASE_INIT;
            CHECK(dvr_cmd_acquire(j,&l));
            if(l.current){
                unsigned issued=0,camera_receipts=0,pass_ends=0,author_receipts=0;uint64_t gen=0,author_occurrence=0;
                CHECK(l.current->tick.tick==t&&l.current->tick.base_tick==t-1);
                for(unsigned i=0;i<l.current->event_count;i++){
                    const DvrCmdEvent *e=l.current->events+i;
                    if(e->location.kind==DVR_CMD_RESOURCE){
                        DvrCmdResourceBinding b;memcpy(&b,l.current->bytes+e->offset,sizeof b);
                        if(b.kind==DVR_CMD_RES_INSTANCE){
                            const DvrCmdVersion *v=dvr_cmd_event_version(j,e);CHECK(v&&v->size==sizeof offsets&&
                                !memcmp(v->data,offsets,sizeof offsets));gen=v?v->generation:0;
                        }
                    }else if(e->location.kind==DVR_CMD_OBSERVATION){
                        DvrCmdObservation o;memcpy(&o,l.current->bytes+e->offset,sizeof o);
                        if(o.kind==DVR_CMD_OBS_CAMERA_WRITER){
                            const DvrCmdCameraWriter *w=&o.u.camera_writer;
                            CHECK(w->generation==pass&&w->renderer==0x6000&&w->camera==0x7000&&w->role==1&&w->eye==2&&
                                o.flags==DVR_CMD_OBS_EXECUTED&&o.request&&e->location.at.kind==DVR_CMD_CURSOR_RAW);
                            CHECK(w->part==camera_receipts+1&&e->location.source==(uintptr_t)(camera+camera_receipts*2));
                            ++camera_receipts;continue;
                        }
                        if(o.kind==DVR_CMD_OBS_PASS_END){
                            CHECK(!o.request&&!e->location.source&&!e->location.at.kind&&o.flags==DVR_CMD_OBS_EXECUTED&&
                                o.u.pass_end.generation==pass&&o.u.pass_end.draws==1&&o.u.pass_end.renderer==0x6000);++pass_ends;continue;
                        }
                        if(o.kind==DVR_CMD_OBS_AUTHORED_CALL){
                            CHECK(o.u.authored.branch==DVR_CMD_BRANCH_OPAQUE&&o.u.authored.lifetime==author.lifetime&&
                                e->location.source==(uintptr_t)draw);author_occurrence=e->location.occurrence;++author_receipts;continue;
                        }
                        if(o.kind!=DVR_CMD_OBS_DRAW_ISSUED)continue;
                        CHECK(e->location.source==g_h3d_blob&&e->location.at.kind==DVR_CMD_CURSOR_DECODED&&e->location.at.offset==1);
                        CHECK(o.request&&o.flags==DVR_CMD_OBS_EXECUTED&&o.u.draw.ext==1&&o.u.draw.indexed==1&&o.u.draw.index_u16==1&&
                            o.u.draw.count==6&&o.u.draw.primitive==RPRIM_TRIANGLES);
                        CHECK(o.u.draw.palette_mask==1&&!o.u.draw.domain);
                        if(t==2||t==3){CHECK(gen&&gen!=last_instance&&o.u.draw.instances==2&&
                            o.u.draw.instance_key==(uintptr_t)offsets&&o.u.draw.instance_generation==gen);last_instance=gen;}
                        else CHECK(!gen&&!o.u.draw.instances&&!o.u.draw.instance_key&&!o.u.draw.instance_generation);
                        CHECK(o.u.draw.camera_writer==((t==1||t==2||t==7||t==9)?pass:0));
                        CHECK(o.u.draw.branch==(t==1?DVR_CMD_BRANCH_OPAQUE:0)&&o.u.draw.author_occurrence==(t==1?author_occurrence:0));
                        CHECK(o.u.draw.author_at.kind==(t==1?DVR_CMD_CURSOR_RAW:DVR_CMD_CURSOR_NONE)&&!o.u.draw.author_at.offset);
                        ++issued;
                    }
                }
                CHECK(issued==1&&camera_receipts==((t<=3||t>=7)?2u:0u)&&pass_ends==(t==1||t==2||t==7||t==9)&&author_receipts==(t==1));
                dvr_cmd_release(j,&l);
            }
        }
        dvr_native_test_stop();
        if(g_failures==failures)puts("native strict H3D issued draw: unseeded ordinary, actual scalar batch, same-address new generation, explicit ordinary reset; exact camera writers/author ancestor/pass end, old marker, overlapping writer, async, rewrite, nesting, retired lifetime and pre-writer draw negatives PASS");
        fflush(stdout);fflush(stderr);_exit(g_failures!=failures);
    }
    if(pid>0){int st=0;waitpid(pid,&st,0);CHECK(WIFEXITED(st)&&WEXITSTATUS(st)==0);}
}

/* Selected indices, not the uploaded span's min/max alone, determine
 * dynamic shader reads. Vertex 1 lies inside the uploaded span but is
 * initially not selected. Changing just the original index list introduces
 * a genuinely unknown shader row and must abort the covered delta. */
static void test_native_dynamic_reads(void){
    for(unsigned mode=0;mode<3;mode++){
        unsigned font=mode!=0;
        pid_t pid=fork();CHECK(pid>=0);
        if(pid==0){
            int failures=g_failures;interp_set_enabled(0);
            const uintptr_t a=0x35600000u,d=a+0x800,top=a+0x1000,bot=a+0x2000;
            DvrCmdLimits limits={2048,262144,1024,4u<<20};
            float vertices[4][3]={{0},{0},{0},{0}};
            vertices[1][font?0:2]=22;
            uint16_t indices[3]={0,2,3};
            uint32_t *raw=NULL,*draw=NULL;
            dvr_native_test_enable_closure();
            for(unsigned t=1;t<=2;t++){
                CHECK(dvr_native_test_begin(limits,t));
                if(t==1){
                    CHECK(render_ready());h3d_fixture_init();if(!g_h3d_on)_exit(1);
                    raw=(uint32_t*)(void*)(g_low+0x2000);draw=raw+128;
                    unsigned bytes=native_closure_state(raw,a,d,8);uint32_t *p=raw+bytes/4;
                    ROp op={.type=ROP_PROGRAM,.u.program.id=font?RPROG_FONT_RECT:RPROG_EFT};p=render_rec(p,&op);
                    op=(ROp){.type=ROP_VS_BOOL,.u.vsb.mask=font?0:16};p=render_rec(p,&op);
                    op=(ROp){.type=ROP_ATTRIB,.unit=0,.u.attrib={.ptr=(uintptr_t)vertices,.stride=12,.type=RATTR_FLOAT,.count=3}};p=render_rec(p,&op);
                    const unsigned start[]={font?0:1,font?9:82,32},count[]={font?5:10,font?1:11,3};
                    for(unsigned i=0;i<(font?3u:2u);i++){
                        op=(ROp){.type=ROP_VS_FLOAT,.unit=count[i],.u.vsf.reg=start[i]};
                        /* The pane's unused texture coordinates address
                         * unwritten c67..c69. With no enabled textures
                         * they cannot contribute to position or colour. */
                        if(font&&i==1)op.u.vsf.v[1]=35.f;
                        p=render_rec(p,&op);
                    }
                    bytes=(unsigned)((uint8_t*)p-(uint8_t*)raw);native_closure_command(raw,bytes,bytes/8);
                    render_display_register((void*)top,256,8,8,RFMT_RGBA8);render_display_register((void*)bot,256,8,8,RFMT_RGBA8);
                    native_closure_fill(a,d,8);
                    op=(ROp){.type=ROP_DRAW,.u.draw={.indices=(uintptr_t)indices,.count=3,.prim=RPRIM_TRIANGLES,.indexed=1,.index_u16=1}};
                    render_rec(draw,&op);
                }else if(mode==2){
                    ROp unit={.type=ROP_TEXUNIT,.unit=2};
                    ROp config={.type=ROP_TEXCONFIG,.u.texcfg.enable_mask=4};
                    render_rec(draw+4,&unit);render_rec(draw+6,&config);
                    native_closure_command(draw+4,16,2);
                }else indices[1]=1;
                unsigned before=g_draws;native_closure_command(draw,8,1);CHECK(g_draws==before+1);
                native_closure_transfer(a,top,8);if(t==1)native_closure_transfer(a,bot,8);
                CHECK(render_scanout(0,(void*)top)&&render_scanout(1,(void*)bot));
                DvrCmdPresent p={.display={top,bot},.valid_mask=3};dvr_native_present(&p,t*1000+100);
                DvrNativeRootAudit audit=dvr_native_test_root();
                DvrCmdJournal *j=dvr_native_test_journal();DvrCmdLease l=DVR_CMD_LEASE_INIT;
                if(t==1){
                    CHECK(audit.source_complete&&dvr_cmd_acquire(j,&l));
                    if(l.current)dvr_cmd_release(j,&l);
                }else{
                    CHECK(!audit.source_complete&&audit.first_blocker==DVR_NATIVE_ROOT_UNKNOWN_STATE&&
                        audit.first_state==DVR_NATIVE_READ_ROW&&audit.first_detail==(mode==2?69u:font?31u:23u));
                    CHECK(!dvr_cmd_acquire_candidate(j,&l));
                    if(dvr_cmd_acquire(j,&l)){CHECK(l.held_after_loss&&l.current->tick.tick==1);dvr_cmd_release(j,&l);}
                }
            }
            dvr_native_test_stop();
            if(g_failures==failures)printf("native strict %s dynamic reads: exact immutable selected index/attribute, unused vertex and unknown row negative PASS\n",font?"FONT_RECT":"EFT");
            fflush(stdout);fflush(stderr);_exit(g_failures!=failures);
        }
        if(pid>0){int st=0;waitpid(pid,&st,0);CHECK(WIFEXITED(st)&&WEXITSTATUS(st)==0);}
    }
}

static void test_native_command_observer(void) {
    if (!g_h3d_on) return;
    pid_t pid=fork(); CHECK(pid>=0);
    if (pid==0) {
        int failures=g_failures;
        interp_set_enabled(0);
        render_set_target((uintptr_t)g_main,RFMT_RGBA8,(uintptr_t)g_depth,RDEPTH_D24S8,TOP_W,TOP_H);
        render_set_viewport(0,0,TOP_W,TOP_H);
        render_set_program_variant(RPROG_H3D_DEFAULT,0);
        for(size_t i=0;i<sizeof g_tex1;i++) g_tex1[i]=(uint8_t)(i*7+11);
        RTexUnit tu={.addr=(uintptr_t)g_tex1,.w=16,.h=16,.min=3,.mag=1};
        render_set_texunit(0,&tu); render_set_texconfig(1,0);
        uint32_t *raw=(uint32_t *)(void *)(g_low+0x1000);
        ROp bit={.type=ROP_VS_BOOL,.u.vsb={.mask=0}},call={.type=ROP_CALL,.u.call={.addr=g_h3d_blob,.size=64}};
        render_rec(raw,&bit); render_rec(raw+2,&call);
        raw[4]=1; raw[5]=0; render_rec(raw+6,&bit);
        uint32_t root[8]; memcpy(root,raw,sizeof root);
        DvrCmdLimits limits={256,65536,256,1u<<20};
        CHECK(!dvr_native_observing());
        CHECK(dvr_native_test_begin(limits,1));
        unsigned before=g_draws;
        CHECK(render_exec_cmds(raw,16)==3 && g_draws==before+1);
        CHECK(dvr_native_test_finish(1100,1));
        DvrCmdJournal *j=dvr_native_test_journal(); DvrCmdLease l=DVR_CMD_LEASE_INIT;
        if (!dvr_cmd_acquire_candidate(j,&l)) _exit(1);
        uint64_t blob_generation=0,index_generation=0,vertex_generation=0,texture_generation=0;
        unsigned ranges=0,returns=0,tokens=0,layouts=0;
        const DvrCmdVersion *old_vertex=NULL,*old_index=NULL,*old_texture=NULL;
        unsigned actual_tex=G.t2d[0];
        for (uint32_t i=0;i<l.current->event_count;i++) {
            const DvrCmdEvent *e=&l.current->events[i];
            const DvrCmdVersion *v=dvr_cmd_event_version(j,e);
            if(e->location.kind==DVR_CMD_RANGE) {
                ++ranges; CHECK(e->size==(ranges==1?16:8));
                CHECK(!memcmp(l.current->bytes+e->offset,ranges==1?root:root+6,e->size));
            } else if(e->location.kind==DVR_CMD_RETURN) {
                uint32_t n; memcpy(&n,l.current->bytes+e->offset,sizeof n);
                CHECK(e->location.source==(uintptr_t)(raw+4) && e->location.at.offset==8 && n==1); ++returns;
            } else if(e->location.kind==DVR_CMD_TOKEN) ++tokens;
            else if(e->location.kind==DVR_CMD_BLOB) {
                CHECK(v&&v->size==2*sizeof(ROp)&&e->location.caller.offset==8);
                if(v)blob_generation=v->generation;
            } else if(e->location.kind==DVR_CMD_RESOURCE) {
                DvrCmdResourceBinding b; memcpy(&b,l.current->bytes+e->offset,sizeof b);
                CHECK(v&&dvr_cmd_resource_size_valid(&b,v));
                if(b.kind==DVR_CMD_RES_H3D_LAYOUT) ++layouts;
                if(b.kind==DVR_CMD_RES_INDEX && v) {
                    CHECK(b.source==(uintptr_t)(g_low+0x400)&&b.u.buffer.layout==(uintptr_t)g_h3d_vtx);
                    CHECK(e->location.at.kind==DVR_CMD_CURSOR_DECODED&&e->location.at.offset==1);
                    index_generation=v->generation; old_index=v;
                }
                if(b.kind==DVR_CMD_RES_VERTEX && v) {
                    CHECK(b.source==(uintptr_t)g_h3d_pos&&b.bytes==4*28);
                    vertex_generation=v->generation; old_vertex=v;
                }
                if(b.kind==DVR_CMD_RES_TEXTURE_LEVEL && v) {
                    CHECK(b.source==(uintptr_t)g_tex1&&b.bytes==sizeof g_tex1&&b.u.texture.encoding==DVR_CMD_TEX_RGBA8);
                    CHECK(actual_tex&&g_tex[actual_tex].pxn==v->size&&!memcmp(g_tex[actual_tex].px,v->data,v->size));
                    texture_generation=v->generation; old_texture=v;
                }
            }
        }
        CHECK(ranges==2&&returns==1&&tokens==2&&layouts==1&&blob_generation&&index_generation&&vertex_generation&&texture_generation);
        DvrCmdStats first=dvr_cmd_stats(j);
        /* Reuse the live command storage and mutate guest geometry without
         * a native upload. The actual selected cached GL data is unchanged. */
        memset(raw,0,sizeof root); g_h3d_pos[0]=999;
        ((uint16_t *)(void *)(g_low+0x400))[0]=3;
        memset(g_tex1,0,sizeof g_tex1);
        CHECK(old_vertex&&((const float *)old_vertex->data)[0]==0);
        CHECK(old_index&&((const uint16_t *)old_index->data)[0]==0);
        CHECK(old_texture&&actual_tex&&!memcmp(g_tex[actual_tex].px,old_texture->data,old_texture->size));
        memcpy(raw,root,sizeof root);
        CHECK(dvr_native_test_begin(limits,2));
        for(unsigned i=0;i<8;i++)CHECK(render_exec_cmds(raw,16)==3 && g_draws==before+2+i);
        CHECK(dvr_native_test_finish(2100,1));
        DvrCmdLease pair=DVR_CMD_LEASE_INIT;
        if(!dvr_cmd_acquire_candidate(j,&pair))_exit(1);
        CHECK(!pair.previous&&l.current->tick.tick==1&&pair.current->tick.tick==2);
        unsigned matched=0,layouts2=0,vertices2=0,indices2=0;uint64_t last_draw=0;
        for(uint32_t i=0;i<pair.current->event_count;i++) {
            const DvrCmdEvent *e=&pair.current->events[i]; const DvrCmdVersion *v=dvr_cmd_event_version(j,e);
            if(v&&(v->generation==blob_generation||v->generation==index_generation||v->generation==vertex_generation||v->generation==texture_generation))++matched;
            if(e->location.kind==DVR_CMD_RESOURCE){
                DvrCmdResourceBinding b;memcpy(&b,pair.current->bytes+e->offset,sizeof b);
                if(b.kind==DVR_CMD_RES_H3D_LAYOUT)++layouts2;
                if(b.kind==DVR_CMD_RES_VERTEX)++vertices2;
                if(b.kind==DVR_CMD_RES_INDEX){CHECK(e->location.at.kind==DVR_CMD_CURSOR_DECODED&&e->location.at.offset==1&&e->location.occurrence>last_draw);last_draw=e->location.occurrence;++indices2;}
            }
        }
        CHECK(matched==18&&layouts2==1&&vertices2==1&&indices2==8);
        printf("native selected geometry: 8 actual draws, layout/index/vertex events 1/8/1 vs 8/8/8; every exact draw cursor preserved\n");
        CHECK(dvr_cmd_stats(j).version_bytes_copied==first.version_bytes_copied);
        dvr_cmd_release(j,&pair); dvr_cmd_release(j,&l);
        /* Re-registration of the exact same address changes blob identity.
         * A registered empty decode still supersedes the raw range. */
        h3d_blob_set(g_h3d_blob,64,NULL,0);
        CHECK(dvr_native_test_begin(limits,3));
        CHECK(render_exec_cmds(raw,16)==3);
        CHECK(dvr_native_test_finish(3100,1));
        if(!dvr_cmd_acquire_candidate(j,&l))_exit(1);
        int empty=0;
        for(uint32_t i=0;i<l.current->event_count;i++) if(l.current->events[i].location.kind==DVR_CMD_BLOB) {
            const DvrCmdVersion *v=dvr_cmd_event_version(j,&l.current->events[i]);
            empty=v&&!v->size&&v->generation!=blob_generation;
        }
        CHECK(empty); dvr_cmd_release(j,&l);
        CHECK(dvr_native_test_begin(limits,4));
        CHECK(render_exec_cmds(raw,16)==3);
        DvrCmdPresent p={0}; dvr_native_present(&p,4100);
        CHECK(!dvr_cmd_acquire(j,&l));
        if(!dvr_cmd_acquire_candidate(j,&l))_exit(1);
        CHECK(l.current->tick.tick==4 && l.current->flags==DVR_CMD_FRAME_CANDIDATE && !l.previous);
        CHECK(!dvr_cmd_can_apply(l.current,NULL));
        dvr_cmd_release(j,&l);
        dvr_native_test_stop(); CHECK(!dvr_native_observing());
        if (g_failures==failures) printf("native command observer: actual root/terminal CALL, registered empty/reused blob, selected immutable geometry/texture, disabled and unproven closure PASS\n");
        fflush(stdout); fflush(stderr); _exit(g_failures!=failures);
    }
    if(pid>0) { int st=0; waitpid(pid,&st,0); CHECK(WIFEXITED(st)&&WEXITSTATUS(st)==0); }
}

static void test_native_command_registry(void) {
    if (!g_h3d_on) return;
    pid_t pid=fork(); CHECK(pid>=0);
    if(pid==0) {
        int failures=g_failures;
        interp_set_enabled(0); g_native_instance_test=1;
        render_set_target((uintptr_t)g_main,RFMT_RGBA8,(uintptr_t)g_depth,RDEPTH_D24S8,TOP_W,TOP_H);
        render_set_viewport(0,0,TOP_W,TOP_H); render_set_texconfig(0,0);
        const uint32_t key=0x12345, fogkey=0x33445566, lightkey=0x778899;
        render_program_alias(key,RPROG_H3D_DEFAULT,0);
        g_fog_lut[3][0]=.375f; g_fl_lut[5][0]=.625f;
        render_fog_lut_set(fogkey,g_fog_lut); fraglight_lut_set(lightkey,g_fl_lut);
        unsigned lh=fraglight_lut_find(lightkey);
        ROp program={.type=ROP_PROGRAM,.u.program={.id=RPROG_CLIP,.key=key}};
        ROp fog={.type=ROP_FOG,.u.fog={.mode=5,.key=fogkey}};
        FLEnv env={.enable=1,.nlights=1}; FLLutBind lb={0,{0},lh};
        ROp fl=fraglight_op(FL_ENV,&env,sizeof env), bind=fraglight_op(FL_LUT,&lb,sizeof lb);
        float offsets[3][3]={{0,0,0},{1,2,3},{4,5,6}};
        ROp batch={.type=ROP_EXT,.u.ext={.kind=H3D_DVR_BATCH,.ptr=(uintptr_t)offsets,.a=3}};
        ROp call={.type=ROP_CALL,.u.call={.addr=g_h3d_blob,.size=64}};
        uint32_t *raw=(uint32_t *)(void *)(g_low+0x1200);
        render_rec(raw,&program);render_rec(raw+2,&fog);render_rec(raw+4,&fl);render_rec(raw+6,&bind);
        render_rec(raw+8,&batch);render_rec(raw+10,&call);raw[12]=raw[13]=0;
        DvrCmdLimits limits={256,65536,256,1u<<20};
        CHECK(dvr_native_test_begin(limits,1));
        unsigned before=g_draws;
        CHECK(render_exec_cmds(raw,48)==6 && g_draws==before+3);
        CHECK(dvr_native_test_finish(1100,1));
        DvrCmdJournal *j=dvr_native_test_journal(); DvrCmdLease old=DVR_CMD_LEASE_INIT;
        if(!dvr_cmd_acquire_candidate(j,&old))_exit(1);
        const DvrCmdVersion *prior[4]={0};
        for(uint32_t i=0;i<old.current->event_count;i++) {
            const DvrCmdEvent *e=&old.current->events[i];
            if(e->location.kind!=DVR_CMD_RESOURCE)continue;
            DvrCmdResourceBinding b; memcpy(&b,old.current->bytes+e->offset,sizeof b);
            const DvrCmdVersion *v=dvr_cmd_event_version(j,e);
            CHECK(v&&dvr_cmd_resource_size_valid(&b,v));
            if(!v)continue;
            if(b.kind==DVR_CMD_RES_PROGRAM_ALIAS) {
                DvrCmdProgramAlias a; memcpy(&a,v->data,sizeof a);
                CHECK(b.source==key&&a.program==RPROG_H3D_DEFAULT&&!a.variant); prior[0]=v;
            } else if(b.kind==DVR_CMD_RES_FOG_LUT) {
                CHECK(b.source==fogkey&&!memcmp(v->data,g_fog_lut,sizeof g_fog_lut)); prior[1]=v;
            } else if(b.kind==DVR_CMD_RES_LIGHT_LUT) {
                CHECK(b.source==lh&&!memcmp(v->data,g_fl_lut,sizeof g_fl_lut)); prior[2]=v;
            } else if(b.kind==DVR_CMD_RES_INSTANCE) {
                CHECK(b.source==(uintptr_t)offsets&&!memcmp(v->data,offsets,sizeof offsets)); prior[3]=v;
            }
        }
        CHECK(prior[0]&&prior[1]&&prior[2]&&prior[3]);
        if(!(prior[0]&&prior[1]&&prior[2]&&prior[3]))_exit(1);
        /* A registry replacement at the same key and reused offset storage
         * must produce new versions without mutating any leased payload. */
        g_fog_lut[3][0]=.25f;g_fl_lut[5][0]=.5f;offsets[1][0]=9;
        render_fog_lut_set(fogkey,g_fog_lut);fraglight_lut_set(lightkey,g_fl_lut);
        CHECK(dvr_native_test_begin(limits,2));
        CHECK(render_exec_cmds(raw,48)==6 && g_draws==before+6);
        CHECK(dvr_native_test_finish(2100,1));
        DvrCmdLease newer=DVR_CMD_LEASE_INIT;if(!dvr_cmd_acquire_candidate(j,&newer))_exit(1);
        unsigned seen=0;
        for(uint32_t i=0;i<newer.current->event_count;i++) {
            const DvrCmdEvent *e=&newer.current->events[i];if(e->location.kind!=DVR_CMD_RESOURCE)continue;
            DvrCmdResourceBinding b;memcpy(&b,newer.current->bytes+e->offset,sizeof b);
            const DvrCmdVersion *v=dvr_cmd_event_version(j,e);if(!v)continue;
            if(b.kind==DVR_CMD_RES_PROGRAM_ALIAS) {CHECK(v->generation==prior[0]->generation);seen|=1;}
            if(b.kind==DVR_CMD_RES_FOG_LUT) {CHECK(v->generation!=prior[1]->generation&&!memcmp(v->data,g_fog_lut,sizeof g_fog_lut));seen|=2;}
            if(b.kind==DVR_CMD_RES_LIGHT_LUT) {CHECK(v->generation!=prior[2]->generation&&!memcmp(v->data,g_fl_lut,sizeof g_fl_lut));seen|=4;}
            if(b.kind==DVR_CMD_RES_INSTANCE) {CHECK(v->generation!=prior[3]->generation&&!memcmp(v->data,offsets,sizeof offsets));seen|=8;}
        }
        CHECK(seen==15&&((const float*)prior[1]->data)[6]==.375f&&((const float*)prior[2]->data)[10]==.625f&&((const float*)prior[3]->data)[3]==1.f);
        dvr_cmd_release(j,&newer);dvr_cmd_release(j,&old);dvr_native_test_stop();
        if(g_failures==failures)printf("native command registry: selected program alias, actual fog/light LUT upload generations, scalar instance spans, leased mutation isolation PASS\n");
        fflush(stdout);fflush(stderr);_exit(g_failures!=failures);
    }
    if(pid>0){int st=0;waitpid(pid,&st,0);CHECK(WIFEXITED(st)&&WEXITSTATUS(st)==0);}
}

/* Real native surface-selection branches, not a duplicate of the registry
 * algorithm. Candidate leases retain original generations across recreation.
 * The mock verifies issued native operations; this is not GPU closure. */
static void test_native_surface_outcomes(void) {
    if(!g_h3d_on)return;
    pid_t pid=fork();CHECK(pid>=0);
    if(pid==0) {
        int failures=g_failures;
        interp_set_enabled(0);
        const uintptr_t a=0x35000000u,b=a+0x400,d=a+0x2000,p=a+0x4000,
                        display=a+0x6000,copy=a+0x8000;
        render_set_target(a,RFMT_RGBA8,d,RDEPTH_D24S8,8,8);
        render_set_target(b,RFMT_RGBA8,0,0,8,8);
        CHECK(!render_fill((void *)p,0x100,0x102030ff,32));
        CHECK(!render_fill((void *)(p+16),0x40,0x405060ff,32));
        render_display_register((void *)display,16*7*4,16,7,RFMT_RGBA8);
        DvrCmdLimits limits={512,131072,256,1u<<20};
        CHECK(dvr_native_test_begin(limits,1));
        DvrCmdGraphicsRequest rq={.kind=DVR_CMD_REQ_FILL,.u.fill={.start={a,a+4},.size={0x401,8},
            .value={0xabcdef12,0x12345678},.bits={32,32}}};
        uint64_t request=dvr_native_request(&rq);CHECK(request!=0);
        CHECK(render_fill((void *)a,0x401,0xabcdef12,32));
        CHECK(render_fill((void *)(a+4),8,0x12345678,32));
        dvr_native_request_end(request);
        CHECK(!render_fill((void *)(p+0x200),0x100,0x6789abcd,32));
        /* Actual ROP target: selects newest containing pre-window fill;
         * no synthetic pending-ring evaluation in the test. */
        ROp target={.type=ROP_TARGET,.u.target={.color=p+32,.w=8,.h=8,
            .cfmt=RFMT_RGBA8,.has_color=1}};
        uint32_t *raw=(uint32_t *)(void *)(g_low+0x1400);
        render_rec(raw,&target);CHECK(render_exec_cmds(raw,8)==1);
        render_set_target(p+0x220,RFMT_RGBA8,0,0,8,8);
        render_set_target(a,RFMT_RGBA8,0,0,16,8); /* recreate, mismatched depth */
        CHECK(render_fill((void *)a,512,0x11223344,32));
        CHECK(render_transfer((void *)(a+64),16,7,RFMT_RGBA8,(void *)display,16,7,RFMT_RGBA8,1,0));
        render_block_copy((void *)a,(void *)copy,512);
        render_block_copy((void *)(a+4),(void *)(copy+0x1000),512); /* interior rejected */
        CHECK(!render_transfer(NULL,0,0,RFMT_RGBA8,(void *)display,16,7,RFMT_RGBA8,0,0));
        CHECK(render_scanout(0,(void *)display));CHECK(!render_scanout(1,NULL));
        DvrCmdPresent present={.display={display,0},.valid_mask=1};
        dvr_native_present(&present,1100);
        DvrCmdJournal *j=dvr_native_test_journal();DvrCmdLease old=DVR_CMD_LEASE_INIT;
        CHECK(!dvr_cmd_acquire(j,&old));if(!dvr_cmd_acquire_candidate(j,&old))_exit(1);
        unsigned begin=0,end=0,range=0,containing=0,fill_end=0,queued=0,latest=0,
                 new_pending=0,retired=0,recreated=0,transfer=0,copy_ok=0,copy_no=0,
                 transfer_no=0,scan=0,fallback=0,request_end=0,target_cursor=0;
        uint64_t oldgen=0,newgen=0,imagegen=0,displaygen=0;
        for(uint32_t i=0;i<old.current->event_count;i++) {
            const DvrCmdEvent *e=&old.current->events[i];
            if(e->location.kind!=DVR_CMD_OBSERVATION)continue;
            DvrCmdObservation o;CHECK(e->size==sizeof o);memcpy(&o,old.current->bytes+e->offset,sizeof o);
            const DvrCmdSurfaceDesc *s=&o.u.surface.src,*t=&o.u.surface.dst;
            if(o.kind==DVR_CMD_OBS_REGISTRY_BEGIN)++begin;
            else if(o.kind==DVR_CMD_OBS_REGISTRY_END)++end;
            else if(o.kind==DVR_CMD_OBS_SURFACE) {
                if(t->key==a&&t->kind==DVR_CMD_SURF_COLOR){CHECK(t->w==8&&t->h==8&&t->flags==DVR_CMD_SURF_READY);oldgen=t->generation;}
                if(t->key==display&&t->kind==DVR_CMD_SURF_DISPLAY_REG){CHECK(!s->generation);displaygen=t->generation;}
            } else if(o.kind==DVR_CMD_OBS_CLEAR) {
                if(o.flags&DVR_CMD_OBS_CLEAR_RANGE&&o.request==request) {
                    CHECK(t->key==a||t->key==b);CHECK(o.u.surface.count==range+1);++range;
                }
                if(o.flags&DVR_CMD_OBS_CLEAR_CONTAINING) {CHECK(t->key==a&&o.request==request);++containing;}
                if(o.flags&DVR_CMD_OBS_CLEAR_PENDING) {
                    if(t->key==p+32){CHECK(o.u.surface.value==0x405060ff&&o.u.surface.start==p+16);
                        CHECK(e->location.at.kind==DVR_CMD_CURSOR_RAW&&e->location.at.offset==0);++latest;}
                    if(t->key==p+0x220){CHECK(o.u.surface.value==0x6789abcd);++new_pending;}
                }
            } else if(o.kind==DVR_CMD_OBS_TARGET&&e->location.at.kind==DVR_CMD_CURSOR_RAW) {
                CHECK(s->key==p+32&&t->key==d);++target_cursor;
            } else if(o.kind==DVR_CMD_OBS_FILL_END&&o.request==request) {
                CHECK(o.u.surface.count==(fill_end?1u:2u));++fill_end;
            } else if(o.kind==DVR_CMD_OBS_FILL_PENDING) {
                CHECK(o.u.surface.start==p+0x200&&o.u.surface.value==0x6789abcd);++queued;
            } else if(o.kind==DVR_CMD_OBS_RETIRE&&t->key==a){CHECK(t->generation==oldgen);++retired;}
            else if(o.kind==DVR_CMD_OBS_ALLOC&&t->key==a){CHECK(t->w==16&&t->h==8&&t->generation!=oldgen);newgen=t->generation;++recreated;}
            else if(o.kind==DVR_CMD_OBS_TRANSFER) {
                if(o.flags&DVR_CMD_OBS_EXECUTED) {
                    CHECK(s->key==a&&s->generation==newgen&&t->key==display&&t->kind==DVR_CMD_SURF_DISPLAY_IMAGE);
                    CHECK(o.u.surface.slot==1&&o.u.surface.src_rect[1]==0&&o.u.surface.src_rect[3]==7);
                    CHECK(o.u.surface.dst_rect[1]==7&&o.u.surface.dst_rect[3]==0);
                    CHECK(o.flags&DVR_CMD_OBS_FULL_DST);imagegen=t->generation;++transfer;
                }else{CHECK(o.flags&DVR_CMD_OBS_SKIPPED);++transfer_no;}
            } else if(o.kind==DVR_CMD_OBS_COPY) {
                if(o.flags&DVR_CMD_OBS_EXECUTED){CHECK(s->key==a&&t->key==copy&&o.flags&DVR_CMD_OBS_FULL_DST);++copy_ok;}
                else{CHECK(o.u.surface.start==a+4&&!t->generation);++copy_no;}
            } else if(o.kind==DVR_CMD_OBS_SCANOUT) {
                CHECK(o.u.surface.count==2);
                if(o.flags&DVR_CMD_OBS_EXECUTED){CHECK(o.u.surface.slot==0&&s->generation==imagegen&&t->generation==displaygen);++scan;}
                else{CHECK(o.u.surface.slot==1&&o.u.surface.value==UINT32_MAX&&!s->generation);++fallback;}
            } else if(o.kind==DVR_CMD_OBS_REQUEST_END&&o.request==request) {
                CHECK(o.u.surface.value==DVR_CMD_REQ_FILL);++request_end;
            }
        }
        CHECK(begin==1&&end==1&&oldgen&&newgen&&imagegen&&displaygen&&range==2&&containing==1&&fill_end==2&&queued==1);
        CHECK(latest==1&&new_pending==1&&retired==1&&recreated==1&&target_cursor==1&&transfer==1&&transfer_no==1);
        CHECK(copy_ok==1&&copy_no==1&&scan==1&&fallback==1&&request_end==1);
        CHECK(dvr_native_test_begin(limits,2));
        render_display_unregister((void *)display);
        render_display_register((void *)display,16*7*4,16,7,RFMT_RGBA8);
        dvr_native_present(&present,2100);
        DvrCmdLease newer=DVR_CMD_LEASE_INIT;if(!dvr_cmd_acquire_candidate(j,&newer))_exit(1);
        unsigned reg_reuse=0,img_retire=0,shape_reuse=0;
        for(uint32_t i=0;i<newer.current->event_count;i++) {
            const DvrCmdEvent *e=&newer.current->events[i];if(e->location.kind!=DVR_CMD_OBSERVATION)continue;
            DvrCmdObservation o;memcpy(&o,newer.current->bytes+e->offset,sizeof o);
            const DvrCmdSurfaceDesc *t=&o.u.surface.dst;
            if(o.kind==DVR_CMD_OBS_SURFACE&&t->key==a){CHECK(t->generation==newgen);++shape_reuse;}
            if(o.kind==DVR_CMD_OBS_RETIRE&&t->key==display){CHECK(t->generation==imagegen);++img_retire;}
            if(o.kind==DVR_CMD_OBS_DISPLAY_REGISTER&&t->key==display){CHECK(t->generation!=displaygen&&!t->flags);++reg_reuse;}
        }
        CHECK(reg_reuse==1&&img_retire==1&&shape_reuse==1&&!newer.previous&&old.current->tick.tick==1);
        dvr_cmd_release(j,&newer);dvr_cmd_release(j,&old);dvr_native_test_stop();
        if(g_failures==failures)printf("native surface outcomes: registry generations, pending/range/containing fills, raw target cursor, transfer/copy negatives, scanout, request association and retirement PASS\n");
        fflush(stdout);fflush(stderr);_exit(g_failures!=failures);
    }
    if(pid>0){int st=0;waitpid(pid,&st,0);CHECK(WIFEXITED(st)&&WEXITSTATUS(st)==0);}
}

/* A retained prior generation must not satisfy a later actual GL selection
 * after observer ownership has been lost. No guest/GL mutation is required
 * for the negative test; the producer must explicitly report the miss. */
static void test_native_missing_generation(void) {
    if(!g_h3d_on)return;
    pid_t pid=fork();CHECK(pid>=0);
    if(pid==0) {
        int failures=g_failures;
        interp_set_enabled(0);
        render_set_target((uintptr_t)g_main,RFMT_RGBA8,(uintptr_t)g_depth,RDEPTH_D24S8,TOP_W,TOP_H);
        render_set_viewport(0,0,TOP_W,TOP_H);render_set_program_variant(RPROG_H3D_DEFAULT,0);
        RTexUnit tu={.addr=(uintptr_t)g_tex1,.w=16,.h=16,.min=3,.mag=1};
        render_set_texunit(0,&tu);render_set_texconfig(1,0);
        ROp call={.type=ROP_CALL,.u.call={.addr=g_h3d_blob,.size=64}};
        uint32_t *raw=(uint32_t *)(void *)(g_low+0x1600);render_rec(raw,&call);raw[2]=raw[3]=0;
        DvrCmdLimits limits={512,131072,256,1u<<20};CHECK(dvr_native_test_begin(limits,1));
        CHECK(render_exec_cmds(raw,16)==1);unsigned tex=G.t2d[0];CHECK(tex!=0);
        dvr_native_texture_invalidate(tex);
        CHECK(render_exec_cmds(raw,16)==1&&G.t2d[0]==tex);
        DvrCmdPresent p={0};dvr_native_present(&p,1100);
        DvrCmdJournal *j=dvr_native_test_journal();DvrCmdLease l=DVR_CMD_LEASE_INIT;
        CHECK(!dvr_cmd_acquire(j,&l));if(!dvr_cmd_acquire_candidate(j,&l))_exit(1);
        unsigned bindings=0,unbinds=0,misses=0;
        for(uint32_t i=0;i<l.current->event_count;i++){
            const DvrCmdEvent *e=&l.current->events[i];
            if(e->location.kind==DVR_CMD_RESOURCE||e->location.kind==DVR_CMD_UNBIND) {
                DvrCmdResourceBinding b;memcpy(&b,l.current->bytes+e->offset,sizeof b);
                if(b.kind!=DVR_CMD_RES_TEXTURE_LEVEL||b.source!=(uintptr_t)g_tex1)continue;
                if(e->location.kind==DVR_CMD_RESOURCE){CHECK(b.u.texture.uploaded_levels==1&&b.u.texture.selected_levels==1);++bindings;}
                else{CHECK(bindings==1);++unbinds;}
            }else if(e->location.kind==DVR_CMD_OBSERVATION){
                DvrCmdObservation o;memcpy(&o,l.current->bytes+e->offset,sizeof o);if(o.kind!=DVR_CMD_OBS_MISSING)continue;
                CHECK(bindings==1&&unbinds==1&&o.u.missing.reason==DVR_CMD_MISSING_SELECTED_RESOURCE);
                CHECK(o.u.missing.binding.source==(uintptr_t)g_tex1&&o.u.missing.binding.u.texture.selected_levels==1);
                CHECK(e->location.at.kind==DVR_CMD_CURSOR_DECODED&&e->location.at.offset==1);++misses;
            }
        }
        CHECK(bindings==1&&unbinds==1&&misses==1);
        dvr_cmd_release(j,&l);dvr_native_test_stop();
        if(g_failures==failures)printf("native missing generation: exact prior unbind and actual decoded selected miss PASS\n");
        fflush(stdout);fflush(stderr);_exit(g_failures!=failures);
    }
    if(pid>0){int st=0;waitpid(pid,&st,0);CHECK(WIFEXITED(st)&&WEXITSTATUS(st)==0);}
}

/* A fractional wide source can have a post-clear height different from
 * subtraction of its separately rounded blit endpoints. Compare the receipt
 * to the actual native GL scissor, including this one-row difference. */
static void test_native_fractional_post_clear(void) {
    if(!g_h3d_on)return;
    pid_t pid=fork();CHECK(pid>=0);
    if(pid==0) {
        int failures=g_failures;
        interp_set_enabled(0);
        render_set_widescreen(427);
        uintptr_t a=0x35000000u,d=0x36000000u,display=0x37000000u;
        render_set_target(a,RFMT_RGBA8,d,RDEPTH_D24S8,240,400);
        render_display_register((void*)display,240*4,240,1,RFMT_RGBA8);
        DvrCmdLimits limits={512,131072,256,1u<<20};
        CHECK(dvr_native_test_begin(limits,1));
        CHECK(render_transfer((void*)a,240,1,RFMT_RGBA8,(void*)display,240,1,RFMT_RGBA8,0,0));
        CHECK(G.sc[0]==0&&G.sc[1]==425&&G.sc[2]==240&&G.sc[3]==1);
        DvrCmdPresent p={0};dvr_native_present(&p,1100);
        DvrCmdJournal *j=dvr_native_test_journal();DvrCmdLease l=DVR_CMD_LEASE_INIT;
        if(!dvr_cmd_acquire_candidate(j,&l))_exit(1);
        unsigned seen=0;
        for(uint32_t i=0;i<l.current->event_count;i++) {
            const DvrCmdEvent *e=&l.current->events[i];if(e->location.kind!=DVR_CMD_OBSERVATION)continue;
            DvrCmdObservation o;memcpy(&o,l.current->bytes+e->offset,sizeof o);
            if(o.kind!=DVR_CMD_OBS_TRANSFER)continue;
            CHECK(o.flags&DVR_CMD_OBS_POST_CLEAR);
            CHECK(o.u.surface.src_rect[3]-o.u.surface.src_rect[1]==2);
            CHECK(!memcmp(o.u.surface.post_clear_rect,G.sc,sizeof G.sc));++seen;
        }
        CHECK(seen==1);dvr_cmd_release(j,&l);dvr_native_test_stop();
        if(g_failures==failures)printf("native fractional post-clear: exact issued scissor differs from blit endpoints PASS\n");
        fflush(stdout);fflush(stderr);_exit(g_failures!=failures);
    }
    if(pid>0){int st=0;waitpid(pid,&st,0);CHECK(WIFEXITED(st)&&WEXITSTATUS(st)==0);}
}

/* Actual SDK CALL recorder -> native raw execution -> immutable candidate.
 * The same pooled token at a different address, rewritten marker, known
 * external write, or subsequent tick cannot inherit author evidence. */
extern uint32_t *func_003CC230(uint32_t *,uint32_t *,uint32_t,uint32_t);
static void test_native_authored_call(void) {
    if(!g_h3d_on)return;
    pid_t pid=fork();CHECK(pid>=0);
    if(pid==0) {
        int failures=g_failures;interp_set_enabled(0);
        render_set_target((uintptr_t)g_main,RFMT_RGBA8,(uintptr_t)g_depth,RDEPTH_D24S8,TOP_W,TOP_H);
        render_set_viewport(0,0,TOP_W,TOP_H);render_set_program_variant(RPROG_H3D_DEFAULT,0);render_set_texconfig(0,0);
        DvrCmdLimits limits={512,131072,256,1u<<20};CHECK(dvr_native_test_begin(limits,1));
        DvrCmdAuthoredCall a={.owner=0x1000,.node=0x2000,.mesh=0x3000,.material=0x4000,.kind=1,
            .submesh=3,.submesh_key=0x5000,.flags=DVR_CMD_AUTHOR_SKINNED,.skeleton=0x6000,
            .blob=g_h3d_blob,.bytes=64,.skin_mode=1,.palette_count=3,.first_register=25,.bone={8,1,9}};
        interp_model_register(a.node,a.owner);a.lifetime=interp_model_lifetime(a.node,a.owner);CHECK(a.lifetime);
        uint32_t *raw=(uint32_t*)(void*)(g_low+0x1800),*copy=raw+16,*rewrite=raw+32,*mutate=raw+48,*retained=raw+64;
        uint32_t slot=0;
        CHECK(dvr_native_author_arm(&a));
        CHECK(func_003CC230(raw,&slot,a.blob,a.bytes)==raw+4&&slot==(uint32_t)(uintptr_t)(raw+2));
        dvr_native_author_end();
        memcpy(copy,raw,16);
        CHECK(dvr_native_author_arm(&a));func_003CC230(rewrite,&slot,a.blob,a.bytes);dvr_native_author_end();
        func_003CC230(rewrite,&slot,a.blob,a.bytes); /* same token, untagged rewrite */
        CHECK(raw[0]==copy[0]&&raw[0]==rewrite[0]);
        CHECK(render_exec_cmds(raw,16)==1&&render_exec_cmds(copy,16)==1&&render_exec_cmds(rewrite,16)==1);
        CHECK(dvr_native_author_arm(&a));func_003CC230(mutate,&slot,a.blob,a.bytes);dvr_native_author_end();
        render_mem_written(mutate,16);CHECK(render_exec_cmds(mutate,16)==1);
        /* An unrelated upload must not erase an independently recorded
         * marker. A known overlapping write still invalidates it above. */
        CHECK(render_exec_cmds(raw,16)==1);
        /* The original list lifecycle can preserve a recorded CALL until
         * the next tick; an arbitrary old raw marker still has no authority. */
        render_dvr_author_list_reset(retained,64);
        CHECK(dvr_native_author_arm(&a));func_003CC230(retained,&slot,a.blob,a.bytes);dvr_native_author_end();
        render_dvr_author_list_seal(retained,16);
        DvrCmdPresent p={0};dvr_native_present(&p,1100);
        DvrCmdJournal *j=dvr_native_test_journal();DvrCmdLease old=DVR_CMD_LEASE_INIT;
        CHECK(!dvr_cmd_acquire(j,&old));if(!dvr_cmd_acquire_candidate(j,&old))_exit(1);
        unsigned seen=0;
        for(uint32_t i=0;i<old.current->event_count;i++) {
            const DvrCmdEvent *e=&old.current->events[i];if(e->location.kind!=DVR_CMD_OBSERVATION)continue;
            DvrCmdObservation o;memcpy(&o,old.current->bytes+e->offset,sizeof o);
            if(o.kind!=DVR_CMD_OBS_AUTHORED_CALL)continue;
            CHECK(e->location.source==(uintptr_t)raw&&e->location.at.kind==DVR_CMD_CURSOR_RAW&&e->location.at.offset==0);
            CHECK(!memcmp(&o.u.authored,&a,sizeof a));++seen;
        }
        CHECK(seen==2);CHECK(dvr_native_test_begin(limits,2));
        CHECK(render_exec_cmds(raw,16)==1);
        CHECK(render_exec_cmds(retained,16)==1);
        render_dvr_author_list_reset(retained,64); /* same address, new list lifetime */
        CHECK(render_exec_cmds(retained,16)==1);
        render_dvr_author_list_retire(retained);
        uint64_t first=a.lifetime;interp_model_retire(a.node);interp_model_register(a.node,a.owner);
        a.lifetime=interp_model_lifetime(a.node,a.owner);CHECK(a.lifetime&&a.lifetime!=first);
        CHECK(dvr_native_author_arm(&a));func_003CC230(raw,&slot,a.blob,a.bytes);dvr_native_author_end();
        CHECK(render_exec_cmds(raw,16)==1);dvr_native_present(&p,2100);
        DvrCmdLease now=DVR_CMD_LEASE_INIT;if(!dvr_cmd_acquire_candidate(j,&now))_exit(1);
        seen=0;
        for(uint32_t i=0;i<now.current->event_count;i++) {
            const DvrCmdEvent *e=&now.current->events[i];if(e->location.kind!=DVR_CMD_OBSERVATION)continue;
            DvrCmdObservation o;memcpy(&o,now.current->bytes+e->offset,sizeof o);
            if(o.kind==DVR_CMD_OBS_AUTHORED_CALL){
                CHECK(o.u.authored.lifetime==(e->location.source==(uintptr_t)retained?first:a.lifetime));++seen;
            }
        }
        CHECK(seen==2);dvr_cmd_release(j,&now);dvr_cmd_release(j,&old);dvr_native_test_stop();
        if(g_failures==failures)printf("native authored CALL: exact cursor, palette, generation and rewrite/copy/tick negatives PASS\n");
        fflush(stdout);fflush(stderr);_exit(g_failures!=failures);
    }
    if(pid>0){int st=0;waitpid(pid,&st,0);CHECK(WIFEXITED(st)&&WEXITSTATUS(st)==0);}
}

/* Execute the actual raw marker path with a registered volume and a
 * separate actor wrapper. A live model's group must survive execution;
 * retiring the volume strips the whole relation, not the model identity. */
static void test_native_shadow_writer_identity(void){
    if(!g_h3d_on)return;
    pid_t pid=fork();CHECK(pid>=0);
    if(pid==0){
        int failures=g_failures;interp_set_enabled(0);
        render_set_target((uintptr_t)g_main,RFMT_RGBA8,(uintptr_t)g_depth,RDEPTH_D24S8,TOP_W,TOP_H);
        render_set_viewport(0,0,TOP_W,TOP_H);render_set_program_variant(RPROG_H3D_DEFAULT,0);render_set_texconfig(0,0);
        DvrCmdLimits limits={1024,262144,256,1u<<20};CHECK(dvr_native_test_begin(limits,1));
        DvrCmdWriterGroup g={.actor=0x1000,.handle=17,.primary=0x2000,.primary_node=0x3000,.shadow=0x4000,.volume=0x5000};
        interp_model_register(g.primary_node,g.primary);interp_model_register(g.volume,g.volume);
        g.primary_lifetime=interp_model_lifetime(g.primary_node,g.primary);
        g.shadow_lifetime=interp_model_lifetime(g.volume,g.volume);
        CHECK(dvr_cmd_writer_group_valid(&g)&&!interp_model_lifetime(g.volume,g.shadow));
        DvrCmdTransformWriter model={.lifetime=g.primary_lifetime,.owner=g.primary,.node=g.primary_node,
            .resource=0x6000,.kind=DVR_CMD_WRITER_MODEL,.base_register=25,.row_count=3,.group=g};
        DvrCmdTransformWriter volume={.lifetime=g.shadow_lifetime,.owner=g.volume,.node=g.volume,
            .resource=0x7000,.kind=DVR_CMD_WRITER_SHADOW,.base_register=25,.row_count=3,.group=g};
        DvrCmdAuthoredCall a={.lifetime=g.shadow_lifetime,.owner=g.volume,.node=g.volume,.mesh=0x8000,
            .resource=volume.resource,.kind=DVR_CMD_AUTHOR_SHADOW_VOLUME,.submesh=1,.submesh_key=0x9000,
            .blob=g_h3d_blob,.bytes=64,.first_register=25,.branch=DVR_CMD_BRANCH_OTHER_WORLD};
        ROp matrix={.type=ROP_VS_FLOAT,.unit=3,.u.vsf={.reg=25,.v={1,0,0,0,0,1,0,0,0,0,1,0}}};
        ROp call={.type=ROP_CALL,.u.call={.addr=a.blob,.size=a.bytes}};
        uint32_t *raw=(uint32_t*)(void*)(g_low+0x1800);
        CHECK(render_rec_transform_writer(raw,&matrix,&model)==raw+2);
        CHECK(render_rec_transform_writer(raw+2,&matrix,&volume)==raw+4);
        CHECK(render_rec_authored(raw+4,&call,&a)==raw+6);
        native_closure_command(raw,8,1);native_closure_command(raw+2,8,1);native_closure_command(raw+4,8,1);
        /* Wrong owner is not equivalent to the registered volume, even
         * if the matrix and original resource match exactly. */
        DvrCmdTransformWriter wrong=volume;wrong.owner=g.shadow;
        DvrCmdAuthoredCall wrong_call=a;wrong_call.owner=g.shadow;
        CHECK(!dvr_cmd_transform_writer_valid(&wrong)&&!dvr_native_author_arm(&wrong_call));
        render_rec_transform_writer(raw+8,&matrix,&wrong);render_rec_authored(raw+10,&call,&wrong_call);
        native_closure_command(raw+8,8,1);native_closure_command(raw+10,8,1);
        /* A separately authored volume without a proved actor association
         * is still a known original operation, but cannot admit a group. */
        DvrCmdTransformWriter independent=volume;independent.group=(DvrCmdWriterGroup){0};
        render_rec_transform_writer(raw+12,&matrix,&independent);
        native_closure_command(raw+12,8,1);
        interp_model_retire(g.volume);interp_model_register(g.volume,g.volume);
        CHECK(interp_model_lifetime(g.volume,g.volume)!=g.shadow_lifetime);
        native_closure_command(raw,8,1);native_closure_command(raw+2,8,1);native_closure_command(raw+4,8,1);
        DvrCmdPresent p={0};dvr_native_present(&p,1100);
        DvrCmdJournal *j=dvr_native_test_journal();DvrCmdLease l=DVR_CMD_LEASE_INIT;
        if(!dvr_cmd_acquire_candidate(j,&l))_exit(1);
        unsigned grouped=0,ungrouped=0,calls=0;
        for(uint32_t i=0;i<l.current->event_count;i++){
            const DvrCmdEvent *e=l.current->events+i;if(e->location.kind!=DVR_CMD_OBSERVATION)continue;
            DvrCmdObservation o;memcpy(&o,l.current->bytes+e->offset,sizeof o);
            if(o.kind==DVR_CMD_OBS_TRANSFORM_WRITER){
                DvrCmdTransformWriter *w=&o.u.transform_writer;
                CHECK(o.flags==DVR_CMD_OBS_EXECUTED&&dvr_cmd_transform_writer_valid(w));
                if(dvr_cmd_writer_group_empty(&w->group))++ungrouped;
                else{CHECK(dvr_cmd_writer_group_equal(&g,&w->group));++grouped;}
            }else if(o.kind==DVR_CMD_OBS_AUTHORED_CALL){CHECK(!memcmp(&a,&o.u.authored,sizeof a));++calls;}
        }
        CHECK(grouped==2&&ungrouped==2&&calls==1);
        dvr_cmd_release(j,&l);dvr_native_test_stop();
        if(g_failures==failures)puts("native shadow writer: construction identity, grouped and independent markers, wrapper alias and retirement negatives PASS");
        fflush(stdout);fflush(stderr);_exit(g_failures!=failures);
    }
    if(pid>0){int st=0;waitpid(pid,&st,0);CHECK(WIFEXITED(st)&&WEXITSTATUS(st)==0);}
}

/* Actual ordinary H3D extension, not a duplicate of the state-cache logic.
 * Model undefined array-backed generic values aggressively in this child. */
static void test_h3d_constant_shadow(void) {
    if (!g_h3d_on) return;
    pid_t pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        g_poison_canonical_arrays = 1;
        H3dAttr *col = &g_h3d_vtx->attr[1];
        const H3dAttr original = *col;
        col->fixed = 1; col->value[0] = .25f; col->value[3] = 1.f;
        render_set_target((uintptr_t)g_main, RFMT_RGBA8, (uintptr_t)g_depth, RDEPTH_D24S8, TOP_W, TOP_H);
        render_set_viewport(0, 0, TOP_W, TOP_H);
        render_set_program_variant(RPROG_H3D_DEFAULT, 0);
        render_set_texconfig(0, 0);
        unsigned d0 = g_draws, c0 = g_attrib_constant_calls;
        h3d_call();
        CHECK(g_draws == d0 + 1 && g_attrib_constant_calls - c0 == 11);
        CHECK(!memcmp(G.ga[3], col->value, sizeof col->value));
        uint64_t digest = g_last_dg;
        c0 = g_attrib_constant_calls;
        for (unsigned i = 0; i < 100; i++) {
            h3d_call();
            CHECK(g_last_dg == digest);
        }
        CHECK(g_draws == d0 + 101 && g_attrib_constant_calls == c0);
        /* Changed constant is applied once; restoring an array invalidates
         * its current-value shadow even if the driver overwrites it. */
        col->value[0] = .75f; h3d_call();
        CHECK(g_attrib_constant_calls == c0 + 1 && g_last_dg != digest);
        H3dAttr fixed = *col;
        *col = original; g_h3d_vtx->dirty = 1;
        h3d_call(); CHECK(G.ga[3][0] == -7.f);
        *col = fixed; g_h3d_vtx->dirty = 1;
        c0 = g_attrib_constant_calls; h3d_call();
        CHECK(g_attrib_constant_calls == c0 + 1 && !memcmp(G.ga[3], col->value, sizeof col->value));
        /* Interleave actual regular renderer draws with the H3D extension:
         * both use the same context-global generic attribute values. */
        render_set_program(RPROG_GR_DEFAULT);
        render_disable_attribs();
        render_set_attrib(0, g_pos, RATTR_FLOAT, 3, 12);
        render_set_attrib(3, g_col, RATTR_FLOAT, 4, 16);
        render_draw(RPRIM_TRIANGLES, 0, 3);
        CHECK(G.ga[3][0] == -7.f);
        c0 = g_attrib_constant_calls; h3d_call();
        CHECK(g_attrib_constant_calls == c0 + 1 && !memcmp(G.ga[3], col->value, sizeof col->value));
        static const float other[4] = {.1f, .2f, .3f, 1.f};
        render_set_program(RPROG_GR_DEFAULT);
        render_set_attrib_const(3, other);
        render_draw(RPRIM_TRIANGLES, 0, 3);
        CHECK(!memcmp(G.ga[3], other, sizeof other));
        c0 = g_attrib_constant_calls; h3d_call();
        CHECK(g_attrib_constant_calls == c0 + 1 && !memcmp(G.ga[3], col->value, sizeof col->value));
        /* Untracked external writers and frame boundaries force refreshes. */
        CHECK(render_draw_bind() == 1);
        mk_glVertexAttrib4f(3, -2.f, -2.f, -2.f, -2.f);
        render_draw_done();
        c0 = g_attrib_constant_calls; h3d_call();
        CHECK(g_attrib_constant_calls == c0 + 11 && !memcmp(G.ga[3], col->value, sizeof col->value));
        render_frame_end();
        mk_glVertexAttrib4f(3, -3.f, -3.f, -3.f, -3.f);
        c0 = g_attrib_constant_calls; h3d_call();
        CHECK(g_attrib_constant_calls == c0 + 11 && !memcmp(G.ga[3], col->value, sizeof col->value));
        CHECK(g_gl_error == 0);
        if (!g_failures) fprintf(stderr,"H3D constant shadow: 1100 repeated writes avoided, draw digests and invalidation PASS\n");
        _exit(g_failures ? 1 : 0);
    }
    if (pid < 0) return;
    int st = 0;
    CHECK(waitpid(pid, &st, 0) == pid);
    CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0);
}

/* A real marker submission containing ordinary decoded H3D blob calls.
 * The trailing non-marker words prevent an artificial chained segment. */
static void h3d_pair_submit(const uint32_t *blobs, unsigned n) {
    uint32_t *cmd = (uint32_t *)(void *)(g_low + 0x2000), *p = cmd;
    for (unsigned i = 0; i < n; i++) {
        ROp call = {0}; call.type = ROP_CALL;
        call.u.call.addr = blobs[i]; call.u.call.size = 64;
        p = render_rec(p, &call);
    }
    p[0] = p[1] = 0;
    CHECK(render_exec_cmds(cmd, (uint32_t)((p + 2 - cmd) * sizeof *p)) == (int)n);
}

static uint32_t h3d_pair_blob(unsigned off, H3dVtx *v, uintptr_t ix, unsigned flags) {
    ROp ops[2] = {0};
    ops[0].type = ROP_EXT; ops[0].u.ext.kind = H3D_VTX; ops[0].u.ext.ptr = (uintptr_t)v;
    ops[1].type = ROP_EXT; ops[1].u.ext.kind = H3D_DRAW; ops[1].flags = flags; ops[1].unit = 1;
    ops[1].u.ext.a = (uint32_t)ix; ops[1].u.ext.b = 6; ops[1].u.ext.c = RPRIM_TRIANGLES;
    uint32_t addr = (uint32_t)(uintptr_t)(g_low + off);
    h3d_blob_set(addr, 64, ops, 2);
    return addr;
}

static void test_h3d_pair_shadow(void) {
    if (!g_h3d_on) return;
    pid_t pid = fork(); CHECK(pid >= 0);
    if (pid == 0) {
        render_set_target((uintptr_t)g_main, RFMT_RGBA8, (uintptr_t)g_depth, RDEPTH_D24S8, TOP_W, TOP_H);
        render_set_viewport(0, 0, TOP_W, TOP_H);
        render_set_program_variant(RPROG_H3D_DEFAULT, 0); render_set_texconfig(0, 0);
        const uint32_t a = g_h3d_blob;
        const uintptr_t ix = (uintptr_t)(g_low + 0x400), ix2 = (uintptr_t)(g_low + 0x440);
        const uint16_t alt[6] = {1, 0, 2, 3, 1, 2};
        memcpy((void *)ix2, alt, sizeof alt);
        H3dVtx *v2 = h3d_vtx_new(); *v2 = *g_h3d_vtx;
        v2->vao = v2->vbo = 0; v2->verts = 0; v2->dirty = 1;
        v2->addr = (uint32_t)(uintptr_t)(g_low + 0x500);
        memcpy((void *)(uintptr_t)v2->addr, g_h3d_pos, 4 * 28);
        ((float *)(uintptr_t)v2->addr)[0] = .125f;
        const uint32_t b = h3d_pair_blob(0x1000, g_h3d_vtx, ix2, 1);
        const uint32_t c = h3d_pair_blob(0x1100, v2, ix2, 1);
        const uint32_t d = h3d_pair_blob(0x1200, v2, ix, 1);
        const uint32_t u = h3d_pair_blob(0x1300, g_h3d_vtx, ix, 3); /* untracked live extension */
        uint32_t mixed[] = {a,a,b,b,c,c,d,d,a,u,a,a};
        const unsigned nm = sizeof mixed / sizeof mixed[0];
        for (unsigned i = 0; i < nm; i++) h3d_pair_submit(&mixed[i], 1); /* warm resources */
        g_pair_draw_record = 1; g_pair_draw_count = 0;
        unsigned va = g_vao_binds, eb = g_ebo_binds;
        for (unsigned i = 0; i < nm; i++) h3d_pair_submit(&mixed[i], 1);
        CHECK(g_pair_draw_count == nm && g_vao_binds - va == nm && g_ebo_binds - eb == nm);
        PairDraw expected[12]; memcpy(expected, g_pair_draws, sizeof expected);
        CHECK(expected[0].vao == expected[2].vao && expected[0].ebo != expected[2].ebo);
        CHECK(expected[2].vao != expected[4].vao && expected[2].ebo == expected[4].ebo);
        CHECK(expected[0].digest != expected[2].digest && expected[2].digest != expected[4].digest);
        g_pair_draw_count = 0; va = g_vao_binds; eb = g_ebo_binds;
        h3d_pair_submit(mixed, nm);
        CHECK(g_pair_draw_count == nm && g_vao_binds - va == 5 && g_ebo_binds - eb == 7);
        for (unsigned i = 0; i < nm; i++) {
            CHECK(g_pair_draws[i].digest == expected[i].digest);
            CHECK(g_pair_draws[i].vao == expected[i].vao && g_pair_draws[i].ebo == expected[i].ebo);
        }
        uint32_t repeated[101]; for (unsigned i = 0; i < 101; i++) repeated[i] = a;
        g_pair_draw_count = 0; va = g_vao_binds; eb = g_ebo_binds;
        h3d_pair_submit(repeated, 101);
        CHECK(g_pair_draw_count == 101 && g_vao_binds - va == 1 && g_ebo_binds - eb == 1);
        for (unsigned i = 0; i < 101; i++) CHECK(g_pair_draws[i].digest == expected[0].digest);
        g_pair_draw_record = 0;
        /* An external caller can change BOTH a foreign VAO and the H3D VAO's
         * EBO between submissions. No binding belief survives the boundary. */
        GLuint foreign; mk_glGenVertexArrays(1, &foreign);
        for (unsigned boundary = 0; boundary < 4; boundary++) {
            if (boundary == 1) render_frame_end();
            if (boundary == 2) { CHECK(render_replay_begin()); CHECK(render_replay_end()); }
            if (boundary == 3) g_mock_context = 2; /* independent context binding state, same mock object names */
            mk_glBindVertexArray(expected[0].vao); mk_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
            mk_glBindVertexArray(foreign);
            va = g_vao_binds; eb = g_ebo_binds;
            h3d_pair_submit(repeated, 2);
            CHECK(g_vao_binds - va == 1 && g_ebo_binds - eb == 1);
            CHECK(G.vao == expected[0].vao && g_vao[G.vao].ebo == expected[0].ebo && g_last_dg == expected[0].digest);
        }
        g_mock_context = 1;
        /* An intervening canonical draw owns its own VAO, so H3D must bind
         * again even when its VAO and EBO names are the same as before. */
        ROp regular[4] = {0};
        regular[0].type = ROP_PROGRAM; regular[0].u.program.id = RPROG_GR_DEFAULT;
        regular[1].type = ROP_ATTRIB; regular[1].unit = 0;
        regular[1].u.attrib.ptr = (uintptr_t)g_pos; regular[1].u.attrib.type = RATTR_FLOAT;
        regular[1].u.attrib.count = 3; regular[1].u.attrib.stride = 12;
        regular[2].type = ROP_ATTRIB; regular[2].unit = 3;
        regular[2].u.attrib.ptr = (uintptr_t)g_col; regular[2].u.attrib.type = RATTR_FLOAT;
        regular[2].u.attrib.count = 4; regular[2].u.attrib.stride = 16;
        regular[3].type = ROP_DRAW; regular[3].u.draw.prim = RPRIM_TRIANGLES; regular[3].u.draw.count = 3;
        uint32_t plain = (uint32_t)(uintptr_t)(g_low + 0x1400);
        h3d_blob_set(plain, 64, regular, 4);
        uint32_t interleaved[] = {a, plain, a};
        /* The ordinary renderer may legitimately change shader state. Warm
         * the sequence, then compare against the same uncached submissions,
         * rather than assuming the first and third draws are identical. */
        for (unsigned i = 0; i < 3; i++) h3d_pair_submit(&interleaved[i], 1);
        g_pair_draw_record = 1; g_pair_draw_count = 0;
        for (unsigned i = 0; i < 3; i++) h3d_pair_submit(&interleaved[i], 1);
        CHECK(g_pair_draw_count == 3);
        PairDraw expected_plain[3]; memcpy(expected_plain, g_pair_draws, sizeof expected_plain);
        va = g_vao_binds; eb = g_ebo_binds;
        g_pair_draw_count = 0;
        h3d_pair_submit(interleaved, 3);
        CHECK(g_pair_draw_count == 3);
        for (unsigned i = 0; i < 3; i++) {
            CHECK(g_pair_draws[i].digest == expected_plain[i].digest);
            CHECK(g_pair_draws[i].vao == expected_plain[i].vao && g_pair_draws[i].ebo == expected_plain[i].ebo);
        }
        CHECK(g_pair_draws[0].vao != g_pair_draws[1].vao && g_pair_draws[0].vao == g_pair_draws[2].vao);
        CHECK(g_pair_draws[0].ebo == g_pair_draws[2].ebo && g_vao_binds - va == 3 && g_ebo_binds - eb == 2);
        CHECK(g_gl_error == 0 && g_core_violations == 0);
        if (!g_failures) fprintf(stderr, "H3D VAO/EBO shadow: 200 repeated binds avoided, changed identities, external/regular draws and submission/frame/replay/context resets PASS\n");
        _exit(g_failures ? 1 : 0);
    }
    if (pid < 0) return;
    int st = 0; CHECK(waitpid(pid, &st, 0) == pid); CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0);
}

/* The marker format is part of saved game memory; use the old formula as an
 * independent oracle, and feed the legacy serialized POOL format directly. */
extern uint32_t render_debug_pool_slot(uint32_t slot);
extern uint32_t render_debug_pool_collect(void);
extern uint64_t render_debug_pool_age_writes(void);
extern uint32_t render_debug_pool_capacity(void);
extern int dvr_tree_marker_texture_snapshot(uintptr_t, uint32_t, unsigned, uint32_t[3]);
static uint32_t pool_fixture_token(uint32_t slot, unsigned gen) {
    uint32_t check = ((slot * 2654435761u >> 28) ^ gen) & 15u;
    return (slot + 1) | (gen << 20) | (check << 28);
}
static uint8_t *pool_fixture_entry(uint8_t *p, unsigned gen, unsigned flags, const ROp *op, uint16_t len) {
    p[0] = (uint8_t)gen; p[1] = (uint8_t)flags; memcpy(p + 2, &len, 2);
    if (len) memcpy(p + 4, op, len);
    return p + 4 + len;
}
#define POOL_FIXTURE_LEN(member) (uint16_t)(offsetof(ROp, u) + sizeof(((ROp *)0)->u.member))
static unsigned g_pool_fixture_seen, g_pool_fixture_grow;
static uint32_t g_pool_fixture_last;
static void pool_fixture_op(const ROp *op) {
    CHECK(op->type == ROP_EXT && op->u.ext.kind == 0x1234);
    g_pool_fixture_seen++;
    g_pool_fixture_last = op->u.ext.a;
    if (g_pool_fixture_grow) {
        /* Execute from a copied ROp while the same recursive render lock
         * admits enough recordings to force a pool reallocation. */
        ROp before = *op, other = {0}; other.type = ROP_EXT; other.u.ext.kind = 0x1234;
        uint32_t capacity = render_debug_pool_capacity();
        g_pool_fixture_grow = 0;
        for (uint32_t i = 0; i <= capacity; i++) {
            other.u.ext.a = 0x80000000u + i;
            render_rec(NULL, &other);
        }
        CHECK(render_debug_pool_capacity() > capacity);
        CHECK(!memcmp(&before, op, sizeof before));
    }
}
static int pool_fixture_run(uint32_t token) {
    uint32_t *m = (uint32_t *)(void *)(g_low + 0x3000);
    m[0] = token; m[1] = RENDER_MARK;
    return render_exec_cmds(m, 8);
}
static void test_pool_hot_lookup(void) {
    if (!g_h3d_on) return;
    pid_t pid = fork(); CHECK(pid >= 0);
    if (pid == 0) {
        RenderExt ext = {.op = pool_fixture_op}; render_set_ext(&ext);
        ROp a = {0}, b = {0}, vp = {0}, tex = {0}, target = {0}, scissor = {0};
        a.type = b.type = ROP_EXT; a.u.ext.kind = b.u.ext.kind = 0x1234;
        a.u.ext.a = 111; b.u.ext.a = 222; a.u.ext.f[7] = 42.5f;
        vp.type = ROP_VIEWPORT; vp.u.rect.w = 240; vp.u.rect.h = 400;
        tex.type = ROP_TEXUNIT; tex.u.tex.addr = 0x34560000u;
        tex.u.tex.w = 8; tex.u.tex.h = 8; tex.u.tex.fmt = TEXFMT_RGBA8;
        target.type = ROP_TARGET; scissor.type = ROP_SCISSOR;
        uint8_t legacy[8 + 7 * (4 + sizeof(ROp))], *q = legacy;
        uint32_t slots = 7;
        memcpy(q, "POOL", 4); memcpy(q + 4, &slots, 4); q += 8;
        q = pool_fixture_entry(q, 255, 1, &a, POOL_FIXTURE_LEN(ext));
        q = pool_fixture_entry(q, 7, 3, &b, POOL_FIXTURE_LEN(ext));
        q = pool_fixture_entry(q, 1, 1, &vp, POOL_FIXTURE_LEN(rect));
        q = pool_fixture_entry(q, 42, 0, NULL, 0);
        q = pool_fixture_entry(q, 12, 1, &tex, POOL_FIXTURE_LEN(tex));
        q = pool_fixture_entry(q, 8, 1, &target, POOL_FIXTURE_LEN(target));
        q = pool_fixture_entry(q, 8, 1, &scissor, POOL_FIXTURE_LEN(rect));
        size_t size = (size_t)(q - legacy);
        CHECK(render_pool_import(legacy, size) == 0);
        void *exported = NULL;
        size_t got = render_pool_export(&exported);
        CHECK(got == size && exported && !memcmp(exported, legacy, size)); free(exported);
        CHECK(render_stats().ops_pooled == 6);
        uint32_t ta = pool_fixture_token(0, 255), tb = pool_fixture_token(1, 7), tt = pool_fixture_token(4, 12);
        uint32_t *m = (uint32_t *)(void *)(g_low + 0x3000), out[3];
        RTexAddrRepair repair = {.old_base = tex.u.tex.addr, .new_base = 0x34570000u,
                                .sheet_size = 256, .sheets = 1, .w = 8, .h = 8, .fmt = TEXFMT_RGBA8};
        CHECK(render_pool_repair_texaddrs(&repair, 1) == 1);
        tex.u.tex.addr = repair.new_base; render_rec(m, &tex);
        CHECK(m[0] == tt && m[1] == RENDER_MARK);
        CHECK(dvr_tree_marker_texture_snapshot((uintptr_t)m, 2, 0, out) == 1 && out[0] == repair.new_base);
        /* All first-frame records were imported/refreshed at the same frame.
         * On the next frame only one age update is needed for 202 hits. */
        render_frame_end();
        uint64_t writes = render_debug_pool_age_writes();
        for (unsigned i = 0; i < 101; i++) {
            CHECK(pool_fixture_run(ta) == 1 && g_pool_fixture_last == 111);
            CHECK(pool_fixture_run(tb) == 1 && g_pool_fixture_last == 222);
        }
        CHECK(g_pool_fixture_seen == 202 && render_debug_pool_age_writes() == writes + 1);
        CHECK(pool_fixture_run(ta ^ 0x10000000u) == 0);
        CHECK(pool_fixture_run(pool_fixture_token(0, 254)) == 0);
        CHECK(pool_fixture_run(0) == 0);
        CHECK(pool_fixture_run(42u << 20) == 0); /* dead generation, no slot bits */
        CHECK(pool_fixture_run(pool_fixture_token(3, 42)) == 0);
        CHECK(pool_fixture_run(pool_fixture_token(10000, 0)) == 0);
        CHECK(g_pool_fixture_seen == 202 && render_debug_pool_age_writes() == writes + 1);
        for (unsigned i = 0; i < 599; i++) render_frame_end();
        CHECK(render_debug_pool_collect() == 0); /* exact 600-frame boundary */
        m[0] = tt; m[1] = RENDER_MARK;
        CHECK(dvr_tree_marker_texture_snapshot((uintptr_t)m, 2, 0, out) == 1 && out[0] == repair.new_base);
        m[0] ^= 0x80000000u;
        CHECK(dvr_tree_marker_texture_snapshot((uintptr_t)m, 2, 0, out) == -1);
        render_frame_end();
        CHECK(render_debug_pool_collect() == 1); /* texture inspection did not refresh age */
        CHECK((render_debug_pool_slot(4) & 1) == 0 && (render_debug_pool_slot(4) >> 24) == 13);
        m[0] = tt; CHECK(dvr_tree_marker_texture_snapshot((uintptr_t)m, 2, 0, out) == -1);
        CHECK(render_debug_pool_slot(0) & 1); /* most recent execution was one frame later */
        render_frame_end();
        CHECK(render_debug_pool_collect() == 1);
        CHECK((render_debug_pool_slot(0) & 1) == 0 && (render_debug_pool_slot(0) >> 24) == 0);
        CHECK((render_debug_pool_slot(1) & 0x10001u) == 0x10001u);
        CHECK((render_debug_pool_slot(2) & 1) && (render_debug_pool_slot(5) & 1) && (render_debug_pool_slot(6) & 1));
        CHECK(render_stats().ops_pooled == 4);
        a.u.ext.a = 333; render_rec(m, &a);
        uint32_t reused = m[0]; CHECK(reused == pool_fixture_token(0, 0));
        CHECK(pool_fixture_run(ta) == 0);
        CHECK(pool_fixture_run(reused) == 1 && g_pool_fixture_last == 333);
        render_rec_pinned(m, &a); CHECK(m[0] == reused);
        render_frame_end(); writes = render_debug_pool_age_writes();
        CHECK(pool_fixture_run(reused) == 1 && render_debug_pool_age_writes() == writes);
        /* Dead slots, pin promotion and wrapped generation survive the same
         * byte-format import/export, including a failed import and recovery. */
        size = render_pool_export(&exported);
        CHECK(size > 8 && exported);
        CHECK(render_pool_import(exported, size - 1) == -1);
        CHECK(pool_fixture_run(reused) == 0 && pool_fixture_run(tb) == 0);
        CHECK(render_pool_import(exported, size) == 0);
        void *again = NULL; got = render_pool_export(&again);
        CHECK(got == size && again && !memcmp(again, exported, size)); free(again); free(exported);
        CHECK(pool_fixture_run(reused) == 1 && pool_fixture_run(tb) == 1 && pool_fixture_run(ta) == 0);
        /* A nested CALL must still copy the operation before running it. */
        uint32_t *inner = (uint32_t *)(void *)(g_low + 0x4000);
        inner[0] = reused; inner[1] = RENDER_MARK;
        ROp call = {0}; call.type = ROP_CALL; call.u.call.addr = (uintptr_t)inner; call.u.call.size = 8;
        render_rec(m, &call); m[2] = m[3] = 0;
        g_pool_fixture_grow = 1;
        CHECK(render_exec_cmds(m, 16) == 1 && !g_pool_fixture_grow && g_pool_fixture_last == 333);
        CHECK(pool_fixture_run(reused) == 1 && pool_fixture_run(ta) == 0);
        if (!g_failures) fprintf(stderr, "Pool hot lookup: exact legacy tokens and POOL bytes; 201 age writes avoided; stale/corrupt, repair, GC boundary, generation wrap, nested realloc PASS\n");
        _exit(g_failures ? 1 : 0);
    }
    if (pid < 0) return;
    int status = 0; CHECK(waitpid(pid, &status, 0) == pid); CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}
#undef POOL_FIXTURE_LEN

typedef struct { float vsf[RENDER_VS_FLOATS * 4]; uint32_t vsb; } FixtureVsf;
static void test_capture_tail32(void) {
    pid_t pid = fork(); CHECK(pid >= 0);
    if (pid == 0) {
        FixtureVsf v;
        _Static_assert(sizeof(FixtureVsf) == sizeof v.vsf + 4, "legacy VSF record layout");
        uint8_t *expected = NULL;
        size_t expected_len = 0, expected_base = 0;
        uint32_t expected_off[160] = {0};
        /* Compare the complete arena record stream, including headers,
         * padding and offsets, through multiple reallocations. */
        for (unsigned mode = 0; mode < 2; mode++) {
            memset(&v, 0, sizeof v);
            for (unsigned i = 0; i < RENDER_VS_FLOATS * 4; i++) {
                uint32_t bits = 0x3f800000u + i * 137u;
                memcpy(&v.vsf[i], &bits, 4);
            }
            interp_submission_begin(900 + mode);
            size_t base = 0, end = 0;
            CHECK(interp_cap_arena_stamp(&base) != 0);
            uint32_t prev = 0;
            for (unsigned i = 0; i < 160; i++) {
                unsigned phase = i & 3u;
                if (phase == 1) v.vsb = i ^ 0x8000u; /* tail only */
                if (phase == 2) {
                    /* Include bitwise float distinctions, not float equality. */
                    uint32_t bits = (i & 4) ? 0x80000000u : 0x7fc00000u + i;
                    memcpy(&v.vsf[RENDER_VS_FLOATS * 4 - 1], &bits, 4);
                }
                uint32_t off = mode ? interp_cap_block_tail32(INTERP_BLK_VSF, v.vsf, sizeof v.vsf, v.vsb) :
                                      interp_cap_block(INTERP_BLK_VSF, &v, sizeof v);
                CHECK(off && !(off & 7));
                if (!off) _exit(1);
                CHECK(!memcmp(interp_cap_arena() + off, &v, sizeof v));
                CHECK(!memcmp(interp_cap_arena() + off + sizeof v, "\0\0\0\0", 4));
                if (i && (phase == 0 || phase == 3)) CHECK(off == prev);
                if (i && (phase == 1 || phase == 2)) CHECK(off != prev);
                if (!mode) expected_off[i] = off;
                else CHECK(expected_off[i] == off);
                prev = off;
            }
            /* Opposite APIs must find the same previous block. A different
             * block kind and odd prefix alignment use independent records. */
            CHECK(interp_cap_block(INTERP_BLK_VSF, &v, sizeof v) == prev);
            CHECK(interp_cap_block_tail32(INTERP_BLK_VSF, v.vsf, sizeof v.vsf, v.vsb) == prev);
            uint8_t odd[11] = {1,2,3,4,5,6,7}; uint32_t tail = 0x89abcdefu;
            memcpy(odd + 7, &tail, 4);
            uint32_t o = mode ? interp_cap_block_tail32(INTERP_BLK_STATE, odd, 7, tail) :
                                interp_cap_block(INTERP_BLK_STATE, odd, sizeof odd);
            CHECK(o && !(o & 7) && !memcmp(interp_cap_arena() + o, odd, sizeof odd));
            CHECK(o != prev && interp_cap_block(INTERP_BLK_STATE, odd, sizeof odd) == o);
            CHECK(interp_cap_arena_stamp(&end) != 0 && end > base && end - base > 65536);
            if (!mode) {
                expected_base = base; expected_len = end - base;
                expected = malloc(expected_len); if (!expected) abort();
                memcpy(expected, interp_cap_arena() + base, expected_len);
            } else CHECK(base == expected_base && end - base == expected_len &&
                         !memcmp(expected, interp_cap_arena() + base, expected_len));
            interp_submission_abort();
        }
        free(expected);
        /* An exact production draw must publish the same legacy block, not
         * merely a unit-test helper. The canonical register state changes
         * on both sides of the split and all three draws are replayed. */
        render_display_register(g_disp_top, sizeof g_disp_top, TOP_W, TOP_H, RFMT_RGBA8);
        interp_submission_begin(902);
        render_fill(g_main, sizeof g_main, 0x101020FFu, 32);
        render_set_target((uintptr_t)g_main, RFMT_RGBA8, 0, 0, TOP_W, TOP_H);
        render_set_viewport(0, 0, TOP_W, TOP_H);
        render_set_program(RPROG_GR_DEFAULT); render_set_texconfig(0, 0);
        render_frag_state()->color_mask = 15; render_frag_dirty();
        render_disable_attribs();
        render_set_attrib(0, g_pos, RATTR_FLOAT, 3, 12);
        render_set_attrib(1, g_col, RATTR_FLOAT, 4, 16);
        for (unsigned i = 0; i < RENDER_VS_FLOATS * 4; i++) v.vsf[i] = (float)i / 128.f;
        v.vsb = 0x8001u;
        uint32_t first = 0, last = 0;
        FixtureVsf first_bytes = v;
        for (unsigned i = 0; i < 3; i++) {
            if (i == 1) v.vsb ^= 0x80u;
            if (i == 2) v.vsf[RENDER_VS_FLOATS * 4 - 1] += 1.f;
            render_set_vs_float(0, v.vsf, RENDER_VS_FLOATS);
            render_set_vs_bool((uint16_t)v.vsb);
            render_draw(RPRIM_STRIP, 0, 4);
            size_t before = 0, after = 0;
            CHECK(interp_cap_arena_stamp(&before) != 0);
            uint32_t o = interp_cap_block(INTERP_BLK_VSF, &v, sizeof v);
            CHECK(o && interp_cap_arena_stamp(&after) != 0 && before == after);
            if (!i) first = o;
            else CHECK(o != last);
            last = o;
        }
        CHECK(first && !memcmp(interp_cap_arena() + first, &first_bytes, sizeof first_bytes));
        render_transfer(g_main, TOP_W, TOP_H, RFMT_RGBA8, g_disp_top, TOP_W, TOP_H, RFMT_RGBA8, 0, 0);
        CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 1);
        InterpFrameInfo info;
        CHECK(interp_debug_frame_info(0, &info) && info.kept_draws == 3);
        InterpFallback why;
        CHECK(interp_replay_frame(1.f, TOP_W, TOP_H, &why) == INTERP_REPLAYED && why == INTERP_FB_NONE);
        /* The output texture has an additional scan-out transform. Compare
         * the replay-owned display attachment to its canonical counterpart. */
        CHECK(render_replay_disp_tex(0) != 0 &&
              tex_content(render_replay_disp_tex(0)) == tex_content(render_debug_display_tex((uintptr_t)g_disp_top, NULL)));
        /* Capacity checks reject before reading the supplied source. Test
         * both an oversized prefix and a size whose record exceeds the
         * actual remaining arena budget, not just arithmetic overflow. */
        const char *e = getenv("ALBW_INTERP_ARENA_MB");
        long mb = e ? atol(e) : 0; if (mb < 4 || mb > 1024) mb = 64;
        const size_t bad[2] = {SIZE_MAX, ((size_t)mb << 20) - 4};
        for (unsigned i = 0; i < 2; i++) {
            interp_submission_begin(903 + i);
            CHECK(interp_cap_block_tail32(INTERP_BLK_VSF, &v, bad[i], 0) == 0);
            CHECK(!interp_capturing());
            CHECK(interp_cap_block_tail32(INTERP_BLK_VSF, v.vsf, sizeof v.vsf, 0) == 0);
            CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 0);
            CHECK(interp_debug_frame_info(0, &info) && info.why == INTERP_FB_OVERFLOW);
        }
        if (!g_failures) fprintf(stderr, "Capture tail32: identical arena bytes and offsets, 160 packets, growth, dedup, actual draw/replay and capacity gates PASS\n");
        _exit(g_failures ? 1 : 0);
    }
    if (pid < 0) return;
    int status = 0; CHECK(waitpid(pid, &status, 0) == pid); CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

/* A complete record must have the exact former packet=*d; packet.temporal=...
 * bytes, independent of later changes to the caller and arena reallocations.
 * The ordinary and temporal replay tests below exercise the same production
 * capture hook with real renderer-produced packets. */
static void test_capture_draw_packet(void) {
    pid_t pid = fork(); CHECK(pid >= 0);
    if (pid == 0) {
        enum { N = 240 };
        InterpDraw *expected = calloc(N, sizeof *expected);
        size_t *offs = calloc(N, sizeof *offs);
        if (!expected || !offs) abort();
        DvrTemporalTag tag;
        memset(&tag, 0, sizeof tag);
        tag.owner=123; tag.mesh=456; tag.material=789; tag.kind=1; tag.frame=999;
        tag.xyz[0]=1.25f; tag.xyz[1]=-0.f; tag.xyz[2]=-2.5f;
        tag.lifetime=UINT64_C(0x123456789abcdef); tag.proof=13; tag.command_proven=1;
        const uintptr_t marker = 0x11223340u;
        const uint32_t token = 0x13579bdfu;
        interp_temporal_set_probe(1000);
        interp_temporal_record_begin(&tag);
        interp_temporal_record_marker(marker, token);
        interp_temporal_record_end();
        for (unsigned mode = 0; mode < 2; ++mode) {
            interp_submission_begin(910 + mode);
            if (mode) interp_temporal_capture_begin(tag.frame, 25);
            InterpSurfDesc c = {.key=1,.addr=100,.w=20,.h=20,.ph=20,.scale=1};
            InterpSurfDesc d = {.key=2,.addr=200,.w=20,.h=20,.ph=20,.scale=1,.depth=1};
            int sc = interp_cap_surface(&c), sd = interp_cap_surface(&d);
            CHECK(sc >= 0 && sd >= 0 && sc != sd);
            size_t base=0, end=0;
            CHECK(interp_cap_arena_stamp(&base) != 0);
            for (unsigned i = 0; i < N; ++i) {
                InterpDraw packet;
                memset(&packet, 0, sizeof packet);
                packet.kind=INTERP_DRAW_EXT; packet.surf_c=sc; packet.surf_d=sd;
                packet.rw=INTERP_RW_C_WRITE|INTERP_RW_D_WRITE|INTERP_RW_D_READ;
                packet.count=3+i; packet.index_generation=UINT64_C(0xdeadbeef0000)+i;
                packet.attr[0].count=3; packet.attr[0].k[0]=(float)i;
                packet.unit[0].mode=INTERP_UNIT_TEX2D; packet.unit[0].tex=42;
                packet.temporal.owner=0xffffffffu; /* must be overwritten */
                InterpDraw before=packet;
                bool tagged = mode && (i % 3 == 0);
                DvrTemporalTag saved = {0};
                if (mode) saved=interp_temporal_marker_enter(marker,tagged?token:token+1);
                expected[i]=packet;
                expected[i].temporal=tagged?tag:(DvrTemporalTag){0};
                size_t at=0;
                CHECK(interp_cap_arena_stamp(&at) != 0);
                offs[i]=((at+7)&~(size_t)7)+8;
                interp_cap_draw(&packet);
                CHECK(!memcmp(&packet,&before,sizeof packet));
                if (mode) interp_temporal_marker_leave(saved);
                memset(&packet,0xa5,sizeof packet);
                CHECK(interp_cap_arena_stamp(&end) != 0);
                CHECK(end==offs[i]+((sizeof packet+7)&~(size_t)7));
                if (!interp_cap_arena() || end < offs[i]+sizeof packet) _exit(1);
                CHECK(!memcmp(interp_cap_arena()+offs[i],&expected[i],sizeof packet));
            }
            CHECK(end-base>65536);
            for (unsigned i = 0; i < N; ++i) {
                const uint8_t *p=interp_cap_arena()+offs[i];
                CHECK(!memcmp(p,&expected[i],sizeof expected[i]));
                for (size_t k=sizeof expected[i]; k<((sizeof expected[i]+7)&~(size_t)7); ++k) CHECK(!p[k]);
            }
            interp_submission_abort();
        }
        interp_temporal_set_probe(0);
        free(expected);free(offs);
        if (!g_failures) fprintf(stderr,"Capture draw packet: 480 exact legacy packets, tag/miss/untagged, immutable caller and arena growth PASS\n");
        _exit(g_failures?1:0);
    }
    if (pid<0) return;
    int status=0; CHECK(waitpid(pid,&status,0)==pid); CHECK(WIFEXITED(status)&&WEXITSTATUS(status)==0);
}

static RTexUnit tex_unit(const void *addr, int w, int h) {
    RTexUnit u;
    memset(&u, 0, sizeof u);
    u.addr = (uintptr_t)addr;
    u.w = (uint16_t)w;
    u.h = (uint16_t)h;
    u.min = 3;
    u.mag = 1;
    return u;
}
static void geometry(void) {
    render_disable_attribs();
    render_set_attrib(0, g_pos, RATTR_FLOAT, 3, 12);
    render_set_attrib(1, g_col, RATTR_FLOAT, 4, 16);
    render_set_attrib(2, g_uv, RATTR_FLOAT, 2, 8);
}

/* one game frame. flags: 1 = the main pass starts without clearing (reads the previous frame's attachments) */
static void game_frame(int flags) {
    /* bottom screen (pruned from the top output's closure) */
    render_fill(g_bot, sizeof g_bot, 0x203040FFu, 32);
    render_set_target((uintptr_t)g_bot, RFMT_RGBA8, 0, 0, TOP_W, 320);
    render_set_viewport(0, 0, TOP_W, 320);
    render_set_program(RPROG_GR_DEFAULT);
    render_set_texconfig(0, 0);
    geometry();
    render_draw(RPRIM_STRIP, 0, 4);
    render_transfer(g_bot, TOP_W, 320, RFMT_RGBA8, g_disp_bot, TOP_W, 320, RFMT_RGBA8, 0, 0);

    /* render-to-texture pass sampling a CPU texture */
    render_fill(g_rtt, sizeof g_rtt, 0x000000FFu, 32);
    render_set_target((uintptr_t)g_rtt, RFMT_RGBA8, 0, 0, 64, 64);
    render_set_viewport(0, 0, 64, 64);
    render_set_program(RPROG_GR_DEFAULT);
    RTexUnit u1 = tex_unit(g_tex1, 16, 16);
    render_set_texunit(0, &u1);
    render_set_texconfig(1, 0);
    geometry();
    render_draw_indexed(RPRIM_TRIANGLES, g_idx, 1, 6);

    /* main pass: fog, fragment lighting, the render-to-texture result and a second CPU texture */
    if (!(flags & 1)) {
        render_fill(g_main, sizeof g_main, 0x101010FFu, 32);
        render_fill(g_depth, sizeof g_depth, 0x00FFFFFFu, 32);
    }
    render_set_target((uintptr_t)g_main, RFMT_RGBA8, (uintptr_t)g_depth, RDEPTH_D24S8, TOP_W, TOP_H);
    render_set_viewport(0, 0, TOP_W, TOP_H);
    RFragState *f = render_frag_state();
    f->depth_test = 1; f->depth_func = 4; f->depth_write = 1; f->blend_enable = 1;
    render_frag_dirty();
    ROp fog;
    memset(&fog, 0, sizeof fog);
    fog.type = ROP_FOG;
    fog.u.fog.mode = 5;
    fog.u.fog.rgb[0] = 200; fog.u.fog.rgb[1] = 40;
    fog.u.fog.key = 0x51515151u;
    render_exec_op(&fog);
    render_set_program_variant(RPROG_H3D_DEFAULT, 0);   /* the real render/h3d.c extension (h3d_init) */
    FLEnv env;
    memset(&env, 0, sizeof env);
    env.enable = 1; env.nlights = 1; env.ambient[0] = 30;
    ROp fl = fraglight_op(FL_ENV, &env, sizeof env);
    render_exec_op(&fl);
    FLLutBind lb = {0, {0}, fraglight_lut_find(0x7777)};
    ROp flb = fraglight_op(FL_LUT, &lb, sizeof lb);
    render_exec_op(&flb);
    RTev tev;
    memset(&tev, 0, sizeof tev);
    for (int i = 0; i < 6; i++) { tev.stage[i].src_rgb[0] = i ? 15 : 1; tev.stage[i].src_a[0] = i ? 15 : 0; tev.stage[i].scale_rgb = 1; tev.stage[i].scale_a = 1; }
    render_set_tev(&tev);
    RTexUnit ur = tex_unit(g_rtt, 64, 64);
    render_set_texunit(0, &ur);
    RTexUnit u2 = tex_unit(g_tex2, 32, 32);
    render_set_texunit(1, &u2);
    render_set_texconfig(3, 0);
    float c[4] = {0.5f, 0.25f, 0.125f, 1.0f};
    render_set_vs_float(10, c, 1);
    geometry();
    render_draw(RPRIM_STRIP, 0, 4);
    float c2[4] = {0.75f, 0.5f, 0.25f, 1.0f};   /* uniforms differ between the draws */
    render_set_vs_float(10, c2, 1);
    render_draw_indexed(RPRIM_TRIANGLES, g_idx, 1, 6);
    render_set_program(RPROG_GR_DEFAULT);
    render_set_texconfig(0, 0);
    render_draw(RPRIM_TRIANGLES, 1, 3);
    h3d_call();   /* a model mesh: decoded blob CALL -> H3D_VTX + H3D_DRAW through render/h3d.c */
    fog.u.fog.mode = 0;
    render_exec_op(&fog);
    f = render_frag_state();
    f->blend_enable = 0;
    render_frag_dirty();

    /* the top screen's transfer (post-clear of the copied rows included) */
    render_transfer(g_main, TOP_W, TOP_H, RFMT_RGBA8, g_disp_top, TOP_W, TOP_H, RFMT_RGBA8, 0, 0);
}

static int captured_frame(uint32_t id, int flags) {
    interp_submission_begin(id);
    game_frame(flags);
    return interp_submission_seal((uintptr_t)g_disp_top);
}

/* ================================================================== snapshots */

static uint64_t canonical_textures_hash(void) {   /* every texture B did not create */
    uint64_t h = 1;
    for (GLuint t = 1; t < g_next_id; t++)
        if (g_tex[t].alive && !g_tex[t].replay) h = h_mix(h_mix(h, t), tex_content(t));
    return h;
}
typedef struct {
    size_t vbo_off, ibo_off;
    RStats st;
    uint64_t pend, sgen, cgen;
} Canon;
static void canon_get(Canon *c) {
    memset(c, 0, sizeof *c);
    render_debug_stream_offsets(&c->vbo_off, &c->ibo_off);
    c->st = render_debug_stats();
    c->pend = render_debug_pending_fills_hash();
    render_debug_spec_gens(&c->sgen, &c->cgen);
}
static uint64_t frame_result_hash(void) {
    uint64_t h = 3;
    h = h_mix(h, tex_content(render_debug_display_tex((uintptr_t)g_disp_top, NULL)));
    h = h_mix(h, tex_content(render_debug_display_tex((uintptr_t)g_disp_bot, NULL)));
    unsigned t = 0;
    render_debug_surface_fbo((uintptr_t)g_main, 0, &t); h = h_mix(h, tex_content(t));
    render_debug_surface_fbo((uintptr_t)g_depth, 1, &t); h = h_mix(h, tex_content(t));
    render_debug_surface_fbo((uintptr_t)g_rtt, 0, &t); h = h_mix(h, tex_content(t));
    render_debug_surface_fbo((uintptr_t)g_bot, 0, &t); h = h_mix(h, tex_content(t));
    return h;
}

/* ================================================================== B */

static int g_hook_calls, g_hook_bump_at = -1, g_hook_cfg;
static void *bump_thread(void *arg) {
    if (arg) interp_notify_cfg_change(); else interp_notify_inval();
    return NULL;
}
static void bump_from_thread(int cfg) {
    pthread_t th;
    pthread_create(&th, NULL, bump_thread, cfg ? (void *)1 : NULL);
    pthread_join(th, NULL);
}
static void node_hook(int node) {
    U(node);
    if (g_hook_calls++ == g_hook_bump_at) bump_from_thread(g_hook_cfg);
}
/* no replay-made object is bound anywhere in the GL context */
static int no_replay_bound(void) {
    for (int u = 0; u < 8; u++)
        if ((G.t2d[u] && g_tex[G.t2d[u]].replay) || (G.tcube[u] && g_tex[G.tcube[u]].replay)) return 0;
    if ((G.draw_fbo && g_fbo[G.draw_fbo].replay) || (G.read_fbo && g_fbo[G.read_fbo].replay)) return 0;
    return 1;
}
static int g_b_out_w = 400, g_b_out_h = 240;   /* the replay's scan-out size */
static InterpStatus run_b(InterpFallback *why) {
    g_live_writes = g_replay_writes = g_b_draws = 0;
    g_hook_calls = 0;
    g_live_param_writes = 0;
    GLuint samp0[8];
    memcpy(samp0, G.samp, sizeof samp0);
    float ga0[16][4];
    memcpy(ga0, G.ga, sizeof ga0);
    uint64_t vao0 = vao_hash();
    InterpStatus s = interp_replay_frame(1.0f, g_b_out_w, g_b_out_h, why);
    /* the generic attribute values (context state) and every VAO the replay did not create: exactly as found */
    CHECK(!memcmp(ga0, G.ga, sizeof ga0));
    CHECK(vao_hash() == vao0);
    CHECK(g_live_param_writes == 0);   /* the replay never writes a parameter of an object canonical uses */
    /* nor changes a unit's sampler binding: each is put back exactly (canonical binds none; a foreign one stays) */
    for (int u = 0; u < 8; u++) CHECK(G.samp[u] == samp0[u]);
    return s;
}

/* the replay falls back, or reproduces exactly what canonical scanned out (invariant 1) */
static uint64_t top_now(void) { return tex_content(render_debug_display_tex((uintptr_t)g_disp_top, NULL)); }
static InterpStatus replay_exact_at(uint64_t top, InterpFallback *why, int line) {
    InterpStatus s = run_b(why);
    if (s == INTERP_REPLAYED && tex_content(render_replay_disp_tex(0)) != top) {
        fprintf(stderr, "FAIL %s:%d: replayed output differs from canonical\n", __FILE__, line);
        g_failures++;
    }
    return s;
}
#define replay_exact(top, why) replay_exact_at((top), (why), __LINE__)

/* ================================================================== tests */

static void test_sandbox_and_exactness(void) {
    /* warm-up frame: creates every surface and program (not captured) */
    game_frame(0);
    render_frame_end();

    unsigned cw0 = g_copy_write_specs;
    CHECK(captured_frame(1, 0) == 1);
    /* the seal's staging vertex / index upload goes through GL_COPY_WRITE_BUFFER: binding
       GL_ELEMENT_ARRAY_BUFFER would modify whichever VAO is bound (or fail with VAO 0 on core) */
    CHECK(g_copy_write_specs >= cw0 + 2);
    InterpFrameInfo fi;
    CHECK(interp_debug_frame_info(0, &fi) && fi.sealed && fi.eligible);
    /* the frame's H3D model draw was captured and is in the top output's closure (a rejected H3D capture makes
       the whole frame ineligible: the eligibility above already depends on it) */
    if (g_h3d_on) CHECK(fi.ext_draws > 0 && fi.kept_ext_draws == fi.ext_draws);
    uint64_t top_canon = tex_content(render_debug_display_tex((uintptr_t)g_disp_top, NULL));
    uint64_t canon_before = canonical_textures_hash();
    unsigned fog_canon = render_debug_fog_tex(0), fl_canon = fraglight_debug_tex(0);
    uint64_t fog_c0 = tex_content(fog_canon), fl_c0 = tex_content(fl_canon);
    Canon c0, c1;
    canon_get(&c0);
    GLuint prog_before = G.prog;

    InterpFallback why = INTERP_FB_COUNT;
    interp_debug_set_node_hook(node_hook);
    GState gs0, gs1;
    gstate_get(&gs0);
    CHECK(run_b(&why) == INTERP_REPLAYED);
    CHECK(why == INTERP_FB_NONE);
    /* the physical GL state is exactly the canonical one again (bindings of every unit, framebuffers, VAO, program,
       fixed-function state): nothing B bound stays bound */
    gstate_get(&gs1);
    CHECK(gstate_eq(&gs0, &gs1));
    CHECK(no_replay_bound());

    /* every kept H3D draw was replayed (from the frame's own staging) */
    if (g_h3d_on) CHECK(interp_debug_frame_info(0, &fi) && fi.replayed_ext_draws == fi.kept_ext_draws && fi.replayed_ext_draws > 0);
    /* 1. live attachments never writable in B; twins used, and exact */
    CHECK(g_live_writes == 0);
    CHECK(g_replay_writes > 0);
    CHECK(g_b_draws > 0);
    unsigned twin_top = render_replay_disp_tex(0);
    CHECK(twin_top != 0 && twin_top != render_debug_display_tex((uintptr_t)g_disp_top, NULL));
    CHECK(g_tex[twin_top].replay);
    CHECK(tex_content(twin_top) == top_canon);
    /* every replayed attachment ends as its canonical surface did, except the main colour buffer: the top
       transfer's post-clear is its own CLEAR node, and nothing in the frame reads g_main after it, so the
       closure prunes it - the twin holds what was scanned out */
    {
        unsigned ct = 0;
        CHECK(render_debug_twin_tex((uintptr_t)g_main, 0) != 0 && tex_content(render_debug_twin_tex((uintptr_t)g_main, 0)) == top_canon);
        render_debug_surface_fbo((uintptr_t)g_main, 0, &ct);
        CHECK(tex_content(ct) != top_canon);   /* canonical g_main was cleared */
        render_debug_surface_fbo((uintptr_t)g_depth, 1, &ct);
        CHECK(render_debug_twin_tex((uintptr_t)g_depth, 1) != 0 && tex_content(render_debug_twin_tex((uintptr_t)g_depth, 1)) == tex_content(ct));
        render_debug_surface_fbo((uintptr_t)g_rtt, 0, &ct);
        CHECK(render_debug_twin_tex((uintptr_t)g_rtt, 0) != 0 && tex_content(render_debug_twin_tex((uintptr_t)g_rtt, 0)) == tex_content(ct));
        CHECK(render_debug_twin_tex((uintptr_t)g_bot, 0) == 0);   /* pruned: never made */
    }

    /* 2. dedicated LUTs + presentation target; canonical textures untouched */
    CHECK(render_debug_fog_tex(1) != 0 && render_debug_fog_tex(1) != fog_canon && g_tex[render_debug_fog_tex(1)].replay);
    CHECK(fraglight_debug_tex(1) != 0 && fraglight_debug_tex(1) != fl_canon && g_tex[fraglight_debug_tex(1)].replay);
    CHECK(tex_content(fog_canon) == fog_c0 && tex_content(fl_canon) == fl_c0);
    CHECK(tex_content(render_debug_fog_tex(1)) == fog_c0);   /* the same LUT, in its own object */
    CHECK(interp_replay_output_tex() == render_replay_screen_tex(0) && interp_replay_output_tex() != 0);
    CHECK(g_tex[interp_replay_output_tex()].replay);
    CHECK(canonical_textures_hash() == canon_before);

    /* 3. canonical bookkeeping unperturbed */
    canon_get(&c1);
    CHECK(c1.vbo_off == c0.vbo_off && c1.ibo_off == c0.ibo_off);
    CHECK(!memcmp(&c1.st, &c0.st, sizeof c1.st));
    CHECK(c1.pend == c0.pend);
    CHECK(c1.sgen == c0.sgen && c1.cgen == c0.cgen);
    U(prog_before);

    /* 4. closure: the bottom pass is pruned, every kept node replayed */
    CHECK(fi.kept < fi.nodes);
    CHECK(fi.kept_draws < fi.draws);
    CHECK(g_hook_calls == (int)fi.kept);
    interp_debug_set_node_hook(NULL);
}

/* 3 (second half): C after B == C without B */
typedef struct { uint64_t result, trace; Canon canon; unsigned draws; int ok; } CResult;
/* end: render_frame_end between B (or its absence) and C; without it C's first command follows the replay
   directly and must not inherit any of B's GL state (programs, bindings, FBOs, VAOs, uniforms) */
static void run_c_child(int with_b, int end, CResult *out) {
    g_failures = 0;
    CHECK(captured_frame(10, 0) == 1);
    if (with_b) {
        InterpFallback why;
        CHECK(run_b(&why) == INTERP_REPLAYED);
        CHECK(g_live_writes == 0);
    }
    if (end) render_frame_end();
    g_draw_trace = 0;
    unsigned d0 = g_draws;
    /* C: a changed vertex colour and texture bytes (the retained frame's texture is forked) */
    g_col[0] = 0.25f;
    g_tex1[5] ^= 0x5A;
    render_mem_written(g_tex1, sizeof g_tex1);
    CHECK(captured_frame(11, 0) == 1);
    render_frame_end();
    out->result = frame_result_hash();
    out->trace = g_draw_trace;
    out->draws = g_draws - d0;
    canon_get(&out->canon);
    out->ok = g_failures == 0;
}
static void test_c_identical_without_b(void) {
    CResult *res = mmap(NULL, 4 * sizeof(CResult), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    CHECK(res != MAP_FAILED);
    if (res == MAP_FAILED) return;
    memset(res, 0, 4 * sizeof *res);
    for (int k = 0; k < 4; k++) {   /* bit 0: with B; bit 1: no render_frame_end before C */
        fflush(stdout); fflush(stderr);
        pid_t pid = fork();
        if (pid == 0) { run_c_child(k & 1, !(k & 2), &res[k]); fflush(stdout); fflush(stderr); _exit(0); }
        int st = 0;
        waitpid(pid, &st, 0);
        CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0);
    }
    for (int k = 0; k < 4; k += 2) {
        const CResult *a = &res[k], *b = &res[k + 1];
        CHECK(a->ok && b->ok);
        CHECK(a->draws > 0 && a->draws == b->draws);
        CHECK(a->trace == b->trace);
        CHECK(a->result == b->result);
        CHECK(a->canon.vbo_off == b->canon.vbo_off && a->canon.ibo_off == b->canon.ibo_off);
        CHECK(!memcmp(&a->canon.st, &b->canon.st, sizeof a->canon.st));
        CHECK(a->canon.pend == b->canon.pend);
        CHECK(a->canon.sgen == b->canon.sgen && a->canon.cgen == b->canon.cgen);
    }
    munmap(res, 4 * sizeof(CResult));
}

/* 4 (second half): reads of attachments from before the capture */
static void test_uncaptured_dependencies(void) {
    InterpFrameInfo fi;
    interp_debug_set_seeding(0);
    CHECK(captured_frame(20, 1) == 0);
    CHECK(interp_debug_frame_info(0, &fi) && !fi.eligible && fi.why == INTERP_FB_UNCAPTURED_DEP);
    InterpFallback why;
    CHECK(run_b(&why) == INTERP_CANONICAL && why == INTERP_FB_UNCAPTURED_DEP);
    CHECK(interp_replay_output_tex() == 0);
    render_frame_end();

    interp_debug_set_seeding(1);
    CHECK(captured_frame(21, 1) == 1);
    CHECK(interp_debug_frame_info(0, &fi) && fi.eligible && fi.seeds_needed > 0);
    uint64_t top = tex_content(render_debug_display_tex((uintptr_t)g_disp_top, NULL));
    CHECK(run_b(&why) == INTERP_REPLAYED);
    CHECK(g_live_writes == 0);
    CHECK(tex_content(render_replay_disp_tex(0)) == top);   /* seeded: still exact */
    render_frame_end();
}

/* 5. concurrent generation bumps */
static void *capture_bump_thread(void *arg) { U(arg); interp_notify_inval(); return NULL; }
static void test_concurrent_generations(void) {
    InterpFallback why;
    InterpFrameInfo fi;
    Canon c0, c1;

    /* during the capture (another thread: a loader) */
    interp_submission_begin(30);
    game_frame(0);
    pthread_t th;
    pthread_create(&th, NULL, capture_bump_thread, NULL);
    pthread_join(th, NULL);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 0);
    CHECK(interp_debug_frame_info(0, &fi) && fi.why == INTERP_FB_INVAL_GEN);
    CHECK(run_b(&why) == INTERP_CANONICAL && why == INTERP_FB_INVAL_GEN);
    render_frame_end();

    /* after the seal: configuration */
    CHECK(captured_frame(31, 0) == 1);
    bump_from_thread(1);
    CHECK(run_b(&why) == INTERP_CANONICAL && why == INTERP_FB_CFG_GEN);
    CHECK(interp_replay_output_tex() == 0);
    render_frame_end();

    /* in the middle of the replay: the whole frame falls back, the canonical state is untouched */
    for (int cfg = 0; cfg < 2; cfg++) {
        CHECK(captured_frame(32 + (uint32_t)cfg, 0) == 1);
        canon_get(&c0);
        uint64_t canon_before = canonical_textures_hash();
        interp_debug_set_node_hook(node_hook);
        g_hook_bump_at = 2;
        g_hook_cfg = cfg;
        CHECK(run_b(&why) == INTERP_CANONICAL);
        CHECK(why == (cfg ? INTERP_FB_CFG_GEN : INTERP_FB_INVAL_GEN));
        CHECK(g_hook_calls == 3);   /* stopped right at the next node */
        CHECK(interp_replay_output_tex() == 0);
        CHECK(g_live_writes == 0);
        canon_get(&c1);
        CHECK(!memcmp(&c0, &c1, sizeof c0));
        CHECK(canonical_textures_hash() == canon_before);
        g_hook_bump_at = -1;
        interp_debug_set_node_hook(NULL);
        render_frame_end();
    }

    /* render_mem_written never bumps: a DMA into a texture is ordered with the submission (the capture keeps
       its own copies); configuration changes do */
    uint32_t g0 = interp_inval_gen(), k0 = interp_cfg_gen();
    render_mem_written(g_tex2, 16);
    CHECK(interp_inval_gen() == g0);
    render_set_widescreen(427);
    CHECK(interp_cfg_gen() != k0);
    render_set_widescreen(400);
    render_frame_end();
    game_frame(0);   /* widescreen surfaces re-made */
    render_frame_end();
}

/* 6. a texture object a retained frame samples is mutated IN PLACE by canonical (the same object canonical always
   uses): the retained frame becomes ineligible (TEX_MUTATED) - never replayed against content other than its own;
   replay-owned objects retire behind their fences */
static size_t tex_index_of(const void *addr) {
    size_t n = render_debug_tex_count();
    for (size_t i = 0; i < n; i++) {
        uintptr_t a = 0;
        render_debug_tex_info(i, &a, NULL, NULL, NULL, NULL, NULL);
        if (a == (uintptr_t)addr) return i;
    }
    return (size_t)-1;
}
static uint32_t tp_seq_of(size_t idx) {
    uint32_t seq = 0;
    for (int i = 0; i < g_tp.nreq; i++) if (g_tp.req[i].tag == idx) seq = g_tp.req[i].seq;
    return seq;
}
static void test_texture_retirement(void) {
    g_tp.active = 1;
    g_tp.async = 1;
    g_tp.nreq = 0;
    g_tex2[0] ^= 0x33;
    render_mem_written(g_tex2, sizeof g_tex2);   /* re-upload: queues a texture-pack request */
    CHECK(captured_frame(40, 0) == 1);
    InterpFrameInfo fi;
    CHECK(interp_debug_frame_info(0, &fi) && fi.texrefs > 0);
    CHECK(g_tp.nreq > 0);
    size_t idx = tex_index_of(g_tex2);
    CHECK(idx != (size_t)-1);
    if (idx == (size_t)-1) return;
    GLuint old = render_debug_tex_gl(idx);
    CHECK(interp_active_texture_referenced(old));
    uint32_t seq = tp_seq_of(idx);
    CHECK(seq != 0);
    TexpackResult r = {idx, seq, 64, 64, calloc(64 * 64, 4)};
    g_tp.ready[g_tp.nready++] = r;
    render_frame_end();   /* tp_drain: the replacement goes into the entry's OWN object */
    GLuint now = render_debug_tex_gl(idx);
    CHECK(now == old && g_tex[now].alive && !g_tex[now].deleted && g_tex[now].w == 64);
    CHECK(interp_debug_frame_info(0, &fi) && !fi.eligible && fi.why == INTERP_FB_TEX_MUTATED);
    InterpFallback why;
    CHECK(run_b(&why) == INTERP_CANONICAL && why == INTERP_FB_TEX_MUTATED);
    CHECK(interp_replay_output_tex() == 0);
    render_frame_end();
    g_tp.active = 0;
    CHECK(captured_frame(41, 0) == 1);   /* a fresh capture names the mutated object and replays it */
    uint64_t top = tex_content(render_debug_display_tex((uintptr_t)g_disp_top, NULL));
    CHECK(run_b(&why) == INTERP_REPLAYED);
    CHECK(tex_content(render_replay_disp_tex(0)) == top);
    render_frame_end();
    g_fence_signaled = 0;
    g_fence_upto = g_fences;

    /* independent fence points: two objects retired one maintenance apart, signalled one at a time */
    {
        GLuint a = 0, b = 0;
        mk_glGenTextures(1, &a);
        mk_glGenTextures(1, &b);
        interp_retire_texture(a);
        render_frame_end();
        uintptr_t fa = g_fences;
        interp_retire_texture(b);
        render_frame_end();
        uintptr_t fb = g_fences;
        CHECK(fb > fa);
        CHECK(!g_tex[a].deleted && !g_tex[b].deleted);
        g_fence_upto = fa;
        render_frame_end();
        CHECK(g_tex[a].deleted && !g_tex[b].deleted);
        g_fence_upto = fb;
        render_frame_end();
        CHECK(g_tex[b].deleted);
    }
    g_fence_signaled = 1;
    g_fence_upto = 0;
    render_frame_end();
    CHECK(interp_retire_pending() == 0);

    /* no glFenceSync: a bounded grace of maintenance calls, never an instant delete */
    {
        GLuint c = 0;
        mk_glGenTextures(1, &c);
        interp_debug_set_fences(0);
        interp_retire_texture(c);
        render_frame_end();
        CHECK(!g_tex[c].deleted);
        int n = 1;
        while (!g_tex[c].deleted && n < 10) { render_frame_end(); n++; }
        CHECK(g_tex[c].deleted && n >= INTERP_NULL_FENCE_GRACE);
        interp_debug_set_fences(1);
    }

    /* a same-content re-upload (a DMA rewriting identical bytes) keeps the object and the shown
       replacement: no fork, no new texture-pack request */
    {
        g_tp.active = 1;
        GLuint gl0 = render_debug_tex_gl(idx);
        CHECK(captured_frame(43, 0) == 1);   /* names gl0 */
        render_frame_end();
        g_tp.nreq = 0;
        /* past g_tex1's mip-chain bound (it ends inside g_tex2: that entry is dirtied too) */
        render_mem_written(g_tex2 + 1024, sizeof g_tex2 - 1024);
        CHECK(captured_frame(44, 0) == 1);
        CHECK(render_debug_tex_gl(idx) == gl0 && g_tex[gl0].w == 64 && !g_tex[gl0].deleted);
        CHECK(interp_debug_frame_info(1, &fi) && fi.submission_id == 43 && fi.eligible);   /* nothing mutated */
        CHECK(g_tp.nreq == 0);
        render_frame_end();
    }

    /* an oversized replacement (beyond GL_MAX_TEXTURE_SIZE) is rejected before anything is touched: the entry keeps
       its object and content, the retained frame naming it stays eligible */
    {
        g_tex2[1] ^= 0x11;
        render_mem_written(g_tex2, sizeof g_tex2);
        g_tp.nreq = 0;
        CHECK(captured_frame(45, 0) == 1);
        uint32_t sq = tp_seq_of(idx);
        CHECK(sq != 0);
        GLuint gl0 = render_debug_tex_gl(idx);
        uint64_t c0 = tex_content(gl0);
        CHECK(interp_active_texture_referenced(gl0));
        TexpackResult big = {idx, sq, 128, 64, calloc(128 * 64, 4)};
        g_tp.ready[g_tp.nready++] = big;
        render_frame_end();
        CHECK(render_debug_tex_gl(idx) == gl0 && g_tex[gl0].alive && !g_tex[gl0].deleted && tex_content(gl0) == c0);
        InterpFallback why;
        CHECK(run_b(&why) == INTERP_REPLAYED);
        render_frame_end();
        g_tp.active = 0;
    }
}

/* ================================================================== review regressions */

static uint32_t g_inval0;
static int inval_bumped(void) { uint32_t g = interp_inval_gen(); int b = g != g_inval0; g_inval0 = g; return b; }

static void draw_quad(uintptr_t color, uintptr_t depth, int dtest, int dwrite) {
    render_set_target(color, RFMT_RGBA8, depth, RDEPTH_D24S8, TOP_W, TOP_H);
    render_set_viewport(0, 0, TOP_W, TOP_H);
    RFragState *f = render_frag_state();
    f->depth_test = (uint8_t)dtest; f->depth_func = 4; f->depth_write = (uint8_t)dwrite; f->blend_enable = 0;
    render_frag_dirty();
    render_set_program(RPROG_GR_DEFAULT);
    render_set_texconfig(0, 0);
    geometry();
    render_draw(RPRIM_STRIP, 0, 4);
}

/* 8. strict-profile faults: a staging upload failure and an incomplete replay FBO fall back cleanly */
static void test_resource_failures(void) {
    InterpFrameInfo fi;
    InterpFallback why;
    g_inject_upload_oom = 1;
    CHECK(captured_frame(50, 0) == 0);
    CHECK(g_inject_upload_oom == 0);   /* the staging upload was reached */
    CHECK(interp_debug_frame_info(0, &fi) && fi.sealed && !fi.eligible && fi.why == INTERP_FB_MISSING_RESOURCE);
    CHECK(run_b(&why) == INTERP_CANONICAL && why == INTERP_FB_MISSING_RESOURCE);
    CHECK(interp_replay_output_tex() == 0);
    render_frame_end();
    /* recovers on the next frame (the staging buffers are re-specified) */
    CHECK(captured_frame(51, 0) == 1);
    uint64_t top = tex_content(render_debug_display_tex((uintptr_t)g_disp_top, NULL));
    CHECK(run_b(&why) == INTERP_REPLAYED);
    CHECK(tex_content(render_replay_disp_tex(0)) == top);
    render_frame_end();

    /* replay FBOs that come back incomplete: no draw lands anywhere, the frame falls back. g_aux has never
       been replayed: its twin (and FBO) is made by this replay */
    interp_submission_begin(52);
    render_fill(g_aux, sizeof g_aux, 0x000000FFu, 32);
    draw_quad((uintptr_t)g_aux, 0, 0, 0);
    render_transfer(g_aux, TOP_W, TOP_H, RFMT_RGBA8, g_disp_top, TOP_W, TOP_H, RFMT_RGBA8, 0, 0);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 1);
    Canon c0, c1;
    canon_get(&c0);
    uint64_t canon_before = canonical_textures_hash();
    g_inject_fbo_incomplete = 1;
    CHECK(run_b(&why) == INTERP_CANONICAL);
    g_inject_fbo_incomplete = 0;
    CHECK(why != INTERP_FB_NONE);
    CHECK(g_live_writes == 0);
    CHECK(interp_replay_output_tex() == 0);
    canon_get(&c1);
    CHECK(!memcmp(&c0, &c1, sizeof c0));
    CHECK(canonical_textures_hash() == canon_before);
    render_frame_end();
    interp_submission_begin(53);
    render_fill(g_aux, sizeof g_aux, 0x000000FFu, 32);
    draw_quad((uintptr_t)g_aux, 0, 0, 0);
    render_transfer(g_aux, TOP_W, TOP_H, RFMT_RGBA8, g_disp_top, TOP_W, TOP_H, RFMT_RGBA8, 0, 0);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 1);
    top = tex_content(render_debug_display_tex((uintptr_t)g_disp_top, NULL));
    CHECK(run_b(&why) == INTERP_REPLAYED);
    CHECK(tex_content(render_replay_disp_tex(0)) == top);
    render_frame_end();
}

/* 9. the shared render buffer: the bottom screen from +80 rows of g_main, its post-transfer clear (a CLEAR
   node) read back by the top pass that follows; the bottom display itself is pruned */
static void test_shared_buffer_clear(void) {
    InterpFrameInfo fi;
    InterpFallback why;
    interp_submission_begin(60);
    render_fill(g_main, sizeof g_main, 0x101010FFu, 32);
    render_fill(g_depth, sizeof g_depth, 0x00FFFFFFu, 32);
    draw_quad((uintptr_t)g_main, (uintptr_t)g_depth, 1, 1);
    render_transfer(g_main + 80 * TOP_W * 4, TOP_W, 320, RFMT_RGBA8, g_disp_bot, TOP_W, 320, RFMT_RGBA8, 0, 0);
    g_col[1] = 0.5f;
    draw_quad((uintptr_t)g_main, (uintptr_t)g_depth, 1, 1);   /* loads g_main: after the clear */
    g_col[1] = 0.0f;
    render_transfer(g_main, TOP_W, TOP_H, RFMT_RGBA8, g_disp_top, TOP_W, TOP_H, RFMT_RGBA8, 0, 0);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 1);
    CHECK(interp_debug_frame_info(0, &fi) && fi.eligible && fi.kept < fi.nodes);
    uint64_t top = tex_content(render_debug_display_tex((uintptr_t)g_disp_top, NULL));
    CHECK(run_b(&why) == INTERP_REPLAYED);
    CHECK(g_live_writes == 0);
    CHECK(tex_content(render_replay_disp_tex(0)) == top);
    CHECK(render_debug_twin_display_tex((uintptr_t)g_disp_bot) == 0);   /* pruned */
    render_frame_end();
}

/* Both outputs must retain their own versioned dependencies, even when
   the same native colour/depth attachments are overwritten for eye 2. */
static void test_stereo_pair_closure(void) {
    static uint8_t right[TOP_W * TOP_H * 4];
    render_display_register(right, sizeof right, TOP_W, TOP_H, RFMT_RGBA8);
    interp_submission_begin(600);
    render_fill(g_main, sizeof g_main, 0x101020FFu, 32);
    render_fill(g_depth, sizeof g_depth, 0x00FFFFFFu, 32);
    draw_quad((uintptr_t)g_main, (uintptr_t)g_depth, 1, 1);
    render_transfer(g_main, TOP_W, TOP_H, RFMT_RGBA8, g_disp_top, TOP_W, TOP_H, RFMT_RGBA8, 0, 0);
    render_fill(g_main, sizeof g_main, 0x604020FFu, 32);
    render_fill(g_depth, sizeof g_depth, 0x00FFFFFFu, 32);
    draw_quad((uintptr_t)g_main, (uintptr_t)g_depth, 1, 1);
    render_transfer(g_main, TOP_W, TOP_H, RFMT_RGBA8, right, TOP_W, TOP_H, RFMT_RGBA8, 0, 0);
    CHECK(interp_submission_seal_pair((uintptr_t)g_disp_top, (uintptr_t)right) == 1);
    uint64_t l=tex_content(render_debug_display_tex((uintptr_t)g_disp_top,NULL));
    uint64_t r=tex_content(render_debug_display_tex((uintptr_t)right,NULL));
    CHECK(l != r);
    unsigned tex[2]={0,0}; InterpFallback why;
    CHECK(interp_replay_native_pair(tex,&why)==1 && why==INTERP_FB_NONE);
    CHECK(tex[0] && tex[1] && tex[0]!=tex[1]);
    CHECK(tex_content(tex[0])==l && tex_content(tex[1])==r);
    render_frame_end();
    interp_submission_begin(601);
    render_fill(g_main, sizeof g_main, 0x101020FFu, 32);
    render_transfer(g_main, TOP_W, TOP_H, RFMT_RGBA8, g_disp_top, TOP_W, TOP_H, RFMT_RGBA8, 0, 0);
    CHECK(interp_submission_seal_pair((uintptr_t)g_disp_top, (uintptr_t)right)==0);
    CHECK(interp_replay_native_pair(tex,&why)==0 && why==INTERP_FB_NO_OUTPUT);
    CHECK(tex[0]==0 && tex[1]==0);
    render_frame_end();
    render_display_unregister(right);
}

/* 9. a draw that tests depth but writes neither depth nor the shared depth's stencil only reads it: its
   colour target (g_aux2, never read by the output) is pruned, the shared depth is not versioned by it */
/* No explicit colour fill between the two eyes: the transfer's actual
   whole-colour clear is the dependency barrier. Partial clear is not. */
static void test_stereo_transfer_clear(void) {
    static uint8_t left[TOP_W * TOP_H * 4], right[TOP_W * TOP_H * 4];
    for (int partial = 0; partial <= 1; ++partial) {
        const int h = partial ? TOP_H - 1 : TOP_H;
        render_display_register(left, sizeof left, TOP_W, h, RFMT_RGBA8);
        render_display_register(right, sizeof right, TOP_W, TOP_H, RFMT_RGBA8);
        interp_submission_begin(610 + partial);
        render_fill(g_main, sizeof g_main, 0x101020FFu, 32);
        render_fill(g_depth, sizeof g_depth, 0x00FFFFFFu, 32);
        draw_quad((uintptr_t)g_main, (uintptr_t)g_depth, 1, 1);
        render_transfer(g_main, TOP_W, h, RFMT_RGBA8, left, TOP_W, h, RFMT_RGBA8, 0, 0);
        render_fill(g_depth, sizeof g_depth, 0x00FFFFFFu, 32);
        draw_quad((uintptr_t)g_main, (uintptr_t)g_depth, 1, 1);
        render_transfer(g_main, TOP_W, TOP_H, RFMT_RGBA8, right, TOP_W, TOP_H, RFMT_RGBA8, 0, 0);
        CHECK(interp_submission_seal_pair((uintptr_t)left, (uintptr_t)right) == 1);
        uint32_t eyes[4];
        CHECK(interp_debug_draw_eyes(eyes));
        CHECK(eyes[0] == 0 && eyes[1] == (uint32_t)!partial &&
              eyes[2] == 1 && eyes[3] == (uint32_t)partial);
        uint64_t l = tex_content(render_debug_display_tex((uintptr_t)left, NULL));
        uint64_t r = tex_content(render_debug_display_tex((uintptr_t)right, NULL));
        unsigned tex[2] = {0, 0}; InterpFallback why;
        CHECK(interp_replay_native_pair(tex, &why) == 1 && why == INTERP_FB_NONE);
        CHECK(tex[0] && tex[1] && tex[0] != tex[1]);
        CHECK(tex_content(tex[0]) == l && tex_content(tex[1]) == r);
        CHECK(g_live_writes == 0);
        render_frame_end();
        render_display_unregister(left);
        render_display_unregister(right);
    }
}

static void test_temporal_pair(void) {
    if(!g_h3d_on)return;
    static uint8_t right[TOP_W*TOP_H*4];
    render_display_register(right,sizeof right,TOP_W,TOP_H,RFMT_RGBA8);
    interp_temporal_set_probe(700);
    DvrTemporalTag tag={.owner=123,.mesh=456,.material=789,.kind=1,.frame=698,.xyz={1,2,3}};
    DvrTemporalTag next=tag;next.frame++;next.xyz[0]=3;
    float off[3]={0};
    CHECK(dvr_temporal_delta(&tag,&next,.5f,off)&&off[0]==-1.f&&off[1]==0&&off[2]==0);
    CHECK(dvr_temporal_delta(&tag,&next,1.f,off)&&off[0]==0);
    next.owner++;CHECK(!dvr_temporal_delta(&tag,&next,.5f,off));next.owner--;
    next.xyz[0]=100;CHECK(!dvr_temporal_delta(&tag,&next,.5f,off));next.xyz[0]=3;
    ROp call={0};call.type=ROP_CALL;call.u.call.addr=g_h3d_blob;call.u.call.size=64;
    uint32_t *cmd=(uint32_t *)(void *)(g_low+0x900);
    for(unsigned frame=699;frame<=700;frame++){
        DvrTemporalTag t=frame==699?tag:next;
        interp_temporal_record_begin(&t);render_rec(cmd,&call);interp_temporal_record_end();
        interp_submission_begin(frame);interp_temporal_capture_begin(t.frame,25);
        for(unsigned eye=0;eye<2;eye++){
            render_fill(g_main,sizeof g_main,eye?0x604020FFu:0x101020FFu,32);
            render_fill(g_depth,sizeof g_depth,0x00FFFFFFu,32);
            render_set_target((uintptr_t)g_main,RFMT_RGBA8,(uintptr_t)g_depth,RDEPTH_D24S8,TOP_W,TOP_H);
            render_set_viewport(0,0,TOP_W,TOP_H);
            render_set_program_variant(RPROG_H3D_DEFAULT,0);render_set_texconfig(0,0);
            CHECK(render_exec_cmds(cmd,8)==1);
            render_transfer(g_main,TOP_W,TOP_H,RFMT_RGBA8,eye?right:g_disp_top,TOP_W,TOP_H,RFMT_RGBA8,0,0);
        }
        CHECK(interp_submission_seal_pair((uintptr_t)g_disp_top,(uintptr_t)right));
    }
    unsigned tex[2];InterpFallback why;InterpTemporalReport report;
    uint64_t l=tex_content(render_debug_display_tex((uintptr_t)g_disp_top,NULL));
    uint64_t r=tex_content(render_debug_display_tex((uintptr_t)right,NULL));
    CHECK(interp_replay_temporal_pair(.5f,tex,&report,&why));
    CHECK(why==INTERP_FB_NONE&&report.moving==2&&report.matched==2&&report.max_offset==1.f);
    CHECK(tex_content(tex[0])!=l&&tex_content(tex[1])!=r);
    CHECK(interp_replay_native_pair(tex,&why));
    CHECK(tex_content(tex[0])==l&&tex_content(tex[1])==r);
    interp_temporal_set_probe(0);interp_reset();render_frame_end();render_display_unregister(right);
}

static void test_readonly_depth(void) {
    InterpFallback why;
    interp_submission_begin(61);
    render_fill(g_main, sizeof g_main, 0x101010FFu, 32);
    render_fill(g_depth, sizeof g_depth, 0x00FFFFFFu, 32);
    render_fill(g_aux2, sizeof g_aux2, 0x000000FFu, 32);
    draw_quad((uintptr_t)g_main, (uintptr_t)g_depth, 1, 1);
    draw_quad((uintptr_t)g_aux2, (uintptr_t)g_depth, 1, 0);    /* depth read only */
    g_col[2] = 0.5f;
    draw_quad((uintptr_t)g_main, (uintptr_t)g_depth, 1, 1);
    g_col[2] = 0.0f;
    render_transfer(g_main, TOP_W, TOP_H, RFMT_RGBA8, g_disp_top, TOP_W, TOP_H, RFMT_RGBA8, 0, 0);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 1);
    uint64_t top = tex_content(render_debug_display_tex((uintptr_t)g_disp_top, NULL));
    unsigned cd = 0;
    render_debug_surface_fbo((uintptr_t)g_depth, 1, &cd);
    CHECK(run_b(&why) == INTERP_REPLAYED);
    CHECK(tex_content(render_replay_disp_tex(0)) == top);
    CHECK(render_debug_twin_tex((uintptr_t)g_aux2, 0) == 0);
    CHECK(render_debug_twin_tex((uintptr_t)g_depth, 1) != 0 && tex_content(render_debug_twin_tex((uintptr_t)g_depth, 1)) == tex_content(cd));
    render_frame_end();
}

/* 9. a draw sampling its own colour attachment (RTT self-feedback) is never captured */
static void test_self_feedback(void) {
    InterpFrameInfo fi;
    interp_submission_begin(62);
    render_fill(g_rtt, sizeof g_rtt, 0x000000FFu, 32);
    render_set_target((uintptr_t)g_rtt, RFMT_RGBA8, 0, 0, 64, 64);
    render_set_viewport(0, 0, 64, 64);
    render_set_program(RPROG_GR_DEFAULT);
    RFragState *f = render_frag_state();
    f->depth_test = 0; f->depth_write = 0;
    render_frag_dirty();
    RTexUnit u = tex_unit(g_rtt, 64, 64);
    render_set_texunit(0, &u);
    render_set_texconfig(1, 0);
    geometry();
    render_draw(RPRIM_STRIP, 0, 4);
    render_transfer(g_main, TOP_W, TOP_H, RFMT_RGBA8, g_disp_top, TOP_W, TOP_H, RFMT_RGBA8, 0, 0);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 0);
    CHECK(interp_debug_frame_info(0, &fi) && !fi.eligible && fi.why == INTERP_FB_UNCAPTURED_DRAW);
    render_frame_end();
}

/* 12. a cube unit after a 2D draw on the same unit: the unit's GL_TEXTURE_2D binding replays as captured */
static void test_cube_pair(void) {
    InterpFallback why;
    for (int i = 0; i < 6; i++) for (size_t k = 0; k < sizeof g_cube[i]; k++) g_cube[i][k] = (uint8_t)(k * 3 + (size_t)i * 41);
    interp_submission_begin(63);
    render_fill(g_main, sizeof g_main, 0x101010FFu, 32);
    render_set_target((uintptr_t)g_main, RFMT_RGBA8, 0, 0, TOP_W, TOP_H);
    render_set_viewport(0, 0, TOP_W, TOP_H);
    RFragState *f = render_frag_state();
    f->depth_test = 0; f->depth_write = 0;
    render_frag_dirty();
    render_set_program(RPROG_GR_DEFAULT);
    RTexUnit u1 = tex_unit(g_tex1, 16, 16);
    render_set_texunit(0, &u1);
    render_set_texconfig(1, 0);
    geometry();
    render_draw(RPRIM_STRIP, 0, 4);
    RTexUnit uc = tex_unit(g_cube[0], 16, 16);
    uc.type = 1;
    for (int i = 0; i < 6; i++) uc.cube[i] = (uintptr_t)g_cube[i];
    render_set_texunit(0, &uc);
    render_draw(RPRIM_TRIANGLES, 1, 3);
    render_transfer(g_main, TOP_W, TOP_H, RFMT_RGBA8, g_disp_top, TOP_W, TOP_H, RFMT_RGBA8, 0, 0);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 1);
    uint64_t top = tex_content(render_debug_display_tex((uintptr_t)g_disp_top, NULL));
    CHECK(run_b(&why) == INTERP_REPLAYED);
    CHECK(tex_content(render_replay_disp_tex(0)) == top);
    render_set_texunit(0, &u1);
    render_frame_end();
}

/* 10. invalidation only when retained content really changes */
static void post_hook_inval(void) { bump_from_thread(0); }
static void post_hook_cfg(void) { bump_from_thread(1); }
static void test_invalidation(void) {
    InterpFallback why;
    InterpFrameInfo fi;
    ROp op;
    memset(&op, 0, sizeof op);
    op.type = ROP_FOG;
    g_inval0 = interp_inval_gen();

    /* a NEW fog key bumps (review #4 C3: a frame captured before it resolved the key as unknown - fog off) */
    render_fog_lut_set(0x0BADF00Du, g_fog_lut);
    CHECK(inval_bumped());
    /* inside a submission: a texture DMA, an unchanged fog key (re-registered), a new LUT handle, an
       identical LUT, a new H3D decode, a non-overlapping forget: the capture stays eligible */
    interp_submission_begin(70);
    game_frame(0);
    render_mem_written(g_tex2, 16);
    render_fog_lut_set(0x51515151u, g_fog_lut);
    render_fog_lut_set(0x0BADF00Du, g_fog_lut);
    fraglight_lut_set(0x7777, (const float(*)[2])g_fl_lut);
    fraglight_lut_set(0x8888, (const float(*)[2])g_fl_lut);
    h3d_blob_set(0x20005000u, 64, &op, 1);
    h3d_blob_set(0x20005000u, 64, &op, 1);
    h3d_forget_range(0x30000000u, 0x30001000u);
    h3d_blob_drop(0x20009000u);
    CHECK(!inval_bumped());
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 1);
    CHECK(interp_debug_frame_info(0, &fi) && fi.eligible);
    CHECK(run_b(&why) == INTERP_REPLAYED);
    /* fragment-lighting rows replayed from the capture's immutable copies */
    CHECK(fraglight_debug_tex(1) != 0 && tex_content(fraglight_debug_tex(1)) == tex_content(fraglight_debug_tex(0)));
    render_frame_end();

    /* each real change bumps exactly when it happens */
    float lut2[128][2];
    memcpy(lut2, g_fog_lut, sizeof lut2);
    lut2[3][0] += 0.5f;
    render_fog_lut_set(0x0BADF00Du, lut2);
    CHECK(inval_bumped());
    float fl2[256][2];
    memcpy(fl2, g_fl_lut, sizeof fl2);
    fl2[9][0] += 0.25f;
    fraglight_lut_set(0x8888, (const float(*)[2])fl2);
    CHECK(inval_bumped());
    op.u.fog.mode = 3;
    h3d_blob_set(0x20005000u, 64, &op, 1);
    CHECK(inval_bumped());
    h3d_forget_range(0x20005000u, 0x20005001u);
    CHECK(inval_bumped());
    h3d_forget_range(0x20005000u, 0x20005001u);   /* already gone */
    CHECK(!inval_bumped());
    h3d_blob_set(0x20006000u, 64, &op, 1);
    CHECK(!inval_bumped());
    h3d_blob_drop(0x20006000u);
    CHECK(inval_bumped());

    /* a retained frame whose fragment-lighting LUT changes after the seal falls back */
    CHECK(captured_frame(71, 0) == 1);
    fraglight_lut_set(0x7777, (const float(*)[2])fl2);
    CHECK(run_b(&why) == INTERP_CANONICAL && why == INTERP_FB_INVAL_GEN);
    render_frame_end();
    fraglight_lut_set(0x7777, (const float(*)[2])g_fl_lut);
    inval_bumped();

    /* a bump that lands after the scan-out but before the result is published (post hook) */
    for (int cfg = 0; cfg < 2; cfg++) {
        CHECK(captured_frame(72 + (uint32_t)cfg, 0) == 1);
        interp_debug_set_post_hook(cfg ? post_hook_cfg : post_hook_inval);
        CHECK(run_b(&why) == INTERP_CANONICAL);
        CHECK(why == (cfg ? INTERP_FB_CFG_GEN : INTERP_FB_INVAL_GEN));
        CHECK(interp_replay_output_tex() == 0);
        CHECK(g_live_writes == 0);
        interp_debug_set_post_hook(NULL);
        render_frame_end();
    }
    inval_bumped();
}


/* ================================================================== review regressions (2) */

/* 5. H3D model draws through the real extension: captured into the frame, replayed from the bytes the canonical GL
   buffers were specified with - not from guest memory the CPU rewrote afterwards without announcing it */
static void test_h3d_replay(void) {
    if (!g_h3d_on) return;
    InterpFrameInfo fi;
    InterpFallback why;
    CHECK(captured_frame(80, 0) == 1);
    CHECK(interp_debug_frame_info(0, &fi) && fi.eligible && fi.ext_draws > 0 && fi.kept_ext_draws == fi.ext_draws);
    uint64_t top = tex_content(render_debug_display_tex((uintptr_t)g_disp_top, NULL));
    float saved = g_h3d_pos[2];
    g_h3d_pos[2] = 0.75f;   /* guest RAM changes after the capture (no render_mem_written) */
    CHECK(run_b(&why) == INTERP_REPLAYED);
    CHECK(g_live_writes == 0);
    CHECK(tex_content(render_replay_disp_tex(0)) == top);
    CHECK(interp_debug_frame_info(0, &fi) && fi.replayed_ext_draws == fi.kept_ext_draws && fi.replayed_ext_draws > 0);
    g_h3d_pos[2] = saved;
    render_frame_end();
    /* sensitivity: the H3D draw matters to the output (a different mesh gives a different top screen) */
    g_h3d_pos[1] = 0.5f;
    h3d_forget_range((uintptr_t)g_h3d_pos, (uintptr_t)g_h3d_pos + 4);   /* re-upload */
    CHECK(captured_frame(81, 0) == 1);
    CHECK(tex_content(render_debug_display_tex((uintptr_t)g_disp_top, NULL)) != top);
    g_h3d_pos[1] = 0.0f;
    h3d_forget_range((uintptr_t)g_h3d_pos, (uintptr_t)g_h3d_pos + 4);
    render_frame_end();
}

/* 1. an H3D forget whose range starts INSIDE an existing blob / index buffer / vertex buffer overlaps it */
static void test_h3d_forget_overlap(void) {
    ROp op;
    memset(&op, 0, sizeof op);
    op.type = ROP_FOG;
    g_inval0 = interp_inval_gen();
    h3d_blob_set(0x20007000u, 0x100, &op, 1);
    CHECK(!inval_bumped());
    h3d_forget_range(0x20007080u, 0x20007090u);   /* inside the blob, past its base */
    CHECK(inval_bumped());
    CHECK(!h3d_blob_known(0x20007000u));
    h3d_forget_range(0x20007100u, 0x20007200u);   /* adjacent, not overlapping */
    CHECK(!inval_bumped());
    if (!g_h3d_on) return;
    /* the model's index / vertex buffers (uploaded by the captured frames above): a range starting inside them */
    h3d_forget_range((uintptr_t)(g_low + 0x400 + 4), (uintptr_t)(g_low + 0x400 + 6));
    CHECK(inval_bumped());
    h3d_forget_range((uintptr_t)g_h3d_pos + 30, (uintptr_t)g_h3d_pos + 31);
    CHECK(inval_bumped());
    render_frame_end();
}

/* The registry must remain a precise ownership index after table growth,
 * replacement, collision-chain removal and arbitrary overlapping reloads. */
static void test_h3d_blob_regions(void) {
    enum { N = 2300 };
    uintptr_t keys[N];
    uint32_t lengths[N];
    bool live[N];
    ROp op = {0}; op.type = ROP_FOG;
    for (unsigned i = 0; i < N; ++i) {
        keys[i] = 0x90000000u + i * 0x40000u + ((i * 13u) & 0x3fffu) * 4u;
        lengths[i] = i % 257;
        live[i] = true;
        h3d_blob_set(keys[i], lengths[i], &op, 1);
    }
    for (unsigned i = 0; i < N; ++i) CHECK(h3d_blob_known(keys[i]));
    uint64_t gen = interp_inval_gen();
    h3d_blob_set(0, 64, &op, 1); /* reserved empty-slot key */
    h3d_blob_drop(0);
    h3d_forget_range(keys[0], keys[0]);
    CHECK(!h3d_blob_known(0) && interp_inval_gen() == gen);
    h3d_forget_range(0xd0000000u, 0xd0001000u);
    CHECK(interp_inval_gen() == gen);
    CHECK(h3d_debug_blob_forget_visits() == 0);
    /* Starts in a preceding region; exact upper boundary is exclusive. */
    uintptr_t edge = 0xd007fff0u;
    h3d_blob_set(edge, 16, &op, 1);
    h3d_forget_range(edge + 16, edge + 17);
    CHECK(h3d_blob_known(edge));
    h3d_blob_set(edge, 64, &op, 1);
    gen = interp_inval_gen();
    h3d_forget_range(edge + 16, edge + 17);
    CHECK(!h3d_blob_known(edge));
    CHECK(interp_inval_gen() == gen + 1);
    CHECK(h3d_debug_blob_forget_visits() <= 2);
    h3d_blob_set(edge, 0, &op, 1);
    h3d_forget_range(edge + 1, edge + 2);
    CHECK(h3d_blob_known(edge));
    h3d_forget_range(edge, edge + 1);
    CHECK(!h3d_blob_known(edge));

    /* A stale maximum span may admit extra regions, never extra removals. */
    uintptr_t long_key = 0xd4001000u;
    h3d_blob_set(long_key, 0x90000u, &op, 1);
    h3d_blob_set(long_key, 32, &op, 1);
    gen = interp_inval_gen();
    h3d_forget_range(long_key + 0x80000u, long_key + 0x80001u);
    CHECK(h3d_blob_known(long_key) && interp_inval_gen() == gen);
    h3d_blob_set(long_key, 0x90000u, &op, 1);
    h3d_forget_range(long_key + 0x80000u, long_key + 0x80001u);
    CHECK(!h3d_blob_known(long_key));

    /* Force clustered keys near the end of the grown power-of-two table.
     * They span the wraparound; remove the middle and check all survivors. */
    uintptr_t cluster = 0xd1000000u;
    while ((((cluster >> 2) * 2654435761u) & 8191u) != 8190u) cluster += 4;
    for (unsigned i = 0; i < 8; ++i) h3d_blob_set(cluster + i * 0x40000u, 16, &op, 1);
    h3d_blob_drop(cluster + 3 * 0x40000u);
    for (unsigned i = 0; i < 8; ++i) CHECK(h3d_blob_known(cluster + i * 0x40000u) == (i != 3));
    for (unsigned i = 0; i < 8; ++i) h3d_blob_drop(cluster + i * 0x40000u);

    uint32_t rng = 0x47f231a9u;
    for (unsigned step = 0; step < 240; ++step) {
        rng = rng * 1664525u + 1013904223u;
        unsigned k = (rng >> 8) % N;
        if (step % 4 == 0) {
            lengths[k] = (rng >> 16) & 0x3ffu;
            h3d_blob_set(keys[k], lengths[k], &op, 1);
            live[k] = true;
        } else if (step % 4 == 1) {
            h3d_blob_drop(keys[k]); live[k] = false;
        } else {
            uintptr_t lo = keys[k] + (rng & 127u), hi = lo + (step % 5 ? 1u : 0x80001u);
            bool hit = false;
            for (unsigned i = 0; i < N; ++i) {
                uint64_t end = (uint64_t)keys[i] + (lengths[i] ? lengths[i] : 1u);
                if (live[i] && keys[i] < hi && end > lo) { live[i] = false; hit = true; }
            }
            gen = interp_inval_gen();
            h3d_forget_range(lo, hi);
            CHECK(interp_inval_gen() == gen + hit);
        }
        for (unsigned i = 0; i < N; ++i) CHECK(h3d_blob_known(keys[i]) == live[i]);
    }
#if UINTPTR_MAX > UINT32_MAX
    uintptr_t wide = (uintptr_t)UINT64_C(0x120007fff0);
    h3d_blob_set(wide, 64, &op, 1);
    h3d_forget_range(wide + 32, wide + 33);
    CHECK(!h3d_blob_known(wide));
#endif
    /* Broad fallback deletes all exact overlaps and preserves outside keys. */
    h3d_forget_range(0x90000000u, 0xc0000000u);
    for (unsigned i = 0; i < N; ++i) CHECK(!h3d_blob_known(keys[i]));
    CHECK(h3d_debug_blob_forget_visits() >= 1000);
    printf("h3d blob regions: %u live-key growth + 240 oracle operations, exact disjoint/edge/cluster/bulk\n", N);
}

#ifdef DVR_H3D_REAL_PMEM_TEST
/* Exercise the real arena restore, including table reallocation after the
 * saved state. Run in a child: restoring GL cache names is intentionally
 * destructive to the mock context's current upload state. */
static void test_h3d_blob_region_restore(void) {
    pid_t pid = fork();
    if (pid == 0) {
        int prior = g_failures;
        ROp op = {0}; op.type = ROP_FOG;
        uintptr_t a = 0xd207fff0u, b = 0xd3000040u;
        h3d_blob_set(a, 64, &op, 1);
        size_t n = h3d_ss_state(NULL, 0, 0), used = pmem_arena_used();
        void *state = malloc(n), *arena = malloc(used);
        CHECK(state && arena);
        if (!state || !arena) _exit(1);
        CHECK(h3d_ss_state(state, n, 0) == n);
        memcpy(arena, pmem_area(PMEM_ARENA, NULL), used);
        h3d_blob_drop(a);
        h3d_blob_set(b, 32, &op, 1);
        for (unsigned i = 0; i < 4500; ++i) h3d_blob_set(0xe0000000u + 16u * i, 8, &op, 1);
        CHECK(!h3d_blob_known(a) && h3d_blob_known(b));
        pmem_arena_restore(arena, used);
        CHECK(h3d_ss_state(state, n, 1) == n);
        CHECK(h3d_blob_known(a) && !h3d_blob_known(b));
        CHECK(!h3d_blob_known(0xe0000000u));
        uint64_t gen = interp_inval_gen();
        h3d_forget_range(a + 32, a + 33);
        CHECK(!h3d_blob_known(a));
        CHECK(interp_inval_gen() == gen + 1);
        CHECK(h3d_debug_blob_forget_visits() <= 2);
        h3d_blob_set(b, 32, &op, 1);
        h3d_forget_range(b, b + 1);
        CHECK(!h3d_blob_known(b));
        printf("h3d blob regions: real pmem snapshot/rehash/restore lifetime PASS\n");
        fflush(stdout); fflush(stderr);
        _exit(g_failures != prior);
    }
    int status = 0;
    CHECK(pid > 0 && waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
}
#endif

/* 3a. a draw with depth AND stencil tests off does not depend on its depth attachment's version: with seeding off
   (an unseeded depth from before the capture) it is still eligible and exact */
static void test_depth_untested(void) {
    InterpFrameInfo fi;
    InterpFallback why;
    interp_debug_set_seeding(0);
    interp_submission_begin(82);
    render_fill(g_aux, sizeof g_aux, 0x000000FFu, 32);
    draw_quad((uintptr_t)g_aux, (uintptr_t)g_depth, 0, 0);   /* g_depth bound, never tested / written / filled */
    render_transfer(g_aux, TOP_W, TOP_H, RFMT_RGBA8, g_disp_top, TOP_W, TOP_H, RFMT_RGBA8, 0, 0);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 1);
    CHECK(interp_debug_frame_info(0, &fi) && fi.eligible && fi.seeds_needed == 0);
    interp_debug_set_seeding(1);
    uint64_t top = tex_content(render_debug_display_tex((uintptr_t)g_disp_top, NULL));
    CHECK(run_b(&why) == INTERP_REPLAYED);
    CHECK(g_live_writes == 0);
    CHECK(tex_content(render_replay_disp_tex(0)) == top);
    render_frame_end();
}

/* 3b. sampling the depth texture attached to the bound draw framebuffer is a feedback loop even with depth writes
   masked (depth test on, write off): never captured */
static void test_depth_feedback(void) {
    InterpFrameInfo fi;
    interp_submission_begin(83);
    render_fill(g_main, sizeof g_main, 0x101010FFu, 32);
    render_fill(g_depth, sizeof g_depth, 0x00FFFFFFu, 32);
    render_set_target((uintptr_t)g_main, RFMT_RGBA8, (uintptr_t)g_depth, RDEPTH_D24S8, TOP_W, TOP_H);
    render_set_viewport(0, 0, TOP_W, TOP_H);
    RFragState *f = render_frag_state();
    f->depth_test = 1; f->depth_func = 4; f->depth_write = 0; f->blend_enable = 0;
    render_frag_dirty();
    render_set_program(RPROG_GR_DEFAULT);
    RTexUnit u = tex_unit(g_depth, TOP_W, TOP_H);
    render_set_texunit(0, &u);
    render_set_texconfig(1, 0);
    geometry();
    render_draw(RPRIM_STRIP, 0, 4);
    render_transfer(g_main, TOP_W, TOP_H, RFMT_RGBA8, g_disp_top, TOP_W, TOP_H, RFMT_RGBA8, 0, 0);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 0);
    CHECK(interp_debug_frame_info(0, &fi) && !fi.eligible && fi.why == INTERP_FB_UNCAPTURED_DRAW);
    render_set_texconfig(0, 0);
    render_frame_end();
}

/* 4. GL errors in blits / seed copies: never INTERP_REPLAYED */
static void test_blit_errors(void) {
    InterpFrameInfo fi;
    InterpFallback why;
    /* the replay's seed -> twin copy fails */
    CHECK(captured_frame(84, 1) == 1);
    CHECK(interp_debug_frame_info(0, &fi) && fi.eligible && fi.seeds_needed > 0);
    g_inject_blit_err = 1;
    interp_debug_set_node_hook(node_hook);
    CHECK(run_b(&why) == INTERP_CANONICAL);
    interp_debug_set_node_hook(NULL);
    CHECK(g_inject_blit_err == 0);   /* reached */
    CHECK(g_hook_calls == 0);        /* the seed copy's own check: the twin is rejected before any node runs */
    CHECK(why == INTERP_FB_MISSING_RESOURCE);
    CHECK(interp_replay_output_tex() == 0);
    CHECK(g_live_writes == 0);
    render_frame_end();
    /* a replayed transfer (blit node) fails */
    CHECK(captured_frame(85, 0) == 1);
    CHECK(interp_debug_frame_info(0, &fi) && fi.eligible && fi.seeds_needed == 0);
    g_inject_blit_err = 1;
    CHECK(run_b(&why) == INTERP_CANONICAL);
    CHECK(g_inject_blit_err == 0);
    CHECK(why == INTERP_FB_MISSING_RESOURCE);
    CHECK(interp_replay_output_tex() == 0);
    render_frame_end();
    /* the capture's seed snapshot fails: no seed (its error, inside the capture window, fails the capture) */
    g_inject_blit_err = 1;
    interp_submission_begin(86);
    draw_quad((uintptr_t)g_aux, 0, 0, 0);   /* loads g_aux as it was before the capture: seed at first touch */
    render_transfer(g_aux, TOP_W, TOP_H, RFMT_RGBA8, g_disp_top, TOP_W, TOP_H, RFMT_RGBA8, 0, 0);
    CHECK(g_inject_blit_err == 0);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 0);
    CHECK(interp_debug_frame_info(0, &fi) && !fi.eligible && fi.why == INTERP_FB_GL_ERROR);
    render_frame_end();
    /* and recovers */
    CHECK(captured_frame(87, 0) == 1);
    uint64_t top = tex_content(render_debug_display_tex((uintptr_t)g_disp_top, NULL));
    CHECK(run_b(&why) == INTERP_REPLAYED);
    CHECK(tex_content(render_replay_disp_tex(0)) == top);
    render_frame_end();
}

/* 2. a texture-pack replacement whose upload fails (GL_OUT_OF_MEMORY): the entry keeps its object (canonical never
   changes objects), the retained frame sampling it is ineligible (the object was written) and the entry re-uploads the
   game's own bytes; inside a capture the GL error fails the capture */
static void test_texpack_upload_error(void) {
    InterpFallback why;
    InterpFrameInfo fi;
    /* asynchronous: tp_drain */
    g_tp.active = 1;
    g_tp.async = 1;
    g_tp.nreq = 0;
    g_tex2[2] ^= 0x44;
    render_mem_written(g_tex2, sizeof g_tex2);
    CHECK(captured_frame(88, 0) == 1);
    size_t idx = tex_index_of(g_tex2);
    CHECK(idx != (size_t)-1);
    if (idx == (size_t)-1) return;
    uint32_t seq = tp_seq_of(idx);
    CHECK(seq != 0);
    GLuint old = render_debug_tex_gl(idx);
    CHECK(interp_active_texture_referenced(old));
    TexpackResult r = {idx, seq, 64, 64, calloc(64 * 64, 4)};
    g_tp.ready[g_tp.nready++] = r;
    g_inject_teximage_oom = 1;
    render_frame_end();   /* tp_drain */
    CHECK(g_inject_teximage_oom == 0);   /* the replacement's upload was reached */
    CHECK(render_debug_tex_gl(idx) == old && g_tex[old].alive && !g_tex[old].deleted);
    int dirty = 0;
    render_debug_tex_info(idx, NULL, NULL, NULL, NULL, NULL, &dirty);
    CHECK(dirty);   /* the game's own bytes again at the next use */
    CHECK(interp_debug_frame_info(0, &fi) && !fi.eligible && fi.why == INTERP_FB_TEX_MUTATED);
    CHECK(run_b(&why) == INTERP_CANONICAL && why == INTERP_FB_TEX_MUTATED);
    render_frame_end();
    /* synchronous (texpack_load) inside a capture: the error fails the capture, the game's own texture is uploaded */
    g_tp.async = 0;
    g_tp.load_w = g_tp.load_h = 32;
    g_tex2[3] ^= 0x22;
    render_mem_written(g_tex2, sizeof g_tex2);
    g_inject_teximage_oom = 1;
    CHECK(captured_frame(89, 0) == 0);
    CHECK(g_inject_teximage_oom == 0);
    CHECK(interp_debug_frame_info(0, &fi) && !fi.eligible && fi.why == INTERP_FB_GL_ERROR);
    GLuint now = render_debug_tex_gl(idx);
    CHECK(now == old && g_tex[now].alive && g_tex[now].w == 32 && g_tex[now].px);   /* the game's 32x32 level 0 */
    render_frame_end();
    g_tp.load_w = g_tp.load_h = 0;
    g_tp.active = 0;
    g_tex2[3] ^= 0x22;
    render_mem_written(g_tex2, sizeof g_tex2);
    game_frame(0);
    render_frame_end();
}

/* 6. a frame's FIRST cube draw on a unit inherits that unit's 2D binding from before the capture: it is captured
   explicitly (a texture entry's object), never left to what the replay's own setup bound there; an inherited
   binding that cannot be identified (a render target) makes the frame ineligible */
static void cube_unit(RTexUnit *uc) {
    *uc = tex_unit(g_cube[0], 16, 16);
    uc->type = 1;
    for (int i = 0; i < 6; i++) uc->cube[i] = (uintptr_t)g_cube[i];
}
static void plain_draw_unit0(const void *tex, int w, int h) {   /* outside any capture: binds `tex` on unit 0 */
    render_set_target((uintptr_t)g_aux2, RFMT_RGBA8, 0, 0, TOP_W, TOP_H);
    render_set_viewport(0, 0, TOP_W, TOP_H);
    render_set_program(RPROG_GR_DEFAULT);
    RTexUnit u = tex_unit(tex, w, h);
    render_set_texunit(0, &u);
    render_set_texconfig(1, 0);
    geometry();
    render_draw(RPRIM_STRIP, 0, 4);
}
static void cube_first_body(void) {
    render_fill(g_main, sizeof g_main, 0x101010FFu, 32);
    render_set_target((uintptr_t)g_main, RFMT_RGBA8, 0, 0, TOP_W, TOP_H);
    render_set_viewport(0, 0, TOP_W, TOP_H);
    RFragState *f = render_frag_state();
    f->depth_test = 0; f->depth_write = 0;
    render_frag_dirty();
    render_set_program(RPROG_GR_DEFAULT);
    RTexUnit uc;
    cube_unit(&uc);
    render_set_texunit(0, &uc);
    render_set_texconfig(1, 0);
    geometry();
    render_draw(RPRIM_TRIANGLES, 1, 3);
    render_transfer(g_main, TOP_W, TOP_H, RFMT_RGBA8, g_disp_top, TOP_W, TOP_H, RFMT_RGBA8, 0, 0);
}
static void cube_first_frame(uint32_t id) {
    interp_submission_begin(id);
    cube_first_body();
}
static void test_cube_first_draw(void) {
    InterpFallback why;
    InterpFrameInfo fi;
    for (int pass = 0; pass < 2; pass++) {   /* the inherited 2D binding known to the shadow, or queried */
        plain_draw_unit0(g_tex1, 16, 16);
        if (pass) render_frame_end();   /* GL shadows invalidated */
        cube_first_frame(90 + (uint32_t)pass);
        CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 1);
        uint64_t top = tex_content(render_debug_display_tex((uintptr_t)g_disp_top, NULL));
        plain_draw_unit0(g_tex2, 32, 32);   /* canonical work after the seal binds something else on unit 0 */
        CHECK(run_b(&why) == INTERP_REPLAYED);
        CHECK(tex_content(render_replay_disp_tex(0)) == top);
        render_frame_end();
    }
    /* inherited: a render target's texture - not identifiable as a retained object */
    render_fill(g_rtt, sizeof g_rtt, 0x000000FFu, 32);
    plain_draw_unit0(g_rtt, 64, 64);
    cube_first_frame(92);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 0);
    CHECK(interp_debug_frame_info(0, &fi) && !fi.eligible && fi.why == INTERP_FB_UNCAPTURED_DRAW);
    render_set_texconfig(0, 0);
    render_frame_end();
}

/* 7. a LUT replacement racing the canonical row upload (between its unlocked prologue and the registry lock): the
   changed rows are uploaded, never marked current while stale */
static float g_race_rows[256][2];
static int g_race_fire;
static void *race_set_thread(void *arg) { U(arg); fraglight_lut_set(0x7777, (const float(*)[2])g_race_rows); return NULL; }
static void race_hook(void) {
    if (!g_race_fire) return;
    g_race_fire = 0;
    pthread_t th;
    pthread_create(&th, NULL, race_set_thread, NULL);
    pthread_join(th, NULL);
}
static void test_fraglight_upload_race(void) {
    fraglight_lut_set(0x8888, (const float(*)[2])g_fl_lut);
    FLLutBind b1 = {1, {0}, fraglight_lut_find(0x8888)};
    ROp op = fraglight_op(FL_LUT, &b1, sizeof b1);
    render_exec_op(&op);
    game_frame(0);   /* rows 0 (0x7777) and 1 (0x8888) uploaded */
    render_frame_end();
    FLLutBind b0 = {1, {0}, 0};
    op = fraglight_op(FL_LUT, &b0, sizeof b0);
    render_exec_op(&op);   /* row 1 changes binding: the next upload is a partial one */
    for (int i = 0; i < 256; i++) { g_race_rows[i][0] = 1.0f - (float)i / 512.0f; g_race_rows[i][1] = 0.5f; }
    fraglight_debug_set_upload_hook(race_hook);
    g_race_fire = 1;
    game_frame(0);
    fraglight_debug_set_upload_hook(NULL);
    CHECK(g_race_fire == 0);   /* the race window was reached */
    GLuint t = fraglight_debug_tex(0);
    CHECK(t && g_tex[t].px && g_tex[t].pxn >= sizeof g_race_rows);
    if (t && g_tex[t].px && g_tex[t].pxn >= sizeof g_race_rows) CHECK(!memcmp(g_tex[t].px, g_race_rows, sizeof g_race_rows));   /* row 0 */
    render_frame_end();
    fraglight_lut_set(0x7777, (const float(*)[2])g_fl_lut);
    game_frame(0);
    render_frame_end();
}


/* 16. GL errors of a capture's CANONICAL commands: a rejected command left the canonical output different from what
   the capture recorded - the capture is ineligible, whoever drains the error */
static void aux_frame_begin(uint32_t id) {
    interp_submission_begin(id);
    render_fill(g_aux, sizeof g_aux, 0x000000FFu, 32);
    draw_quad((uintptr_t)g_aux, 0, 0, 0);
}
static void top_transfer_of(void *src) { render_transfer(src, TOP_W, TOP_H, RFMT_RGBA8, g_disp_top, TOP_W, TOP_H, RFMT_RGBA8, 0, 0); }
static void test_canonical_gl_errors(void) {
    InterpFrameInfo fi;
    InterpFallback why;
    /* a) the canonical top-screen transfer is rejected; another GL-thread component (a platform readback...) drains
       the error before the seal (gl_err_drain): the window's sticky flag already failed the capture */
    aux_frame_begin(94);
    uint64_t disp0 = tex_content(render_debug_display_tex((uintptr_t)g_disp_top, NULL));
    g_inject_blit_err = 1;
    top_transfer_of(g_aux);
    CHECK(g_inject_blit_err == 0);
    CHECK(tex_content(render_debug_display_tex((uintptr_t)g_disp_top, NULL)) == disp0);   /* the display kept its old image */
    (void)gl_err_drain();   /* every glGetError of the port goes through gl_err_drain / gl_err_take (grep-enforced) */
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 0);
    CHECK(interp_debug_frame_info(0, &fi) && !fi.eligible && fi.why == INTERP_FB_GL_ERROR);
    CHECK(run_b(&why) == INTERP_CANONICAL && why == INTERP_FB_GL_ERROR);
    CHECK(interp_replay_output_tex() == 0);
    render_frame_end();
    /* b) a rejected canonical draw, its error drained by a later seed copy (gl_err_drain inside the capture) */
    interp_submission_begin(95);
    render_fill(g_aux, sizeof g_aux, 0x000000FFu, 32);
    g_inject_draw_err = 1;
    draw_quad((uintptr_t)g_aux, 0, 0, 0);
    CHECK(g_inject_draw_err == 0);
    draw_quad((uintptr_t)g_aux2, 0, 0, 0);   /* g_aux2 not cleared in this frame: a seed snapshot (drains first) */
    top_transfer_of(g_aux);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 0);
    CHECK(interp_debug_frame_info(0, &fi) && !fi.eligible && fi.why == INTERP_FB_GL_ERROR);
    render_frame_end();
    /* c) an error still pending at the seal (a draw after the top transfer; nothing drained it) */
    aux_frame_begin(96);
    top_transfer_of(g_aux);
    g_inject_draw_err = 1;
    draw_quad((uintptr_t)g_aux2, 0, 0, 0);
    CHECK(g_inject_draw_err == 0);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 0);
    CHECK(interp_debug_frame_info(0, &fi) && !fi.eligible && fi.why == INTERP_FB_GL_ERROR);
    render_frame_end();
    /* and recovers */
    aux_frame_begin(97);
    top_transfer_of(g_aux);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 1);
    uint64_t top = tex_content(render_debug_display_tex((uintptr_t)g_disp_top, NULL));
    CHECK(run_b(&why) == INTERP_REPLAYED);
    CHECK(tex_content(render_replay_disp_tex(0)) == top);
    render_frame_end();
}

/* 17. texture object names that cannot be bound / generated: an upload never falls through to the unit's previous
   binding (GL leaves it in place when it rejects a bind) and nothing is uploaded without an object of its own */
static void test_bind_failures(void) {
    InterpFallback why;
    InterpFrameInfo fi;
    g_tp.active = 1;
    g_tp.async = 1;
    g_tp.nreq = 0;
    g_tex1[6] ^= 0x11;
    render_mem_written(g_tex1, sizeof g_tex1);
    g_tex2[6] ^= 0x11;
    render_mem_written(g_tex2, sizeof g_tex2);
    CHECK(captured_frame(98, 0) == 1);
    size_t i1 = tex_index_of(g_tex1), i2 = tex_index_of(g_tex2);
    CHECK(i1 != (size_t)-1 && i2 != (size_t)-1);
    if (i1 == (size_t)-1 || i2 == (size_t)-1) return;
    uint32_t s1 = tp_seq_of(i1), s2 = tp_seq_of(i2);
    CHECK(s1 && s2);
    GLuint o1 = render_debug_tex_gl(i1), o2 = render_debug_tex_gl(i2);
    uint64_t c2 = tex_content(o2), p2 = tex_obj_params(o2);
    /* a) after the seal: g_tex1's replacement (32x32) binds o1 on unit 7, g_tex2's (64x64) bind is rejected - its
       upload must not re-specify o1, still bound there */
    TexpackResult r1 = {i1, s1, 32, 32, calloc(32 * 32, 4)}, r2 = {i2, s2, 64, 64, calloc(64 * 64, 4)};
    memset(r2.rgba, 0x22, 64 * 64 * 4);
    g_tp.ready[g_tp.nready++] = r1;
    g_tp.ready[g_tp.nready++] = r2;
    g_inject_bind_reject = o2;
    render_frame_end();   /* tp_drain */
    CHECK(g_inject_bind_reject == 0);   /* reached */
    CHECK(g_tex[o1].alive && g_tex[o1].w == 32);   /* o1 holds ITS replacement */
    CHECK(g_tex[o2].alive && tex_content(o2) == c2 && tex_obj_params(o2) == p2);   /* o2 untouched */
    int dirty = 0;
    render_debug_tex_info(i2, NULL, NULL, NULL, NULL, NULL, &dirty);
    CHECK(dirty);
    CHECK(render_debug_tex_gl(i1) == o1 && render_debug_tex_gl(i2) == o2);
    render_frame_end();
    /* b) the same rejected bind while a submission is captured: the capture fails (its error) */
    g_tp.nreq = 0;
    interp_submission_begin(99);
    game_frame(0);   /* g_tex2 re-uploaded (dirty) and requested again */
    s2 = tp_seq_of(i2);
    CHECK(s2 != 0);
    c2 = tex_content(o2);
    TexpackResult r3 = {i2, s2, 64, 64, calloc(64 * 64, 4)};
    g_tp.ready[g_tp.nready++] = r3;
    g_inject_bind_reject = o2;
    render_frame_end();   /* tp_drain inside the capture */
    CHECK(g_inject_bind_reject == 0);
    CHECK(tex_content(o2) == c2);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 0);
    CHECK(interp_debug_frame_info(0, &fi) && !fi.eligible && fi.why == INTERP_FB_GL_ERROR);
    render_frame_end();
    g_tp.active = 0;
    g_tp.nready = 0;
    game_frame(0);   /* settled: every texture uploaded without the pack */
    render_frame_end();
    /* c) tex_upload: the first bind of a new entry's object is rejected - the upload does not land in the object
       unit 0 still holds (g_tex1's) */
    for (size_t k = 0; k < sizeof g_tex3; k++) g_tex3[k] = (uint8_t)(k * 3 + 5);
    plain_draw_unit0(g_tex1, 16, 16);
    o1 = render_debug_tex_gl(i1);
    uint64_t c1 = tex_content(o1), p1 = tex_obj_params(o1);
    g_inject_bind_reject = g_next_id;   /* the name tex_lookup is about to generate */
    plain_draw_unit0(g_tex3, 32, 32);
    CHECK(g_inject_bind_reject == 0);
    CHECK(g_tex[o1].alive && tex_content(o1) == c1 && tex_obj_params(o1) == p1);
    size_t i3 = tex_index_of(g_tex3);
    CHECK(i3 != (size_t)-1);
    if (i3 == (size_t)-1) return;
    render_debug_tex_info(i3, NULL, NULL, NULL, NULL, NULL, &dirty);
    CHECK(dirty);   /* uploaded at its next use */
    render_frame_end();
    plain_draw_unit0(g_tex3, 32, 32);
    GLuint o3 = render_debug_tex_gl(i3);
    CHECK(o3 && g_tex[o3].alive && g_tex[o3].w == 32 && g_tex[o3].px);
    render_frame_end();
    /* d) no name at all (glGenTextures gives 0, twice: tex_lookup and tex_upload's retry): nothing uploaded, unit 0's
       previous binding untouched; inside a capture the error fails it */
    static uint8_t g_tex4[16 * 16 * 4];
    for (size_t k = 0; k < sizeof g_tex4; k++) g_tex4[k] = (uint8_t)(k * 11 + 1);
    plain_draw_unit0(g_tex1, 16, 16);
    c1 = tex_content(o1);
    interp_submission_begin(100);
    g_inject_gentex_zero = 2;
    plain_draw_unit0(g_tex4, 16, 16);
    CHECK(g_inject_gentex_zero == 0);
    CHECK(tex_content(o1) == c1);
    top_transfer_of(g_aux2);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 0);
    CHECK(interp_debug_frame_info(0, &fi) && !fi.eligible && fi.why == INTERP_FB_GL_ERROR);
    CHECK(run_b(&why) == INTERP_CANONICAL);
    render_set_texconfig(0, 0);
    render_frame_end();
    plain_draw_unit0(g_tex4, 16, 16);   /* recovers: a name and its upload */
    size_t i4 = tex_index_of(g_tex4);
    CHECK(i4 != (size_t)-1 && render_debug_tex_gl(i4) && g_tex[render_debug_tex_gl(i4)].px);
    render_set_texconfig(0, 0);
    render_frame_end();
    g_tex1[6] ^= 0x11;
    render_mem_written(g_tex1, sizeof g_tex1);
    g_tex2[6] ^= 0x11;
    render_mem_written(g_tex2, sizeof g_tex2);
    game_frame(0);
    render_frame_end();
}

/* 18. texture 0 enabled with a cube type but nothing to bind (zero size): the shader samples whatever cube map unit 3
   holds from before - never captured */
static void test_cube_zero_width(void) {
    InterpFrameInfo fi;
    interp_submission_begin(101);
    render_fill(g_main, sizeof g_main, 0x101010FFu, 32);
    render_set_target((uintptr_t)g_main, RFMT_RGBA8, 0, 0, TOP_W, TOP_H);
    render_set_viewport(0, 0, TOP_W, TOP_H);
    RFragState *f = render_frag_state();
    f->depth_test = 0; f->depth_write = 0;
    render_frag_dirty();
    render_set_program(RPROG_GR_DEFAULT);
    RTexUnit uc;
    cube_unit(&uc);
    uc.w = 0;
    render_set_texunit(0, &uc);
    render_set_texconfig(1, 0);
    geometry();
    render_draw(RPRIM_TRIANGLES, 1, 3);
    top_transfer_of(g_main);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 0);
    CHECK(interp_debug_frame_info(0, &fi) && !fi.eligible && fi.why == INTERP_FB_UNCAPTURED_DRAW);
    render_set_texconfig(0, 0);
    render_frame_end();
}

/* 19. the GL state canonical commands inherit: a capture's seed snapshots and a replay leave it exactly as it was.
   Three runs (fork): no capture; captured A; captured A + B. Each: a non-default stencil write mask, then A (seeds of
   g_main / g_depth, a cube draw on unit 0), a canonical cube draw binding another cube map on unit 3, (B), then C
   with an enabled zero-size cube unit - it samples the cube map unit 3 inherited. Everything must be identical. */
static uint8_t g_cube2[6][16 * 16 * 4];
typedef struct { uint64_t trace, result; GState g_seed, g_seal; unsigned draws; int ok; } SResult;
static void cube2_unit(RTexUnit *uc) {
    *uc = tex_unit(g_cube2[0], 16, 16);
    uc->type = 1;
    for (int i = 0; i < 6; i++) uc->cube[i] = (uintptr_t)g_cube2[i];
}
static void cube_draw_into(const void *color, const RTexUnit *uc) {
    render_set_target((uintptr_t)color, RFMT_RGBA8, 0, 0, TOP_W, TOP_H);
    render_set_viewport(0, 0, TOP_W, TOP_H);
    RFragState *f = render_frag_state();
    f->depth_test = 0; f->depth_write = 0; f->stencil_test = 0;
    render_frag_dirty();
    render_set_program(RPROG_GR_DEFAULT);
    render_set_texunit(0, uc);
    render_set_texconfig(1, 0);
    geometry();
    render_draw(RPRIM_TRIANGLES, 1, 3);
}
static void run_state_child(int capture, int with_b, SResult *out) {
    g_failures = 0;
    InterpFallback why;
    render_frame_end();
    /* inherited: stencil write mask 0x0F */
    render_set_target((uintptr_t)g_main, RFMT_RGBA8, (uintptr_t)g_depth, RDEPTH_D24S8, TOP_W, TOP_H);
    render_set_viewport(0, 0, TOP_W, TOP_H);
    RFragState *f = render_frag_state();
    f->depth_test = 1; f->depth_func = 4; f->depth_write = 1; f->blend_enable = 0;
    f->stencil_test = 1; f->stencil_func = 1; f->stencil_ref = 1; f->stencil_mask = 0xFF; f->stencil_write = 0x0F;
    f->stencil_fail = 0; f->stencil_zfail = 0; f->stencil_zpass = 3;
    render_frag_dirty();
    render_set_program(RPROG_GR_DEFAULT);
    render_set_texconfig(0, 0);
    geometry();
    render_draw(RPRIM_STRIP, 0, 4);
    f = render_frag_state();
    f->stencil_test = 0;
    render_frag_dirty();
    g_draw_trace = 0;
    unsigned d0 = g_draws;
    GLuint cwb = 0;   /* some other component's GL_COPY_WRITE_BUFFER binding: the seal's staging upload keeps it */
    glGenBuffers(1, &cwb);
    glBindBuffer(0x8F37, cwb);
    /* A */
    if (capture) interp_submission_begin(110);
    draw_quad((uintptr_t)g_main, (uintptr_t)g_depth, 1, 1);   /* g_main / g_depth loaded: seed snapshots (captured) */
    gstate_get(&out->g_seed);
    RTexUnit uc;
    cube_unit(&uc);
    cube_draw_into(g_main, &uc);
    top_transfer_of(g_main);
    if (capture) CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 1);
    gstate_get(&out->g_seal);
    /* canonical work after the seal: another cube map on unit 3 */
    RTexUnit uc2;
    cube2_unit(&uc2);
    cube_draw_into(g_aux2, &uc2);
    if (with_b) {
        GState b0, b1;
        uint64_t tr = g_draw_trace;   /* B's own draws are not canonical ones */
        unsigned dn = g_draws;
        gstate_get(&b0);
        CHECK(run_b(&why) == INTERP_REPLAYED);
        gstate_get(&b1);
        CHECK(gstate_eq(&b0, &b1));
        CHECK(no_replay_bound());
        g_draw_trace = tr;
        d0 += g_draws - dn;
    }
    /* C: an enabled cube unit with nothing to bind samples the inherited unit 3 */
    uc2.w = 0;
    cube_draw_into(g_aux2, &uc2);
    draw_quad((uintptr_t)g_main, (uintptr_t)g_depth, 1, 1);
    top_transfer_of(g_main);
    render_frame_end();
    unsigned t = 0;
    render_debug_surface_fbo((uintptr_t)g_aux2, 0, &t);
    out->result = h_mix(frame_result_hash(), tex_content(t));
    out->trace = g_draw_trace;
    out->draws = g_draws - d0;
    out->ok = g_failures == 0;
}
static void test_state_restore(void) {
    for (int i = 0; i < 6; i++) for (size_t k = 0; k < sizeof g_cube2[i]; k++) g_cube2[i][k] = (uint8_t)(k * 5 + (size_t)i * 77 + 3);
    SResult *res = mmap(NULL, 3 * sizeof(SResult), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    CHECK(res != MAP_FAILED);
    if (res == MAP_FAILED) return;
    memset(res, 0, 3 * sizeof *res);
    for (int k = 0; k < 3; k++) {
        fflush(stdout); fflush(stderr);
        pid_t pid = fork();
        if (pid == 0) { run_state_child(k > 0, k == 2, &res[k]); fflush(stdout); fflush(stderr); _exit(0); }
        int st = 0;
        waitpid(pid, &st, 0);
        CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0);
    }
    for (int k = 0; k < 3; k++) CHECK(res[k].ok && res[k].draws > 0);
    for (int k = 1; k < 3; k++) {
        CHECK(gstate_eq(&res[0].g_seed, &res[k].g_seed));   /* the seed snapshots left the GL state as it was */
        CHECK(gstate_eq(&res[0].g_seal, &res[k].g_seal));   /* so did the seal (staging upload) */
        CHECK(res[k].trace == res[0].trace);
        CHECK(res[k].result == res[0].result);
        CHECK(res[k].draws == res[0].draws);
    }
    munmap(res, 3 * sizeof(SResult));
}

/* 20. the graph of a cube draw's paired 2D binding (a render target left bound on its unit): it is read at its
   version (its twin is made and holds it) and it is never the draw's own colour attachment (feedback) */
static void test_cube_rtt_pair(void) {
    InterpFrameInfo fi;
    InterpFallback why;
    RTexUnit uc;
    cube_unit(&uc);
    /* the pair is read: g_rtt is only sampled by a pruned draw (into g_aux2), then left bound on unit 0 */
    interp_submission_begin(102);
    render_fill(g_rtt, sizeof g_rtt, 0x00FF00FFu, 32);
    render_fill(g_aux2, sizeof g_aux2, 0x000000FFu, 32);
    render_fill(g_main, sizeof g_main, 0x101010FFu, 32);
    render_set_target((uintptr_t)g_aux2, RFMT_RGBA8, 0, 0, TOP_W, TOP_H);
    render_set_viewport(0, 0, TOP_W, TOP_H);
    RFragState *f = render_frag_state();
    f->depth_test = 0; f->depth_write = 0; f->stencil_test = 0;
    render_frag_dirty();
    render_set_program(RPROG_GR_DEFAULT);
    RTexUnit ur = tex_unit(g_rtt, 64, 64);
    render_set_texunit(0, &ur);
    render_set_texconfig(1, 0);
    geometry();
    render_draw(RPRIM_STRIP, 0, 4);
    cube_draw_into(g_main, &uc);
    top_transfer_of(g_main);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 1);
    CHECK(interp_debug_frame_info(0, &fi) && fi.eligible && fi.kept < fi.nodes);
    uint64_t top = tex_content(render_debug_display_tex((uintptr_t)g_disp_top, NULL));
    CHECK(run_b(&why) == INTERP_REPLAYED);
    CHECK(tex_content(render_replay_disp_tex(0)) == top);
    CHECK(render_debug_twin_tex((uintptr_t)g_rtt, 0) != 0);
    render_frame_end();
    /* feedback: the pair is the cube draw's own colour attachment */
    interp_submission_begin(103);
    render_fill(g_aux, sizeof g_aux, 0x00FF00FFu, 32);
    render_fill(g_aux2, sizeof g_aux2, 0x000000FFu, 32);
    render_set_target((uintptr_t)g_aux2, RFMT_RGBA8, 0, 0, TOP_W, TOP_H);
    render_set_viewport(0, 0, TOP_W, TOP_H);
    render_set_program(RPROG_GR_DEFAULT);
    RTexUnit ua = tex_unit(g_aux, TOP_W, TOP_H);
    render_set_texunit(0, &ua);
    render_set_texconfig(1, 0);
    geometry();
    render_draw(RPRIM_STRIP, 0, 4);
    cube_draw_into(g_aux, &uc);   /* g_aux's texture still bound in 2D on unit 0 while g_aux is the target */
    top_transfer_of(g_aux);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 0);
    CHECK(interp_debug_frame_info(0, &fi) && !fi.eligible && fi.why == INTERP_FB_UNCAPTURED_DRAW);
    render_set_texconfig(0, 0);
    render_frame_end();
}

/* 21. each replay-side GL error check on its own: a rejected replayed blit stops the replay at that node; an error of
   a command with no check of its own (a draw) is caught at the end of the replay */
static void test_replay_errors(void) {
    InterpFrameInfo fi;
    InterpFallback why;
    /* g_aux -> g_aux2 (a transfer into a surface), sampled by the main pass: nodes run after that blit */
    interp_submission_begin(104);
    render_fill(g_aux, sizeof g_aux, 0x000000FFu, 32);
    draw_quad((uintptr_t)g_aux, 0, 0, 0);
    render_transfer(g_aux, TOP_W, TOP_H, RFMT_RGBA8, g_aux2, TOP_W, TOP_H, RFMT_RGBA8, 0, 0);
    render_fill(g_main, sizeof g_main, 0x101010FFu, 32);
    render_set_target((uintptr_t)g_main, RFMT_RGBA8, 0, 0, TOP_W, TOP_H);
    render_set_viewport(0, 0, TOP_W, TOP_H);
    RFragState *f = render_frag_state();
    f->depth_test = 0; f->depth_write = 0; f->stencil_test = 0;
    render_frag_dirty();
    render_set_program(RPROG_GR_DEFAULT);
    RTexUnit u = tex_unit(g_aux2, TOP_W, TOP_H);
    render_set_texunit(0, &u);
    render_set_texconfig(1, 0);
    geometry();
    render_draw(RPRIM_STRIP, 0, 4);
    top_transfer_of(g_main);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 1);
    CHECK(interp_debug_frame_info(0, &fi) && fi.eligible && fi.seeds_needed == 0 && fi.kept >= 5);
    uint64_t top = tex_content(render_debug_display_tex((uintptr_t)g_disp_top, NULL));
    g_inject_blit_err = 1;   /* the first replayed blit: g_aux -> g_aux2 */
    interp_debug_set_node_hook(node_hook);
    CHECK(run_b(&why) == INTERP_CANONICAL && why == INTERP_FB_MISSING_RESOURCE);
    CHECK(g_inject_blit_err == 0);
    CHECK(g_hook_calls > 0 && g_hook_calls < (int)fi.kept);   /* stopped at the blit node */
    CHECK(interp_replay_output_tex() == 0);
    /* the scan-out's draw (after every node) GL rejects: only the end-of-replay check sees it */
    g_inject_draw_err = (int)fi.kept_draws + 1;
    CHECK(run_b(&why) == INTERP_CANONICAL && why == INTERP_FB_MISSING_RESOURCE);
    CHECK(g_inject_draw_err == 0);
    CHECK(g_hook_calls == (int)fi.kept);
    CHECK(interp_replay_output_tex() == 0);
    interp_debug_set_node_hook(NULL);
    /* and the frame still replays exactly */
    CHECK(run_b(&why) == INTERP_REPLAYED);
    CHECK(tex_content(render_replay_disp_tex(0)) == top);
    render_set_texconfig(0, 0);
    render_frame_end();
}

/* 8. render_display_register bumps the configuration generation INSIDE the render lock, before the display is
   invalidated (a replay holds that lock from begin to end: its final generation check can never accept output for a
   display already invalidated). Probed at the bump: another thread asking for the render lock must still wait */
/* The probe: another thread TRIES the render lock (never blocks) and is joined before the hook returns - no timing
   window, and its result is read only after the join (no data race) */
static int g_probe_result = -1;
static void *lock_probe_thread(void *arg) {
    *(int *)arg = render_debug_trylock();   /* 1: the lock was free */
    return NULL;
}
static void cfg_probe_hook(void) {
    if (g_probe_result != -1) return;
    int free_ = -1;
    pthread_t th;
    if (pthread_create(&th, NULL, lock_probe_thread, &free_) != 0) { g_probe_result = -2; return; }
    pthread_join(th, NULL);
    g_probe_result = free_ == 0 ? 1 : 0;   /* 1: the bump happened while the render lock was held */
}
static void test_display_register_order(void) {
    InterpFallback why;
    CHECK(captured_frame(93, 0) == 1);
    g_probe_result = -1;
    interp_debug_set_cfg_hook(cfg_probe_hook);
    render_display_register(g_disp_top, sizeof g_disp_top, TOP_W, TOP_H, RFMT_RGBA8);
    interp_debug_set_cfg_hook(NULL);
    CHECK(g_probe_result == 1);
    CHECK(run_b(&why) == INTERP_CANONICAL && why == INTERP_FB_CFG_GEN);
    render_frame_end();
    game_frame(0);   /* the display image is made again */
    render_frame_end();
}

/* ================================================================== reviewer probes (round 4) */

/* differential runs: `scen(v)` for v = 0 .. n-1, each in a forked child from the same state; what each rendered and
   the canonical GL objects / context state it left, all name-free */
typedef struct { uint64_t trace, result, objs, gs; unsigned draws, dfb, bound_del; int fails, ok; } DResult;
static uint64_t objs_hash(void) {   /* every texture entry's object: content + raw (object) parameters */
    uint64_t h = 5;
    size_t n = render_debug_tex_count();
    for (size_t i = 0; i < n; i++) {
        GLuint t = render_debug_tex_gl(i);
        h = h_mix(h_mix(h, tex_content(t)), tex_obj_params(t));
    }
    return h;
}
static uint64_t gstate_hash(void) {   /* the GL context state, names replaced by what they name */
    GState x;
    gstate_get(&x);
    uint64_t h = 17;
    for (int u = 0; u < 8; u++) {
        h = h_mix(h_mix(h, tex_content(x.t2d[u])), tex_obj_params(x.t2d[u]));
        h = h_mix(h_mix(h, tex_content(x.tcube[u])), tex_obj_params(x.tcube[u]));
        h = h_mix(h, x.samp[u] ? 1 : 0);
        x.t2d[u] = x.tcube[u] = x.samp[u] = 0;
    }
    h = h_mix(h, x.draw_fbo && x.draw_fbo < MAXN ? tex_content(g_fbo[x.draw_fbo].color) : 0);
    h = h_mix(h, x.read_fbo && x.read_fbo < MAXN ? tex_content(g_fbo[x.read_fbo].color) : 0);
    x.draw_fbo = x.read_fbo = x.prog = x.vao = x.array_buf = x.copy_write_buf = 0;
    return h_bytes(h, &x, sizeof x);   /* ga (generic attribute values) included */   /* the active unit and every other piece of state as is */
}
static void diff_run(void (*scen)(int), int n, DResult *out) {
    DResult *m = mmap(NULL, (size_t)n * sizeof *m, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    CHECK(m != MAP_FAILED);
    if (m == MAP_FAILED) return;
    memset(m, 0, (size_t)n * sizeof *m);
    for (int v = 0; v < n; v++) {
        fflush(stdout); fflush(stderr);
        pid_t pid = fork();
        if (pid == 0) {
            g_failures = 0;
            g_canon_trace = 0;
            g_canon_draws = 0;
            g_default_fb_touch = 0;
            g_canon_bound_deletes = 0;
            scen(v);
            m[v].trace = g_canon_trace;
            m[v].result = frame_result_hash();
            m[v].objs = objs_hash();
            m[v].gs = gstate_hash();
            m[v].draws = g_canon_draws;
            m[v].dfb = g_default_fb_touch;
            m[v].bound_del = g_canon_bound_deletes;
            m[v].fails = g_failures;
            m[v].ok = 1;
            fflush(stdout); fflush(stderr);
            _exit(0);
        }
        int st = 0;
        waitpid(pid, &st, 0);
        CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0);
    }
    memcpy(out, m, (size_t)n * sizeof *m);
    munmap(m, (size_t)n * sizeof *m);
    for (int v = 0; v < n; v++) CHECK(out[v].ok && out[v].fails == 0 && out[v].draws > 0);
}
static void diff_same(const DResult *r, int n, const char *what) {
    for (int v = 0; v < n; v++)
        if (r[v].trace != r[0].trace || r[v].result != r[0].result || r[v].objs != r[0].objs || r[v].gs != r[0].gs ||
            r[v].draws != r[0].draws)
            fprintf(stderr, "  %s: diff run %d: trace %016llx result %016llx objs %016llx gs %016llx draws %u (run 0: draws %u)\n", what, v,
                    (unsigned long long)r[v].trace, (unsigned long long)r[v].result, (unsigned long long)r[v].objs,
                    (unsigned long long)r[v].gs, r[v].draws, r[0].draws);
    for (int v = 1; v < n; v++) {
        CHECK(r[v].trace == r[0].trace);
        CHECK(r[v].result == r[0].result);
        CHECK(r[v].objs == r[0].objs);
        CHECK(r[v].gs == r[0].gs);
        CHECK(r[v].draws == r[0].draws);
    }
}
static void draw_units_into(const void *color, const RTexUnit *u0, const RTexUnit *u1) {
    render_set_target((uintptr_t)color, RFMT_RGBA8, 0, 0, TOP_W, TOP_H);
    render_set_viewport(0, 0, TOP_W, TOP_H);
    RFragState *f = render_frag_state();
    f->depth_test = 0; f->depth_write = 0; f->stencil_test = 0; f->blend_enable = 0;
    render_frag_dirty();
    render_set_program(RPROG_GR_DEFAULT);
    render_set_texunit(0, u0);
    if (u1) render_set_texunit(1, u1);
    render_set_texconfig(u1 ? 3 : 1, 0);
    geometry();
    render_draw(RPRIM_STRIP, 0, 4);
}

/* Actual native upload, decode, dirty index, draw and capture lifetime. A
 * level-zero hash alone cannot establish equality of the lower mip. */
extern size_t render_debug_tex_proof_bytes(void);
typedef struct {
    uint8_t mip_bytes[5][sizeof g_reuse_probe_bytes];
    uint64_t content[5], params[5];
    uint64_t draw_trace;
    unsigned draws;
} ReusePolicyReceipt;
static void reuse_policy_snapshot(ReusePolicyReceipt *r, unsigned stage, GLuint tex) {
    CHECK(g_reuse_probe_tex == tex && g_tex[tex].pxn == 16*16*4 && g_tex[tex].px);
    memcpy(r->mip_bytes[stage], g_reuse_probe_bytes, sizeof g_reuse_probe_bytes);
    if (g_tex[tex].px && g_tex[tex].pxn == 16*16*4)
        CHECK(!memcmp(g_tex[tex].px, g_reuse_probe_bytes, 16*16*4));
    r->content[stage] = tex_content(tex);
    r->params[stage] = tex_obj_params(tex);
}
static void test_native_texture_upload_reuse(void) {
    /* Run every policy from the same parent before its first native upload
     * (the production policy is cached once per process). Fixed expectations
     * here are independent of the renderer's environment parsing. */
    static const struct { const char *name, *opt, *veto, *dump; bool reuse; } cases[] = {
        {"default", NULL, NULL, NULL, false},
        {"opt-in", "1", NULL, NULL, true},
        {"veto", "1", "1", NULL, false},
        {"explicit-zero", "0", NULL, NULL, false},
        {"invalid-opt-in", "true", NULL, NULL, false},
        {"legacy-presence-veto", "1", "0", NULL, false},
        {"dump-veto", "1", NULL, "/dev/null", false},
    };
    enum { N = sizeof cases / sizeof cases[0] };
    CHECK(render_stats().tex_uploads == 0 && render_debug_tex_proof_bytes() == 0);
    ReusePolicyReceipt *receipts = mmap(NULL, N*sizeof *receipts, PROT_READ|PROT_WRITE, MAP_SHARED|MAP_ANONYMOUS, -1, 0);
    CHECK(receipts != MAP_FAILED);
    if (receipts == MAP_FAILED) return;
    memset(receipts, 0, N*sizeof *receipts);
    for (unsigned k = 0; k < N; k++) {
      fflush(stdout); fflush(stderr);
      pid_t pid = fork(); CHECK(pid >= 0);
      if (pid == 0) {
        if (cases[k].opt) setenv("ALBW_DVR_TEXUPLOAD_REUSE", cases[k].opt, 1); else unsetenv("ALBW_DVR_TEXUPLOAD_REUSE");
        if (cases[k].veto) setenv("ALBW_NO_TEXUPLOAD_REUSE", cases[k].veto, 1); else unsetenv("ALBW_NO_TEXUPLOAD_REUSE");
        if (cases[k].dump) setenv("ALBW_TEX_DUMP_DIR", cases[k].dump, 1); else unsetenv("ALBW_TEX_DUMP_DIR");
        ReusePolicyReceipt *r = &receipts[k];
        static uint8_t raw[16 * 16 * 4 + 8 * 8 * 4 + 16 * 16 * 4];
        for (size_t i = 0; i < sizeof raw; i++) raw[i] = (uint8_t)(i * 13 + 7);
        RTexUnit u = tex_unit(raw, 16, 16);
        u.min = 1; u.max_level = 1;
        bool reuse = cases[k].reuse;
        g_reuse_probe_on = 1;
        unsigned before_draws = g_draws;
        interp_submission_begin(1200);
        draw_units_into(g_main, &u, NULL);
        top_transfer_of(g_main);
        CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 1);
        size_t idx = tex_index_of(raw);
        CHECK(idx != (size_t)-1);
        if (idx == (size_t)-1) _exit(1);
        GLuint tex = render_debug_tex_gl(idx);
        uint64_t digest = tex_content(tex);
        CHECK(g_tex[tex].w == 16 && g_tex[tex].h == 16 && g_tex[tex].mip != 0);
        CHECK(g_reuse_probe_levels == 2);
        CHECK(render_debug_tex_proof_bytes() == (reuse ? sizeof g_reuse_probe_bytes : 0));
        reuse_policy_snapshot(r, 0, tex);
        render_frame_end();
        uint64_t uploads = render_stats().tex_uploads;
        /* Notifications inside the decoded bytes and outside the actual
         * mip chain (but inside the conservative dirty span). */
        for (int i = 0; i < 20; i++) {
            render_mem_written(raw + (i & 1 ? 0 : 16*16*4+8*8*4), 1);
            draw_units_into(g_main, &u, NULL);
            CHECK(render_debug_tex_gl(idx) == tex && tex_content(tex) == digest);
        }
        CHECK(render_stats().tex_uploads - uploads == (reuse ? 0u : 20u));
        CHECK(g_reuse_probe_levels == (reuse ? 2u : 42u));
        reuse_policy_snapshot(r, 1, tex);
        CHECK(!memcmp(r->mip_bytes[0], r->mip_bytes[1], sizeof g_reuse_probe_bytes));
        InterpFrameInfo fi;
        CHECK(interp_debug_frame_info(0, &fi) && fi.eligible == reuse);
        /* Lower mip only: identical level-zero hash, different exact bytes. */
        raw[16*16*4+9] ^= 0x55;
        render_mem_written(raw + 16*16*4+9, 1);
        uploads = render_stats().tex_uploads;
        draw_units_into(g_main, &u, NULL);
        CHECK(render_stats().tex_uploads == uploads + 1 && tex_content(tex) != digest);
        CHECK(interp_debug_frame_info(0, &fi) && !fi.eligible);
        reuse_policy_snapshot(r, 2, tex);
        CHECK(!memcmp(r->mip_bytes[0], r->mip_bytes[2], 16*16*4));
        CHECK(memcmp(r->mip_bytes[0]+16*16*4, r->mip_bytes[2]+16*16*4, 8*8*4));
        digest = tex_content(tex);
        /* Save load explicitly drops every proof. */
        render_ss_loaded();
        uploads = render_stats().tex_uploads;
        draw_units_into(g_main, &u, NULL);
        CHECK(render_stats().tex_uploads == uploads + 1 && tex_content(tex) == digest);
        reuse_policy_snapshot(r, 3, tex);
        CHECK(!memcmp(r->mip_bytes[2], r->mip_bytes[3], sizeof g_reuse_probe_bytes));
        /* A failed GL upload must never establish a proof of those bytes. */
        raw[0] ^= 0x71;
        render_mem_written(raw, 1);
        g_inject_teximage_oom = 1;
        draw_units_into(g_main, &u, NULL);
        CHECK(g_inject_teximage_oom == 0);
        render_mem_written(raw, 1);
        uploads = render_stats().tex_uploads;
        draw_units_into(g_main, &u, NULL);
        CHECK(render_stats().tex_uploads == uploads + 1 && tex_content(tex) != digest);
        reuse_policy_snapshot(r, 4, tex);
        r->draw_trace = g_draw_trace;
        r->draws = g_draws - before_draws;
        CHECK(render_debug_tex_proof_bytes() == (reuse ? sizeof g_reuse_probe_bytes : 0));
        if (!g_failures) fprintf(stderr, "Native upload reuse (%s): %u/20 unchanged uploads avoided; exact mip mutation, capture, state load and failed upload PASS\n", cases[k].name, reuse ? 20 : 0);
        _exit(g_failures ? 1 : 0);
      }
      if (pid < 0) break;
      int status = 0; CHECK(waitpid(pid, &status, 0) == pid); CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    }
    for (unsigned k = 1; k < N; k++) CHECK(!memcmp(&receipts[0], &receipts[k], sizeof *receipts));
    if (!g_failures) fprintf(stderr, "Native upload policy: all seven modes exact RGBA mip bytes, texture parameters and canonical draw trace PASS\n");
    munmap(receipts, N*sizeof *receipts);
}

/* probe 1: a rejected canonical draw whose error a program-binary save drains (platform.c's drain / get / drain
   around glGetProgramBinary) before anything of the renderer checks: the capture still fails (sticky window flag) */
static void test_probe_shader_cache_drain(void) {
    InterpFrameInfo fi;
    unsigned g0 = g_binary_gets;
    interp_submission_begin(200);
    render_fill(g_aux, sizeof g_aux, 0x000000FFu, 32);
    g_inject_draw_err = 1;
    draw_quad((uintptr_t)g_aux, 0, 0, 0);   /* rejected: GL_INVALID_OPERATION pending */
    CHECK(g_inject_draw_err == 0);
    render_set_program_variant(RPROG_H3D_DEFAULT, 77);   /* never built: built (and its binary saved) right here */
    render_set_texconfig(0, 0);
    geometry();
    render_draw(RPRIM_STRIP, 0, 4);
    CHECK(g_binary_gets > g0);   /* the save's drain ran inside the capture */
    top_transfer_of(g_aux);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 0);
    CHECK(interp_debug_frame_info(0, &fi) && !fi.eligible && fi.why == INTERP_FB_GL_ERROR);
    InterpFallback why;
    CHECK(run_b(&why) == INTERP_CANONICAL && why == INTERP_FB_GL_ERROR);
    render_set_program(RPROG_GR_DEFAULT);
    render_frame_end();
}

/* probe 2 (GLES): glUnmapBuffer reports GL_FALSE for the stream buffer: the data is re-specified and uploaded again
   (the canonical draws fetch exactly the bytes they would have), and the capture fails */
static void scen_unmap(int inject) {
    InterpFrameInfo fi;
    interp_submission_begin(210);
    render_fill(g_aux, sizeof g_aux, 0x000000FFu, 32);
    draw_quad((uintptr_t)g_aux, 0, 0, 0);
    unsigned u0 = g_unmaps;
    g_inject_unmap_false = inject;
    draw_quad((uintptr_t)g_aux, 0, 0, 0);   /* its vertex stream: the unmap fails */
    CHECK(g_inject_unmap_false == 0);
    CHECK(g_unmaps > u0);
    draw_quad((uintptr_t)g_aux, 0, 0, 0);   /* streams after the re-specified one */
    top_transfer_of(g_aux);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == !inject);
    CHECK(interp_debug_frame_info(0, &fi) && fi.eligible == !inject);
    if (inject) CHECK(fi.why == INTERP_FB_GL_ERROR);
    render_frame_end();
    game_frame(0);   /* the next frame streams normally */
    render_frame_end();
}
static void test_probe_unmap_false(void) {
    if (!g_gl_es) return;   /* the mapped stream path is the GLES one */
    DResult r[2];
    diff_run(scen_unmap, 2, r);
    diff_same(r, 2, "scen_unmap");
}

/* probe 4: one texture on units 0 and 1, unit 1 asking for mipmaps and another filter (the entry is re-uploaded with
   its mip chain while unit 0 holds it): canonical renders exactly the same with and without the captures */
static void alias_units(RTexUnit *u0, RTexUnit *u1) {
    *u0 = tex_unit(g_tex3, 32, 32);   /* LINEAR: the base level only */
    *u1 = *u0;
    u1->min = 5; u1->mag = 0; u1->max_level = 2;   /* LINEAR_MIPMAP_LINEAR over 3 levels, NEAREST */
}
static void scen_alias(int cap) {
    RTexUnit u0, u1;
    alias_units(&u0, &u1);
    if (cap) interp_submission_begin(220);
    render_fill(g_aux2, sizeof g_aux2, 0x000000FFu, 32);
    draw_units_into(g_aux2, &u0, NULL);
    top_transfer_of(g_aux2);
    if (cap) interp_submission_seal((uintptr_t)g_disp_top);   /* retained: names g_tex3's object */
    render_frame_end();
    if (cap) interp_submission_begin(221);
    render_fill(g_aux2, sizeof g_aux2, 0x000000FFu, 32);
    draw_units_into(g_aux2, &u0, NULL);
    draw_units_into(g_aux2, &u0, &u1);
    draw_units_into(g_aux2, &u0, &u1);
    top_transfer_of(g_aux2);
    if (cap) {
        interp_submission_seal((uintptr_t)g_disp_top);
        InterpFallback why;
        replay_exact(top_now(), &why);   /* aliased units replay exactly as canonical sampled them, or fall back */
    }
    render_frame_end();
    draw_units_into(g_aux2, &u0, &u1);
    draw_units_into(g_aux2, &u0, NULL);
    render_set_texconfig(0, 0);
    render_frame_end();
}
static void test_probe_two_unit_alias(void) {
    for (size_t k = 0; k < sizeof g_tex3; k++) g_tex3[k] = (uint8_t)(k * 3 + 5);
    render_mem_written(g_tex3, sizeof g_tex3);
    DResult r[2];
    diff_run(scen_alias, 2, r);
    diff_same(r, 2, "scen_alias");
}

/* probe 5: the replay's sampler state never stays on a unit / object canonical uses: a canonical cube draw right after
   a replay (different wrap / filter on the cube) samples with its own parameters */
static void scen_cube_leak(int replay) {
    InterpFallback why;
    plain_draw_unit0(g_tex1, 16, 16);
    render_frame_end();
    cube_first_frame(230);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 1);
    if (replay) {
        /* sampler bindings another GL user left (the canonical path binds none): put back exactly, not to zero */
        GLuint fs[2];
        mk_GenSamplers(2, fs);
        mk_BindSampler(1, fs[0]);
        mk_BindSampler(3, fs[1]);
        CHECK(run_b(&why) == INTERP_REPLAYED);
        CHECK(g_live_param_writes == 0);
        CHECK(G.samp[1] == fs[0] && G.samp[3] == fs[1]);
        mk_BindSampler(1, 0);
        mk_BindSampler(3, 0);
    }
    RTexUnit uc;
    cube_unit(&uc);
    uc.wrap_s = 2; uc.wrap_t = 3; uc.min = 0; uc.mag = 0;
    cube_draw_into(g_main, &uc);
    cube_unit(&uc);
    cube_draw_into(g_main, &uc);
    render_set_texconfig(0, 0);
    render_frame_end();
}
static void test_probe_cube_sampler_leak(void) {
    DResult r[2];
    diff_run(scen_cube_leak, 2, r);
    diff_same(r, 2, "scen_cube_leak");
}

/* probe 6: no framebuffer name for the capture's seed snapshots (depth and colour): the default framebuffer's read /
   draw buffers are never touched, canonical renders the same, the capture is rejected */
static void scen_zero_fbo(int inject) {
    InterpFrameInfo fi;
    game_frame(0);
    render_frame_end();
    g_genfbo_zero_hits = 0;
    interp_debug_set_seeding(1);
    interp_submission_begin(240);
    g_inject_genfbo_zero = inject;
    game_frame(1);   /* g_main / g_depth from before the capture: seeds at their first touch */
    g_inject_genfbo_zero = 0;
    CHECK(!inject || g_genfbo_zero_hits > 0);   /* the seeds' framebuffers were asked for */
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == !inject);
    CHECK(interp_debug_frame_info(0, &fi) && fi.eligible == !inject);
    CHECK(g_default_fb_touch == 0);
    render_frame_end();
    game_frame(0);
    render_frame_end();
}
static void test_probe_zero_fbo(void) {
    DResult r[2];
    diff_run(scen_zero_fbo, 2, r);
    diff_same(r, 2, "scen_zero_fbo");
    CHECK(r[0].dfb == 0 && r[1].dfb == 0);
}

/* probe 7: an inherited binding (unit 0's 2D binding under a cube draw, from before the capture) whose texture is then
   re-uploaded: no object canonical has bound is ever deleted (no capture-side copy / retirement of canonical
   objects), and the later cube draws see the same binding with and without the captures */
static void scen_inherited(int cap) {
    plain_draw_unit0(g_tex2, 32, 32);   /* unit 0: g_tex2's object, inherited by the cube draws below */
    if (cap) {
        cube_first_frame(250);
        CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 1);
        InterpFallback why;
        CHECK(replay_exact(top_now(), &why) == INTERP_REPLAYED);   /* the inherited pair, replayed */
    } else {
        cube_first_body();
    }
    g_tex2[9] ^= 0x7E;
    render_mem_written(g_tex2, sizeof g_tex2);
    RTexUnit uc, u2 = tex_unit(g_tex2, 32, 32);
    cube_unit(&uc);
    draw_units_into(g_main, &uc, &u2);   /* unit 0 cube (keeps the 2D binding), unit 1 re-uploads g_tex2 in place */
    render_frame_end();
    if (cap) {   /* the retained frame samples the re-uploaded object: never replayed from its new storage */
        InterpFallback why;
        CHECK(run_b(&why) != INTERP_REPLAYED);
    }
    for (uint32_t k = 0; k < 2; k++) {   /* frames binding no texture: the retained frame naming the object leaves */
        if (cap) interp_submission_begin(251 + k);
        render_fill(g_aux, sizeof g_aux, 0x000000FFu, 32);
        top_transfer_of(g_aux);
        if (cap) interp_submission_seal((uintptr_t)g_disp_top);
        render_frame_end();
    }
    for (int k = 0; k < 3; k++) render_frame_end();   /* maintenance: every fence signalled */
    cube_draw_into(g_main, &uc);   /* samples unit 0's inherited 2D binding */
    render_set_texconfig(0, 0);
    render_frame_end();
    g_tex2[9] ^= 0x7E;
    render_mem_written(g_tex2, sizeof g_tex2);
    CHECK(g_canon_bound_deletes == 0);
    size_t i2 = tex_index_of(g_tex2);
    CHECK(i2 != (size_t)-1 && g_tex[render_debug_tex_gl(i2)].alive);
}
static void test_probe_inherited_binding(void) {
    DResult r[2];
    diff_run(scen_inherited, 2, r);
    diff_same(r, 2, "scen_inherited");
    CHECK(r[0].bound_del == 0 && r[1].bound_del == 0);
}

/* the cube pair's binding query (unit 0's 2D binding not known to the shadows: right after render_frame_end) puts the
   physical active unit back: the next cube draw's parameter changes reach the cube map (as without a capture) */
static void scen_cube_pair_unit(int cap) {
    plain_draw_unit0(g_tex1, 16, 16);
    render_frame_end();   /* GL shadows invalidated: rcap_cube_pair queries */
    if (cap) cube_first_frame(260);
    else cube_first_body();
    RTexUnit uc;
    cube_unit(&uc);
    uc.wrap_s = 3; uc.min = 0; uc.mag = 0;   /* parameters set on unit 3 through the active-unit shadow */
    cube_draw_into(g_main, &uc);
    if (cap) interp_submission_seal((uintptr_t)g_disp_top);
    render_set_texconfig(0, 0);
    render_frame_end();
}
static void test_cube_pair_active_unit(void) {
    DResult r[2];
    diff_run(scen_cube_pair_unit, 2, r);
    diff_same(r, 2, "scen_cube_pair_unit");
}

/* the block copy's rejected blit (render_block_copy into the top display inside a capture): the capture fails */
static void test_block_copy_error(void) {
    InterpFrameInfo fi;
    aux_frame_begin(270);
    g_inject_blit_err = 1;
    render_block_copy(g_aux, g_disp_top, sizeof g_aux);
    CHECK(g_inject_blit_err == 0);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 0);
    CHECK(interp_debug_frame_info(0, &fi) && !fi.eligible && fi.why == INTERP_FB_GL_ERROR);
    render_frame_end();
    aux_frame_begin(271);   /* and recovers */
    render_block_copy(g_aux, g_disp_top, sizeof g_aux);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 1);
    uint64_t top = tex_content(render_debug_display_tex((uintptr_t)g_disp_top, NULL));
    InterpFallback why;
    CHECK(run_b(&why) == INTERP_REPLAYED);
    CHECK(tex_content(render_replay_disp_tex(0)) == top);
    render_frame_end();
}

/* ================================================================== review regressions (4) */

/* C1: one object on units 0 and 1 with different sampler requests. bind_unit writes the parameters into the object
   per unit, so canonically BOTH units sample with the last unit's; the replay (a sampler object per unit) must
   sample exactly that too - a 2D texture entry and a render target alike */
static void alias_frame(uint32_t id, const RTexUnit *u0, const RTexUnit *u1) {
    interp_submission_begin(id);
    render_fill(g_aux2, sizeof g_aux2, 0x000000FFu, 32);
    draw_units_into(g_aux2, u0, u1);
    top_transfer_of(g_aux2);
}
static void test_r4_alias_replay(void) {
    InterpFallback why;
    RTexUnit a0 = tex_unit(g_tex2, 32, 32), a1 = a0;
    a0.wrap_s = a0.wrap_t = 2; a0.min = 3; a0.mag = 1;   /* REPEAT, LINEAR */
    a1.wrap_s = a1.wrap_t = 0; a1.min = 0; a1.mag = 0;   /* CLAMP_TO_EDGE, NEAREST */
    alias_frame(300, &a0, &a1);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 1);
    CHECK(replay_exact(top_now(), &why) == INTERP_REPLAYED);
    render_set_texconfig(0, 0);
    render_frame_end();
    /* the render target g_rtt on both units */
    render_fill(g_rtt, sizeof g_rtt, 0x336699FFu, 32);
    RTexUnit r0 = tex_unit(g_rtt, 64, 64), r1 = r0;
    r0.wrap_s = r0.wrap_t = 2; r0.min = 3; r0.mag = 1;
    r1.wrap_s = r1.wrap_t = 3; r1.min = 0; r1.mag = 0;   /* MIRRORED_REPEAT, NEAREST */
    interp_submission_begin(301);
    render_fill(g_rtt, sizeof g_rtt, 0x336699FFu, 32);
    render_fill(g_aux2, sizeof g_aux2, 0x000000FFu, 32);
    draw_units_into(g_aux2, &r0, &r1);
    top_transfer_of(g_aux2);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 1);
    CHECK(replay_exact(top_now(), &why) == INTERP_REPLAYED);
    render_set_texconfig(0, 0);
    render_frame_end();
}

/* C4: a cube on unit 1 keeps unit 1's 2D binding, which the shader still samples (tex1); its object's parameters can
   change after the seal. Unit 0's cube is sampled from texcube0 only (unit 0's 2D binding is never read): unaffected */
static void test_r4_cube_pair_unit1(void) {
    InterpFallback why;
    InterpFrameInfo fi;
    RTexUnit p0 = tex_unit(g_tex1, 16, 16), pa = tex_unit(g_tex2, 32, 32);
    pa.wrap_s = pa.wrap_t = 2;
    draw_units_into(g_aux2, &p0, &pa);   /* unit 1: g_tex2's object, REPEAT */
    interp_submission_begin(310);
    render_fill(g_aux2, sizeof g_aux2, 0x000000FFu, 32);
    RTexUnit uc;
    cube_unit(&uc);
    draw_units_into(g_aux2, &p0, &uc);   /* unit 1 cube: unit 1's 2D binding (g_tex2) stays and is sampled */
    top_transfer_of(g_aux2);
    int sealed = interp_submission_seal((uintptr_t)g_disp_top);
    uint64_t top = top_now();
    RTexUnit pb = pa;
    pb.wrap_s = pb.wrap_t = 0; pb.min = 0; pb.mag = 0;
    draw_units_into(g_main, &p0, &pb);   /* canonical after the seal: g_tex2's object gets other parameters */
    CHECK(replay_exact(top, &why) == INTERP_CANONICAL);
    CHECK(!sealed && interp_debug_frame_info(0, &fi) && fi.why == INTERP_FB_UNCAPTURED_DRAW);
    render_set_texconfig(0, 0);
    render_frame_end();
}

/* C2: the first bind of a fresh texture / framebuffer name is rejected (GL keeps the unit's / target's previous
   binding): nothing is written through the previous binding - canonical renders exactly as without the fault */
static void scen_seed_bind(int v) {
    game_frame(0);
    render_frame_end();
    interp_debug_set_seeding(1);
    interp_submission_begin(320);
    if (v == 1) g_inject_bind_reject_next = 1;   /* the first seed's texture */
    if (v == 2) g_inject_fresh_fbo_bind = 0;     /* the first seed's framebuffer */
    game_frame(1);   /* g_main / g_depth from before the capture: seeded at their first touch */
    CHECK(g_inject_bind_reject_next == 0 && g_inject_bind_reject == 0 && g_inject_fresh_fbo_bind == -1);
    g_inject_fresh_fbo_bind = -1;
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == !v);
    render_frame_end();
    game_frame(0);
    render_frame_end();
}
static void test_r4_seed_bind(void) {
    DResult r[3];
    diff_run(scen_seed_bind, 3, r);
    diff_same(r, 3, "scen_seed_bind");
}

/* C2 (replay side), C5: a process's FIRST replay allocates the replay-owned LUT textures, samplers and combined
   framebuffers. A rejected first bind writes nothing into the canonical object still bound there; an allocation
   error is the replay's own (never drained away before it is judged); a framebuffer that was never bound is never
   cached - the next replay renders exactly */
static void scen_first_replay(int v) {
    InterpFallback why;
    game_frame(0);
    render_frame_end();
    CHECK(captured_frame(1, 0) == 1);
    uint64_t top = top_now();
    unsigned fl0 = fraglight_debug_tex(0), fog0 = render_debug_fog_tex(0);
    uint64_t flc = tex_content(fl0), fogc = tex_content(fog0);
    if (v == 1) g_inject_fresh_bind_unit = 4 + 1;   /* FL_LUT_UNIT: the replay LUT texture's first bind */
    if (v == 2) g_inject_fresh_bind_unit = 6 + 1;   /* FOG_LUT_UNIT */
    if (v == 3) g_inject_gensamp_err = 1;           /* the replay samplers: names, and GL_OUT_OF_MEMORY */
    if (v >= 4 && v < 12) g_inject_fresh_fbo_bind = v - 4;   /* each fresh framebuffer the replay binds, in turn */
    if (v == 12) g_inject_genvao_zero = 1;          /* the replay VAO: no name (GLES: VAO 0 is a real object) */
    if (v == 13) g_inject_fresh_vao_bind = 1;       /* the replay VAO's first bind (the previous VAO stays bound) */
    InterpStatus s = replay_exact(top, &why);   /* run_b: VAO 0 and every canonical VAO untouched */
    int hit = v && !g_inject_fresh_bind_unit && !g_inject_gensamp_err && g_inject_fresh_fbo_bind == -1 &&
              !g_inject_genvao_zero && !g_inject_fresh_vao_bind;
    g_inject_fresh_bind_unit = 0;
    g_inject_gensamp_err = 0;
    g_inject_fresh_fbo_bind = -1;
    g_inject_genvao_zero = g_inject_fresh_vao_bind = 0;
    if (v && (v < 4 || v >= 12)) CHECK(hit);
    if (hit) CHECK(s == INTERP_CANONICAL);
    if (!v) CHECK(s == INTERP_REPLAYED);
    CHECK(tex_content(fl0) == flc && tex_content(fog0) == fogc);   /* the canonical LUTs untouched */
    render_frame_end();
    CHECK(captured_frame(2, 0) == 1);   /* recovers: the next replay renders exactly */
    CHECK(replay_exact(top_now(), &why) == INTERP_REPLAYED);
    render_frame_end();
    game_frame(0);
    render_frame_end();
}
static void test_r4_first_replay(void) {
    enum { N = 14 };
    DResult r[N];
    diff_run(scen_first_replay, N, r);
    diff_same(r, N, "scen_first_replay");
}

/* C3: the replay's fog LUT. (a) a rejected upload is never taken as current by a later replay; (b) a key first
   registered after the seal cannot turn on fog the canonical frame did not have */
static void fog_frame(uint32_t id, uint32_t key) {
    interp_submission_begin(id);
    render_fill(g_aux, sizeof g_aux, 0x000000FFu, 32);
    ROp fog;
    memset(&fog, 0, sizeof fog);
    fog.type = ROP_FOG;
    fog.u.fog.mode = 5;
    fog.u.fog.rgb[0] = 10; fog.u.fog.rgb[2] = 220;
    fog.u.fog.key = key;
    render_exec_op(&fog);
    draw_quad((uintptr_t)g_aux, 0, 0, 0);
    fog.u.fog.mode = 0;
    render_exec_op(&fog);
    top_transfer_of(g_aux);
}
static void test_r4_fog(void) {
    InterpFallback why;
    static float lut2[128][2], lut3[128][2];
    for (int i = 0; i < 128; i++) { lut2[i][0] = 1.0f - (float)i / 128.0f; lut2[i][1] = 0.5f; lut3[i][0] = 0.25f; lut3[i][1] = 0.0f; }
    render_fog_lut_set(0x52525252u, lut2);
    fog_frame(330, 0x52525252u);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 1);
    uint64_t top = top_now();
    g_inject_teximage_oom = 1;   /* the replay LUT upload of the new key */
    CHECK(replay_exact(top, &why) == INTERP_CANONICAL);
    CHECK(g_inject_teximage_oom == 0);
    CHECK(replay_exact(top, &why) == INTERP_REPLAYED);   /* uploaded again, exact */
    render_frame_end();
    fog_frame(331, 0x53535353u);   /* not registered: canonical draws without fog */
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 1);
    top = top_now();
    render_fog_lut_set(0x53535353u, lut3);
    CHECK(replay_exact(top, &why) == INTERP_CANONICAL);
    render_frame_end();
}

/* C5: GL errors of interpolation-only work (a failed staging buffer name, a failed replay fence) are taken where
   they happen: none is left pending for the next capture window to (wrongly) blame its submission for */
static void test_r4_error_leaks(void) {
    InterpFallback why;
    InterpFrameInfo fi;
    interp_reset();   /* frame-owned buffers retired: the next seal names new ones */
    aux_frame_begin(340);
    top_transfer_of(g_aux);
    g_inject_genbuf_zero = 1;
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 0);
    CHECK(g_inject_genbuf_zero == 0);
    CHECK(interp_debug_frame_info(0, &fi) && fi.why == INTERP_FB_MISSING_RESOURCE);
    render_frame_end();
    aux_frame_begin(341);
    top_transfer_of(g_aux);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 1);
    g_inject_fence_err = 1;
    CHECK(replay_exact(top_now(), &why) == INTERP_REPLAYED);   /* the fence follows the output: it is unaffected */
    CHECK(g_inject_fence_err == 0);
    render_frame_end();
    aux_frame_begin(342);
    top_transfer_of(g_aux);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 1);
    render_frame_end();
}

/* I1: the H3D index upload goes through GL_COPY_WRITE_BUFFER and puts the binding it found back */
static void test_r4_h3d_copy_write(void) {
    if (!g_h3d_on) return;
    GLuint b = 0;
    mk_glGenBuffers(1, &b);
    mk_glBindBuffer(0x8F37, b);
    uint16_t *ix = (uint16_t *)(void *)(g_low + 0x400);
    render_mem_written(ix, 12);   /* the index buffer is uploaded again at its next draw */
    unsigned cw0 = g_copy_write_specs;
    game_frame(0);
    CHECK(g_copy_write_specs > cw0);
    CHECK(G.copy_write_buf == b);
    mk_glBindBuffer(0x8F37, 0);
    render_frame_end();
}


/* ================================================================== closure re-check regressions (review 4) */

/* CRITICAL: the replay's scan-out texture / framebuffer re-made at a new output size. A rejected first bind of either
   specifies / attaches nothing through what stays bound - unit 0: the canonical texture entry (g_tex1) the replay's
   last draw sampled (run_b: no parameter write; the object's content and later canonical samples the same); the
   previous framebuffer: a replay twin's (no re-attachment). The replay falls back */
static void scen_scanout_bind(int v) {
    InterpFallback why;
    RTexUnit u0 = tex_unit(g_tex1, 16, 16);
    aux_frame_begin(400);
    draw_units_into(g_aux2, &u0, NULL);   /* the replay's last draw: g_tex1's object on unit 0 */
    top_transfer_of(g_aux2);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 1);
    uint64_t top = top_now();
    CHECK(replay_exact(top, &why) == INTERP_REPLAYED);   /* twins, combined framebuffers and scan-out made */
    unsigned ra = g_reattach;
    g_b_out_w = 200; g_b_out_h = 120;   /* a new scan-out size: its texture and framebuffer are made again */
    if (v == 1) g_inject_fresh_bind_unit = 0 + 1;
    if (v == 2) g_inject_fresh_fbo_bind = 0;
    InterpStatus s = replay_exact(top, &why);
    CHECK(g_inject_fresh_bind_unit == 0 && g_inject_fresh_fbo_bind == -1);   /* the scan-out's binds were the ones hit */
    g_inject_fresh_bind_unit = 0;
    g_inject_fresh_fbo_bind = -1;
    CHECK(v ? s == INTERP_CANONICAL : s == INTERP_REPLAYED);
    CHECK(g_reattach == ra);
    CHECK(replay_exact(top, &why) == INTERP_REPLAYED);   /* recovers at the new size */
    g_b_out_w = 400; g_b_out_h = 240;
    render_frame_end();
    draw_units_into(g_main, &u0, NULL);   /* canonical samples g_tex1's object afterwards */
    render_set_texconfig(0, 0);
    render_frame_end();
}
static void test_rc_scanout_bind(void) {
    DResult r[3];
    diff_run(scen_scanout_bind, 3, r);
    diff_same(r, 3, "scen_scanout_bind");
}

/* CRITICAL: a rejected first bind of a fresh staging buffer while another GL user's buffer is bound to
   GL_COPY_WRITE_BUFFER: that buffer is never re-specified (it keeps its 7 bytes), its binding stays, the bind's error
   is taken by the upload (the next capture is eligible) */
static void test_rc_staging_bind(void) {
    InterpFrameInfo fi;
    InterpFallback why;
    static const uint8_t foreign[7] = {1, 2, 3, 4, 5, 6, 7};
    GLuint fb = 0;
    mk_glGenBuffers(1, &fb);
    mk_glBindBuffer(0x8F37, fb);
    mk_glBufferData(0x8F37, 7, foreign, 0x88E4);
    interp_reset();   /* frame-owned buffers retired: the next seal names new ones */
    aux_frame_begin(410);
    top_transfer_of(g_aux);
    g_inject_fresh_cw_bind = 1;
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 0);
    CHECK(g_inject_fresh_cw_bind == 0);
    CHECK(interp_debug_frame_info(0, &fi) && !fi.eligible);
    CHECK(G.copy_write_buf == fb && g_buf[fb].n == 7 && !memcmp(g_buf[fb].b, foreign, 7));
    CHECK(g_gl_error == 0);
    render_frame_end();
    aux_frame_begin(411);   /* recovers */
    top_transfer_of(g_aux);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 1);
    CHECK(replay_exact(top_now(), &why) == INTERP_REPLAYED);
    CHECK(G.copy_write_buf == fb && g_buf[fb].n == 7 && !memcmp(g_buf[fb].b, foreign, 7));
    mk_glBindBuffer(0x8F37, 0);
    render_frame_end();
}

/* (same class, H3D) the process's first model index buffer, specified through GL_COPY_WRITE_BUFFER while another GL
   user's buffer is bound there: a rejected first bind re-specifies nothing (the foreign buffer keeps its 7 bytes and
   its binding), the draw is dropped, and the next frame uploads and draws it */
static void scen_h3d_ibo_bind(int v) {
    static const uint8_t foreign[7] = {7, 6, 5, 4, 3, 2, 1};
    GLuint fb = 0;
    mk_glGenBuffers(1, &fb);
    mk_glBindBuffer(0x8F37, fb);
    mk_glBufferData(0x8F37, 7, foreign, 0x88E4);
    H3dStats st0 = h3d_stats();
    g_inject_fresh_cw_bind = v;
    game_frame(0);   /* not captured: the only GL_COPY_WRITE_BUFFER bind is the H3D index upload */
    CHECK(g_inject_fresh_cw_bind == 0);
    CHECK(G.copy_write_buf == fb && g_buf[fb].n == 7 && !memcmp(g_buf[fb].b, foreign, 7));
    H3dStats st1 = h3d_stats();
    CHECK(st1.dropped - st0.dropped == (unsigned)v);
    (void)mk_glGetError();
    render_frame_end();
    game_frame(0);
    CHECK(G.copy_write_buf == fb && g_buf[fb].n == 7 && !memcmp(g_buf[fb].b, foreign, 7));
    CHECK(h3d_stats().dropped == st1.dropped);   /* uploaded and drawn */
    render_frame_end();
}
static void test_rc_h3d_ibo_bind(void) {
    if (!g_h3d_on) return;
    DResult r[2];
    diff_run(scen_h3d_ibo_bind, 2, r);   /* forked: each child's first index upload is a fresh name's */
}

/* closure re-check #2 (CRITICAL 1, IMPORTANT 6): a regular draw, then an H3D draw dropped because a fresh name's first
   bind was rejected (0: the index buffer's, 1: the model VAO's, 2: its vertex buffer's), then a regular draw. The
   dropped draw never reaches render_draw_bind (which invalidates render.c's VAO shadow), so it must leave the bound VAO
   as found: the third draw runs in render.c's VAO. Nothing is written through the binding that stayed (render.c's VAO
   keeps its attribute pointers, its stream VBO its size and bytes); the next frame uploads and draws the model */
static void scen_h3d_fresh_binds(int v) {
    draw_quad((uintptr_t)g_main, 0, 0, 0);
    GLuint rv = G.vao, ab = G.array_buf;
    CHECK(rv != 0 && ab != 0);
    MVao vao0 = g_vao[rv];
    size_t abn = g_buf[ab].n;
    uint64_t abh = abn ? h_bytes(1, g_buf[ab].b, abn) : 0;
    H3dStats st0 = h3d_stats();
    if (v == 0) g_inject_fresh_cw_bind = 1;
    if (v == 1) g_inject_fresh_vao_bind = 1;
    if (v == 2) g_inject_fresh_ab_bind = 1;
    h3d_call();
    CHECK(!g_inject_fresh_cw_bind && !g_inject_fresh_vao_bind && !g_inject_fresh_ab_bind);   /* the H3D binds were hit */
    g_inject_fresh_cw_bind = g_inject_fresh_vao_bind = g_inject_fresh_ab_bind = 0;
    CHECK(h3d_stats().dropped - st0.dropped == 1);
    CHECK(G.vao == rv);
    CHECK(!memcmp(&g_vao[rv], &vao0, offsetof(MVao, alive)));
    CHECK(g_buf[ab].n == abn && (abn ? h_bytes(1, g_buf[ab].b, abn) : 0) == abh);
    (void)mk_glGetError();   /* the rejected bind's error (no capture open) */
    draw_quad((uintptr_t)g_main, 0, 0, 0);
    CHECK(G.vao == rv);   /* not left in VAO 0 / the model's VAO by a stale shadow */
    render_frame_end();
    st0 = h3d_stats();
    game_frame(0);
    CHECK(h3d_stats().dropped == st0.dropped);   /* uploaded and drawn */
    render_frame_end();
}
static void test_rc2_h3d_fresh_binds(void) {
    if (!g_h3d_on) return;
    DResult r[3];
    diff_run(scen_h3d_fresh_binds, 3, r);   /* forked: each child's first H3D upload uses fresh names */
}

/* closure re-check #2 (IMPORTANT 6): the canonical fog LUT texture's first bind rejected (the process's first fog
   draw): nothing is written through unit 6's previous binding (texture 0 here), that draw has no fog, a later draw
   makes the texture */
static void scen_fog_tex_bind(int v) {
    unsigned w0 = g_tex0_writes;
    if (v) g_inject_fresh_bind_unit = 6 + 1;   /* FOG_LUT_UNIT */
    game_frame(0);
    CHECK(g_inject_fresh_bind_unit == 0);
    g_inject_fresh_bind_unit = 0;
    CHECK(g_tex0_writes == w0);   /* (the frame's next fog draw made the texture) */
    (void)mk_glGetError();
    render_frame_end();
    game_frame(0);
    CHECK(render_debug_fog_tex(0) != 0 && g_tex0_writes == w0);
    render_frame_end();
}
static void test_rc2_fog_tex_bind(void) {
    DResult r[2];
    diff_run(scen_fog_tex_bind, 2, r);   /* forked: each child's first fog draw makes the canonical LUT texture */
}

/* closure re-check #2 (IMPORTANT 6): a fresh combined colour + depth framebuffer that is incomplete is never cached:
   deleted, the draw dropped, made again by the next draw */
static uint8_t g_rc2_c[TOP_W * TOP_H * 4], g_rc2_d[TOP_W * TOP_H * 4];
static void test_rc2_incomplete_fbo(void) {
    g_inject_canon_incomplete = 2;   /* g_rc2_c's, g_rc2_d's (surface_alloc), then the combined one */
    g_injected_incomplete = 0;
    draw_quad((uintptr_t)g_rc2_c, (uintptr_t)g_rc2_d, 1, 1);
    CHECK(g_inject_canon_incomplete == -1 && g_injected_incomplete != 0);
    g_inject_canon_incomplete = -1;
    GLuint bad = g_injected_incomplete;
    CHECK(!g_fbo[bad].alive);
    draw_quad((uintptr_t)g_rc2_c, (uintptr_t)g_rc2_d, 1, 1);
    CHECK(G.draw_fbo && G.draw_fbo != bad && g_fbo[G.draw_fbo].alive && g_fbo[G.draw_fbo].color && g_fbo[G.draw_fbo].depth);
    render_frame_end();
}

/* closure re-check #2 (IMPORTANT 5): a display image whose framebuffer could not be made. The transfer copies nothing,
   so it neither clears the source nor marks the display shown; the next transfer makes the image again */
static uint8_t g_rc2_disp[TOP_W * TOP_H * 4], g_rc2_rtt[TOP_W * TOP_H * 4];
static void test_rc2_display_no_fbo(void) {
    render_display_register(g_rc2_disp, sizeof g_rc2_disp, TOP_W, TOP_H, RFMT_RGBA8);
    draw_quad((uintptr_t)g_main, 0, 0, 0);
    unsigned mt = 0, fb = 0;
    render_debug_surface_fbo((uintptr_t)g_main, 0, &mt);
    uint64_t c0 = tex_content(mt);
    g_inject_fresh_fbo_bind = 0;   /* the display image's framebuffer */
    render_transfer(g_main, TOP_W, TOP_H, RFMT_RGBA8, g_rc2_disp, TOP_W, TOP_H, RFMT_RGBA8, 0, 0);
    CHECK(g_inject_fresh_fbo_bind == -1);
    g_inject_fresh_fbo_bind = -1;
    (void)mk_glGetError();
    CHECK(tex_content(mt) == c0);   /* the source is not cleared: nothing was copied out of it */
    CHECK(!render_display_shown(g_rc2_disp));
    render_transfer(g_main, TOP_W, TOP_H, RFMT_RGBA8, g_rc2_disp, TOP_W, TOP_H, RFMT_RGBA8, 0, 0);
    CHECK(render_debug_display_tex((uintptr_t)g_rc2_disp, &fb) != 0 && fb != 0);   /* made again */
    CHECK(render_display_shown(g_rc2_disp));
    render_frame_end();
    render_display_unregister(g_rc2_disp);
}

/* closure re-check #2 (IMPORTANT 5): a render-to-texture surface whose texture could not be made, sampled: no sampler
   parameter is written through texture 0 */
static void test_rc2_rtt_no_tex(void) {
    g_inject_fresh_bind_unit = 0 + 1;   /* g_rc2_rtt's texture (surface_alloc binds it on unit 0) */
    draw_quad((uintptr_t)g_rc2_rtt, 0, 0, 0);
    CHECK(g_inject_fresh_bind_unit == 0);
    g_inject_fresh_bind_unit = 0;
    (void)mk_glGetError();
    unsigned w0 = g_tex0_writes;
    RTexUnit u0 = tex_unit(g_rc2_rtt, TOP_W, TOP_H);
    u0.wrap_s = u0.wrap_t = 2; u0.min = 1; u0.mag = 1;
    draw_units_into(g_aux2, &u0, NULL);
    CHECK(g_tex0_writes == w0);
    render_frame_end();
}

/* closure re-check #2 (IMPORTANT 5): the ALBW_RENDER_DUMP debug readers around a draw whose colour surface has no
   framebuffer of its own (its first bind rejected; the draw goes through the combined colour + depth one): they
   never read framebuffer 0 (the window's) */
static uint8_t g_rc2_dc[TOP_W * TOP_H * 4], g_rc2_dd[TOP_W * TOP_H * 4];
static void test_rc2_dump_no_fbo(void) {
    unsigned dfb = g_default_fb_touch;
    g_inject_fresh_fbo_bind = 0;   /* g_rc2_dc's framebuffer (its texture is made) */
    draw_quad((uintptr_t)g_rc2_dc, (uintptr_t)g_rc2_dd, 1, 1);
    CHECK(g_inject_fresh_fbo_bind == -1);
    g_inject_fresh_fbo_bind = -1;
    (void)mk_glGetError();
    unsigned d0 = g_draws;
    render_debug_set_dump(0, LONG_MAX);
    draw_quad((uintptr_t)g_rc2_dc, (uintptr_t)g_rc2_dd, 1, 1);
    render_debug_set_dump(-1, -1);
    CHECK(g_draws > d0);   /* drawn (through the combined framebuffer), with the dump's probe */
    CHECK(g_default_fb_touch == dfb);
    render_frame_end();
}

/* (same class, canonical) a fresh combined colour + depth framebuffer whose first bind is rejected: nothing is attached
   through the framebuffer still bound (the previous target's), and it is never cached */
static uint8_t g_rc_c[TOP_W * TOP_H * 4], g_rc_d[TOP_W * TOP_H * 4];
static void test_rc_combined_fbo_bind(void) {
    draw_quad((uintptr_t)g_main, 0, 0, 0);   /* the bound framebuffer: g_main's */
    unsigned ra = g_reattach;
    GLuint mf = G.draw_fbo, mc = g_fbo[mf].color, md = g_fbo[mf].depth;
    g_inject_fresh_fbo_bind = 2;   /* g_rc_c's, g_rc_d's (surface_alloc), then the combined one */
    draw_quad((uintptr_t)g_rc_c, (uintptr_t)g_rc_d, 1, 1);
    CHECK(g_inject_fresh_fbo_bind == -1);
    g_inject_fresh_fbo_bind = -1;
    CHECK(g_reattach == ra && g_fbo[mf].color == mc && g_fbo[mf].depth == md);
    (void)mk_glGetError();   /* the rejected bind's error (no capture open) */
    draw_quad((uintptr_t)g_rc_c, (uintptr_t)g_rc_d, 1, 1);   /* made again: complete */
    CHECK(G.draw_fbo && G.draw_fbo != mf && g_fbo[G.draw_fbo].color && g_fbo[G.draw_fbo].depth);
    render_frame_end();
}

/* IMPORTANT: a surface whose framebuffer could not be made (first bind rejected: s->fbo == 0). Its creation clear,
   later fills and transfers never touch framebuffer 0 (the window's); a capture touching it is not replayed (canonical
   cleared / copied nothing, a replay twin would) */
static uint8_t g_rc_nofbo[TOP_W * TOP_H * 4];
static void test_rc_surface_no_fbo(void) {
    InterpFrameInfo fi;
    InterpFallback why;
    unsigned dfb = g_default_fb_touch;
    g_inject_fresh_fbo_bind = 0;
    render_fill(g_rc_nofbo, sizeof g_rc_nofbo, 0x000000FFu, 32);
    draw_quad((uintptr_t)g_rc_nofbo, 0, 0, 0);   /* surface_get: the rejected FBO, then its creation clear */
    CHECK(g_inject_fresh_fbo_bind == -1);
    g_inject_fresh_fbo_bind = -1;
    (void)mk_glGetError();   /* the rejected bind's error (no capture open) */
    CHECK(g_default_fb_touch == dfb);
    render_frame_end();
    interp_submission_begin(420);
    render_fill(g_rc_nofbo, sizeof g_rc_nofbo, 0x336699FFu, 32);
    draw_quad((uintptr_t)g_rc_nofbo, 0, 0, 0);
    top_transfer_of(g_rc_nofbo);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 0);
    CHECK(interp_debug_frame_info(0, &fi) && fi.why == INTERP_FB_MISSING_RESOURCE);
    CHECK(replay_exact(top_now(), &why) != INTERP_REPLAYED);
    CHECK(g_default_fb_touch == dfb);
    render_frame_end();
}

/* IMPORTANT: a sampler object another GL user left bound on a unit the canonical draws sample overrides the parameters
   canonical wrote; the replay would bind its own: never captured. Bound when the capture opens (and gone again before
   the seal: render_cap_entry's check), or bound inside it (render_cap_end's) */
static void rc_sampler_frame(uint32_t id, int bind_inside, GLuint fs) {
    RTexUnit p0 = tex_unit(g_tex1, 16, 16), p1 = tex_unit(g_tex2, 32, 32);
    p1.wrap_s = p1.wrap_t = 2; p1.min = 1; p1.mag = 1;   /* REPEAT, LINEAR */
    interp_submission_begin(id);
    render_fill(g_aux2, sizeof g_aux2, 0x000000FFu, 32);
    if (bind_inside) mk_BindSampler(1, fs);
    draw_units_into(g_aux2, &p0, &p1);
    top_transfer_of(g_aux2);
}
static void test_rc_foreign_sampler(void) {
    InterpFrameInfo fi;
    InterpFallback why;
    GLuint fs = 0;
    mk_GenSamplers(1, &fs);
    mk_SamplerParameteri(fs, 0x2801 /* MIN */, 0x2600);
    mk_SamplerParameteri(fs, 0x2800 /* MAG */, 0x2600);
    mk_SamplerParameteri(fs, 0x2802 /* WRAP_S */, 0x812F);
    mk_SamplerParameteri(fs, 0x2803 /* WRAP_T */, 0x812F);
    for (int inside = 0; inside < 2; inside++) {
        if (!inside) mk_BindSampler(1, fs);   /* before the capture */
        rc_sampler_frame(430 + (uint32_t)inside, inside, fs);
        CHECK(G.samp[1] == fs);   /* another GL user's binding: never changed */
        if (!inside) mk_BindSampler(1, 0);   /* unbound again before the seal: only the entry check sees it */
        CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 0);
        CHECK(interp_debug_frame_info(0, &fi) && fi.why == INTERP_FB_UNCAPTURED_DRAW);
        CHECK(replay_exact(top_now(), &why) != INTERP_REPLAYED);
        mk_BindSampler(1, 0);
        render_set_texconfig(0, 0);
        render_frame_end();
    }
    rc_sampler_frame(432, 0, fs);   /* nothing bound: captured and replayed exactly */
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 1);
    CHECK(replay_exact(top_now(), &why) == INTERP_REPLAYED);
    render_set_texconfig(0, 0);
    render_frame_end();
}

/* IMPORTANT: the current generic vertex attribute values (context state) the replay sets for constant inputs are put
   back: a canonical constant set after the seal is what GL holds after the replay (run_b compares them all) */
/* closure re-check #2 (CRITICAL 2): the replay also samples the fragment-lighting LUT (unit 4) and the fog LUT (unit 6).
   A foreign sampler there - a mipmapped one makes the single-level LUT incomplete - bound after the seal: the replay
   samples without it (as the capture did) and binds it again; bound when the capture opens (gone again before the
   seal) or inside the capture: not captured */
static void test_rc2_lut_samplers(void) {
    static const int lu[2] = {4, 6};
    InterpFrameInfo fi;
    InterpFallback why;
    GLuint fs = 0;
    mk_GenSamplers(1, &fs);
    mk_SamplerParameteri(fs, 0x2801 /* MIN */, 0x2700 /* NEAREST_MIPMAP_NEAREST */);
    mk_SamplerParameteri(fs, 0x2800 /* MAG */, 0x2600);
    /* warm-up (not captured): the mock digests every uniform a program has set, read or not - test_r4_fog left a
       fog colour in the GR program that game_frame's fog-off draws do not read (nor re-upload) */
    game_frame(0);
    render_frame_end();
    for (int k = 0; k < 2; k++) {
        GLuint u = (GLuint)lu[k];
        CHECK(captured_frame(450 + (uint32_t)k, 0) == 1);
        mk_BindSampler(u, fs);
        CHECK(replay_exact(top_now(), &why) == INTERP_REPLAYED);
        CHECK(G.samp[u] == fs);
        mk_BindSampler(u, 0);
        render_frame_end();
        for (int inside = 0; inside < 2; inside++) {
            if (!inside) mk_BindSampler(u, fs);   /* before the capture */
            interp_submission_begin(452 + (uint32_t)(2 * k + inside));
            if (inside) mk_BindSampler(u, fs);
            game_frame(0);
            CHECK(G.samp[u] == fs);   /* another GL user's binding: never changed */
            if (!inside) mk_BindSampler(u, 0);   /* unbound again before the seal: only the entry check sees it */
            CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 0);
            CHECK(interp_debug_frame_info(0, &fi) && fi.why == INTERP_FB_UNCAPTURED_DRAW);
            CHECK(replay_exact(top_now(), &why) != INTERP_REPLAYED);
            mk_BindSampler(u, 0);
            render_frame_end();
        }
    }
}

/* closure re-check #3: canonical scan-out samples the display image with its own parameters, as replay's
   scan-out does, whatever sampler another GL user left on unit 0 - and that binding is put back */
static void test_rc3_scanout_sampler(void) {
    GLuint fs = 0;
    mk_GenSamplers(1, &fs);
    mk_SamplerParameteri(fs, 0x2801 /* MIN */, 0x2703 /* LINEAR_MIPMAP_LINEAR */);
    mk_SamplerParameteri(fs, 0x2800 /* MAG */, 0x2601 /* LINEAR */);
    mk_SamplerParameteri(fs, 0x2802 /* WRAP_S */, 0x8370 /* MIRRORED_REPEAT */);
    game_frame(0);
    CHECK(render_scanout(0, g_disp_top) == 1);
    uint64_t own = g_last_eff0;
    mk_BindSampler(0, fs);
    CHECK(render_scanout(0, g_disp_top) == 1);
    CHECK(own && g_last_eff0 == own);   /* not the foreign sampler's filter / wrap */
    CHECK(G.samp[0] == fs);    /* another GL user's binding: put back */
    mk_BindSampler(0, 0);
    render_frame_end();
}

static void test_rc_generic_attribs(void) {
    InterpFallback why;
    static const float k1[4] = {0.25f, 0.5f, 0.75f, 1.0f}, k2[4] = {0.9f, 0.8f, 0.7f, 0.6f};
    interp_submission_begin(440);
    render_fill(g_aux, sizeof g_aux, 0x000000FFu, 32);
    render_set_target((uintptr_t)g_aux, RFMT_RGBA8, 0, 0, TOP_W, TOP_H);
    render_set_viewport(0, 0, TOP_W, TOP_H);
    render_set_program(RPROG_GR_DEFAULT);
    render_set_texconfig(0, 0);
    geometry();
    render_set_attrib_const(1, k1);   /* the colour input as a constant */
    render_draw(RPRIM_STRIP, 0, 4);
    top_transfer_of(g_aux);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 1);
    uint64_t top = top_now();
    geometry();
    render_set_attrib_const(1, k2);
    draw_quad((uintptr_t)g_aux2, 0, 0, 0);   /* canonical after the seal: attribute 1 = k2 */
    render_set_attrib_const(1, k2);
    render_draw(RPRIM_STRIP, 0, 4);
    CHECK(!memcmp(G.ga[1], k2, sizeof k2));
    CHECK(replay_exact(top, &why) == INTERP_REPLAYED);
    CHECK(!memcmp(G.ga[1], k2, sizeof k2));
    render_frame_end();
}

/* closure re-check #2 (IMPORTANT 4): another GL user's current generic values on an attribute the replay draws only as
   an array (0) and on one it draws as an array, then as a constant (1): both put back exactly - snapshotted before
   the replay's first draw, not after an array draw has left the value undefined */
static void test_rc2_attrib_snapshot(void) {
    InterpFallback why;
    static const float k1[4] = {0.25f, 0.5f, 0.75f, 1.0f}, f0[4] = {3, 4, 5, 6}, f1[4] = {7, 8, 9, 10};
    interp_submission_begin(462);
    render_fill(g_aux, sizeof g_aux, 0x000000FFu, 32);
    render_set_target((uintptr_t)g_aux, RFMT_RGBA8, 0, 0, TOP_W, TOP_H);
    render_set_viewport(0, 0, TOP_W, TOP_H);
    render_set_program(RPROG_GR_DEFAULT);
    render_set_texconfig(0, 0);
    geometry();
    render_draw(RPRIM_STRIP, 0, 4);   /* attribute 1: an array */
    geometry();
    render_set_attrib_const(1, k1);   /* ... then a constant */
    render_draw(RPRIM_STRIP, 0, 4);
    top_transfer_of(g_aux);
    CHECK(interp_submission_seal((uintptr_t)g_disp_top) == 1);
    uint64_t top = top_now();
    mk_glVertexAttrib4f(0, f0[0], f0[1], f0[2], f0[3]);   /* another GL user's values */
    mk_glVertexAttrib4f(1, f1[0], f1[1], f1[2], f1[3]);
    CHECK(replay_exact(top, &why) == INTERP_REPLAYED);
    CHECK(!memcmp(G.ga[0], f0, sizeof f0) && !memcmp(G.ga[1], f1, sizeof f1));
    render_frame_end();
}

/* closure re-check #2 (CRITICAL 3): another GL user's GL_TIME_ELAPSED query in progress across a replay. The replay
   is not timed (its Begin would fail and its End would end theirs): replayed exactly, their query still active */
static void test_rc2_foreign_timer(void) {
    if (g_gl_es) return;   /* no GL_TIME_ELAPSED timing on GLES */
    InterpFallback why;
    GLuint fq = 0;
    mk_GenQueries(1, &fq);
    game_frame(0);   /* warm-up (not captured), as test_rc2_lut_samplers */
    render_frame_end();
    CHECK(captured_frame(460, 0) == 1);
    mk_BeginQuery(0x88BF, fq);
    CHECK(replay_exact(top_now(), &why) == INTERP_REPLAYED);
    CHECK(g_active_tq == fq);
    mk_EndQuery(0x88BF);
    CHECK(g_gl_error == 0);
    render_frame_end();
}

/* 7. telemetry */
static void test_perf(void) {
    InterpPerf p;
    interp_perf_get(&p);
    CHECK(interp_perf_enabled());
    CHECK(p.submissions >= 8 && p.sealed >= 8 && p.eligible >= 5);
    CHECK(p.replays >= 6 && p.replayed >= 3 && p.fallbacks >= 4);
    CHECK(p.fallback[INTERP_FB_INVAL_GEN] >= 2 && p.fallback[INTERP_FB_CFG_GEN] >= 2 && p.fallback[INTERP_FB_UNCAPTURED_DEP] >= 1);
    CHECK(p.draws_captured > 0 && p.draws_replayed > 0 && p.nodes_kept > 0 && p.nodes_pruned > 0);
    CHECK(p.seeds_taken > 0 && p.tex_retired > 0 && p.tex_deleted > 0 && p.retire_deferred > 0);
    CHECK(p.replay_ns > 0 && p.submit_ns > 0 && p.seal_ns > 0);
    if (!g_gl_es) CHECK(p.gpu_samples > 0 && p.gpu_ns >= 250000);   /* GLES: no GL_TIME_ELAPSED */
    CHECK(p.arena_bytes_max > 0 && p.vtx_bytes_max > 0 && p.idx_bytes_max > 0);
    CHECK(p.fences > 0 && p.null_fence_grace > 0);
    for (int k = INTERP_PCT_SUBMIT; k <= INTERP_PCT_REPLAY; k++)
        CHECK(p.pct_samples[k] > 0 && p.p50[k] > 0 && p.p50[k] <= p.p95[k] && p.p95[k] <= p.p99[k]);
    if (!g_gl_es) CHECK(p.pct_samples[INTERP_PCT_GPU] > 0 && p.p99[INTERP_PCT_GPU] >= 250000);
    CHECK(p.presents == 0 && p.pct_samples[INTERP_PCT_PRESENT] == 0);   /* Phase 2 slots: unused here */
    interp_perf_note_present(8000000, 2, 1, 500000);
    interp_perf_note_present(9000000, 3, 0, 700000);
    interp_perf_get(&p);
    CHECK(p.presents == 2 && p.missed_slots == 1 && p.queue_depth_max == 3);
    CHECK(p.pct_samples[INTERP_PCT_PRESENT] == 2 && p.p50[INTERP_PCT_PRESENT] >= 8000000);
    FILE *f = tmpfile();
    CHECK(f != NULL);
    if (f) {
        interp_perf_report(f);
        CHECK(ftell(f) > 0);
        fclose(f);
    }
    interp_perf_reset();
    interp_perf_get(&p);
    CHECK(p.replays == 0);
}

static char g_cache_paths[2][128];
static void ps_case(void (*fn)(void), const char *name);
static void oversized_index_case(void);
static void midraw_wrap_case(void);
static void huge_count_case(void);
static void interleaved_big_case(void);
static void unmap_false_midraw_case(void);
static int run_suite(void) {
    /* the program binary cache open (a program built inside a capture saves its binary: the reviewer's shader-cache
       drain), in fresh per-process files */
    unsetenv("ALBW_NO_PROGRAM_CACHE");
    unsetenv("ALBW_NO_PROGRAM_BIN");
    const char *tmp = getenv("TMPDIR");
    if (!tmp || !*tmp) tmp = "/tmp";
    snprintf(g_cache_paths[0], sizeof g_cache_paths[0], "%s/interp_sandbox_%d.cache", tmp, (int)getpid());
    snprintf(g_cache_paths[1], sizeof g_cache_paths[1], "%s/interp_sandbox_%d.bin", tmp, (int)getpid());
    remove(g_cache_paths[0]);
    remove(g_cache_paths[1]);
    setenv("ALBW_PROGRAM_CACHE", g_cache_paths[0], 1);
    setenv("ALBW_PROGRAM_BIN", g_cache_paths[1], 1);
    setenv("ALBW_NO_PREWARM", "1", 1);
    setenv("ALBW_INTERP", "1", 1);
    setenv("ALBW_INTERP_PERF", "1", 1);
    unsetenv("ALBW_NO_SPEC");
    unsetenv("ALBW_NO_GLSHADOW");
    init_mock_gl();
    test_native_deferred_receipts();
    test_native_range_writer();
    test_native_retained_root();
    test_native_resource_bootstrap();
    test_native_root_coverage();
    test_native_closure_lineage();
    test_native_h3d_issue();
    test_native_dynamic_reads();
    CHECK(render_ready() == 1);
    CHECK(interp_enabled());
    h3d_init();   /* the real render/h3d.c extension: model blob CALLs, H3D_VTX / H3D_DRAW */
    h3d_fixture_init();
    test_native_command_observer();
    test_native_command_registry();
    test_native_resource_collision();
    test_native_definition_alias();
    test_native_mutation_gap();
    test_native_surface_outcomes();
    test_native_missing_generation();
    test_native_fractional_post_clear();
    test_native_authored_call();
    test_native_shadow_writer_identity();
    test_h3d_constant_shadow();
    test_h3d_pair_shadow();
    test_pool_hot_lookup();
    test_capture_tail32();
    test_capture_draw_packet();

    /* load time (before any capture): LUTs, displays, texture bytes */
    for (int i = 0; i < 128; i++) { g_fog_lut[i][0] = (float)i / 128.0f; g_fog_lut[i][1] = 0.001f; }
    for (int i = 0; i < 256; i++) { g_fl_lut[i][0] = (float)i / 256.0f; g_fl_lut[i][1] = 0.0f; }
    render_fog_lut_set(0x51515151u, g_fog_lut);
    fraglight_lut_set(0x7777, (const float(*)[2])g_fl_lut);
    render_display_register(g_disp_top, sizeof g_disp_top, TOP_W, TOP_H, RFMT_RGBA8);
    render_display_register(g_disp_bot, sizeof g_disp_bot, TOP_W, 320, RFMT_RGBA8);
    for (size_t i = 0; i < sizeof g_tex1; i++) g_tex1[i] = (uint8_t)(i * 7);
    for (size_t i = 0; i < sizeof g_tex2; i++) g_tex2[i] = (uint8_t)(i * 13 + 1);
    test_native_texture_upload_reuse();

    test_r4_first_replay();   /* forks: each child's replay is its process's first */
    test_rc_h3d_ibo_bind();   /* forks: each child's first H3D index upload */
    test_rc2_h3d_fresh_binds();   /* forks: each child's first H3D index / vertex upload */
    test_rc2_fog_tex_bind();      /* forks: each child's first fog draw */
    test_sandbox_and_exactness();
    test_c_identical_without_b();
    test_uncaptured_dependencies();
    test_concurrent_generations();
    test_texture_retirement();
    test_resource_failures();
    test_shared_buffer_clear();
    test_stereo_pair_closure();
    test_stereo_transfer_clear();
    test_temporal_pair();
    test_readonly_depth();
    test_self_feedback();
    test_cube_pair();
    test_invalidation();
    test_h3d_replay();
    test_h3d_forget_overlap();
    test_h3d_blob_regions();
#ifdef DVR_H3D_REAL_PMEM_TEST
    test_h3d_blob_region_restore();
#endif
    test_depth_untested();
    test_depth_feedback();
    test_blit_errors();
    test_texpack_upload_error();
    test_cube_first_draw();
    test_fraglight_upload_race();
    test_canonical_gl_errors();
    test_bind_failures();
    test_cube_zero_width();
    test_state_restore();
    test_cube_rtt_pair();
    test_replay_errors();
    test_display_register_order();
    test_probe_shader_cache_drain();
    test_probe_unmap_false();
    test_probe_two_unit_alias();
    test_probe_cube_sampler_leak();
    test_probe_zero_fbo();
    test_probe_inherited_binding();
    test_cube_pair_active_unit();
    test_block_copy_error();
    test_r4_alias_replay();
    test_r4_cube_pair_unit1();
    test_r4_seed_bind();
    test_r4_fog();
    test_r4_error_leaks();
    test_r4_h3d_copy_write();
    test_rc_scanout_bind();
    test_rc_staging_bind();
    test_rc_combined_fbo_bind();
    test_rc_surface_no_fbo();
    test_rc_foreign_sampler();
    test_rc_generic_attribs();
    test_rc2_lut_samplers();
    test_rc3_scanout_sampler();
    test_rc2_foreign_timer();
    test_rc2_attrib_snapshot();
    test_rc2_incomplete_fbo();
    test_rc2_display_no_fbo();
    test_rc2_rtt_no_tex();
    test_rc2_dump_no_fbo();
    test_perf();
    ps_case(oversized_index_case, "oversized indexed draw");   /* forks */
    ps_case(midraw_wrap_case, "stream wrap inside a draw");
    ps_case(huge_count_case, "vertex count that overflows 32-bit sizes");
    ps_case(interleaved_big_case, "a large interleaved draw is one upload");   /* the desktop default path too */
    ps_case(unmap_false_midraw_case, "stream store lost between two uploads of a draw");

    /* the strict profile held throughout */
    CHECK(g_core_violations == 0);
    CHECK(g_es_violations == 0);
    CHECK(g_incomplete == 0);
    CHECK(g_reattach == 0);

    remove(g_cache_paths[0]);
    remove(g_cache_paths[1]);
    const char *prof = g_gl_es ? "GLES 3.2" : "GL 3.3 core";
    if (g_failures) {
        fprintf(stderr, "interp_sandbox_test (%zu-bit, %s): %d FAILED\n", sizeof(void *) * 8, prof, g_failures);
        return 1;
    }
    printf("interp_sandbox_test (%zu-bit, %s): ALL PASSED\n", sizeof(void *) * 8, prof);
    return 0;
}

/* ================================================================== persistent stream ring
 * GLES with GL_EXT_buffer_storage and ALBW_STREAM=persist (the Android default): render.c maps the vertex / index
 * stream buffers once and writes a ring of fenced segments. Checked by the mock's oracle (ps_note_draw / ps_check):
 * no mapped byte an issued draw still reads is ever rewritten before a fence created after that draw signalled. */

static void ps_target(void) {
    render_fill(g_bot, sizeof g_bot, 0x203040FFu, 32);
    render_set_target((uintptr_t)g_bot, RFMT_RGBA8, 0, 0, TOP_W, 320);
    render_set_viewport(0, 0, TOP_W, 320);
    render_set_program(RPROG_GR_DEFAULT);
    render_set_texconfig(0, 0);
    geometry();
}
static unsigned ps_mapped(void) {   /* buffers mapped persistently right now */
    unsigned n = 0;
    for (GLuint b = 1; b < g_next_id && b < MAXN; b++) n += g_buf[b].alive && g_buf[b].pmap;
    return n;
}
/* each case in its own process: the ring starts empty, a retired ring stays retired */
static void ps_case(void (*fn)(void), const char *name) {
    fflush(stdout); fflush(stderr);
    pid_t pid = fork();
    if (pid == 0) {
        g_failures = 0;
        fn();
        fflush(stdout); fflush(stderr);
        _exit(g_failures ? 1 : 0);
    }
    int st = 0;
    waitpid(pid, &st, 0);
    if (pid < 0 || !WIFEXITED(st) || WEXITSTATUS(st)) {
        fprintf(stderr, "FAIL case (own process): %s%s\n", name, pid > 0 && WIFSIGNALED(st) ? " (crashed)" : "");
        g_failures++;
    }
}

/* the ring is in use: both stream buffers mapped once, uploads are plain writes (no map / unmap pair, no store
   re-specified), every draw is issued and nothing races on a GPU that keeps up */
static void pst_basic(void) {
    CHECK(ps_mapped() == 2);
    unsigned d0 = g_draws, u0 = g_unmaps;
    for (int f = 0; f < 3; f++) {
        ps_target();
        render_draw(RPRIM_STRIP, 0, 4);
        render_draw_indexed(RPRIM_TRIANGLES, g_idx, 1, 6);
        render_draw(RPRIM_TRIANGLES, 1, 3);
        render_frame_end();
    }
    CHECK(g_draws == d0 + 9);
    CHECK(g_unmaps == u0);
    CHECK(ps_mapped() == 2);
    CHECK(g_ps_races == 0);
    CHECK(g_ps_blocking_waits == 0 && !g_ps_runaway);
    CHECK(g_immutable_respecs == 0);
    CHECK(g_gl_error == 0);
}

/* #126 review, finding 4: an indexed draw whose indices cannot fit the index stream buffer is dropped before its
   indices are read - nothing is drawn from the stale indices at offset 0, the index memory is never scanned. Every
   profile (the map / glBufferSubData paths drew from stale data too) */
static void oversized_index_case(void) {
    size_t cap = (8u << 20) / 4;   /* render.c: STREAM_BYTES / 4, the index stream buffer */
    uint8_t *big = malloc(cap + 16);
    if (!big) abort();
    for (size_t i = 0; i < cap + 16; i++) big[i] = (uint8_t)(i & 3);
    ps_target();
    render_draw_indexed(RPRIM_TRIANGLES, g_idx, 1, 6);
    unsigned d0 = g_draws;
    render_draw_indexed(RPRIM_TRIANGLES, big, 0, (uint32_t)cap + 3);       /* u8: one triangle too many */
    CHECK(g_draws == d0);
    render_draw_indexed(RPRIM_TRIANGLES, big, 1, (uint32_t)(cap / 2) + 3); /* u16: the same */
    CHECK(g_draws == d0);
    /* a count from a corrupt command list: the indices are one readable page, then nothing */
    size_t pg = (size_t)sysconf(_SC_PAGESIZE);
    uint8_t *m = mmap(NULL, 2 * pg, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (m == MAP_FAILED || mprotect(m + pg, pg, PROT_NONE)) abort();
    render_draw_indexed(RPRIM_TRIANGLES, m, 1, 0x7FFFFFF0u);
    CHECK(g_draws == d0);
    munmap(m, 2 * pg);
    render_draw_indexed(RPRIM_TRIANGLES, g_idx, 1, 6);   /* the next draw is unaffected */
    CHECK(g_draws == d0 + 1);
    CHECK(g_ps_races == 0);
    CHECK(g_gl_error == 0);
    free(big);
}

/* big vertex arrays for laps of the 8 MiB vertex ring (4 segments of 2 MiB): three attributes far apart in one
   block - three upload groups a draw - whose bytes differ from vertex to vertex, so a rewrite with other vertices
   changes what an earlier draw's range hashes to */
#define PS_NV 262144u
static float *g_ps_big;
static void ps_big_geometry(void) {
    const size_t nv = PS_NV + 16;
    if (!g_ps_big) {
        g_ps_big = malloc(nv * 9 * sizeof(float));
        if (!g_ps_big) abort();
        for (size_t i = 0; i < nv * 9; i++) g_ps_big[i] = (float)(i % 9973) * 0.25f + 1.0f;
    }
    render_disable_attribs();
    render_set_attrib(0, g_ps_big, RATTR_FLOAT, 3, 12);
    render_set_attrib(1, g_ps_big + nv * 3, RATTR_FLOAT, 4, 16);
    render_set_attrib(2, g_ps_big + nv * 7, RATTR_FLOAT, 2, 8);
}
static void ps_small_draw(void) {
    geometry();
    render_draw(RPRIM_STRIP, 0, 4);
}

/* #126 review, finding 1: a draw with several upload groups whose first group straddles two segments. The segment
   it left must be fenced after that draw is issued, not at the draw's next upload: on the next lap the writer waits
   for that fence and then rewrites the segment, which the draw may still be reading if the fence predates it */
static void pst_multi_group_straddle(void) {
    g_ps_lag = 1;
    ps_target();
    unsigned d0 = g_draws;
    ps_big_geometry();
    render_draw(RPRIM_TRIANGLES, 0, 180000);   /* D1: 2.16 MB (segments 0-1), then 2.88 MB and 1.44 MB */
    ps_small_draw();                           /* D2 */
    ps_big_geometry();
    render_draw(RPRIM_TRIANGLES, 3, 180000);   /* D3: wraps, rewrites segments 0 and 1 with other vertices */
    ps_small_draw();                           /* D4 (the oracle looks at what D1..D3 still read) */
    CHECK(g_draws == d0 + 4);
    CHECK(g_ps_races == 0);
    CHECK(ps_mapped() == 2);
    CHECK(g_gl_error == 0);
}

/* ... and a draw whose own uploads lap the ring (3 + 4 + 2 MiB into 8) cannot be issued: its last group would
   overwrite its first, which no fence can wait for. It is dropped; the ring goes on */
static void pst_draw_larger_than_ring(void) {
    g_ps_lag = 1;
    ps_target();
    ps_small_draw();
    unsigned d0 = g_draws;
    ps_big_geometry();
    render_draw(RPRIM_TRIANGLES, 0, PS_NV);
    CHECK(g_draws == d0);
    ps_small_draw();
    ps_big_geometry();
    render_draw(RPRIM_TRIANGLES, 5, 180000);
    ps_small_draw();
    CHECK(g_draws == d0 + 3);
    CHECK(g_ps_races == 0);
    CHECK(ps_mapped() == 2);
    CHECK(g_gl_error == 0);
}

/* #126 review, finding 2: an upload exactly the size of the index ring (2 MiB) wraps to offset 0 while the writer
   is still in segment 0, where an issued draw's indices sit. The wrapped range covers the writer's own segment:
   it needs a fence after that draw and a wait like any other segment */
static void pst_full_ring_index_wrap(void) {
    const uint32_t n = (8u << 20) / 4;   /* render.c: STREAM_BYTES / 4 */
    uint8_t *idx = malloc(n);
    if (!idx) abort();
    uint8_t *idx2 = malloc(n);   /* other bytes: I3 rewriting I2's range changes what I2 reads */
    if (!idx2) abort();
    for (uint32_t i = 0; i < n; i++) { idx[i] = (uint8_t)(3 - (i & 3)); idx2[i] = (uint8_t)((i + 1) & 3); }
    g_ps_lag = 1;
    ps_target();
    unsigned d0 = g_draws;
    render_draw_indexed(RPRIM_TRIANGLES, g_idx, 1, 6);   /* I1: 12 bytes at offset 0 */
    render_draw_indexed(RPRIM_TRIANGLES, idx, 0, n - 1);   /* I2: the whole ring but one byte... */
    render_draw_indexed(RPRIM_TRIANGLES, idx2, 0, n);      /* I3: ... and the whole ring, over I2's indices */
    ps_small_draw();
    CHECK(g_draws == d0 + 4);
    CHECK(g_ps_races == 0);
    CHECK(ps_mapped() == 2);
    CHECK(g_gl_error == 0);
    free(idx);
    free(idx2);
}

/* #126 review, finding 3: only a fence that signalled (ALREADY_SIGNALED / CONDITION_SATISFIED) lets the writer
   back into a segment. No sync object, GL_WAIT_FAILED or a fence that never signals within a bounded wait give
   persistent streaming up: both rings are unmapped and replaced by map-per-upload buffers, nothing is written
   into the old segment, and drawing goes on. how: 0 null fence, 1 GL_WAIT_FAILED, 2 a fence that never signals */
static unsigned ps_dead_arrays(void) {   /* enabled attribute arrays whose buffer is deleted, over every live VAO */
    unsigned n = 0;
    for (GLuint v = 1; v < g_next_id && v < MAXN; v++)
        for (int i = 0; g_vao[v].alive && i < 16; i++)
            n += g_vao[v].en[i] && g_vao[v].buf[i] && !g_buf[g_vao[v].buf[i]].alive;
    return n;
}
static void ps_sync_failure(int how) {
    g_ps_lag = 1;
    ps_target();
    unsigned d0 = g_draws, u0 = g_unmaps;
    ps_big_geometry();
    render_draw(RPRIM_TRIANGLES, 0, 180000);   /* D1: segments 0..3 */
    if (how == 0) g_inject_fence_err = 1;      /* the fence of a segment D1 reads: no sync object */
    ps_small_draw();                           /* D2 */
    if (how == 1) g_inject_wait_failed = 1;
    /* how 2 with a capture window open and the old store lost while it was mapped (glUnmapBuffer GL_FALSE): the
       draws issued from it may have read anything, so the window must hear of it (Codex 7) */
    if (how == 2) { g_ps_stuck = 1; g_inject_unmap_false = 1; g_gl_err_window = 1; g_gl_err_seen = 0; }
    ps_big_geometry();
    /* D3 wraps: its first group (1.98 MB) fits segment 0, which D1 still reads, and is written before any other
       segment's fence is waited for */
    render_draw(RPRIM_TRIANGLES, 3, 165000);
    g_ps_stuck = 0;
    if (how == 2) { CHECK(g_gl_err_seen == 1); g_gl_err_window = 0; g_gl_err_seen = 0; }
    /* the draw being set up was dropped: the stream VAO, which scan-out draws with next, has no enabled array
       left on a deleted buffer (Codex 2) */
    CHECK(ps_dead_arrays() == 0);
    ps_small_draw();
    ps_big_geometry();
    for (int i = 0; i < 4; i++) render_draw(RPRIM_TRIANGLES, 5 + (uint32_t)i, 180000);   /* laps of the new buffer */
    render_draw_indexed(RPRIM_TRIANGLES, g_idx, 1, 6);
    ps_small_draw();
    CHECK(g_ps_races == 0);                    /* D1's bytes were never rewritten under it */
    CHECK(!g_ps_runaway);                      /* the wait is bounded */
    CHECK(g_ps_blocking_waits <= 8);
    CHECK(ps_mapped() == 0);                   /* persistent streaming retired ... */
    CHECK(g_unmaps > u0);                      /* ... for the map-per-upload path */
    CHECK(g_draws >= d0 + 9 && g_draws <= d0 + 10);   /* only the draw being set up at the failure may be dropped */
    CHECK(g_immutable_respecs == 0);
    CHECK(g_gl_error == 0);                    /* the failure's GL error is taken, not left for the next bracket */
}
static void pst_null_fence(void) { ps_sync_failure(0); }
static void pst_wait_failed(void) { ps_sync_failure(1); }
static void pst_stuck_fence(void) { ps_sync_failure(2); }

/* #126 review, findings 5 and 6: render_env reads each switch once per process (host side: never part of a save
   state) - a later change of the environment is not seen, an unset switch is NULL */
static void test_render_env(void) {
    setenv("ALBW_H3D_MATSEL", "first", 1);
    unsetenv("ALBW_SKEL_TRAP");
    const char *v = render_env(RENV_H3D_MATSEL);
    CHECK(v && !strcmp(v, "first"));
    CHECK(render_env(RENV_SKEL_TRAP) == NULL);
    unsetenv("ALBW_H3D_MATSEL");
    setenv("ALBW_SKEL_TRAP", "1", 1);
    CHECK(render_env(RENV_H3D_MATSEL) == v);
    CHECK(render_env(RENV_SKEL_TRAP) == NULL);
    CHECK(render_env(RENV_COUNT) == NULL);
    unsetenv("ALBW_SKEL_TRAP");
}

/* Codex 5: uploads of one draw that fit the ring but would cross its end are not a reason to drop the draw - the
   writer starts over before the first group instead. Offset 2.0 MB, then 2.16 + 2.88 + 1.44 MB */
static void pst_fitting_draw_wraps_first(void) {
    g_ps_lag = 1;
    ps_target();
    unsigned d0 = g_draws;
    ps_big_geometry();
    render_draw(RPRIM_TRIANGLES, 0, 55555);    /* 2.0 MB */
    render_draw(RPRIM_TRIANGLES, 2, 180000);
    CHECK(g_draws == d0 + 2);
    uint64_t dg = g_last_dg;
    render_draw(RPRIM_TRIANGLES, 2, 180000);
    CHECK(g_last_dg == dg);
    CHECK(g_ps_races == 0);
    CHECK(g_gl_error == 0);
}

/* Codex 1 (every profile): the stream buffer wraps between two upload groups of one draw. On the map and
   glBufferSubData paths a wrap discards the whole store (MAP_INVALIDATE_BUFFER, glBufferData orphan), the draw's
   first group included, so the wrap has to come before the first group. The same draw issued again reads the
   same bytes: equal digests */
static void midraw_wrap_case(void) {
    ps_target();
    unsigned d0 = g_draws;
    ps_big_geometry();
    render_draw(RPRIM_TRIANGLES, 0, 180000);   /* 6.48 MB of the 8 MiB */
    render_draw(RPRIM_TRIANGLES, 7, 100000);   /* 1.2 MB fits the tail, the next 1.6 MB does not */
    uint64_t dg = g_last_dg;
    render_draw(RPRIM_TRIANGLES, 7, 100000);
    CHECK(g_draws == d0 + 3);
    CHECK(g_last_dg == dg);
    CHECK(g_ps_races == 0);
    CHECK(g_gl_error == 0);
}

/* Codex 4 (32-bit builds): a vertex count whose byte spans overflow size_t (2^30 + 1 vertices of 12, 16 and 8
   bytes: 12, 16 and 8 bytes mod 2^32) passed the size limit, one vertex went up and the draw was issued with the
   whole count */
static void huge_count_case(void) {
    ps_target();
    ps_small_draw();
    unsigned d0 = g_draws;
    render_draw(RPRIM_TRIANGLES, 0, 0x40000001u);
    CHECK(g_draws == d0);
    ps_small_draw();
    CHECK(g_draws == d0 + 1);
    CHECK(g_gl_error == 0);
}

/* Codex round 2, finding 3: the draw's size is that of the uploads it makes. Three attributes interleaved in one
   36-byte record go up as ONE group: a draw of 80001 vertices uploads 2.88 MB once and must not be sized as three
   uploads (8.64 MB, over the 8 MiB buffer) and dropped. And two uploads of exactly 4 MiB fill the buffer exactly */
extern unsigned long render_vtx_uploads, render_vtx_uploads_saved;
static void interleaved_big_case(void) {
    ps_target();
    ps_big_geometry();
    render_disable_attribs();
    render_set_attrib(0, g_ps_big, RATTR_FLOAT, 3, 36);
    render_set_attrib(1, g_ps_big + 3, RATTR_FLOAT, 4, 36);
    render_set_attrib(2, g_ps_big + 7, RATTR_FLOAT, 2, 36);
    unsigned d0 = g_draws;
    unsigned long up0 = render_vtx_uploads, sv0 = render_vtx_uploads_saved;
    render_draw(RPRIM_TRIANGLES, 0, 80001);
    CHECK(g_draws == d0 + 1);
    /* ONE upload, really (Codex round 3, finding 5): two of 2.88 MB would fit and be issued as well */
    CHECK(render_vtx_uploads - up0 == 1 && render_vtx_uploads_saved - sv0 == 2);
    render_disable_attribs();
    render_set_attrib(0, g_ps_big, RATTR_FLOAT, 4, 16);                     /* 262144 vertices of 16 bytes: 4 MiB */
    render_set_attrib(1, g_ps_big + 4 * (PS_NV + 8), RATTR_FLOAT, 4, 16);   /* and 4 MiB elsewhere */
    render_draw(RPRIM_TRIANGLES, 0, PS_NV);
    CHECK(g_draws == d0 + 2);
    CHECK(render_vtx_uploads - up0 == 3 && render_vtx_uploads_saved - sv0 == 2);   /* two uploads, none saved */
    CHECK(g_ps_races == 0);
    CHECK(g_gl_error == 0);
}

/* Codex round 2, finding 5: the index upload of an indexed draw fails after its vertices are set up (the index
   ring's fence wait fails, which retires both rings: the vertices just uploaded sat in the deleted vertex ring).
   The draw must not be issued; the next one streams from the replacement buffers */
static void pst_index_sync_failure(void) {
    const uint32_t n = (8u << 20) / 4;   /* render.c: STREAM_BYTES / 4 */
    uint8_t *idx = malloc(n);
    if (!idx) abort();
    for (uint32_t i = 0; i < n; i++) idx[i] = (uint8_t)(i & 3);
    g_ps_lag = 1;
    ps_target();
    render_draw_indexed(RPRIM_TRIANGLES, g_idx, 1, 6);     /* I1: 12 bytes at offset 0 */
    render_draw_indexed(RPRIM_TRIANGLES, idx, 0, n - 1);   /* I2: wraps, every segment of the index ring */
    CHECK(ps_mapped() == 2);
    unsigned d0 = g_draws;
    g_inject_wait_failed = 1;
    render_draw_indexed(RPRIM_TRIANGLES, g_idx, 1, 6);     /* I3: wraps onto segment 0, whose fence wait fails */
    CHECK(g_inject_wait_failed == 0);
    CHECK(ps_mapped() == 0);
    CHECK(g_draws == d0);                                  /* not issued from the replacement buffers */
    CHECK(ps_dead_arrays() == 0);
    render_draw_indexed(RPRIM_TRIANGLES, g_idx, 1, 6);
    ps_small_draw();
    CHECK(g_draws == d0 + 2);
    CHECK(g_ps_races == 0);
    CHECK(g_gl_error == 0);
    free(idx);
}

/* Codex round 2, finding 1 (the GLES map path; elsewhere nothing is unmapped and the draw is simply issued):
   glUnmapBuffer reports GL_FALSE on the SECOND vertex upload of a draw. The recovery re-specifies the whole store,
   which takes the draw's first upload with it: the draw is dropped, not issued with its first attribute reading
   the new, empty store */
static void unmap_false_midraw_case(void) {
    ps_target();
    ps_small_draw();   /* three arrays with three strides: three uploads */
    uint64_t dg = g_last_dg;
    unsigned d0 = g_draws, u0 = g_unmaps;
    g_inject_unmap_false = 2;
    ps_small_draw();
    unsigned issued = g_unmaps > u0 ? 0 : 1;   /* this profile maps per upload: the draw lost its first upload */
    if (!issued) CHECK(g_inject_unmap_false == 0);
    g_inject_unmap_false = 0;
    CHECK(g_draws == d0 + issued);
    ps_small_draw();
    CHECK(g_draws == d0 + issued + 1);
    CHECK(g_last_dg == dg);
    CHECK(g_gl_error == 0);
}

static int run_persist_suite(void) {
    setenv("ALBW_STREAM", "persist", 1);
    setenv("ALBW_NO_PROGRAM_CACHE", "1", 1);
    setenv("ALBW_NO_PREWARM", "1", 1);
    unsetenv("ALBW_INTERP");
    unsetenv("ALBW_NO_VTX_OPT");
    g_gl_es = 1;
    g_mock_buffer_storage = 1;
    init_mock_gl();
    CHECK(render_ready() == 1);
    test_render_env();
    ps_case(pst_basic, "basic");
    ps_case(oversized_index_case, "oversized indexed draw");
    ps_case(pst_multi_group_straddle, "multi-group straddle");
    ps_case(pst_draw_larger_than_ring, "draw larger than the ring");
    ps_case(pst_full_ring_index_wrap, "full-ring index wrap");
    ps_case(pst_null_fence, "sync failure: no sync object");
    ps_case(pst_wait_failed, "sync failure: GL_WAIT_FAILED");
    ps_case(pst_stuck_fence, "sync failure: a fence that never signals");
    ps_case(pst_fitting_draw_wraps_first, "a draw that fits wraps before its first group");
    ps_case(midraw_wrap_case, "stream wrap inside a draw");
    ps_case(huge_count_case, "vertex count that overflows 32-bit sizes");
    ps_case(interleaved_big_case, "a large interleaved draw is one upload");
    ps_case(pst_index_sync_failure, "sync failure at the index upload of a draw");
    ps_case(unmap_false_midraw_case, "stream store lost between two uploads of a draw");
    if (g_failures) {
        fprintf(stderr, "interp_sandbox_test (%zu-bit, GLES 3.2 persistent stream): %d FAILED\n", sizeof(void *) * 8, g_failures);
        return 1;
    }
    printf("interp_sandbox_test (%zu-bit, GLES 3.2 persistent stream): ALL PASSED\n", sizeof(void *) * 8);
    return 0;
}

int main(void) {
#ifdef DVR_NATIVE_STRICT_EGL
    setenv("ALBW_NO_PREWARM","1",1);unsetenv("ALBW_INTERP");
    init_mock_gl();test_native_retained_root();test_native_closure_lineage();test_native_h3d_issue();test_native_dynamic_reads();return !!g_failures;
#endif
    /* the persistent-stream profile and the GLES profile each in a child (renderer statics start clean), then
       desktop core here */
    fflush(stdout); fflush(stderr);
    pid_t ps_pid = fork();
    if (ps_pid == 0) {
        int r = run_persist_suite();
        fflush(stdout); fflush(stderr);
        _exit(r);
    }
    int ps_st = 0;
    waitpid(ps_pid, &ps_st, 0);
    int ps_ok = ps_pid > 0 && WIFEXITED(ps_st) && WEXITSTATUS(ps_st) == 0;
    pid_t pid = fork();
    if (pid == 0) {
        g_gl_es = 1;
        int r = run_suite();
        fflush(stdout); fflush(stderr);
        _exit(r);
    }
    int st = 0;
    waitpid(pid, &st, 0);
    int es_ok = pid > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0;
    int r = run_suite();
    if (!es_ok) fprintf(stderr, "interp_sandbox_test: GLES profile FAILED\n");
    if (!ps_ok) fprintf(stderr, "interp_sandbox_test: GLES persistent stream profile FAILED\n");
    return r || !es_ok || !ps_ok;
}
