/* Headless mock-GL unit test for render.c hot-path optimizations:
 *   T1-5: ALBW_EFT_FRAG env caching
 *   T1-6: Per-draw GL state shadowing (FBO, active/bound textures, RT sampler params,
 *         VAO/constant attribs, apply_frag fixed-function state) & all invalidation points
 *   T1-7: spec_program() two-tier memoization & async spec_poll_pending() activation
 *   T2-1: texture content hash, re-hash backoff, render_mem_written page index (+ ALBW_NO_TEXHASH_OPT=1)
 *   T2-2: per-frame index min/max cache, coalesced interleaved vertex uploads (+ ALBW_NO_VTX_OPT=1)
 *   T2-4: renderer side of the asynchronous texture pack (texpack_* stubbed here; texpack_async_test.c
 *         tests the real worker)
 *
 * Links directly against real render.c, spec_key.c, prog_cache.c, fraglight.c,
 * prim.c, effects.c, font.c, texdecode.c with a mock GL/SDL driver (no GPU/display required).
 * Compile & run with both -m32 and -m64.
 */
#define _GNU_SOURCE
#include "../render.h"
#include "../texpack.h"
#include "../texdecode.h"
#include "../fraglight.h"
#include "../spec_key.h"
#include "../prog_cache.h"
#include "../../platform/gl.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

/* ================================================================== test assertions */

static int g_failures;

#define CHECK(cond)                                                                           \
    do {                                                                                      \
        if (!(cond)) {                                                                        \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                   \
            g_failures++;                                                                     \
        }                                                                                     \
    } while (0)

/* ================================================================== mock GL call counters & state */

typedef struct {
    unsigned bind_fbo;
    unsigned bind_fbo_read;
    unsigned bind_fbo_draw;
    unsigned active_tex;
    unsigned bind_tex2d;
    unsigned bind_texcube;
    unsigned tex_param_i;
    unsigned tex_param_f;
    unsigned tex_param_fv;
    unsigned bind_vao;
    unsigned enable_attrib;
    unsigned disable_attrib;
    unsigned attrib4f;
    unsigned use_program;
    unsigned gl_enable;
    unsigned gl_disable;
    unsigned blend_eq;
    unsigned blend_func;
    unsigned blend_color;
    unsigned logic_op;
    unsigned depth_func;
    unsigned depth_mask;
    unsigned color_mask;
    unsigned stencil_func;
    unsigned stencil_op;
    unsigned stencil_mask;
    unsigned front_face;
    unsigned cull_face;
    unsigned depth_range;
    unsigned poly_offset;
    unsigned scissor;
    unsigned viewport;
    unsigned shader_start;
    unsigned prog_start;
    unsigned draw_arrays;
    unsigned draw_elements_bv;
    unsigned tex_image;
    unsigned buf_subdata;
    unsigned attrib_ptr;
} MockCounts;

static MockCounts g_cnt;

static struct {
    GLuint cur_fbo;
    GLuint cur_prog;
    GLuint cur_vao;
    int active_unit;
    GLuint bound_tex2d[8];
    GLuint bound_texcube[8];
    GLuint last_param_tex;
    int last_param_unit;
    GLenum last_param_pname;
    GLint last_param_val;
    GLint last_vp[4];
    bool enabled_blend;
    bool enabled_logic;
    bool enabled_depth;
    bool enabled_stencil;
    bool enabled_cull;
    bool enabled_poly_offset;
    bool enabled_scissor;
    float attrib4f_val[16][4];
    bool rvao_enabled[16];
    GLuint next_id;
    int parallel_compile;
    int poll_ready;
    GLuint last_spec_prog;
    int last_teximg_w, last_teximg_h;
    GLuint bound_array_buf;
    size_t attr_off[16];
    GLsizei attr_stride[16];
    GLint last_basevertex;
    GLint last_fog[2];
    float last_fog_color[3];
    unsigned fog_u2i_calls, fog_u3f_calls;
} g_gl = { .next_id = 10 };

#define ARRAY_BUFFER_TARGET 0x8892
static uint8_t g_vbo_mem[8u << 20];   /* contents of the streaming vertex buffer (STREAM_BYTES) */

static void counts_reset(void) { memset(&g_cnt, 0, sizeof g_cnt); }

/* ================================================================== mock GL core function pointers */

int g_gl_es = 0;
int g_gl_err_window;      /* gl.h error helper state (platform.c in the game) */
unsigned g_gl_err_seen;

static void m_Clear(GLbitfield m) { (void)m; }
static void m_Flush(void) {}
static void m_ReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum t, void *p) {
    (void)x; (void)y; (void)w; (void)h; (void)f; (void)t;
    if (f == 0x1902 /* GL_DEPTH_COMPONENT */ && t == GL_FLOAT && p) *(float *)p = 0.75f;
}
static void m_ClearColor(GLclampf r, GLclampf g, GLclampf b, GLclampf a) { (void)r; (void)g; (void)b; (void)a; }
static void m_Viewport(GLint x, GLint y, GLsizei w, GLsizei h) {
    g_gl.last_vp[0] = x; g_gl.last_vp[1] = y; g_gl.last_vp[2] = w; g_gl.last_vp[3] = h;
    g_cnt.viewport++;
}
static void m_Scissor(GLint x, GLint y, GLsizei w, GLsizei h) { (void)x; (void)y; (void)w; (void)h; g_cnt.scissor++; }

static void set_cap(GLenum cap, bool on) {
    switch (cap) {
    case GL_BLEND: g_gl.enabled_blend = on; break;
    case 0x0BF2 /* GL_COLOR_LOGIC_OP */: g_gl.enabled_logic = on; break;
    case GL_DEPTH_TEST: g_gl.enabled_depth = on; break;
    case 0x0B90 /* GL_STENCIL_TEST */: g_gl.enabled_stencil = on; break;
    case GL_CULL_FACE: g_gl.enabled_cull = on; break;
    case 0x8037 /* GL_POLYGON_OFFSET_FILL */: g_gl.enabled_poly_offset = on; break;
    case GL_SCISSOR_TEST: g_gl.enabled_scissor = on; break;
    default: break;
    }
}
static void m_Enable(GLenum cap) { g_cnt.gl_enable++; set_cap(cap, true); }
static void m_Disable(GLenum cap) { g_cnt.gl_disable++; set_cap(cap, false); }
static void m_BlendFunc(GLenum s, GLenum d) { (void)s; (void)d; }
static void m_DepthFunc(GLenum f) { (void)f; g_cnt.depth_func++; }
static void m_DepthMask(GLboolean m) { (void)m; g_cnt.depth_mask++; }
static const GLubyte *m_GetString(GLenum n) {
    if (n == GL_VENDOR) return (const GLubyte *)"MockVendor";
    if (n == GL_RENDERER) return (const GLubyte *)"MockRenderer";
    return (const GLubyte *)"3.3.0 Mock";
}
static GLenum m_GetError(void) { return 0; }
static GLuint g_read_fbo;   /* GL_READ_FRAMEBUFFER binding (g_gl.cur_fbo: the draw binding) */
static void m_GetIntegerv(GLenum p, GLint *v) {
    if (!v) return;
    if (p == 0x0D33 /* GL_MAX_TEXTURE_SIZE */) { *v = 4096; return; }
    if (p == 0x84E0 /* GL_ACTIVE_TEXTURE */) { *v = GL_TEXTURE0 + g_gl.active_unit; return; }
    /* bindings (render.c checks a fresh name's first bind by query before writing through it) */
    if (p == 0x8069 /* GL_TEXTURE_BINDING_2D */) {
        *v = g_gl.active_unit >= 0 && g_gl.active_unit < 8 ? (GLint)g_gl.bound_tex2d[g_gl.active_unit] : 0;
        return;
    }
    if (p == 0x8CA6 /* GL_DRAW_FRAMEBUFFER_BINDING */) { *v = (GLint)g_gl.cur_fbo; return; }
    if (p == 0x8CAA /* GL_READ_FRAMEBUFFER_BINDING */) { *v = (GLint)g_read_fbo; return; }
    *v = 0;
}
static void m_PixelStorei(GLenum p, GLint v) { (void)p; (void)v; }
static void m_GenTextures(GLsizei n, GLuint *ids) { for (GLsizei i = 0; i < n; i++) ids[i] = g_gl.next_id++; }
static void m_DeleteTextures(GLsizei n, const GLuint *ids) { (void)n; (void)ids; }
static void m_BindTexture(GLenum target, GLuint tex) {
    if (target == GL_TEXTURE_2D) {
        g_cnt.bind_tex2d++;
        if (g_gl.active_unit >= 0 && g_gl.active_unit < 8) g_gl.bound_tex2d[g_gl.active_unit] = tex;
    } else if (target == 0x8513 /* GL_TEXTURE_CUBE_MAP */) {
        g_cnt.bind_texcube++;
        if (g_gl.active_unit >= 0 && g_gl.active_unit < 8) g_gl.bound_texcube[g_gl.active_unit] = tex;
    }
}
static void m_ActiveTexture(GLenum u) {
    g_cnt.active_tex++;
    g_gl.active_unit = (int)(u - GL_TEXTURE0);
}
static void m_TexImage2D(GLenum t, GLint l, GLint ifmt, GLsizei w, GLsizei h, GLint b, GLenum fmt, GLenum ty, const void *p) {
    (void)t; (void)ifmt; (void)b; (void)fmt; (void)ty; (void)p;
    if (l == 0) { g_cnt.tex_image++; g_gl.last_teximg_w = w; g_gl.last_teximg_h = h; }
}
static void m_TexSubImage2D(GLenum t, GLint l, GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum ty, const void *p) {
    (void)t; (void)l; (void)x; (void)y; (void)w; (void)h; (void)fmt; (void)ty; (void)p;
}
static void m_TexParameteri(GLenum target, GLenum pname, GLint param) {
    g_cnt.tex_param_i++;
    g_gl.last_param_unit = g_gl.active_unit;
    g_gl.last_param_pname = pname;
    g_gl.last_param_val = param;
    if (target == GL_TEXTURE_2D && g_gl.active_unit >= 0 && g_gl.active_unit < 8)
        g_gl.last_param_tex = g_gl.bound_tex2d[g_gl.active_unit];
}
static void m_GenBuffers(GLsizei n, GLuint *ids) { for (GLsizei i = 0; i < n; i++) ids[i] = g_gl.next_id++; }
static void m_DeleteBuffers(GLsizei n, const GLuint *ids) { (void)n; (void)ids; }
static void m_BindBuffer(GLenum t, GLuint b) { if (t == ARRAY_BUFFER_TARGET) g_gl.bound_array_buf = b; }
static void m_BufferData(GLenum t, GLsizeiptr s, const void *d, GLenum u) { (void)t; (void)s; (void)d; (void)u; }
static void m_BufferSubData(GLenum t, GLintptr o, GLsizeiptr s, const void *d) {
    if (t != ARRAY_BUFFER_TARGET) return;
    g_cnt.buf_subdata++;
    if (o >= 0 && s >= 0 && (size_t)o + (size_t)s <= sizeof g_vbo_mem && d) memcpy(g_vbo_mem + o, d, (size_t)s);
}
static void m_GenVertexArrays(GLsizei n, GLuint *ids) { for (GLsizei i = 0; i < n; i++) ids[i] = g_gl.next_id++; }
static void m_BindVertexArray(GLuint v) { g_cnt.bind_vao++; g_gl.cur_vao = v; }
static void m_VertexAttribPointer(GLuint i, GLint s, GLenum t, GLboolean n, GLsizei st, const void *p) {
    (void)s; (void)t; (void)n;
    g_cnt.attrib_ptr++;
    if (i < 16) { g_gl.attr_off[i] = (size_t)(uintptr_t)p; g_gl.attr_stride[i] = st; }
}
static void m_EnableVertexAttribArray(GLuint i) {
    g_cnt.enable_attrib++;
    if (i < 16) g_gl.rvao_enabled[i] = true;
}
static void m_DrawArrays(GLenum m, GLint f, GLsizei c) { (void)m; (void)f; (void)c; g_cnt.draw_arrays++; }
static void m_DrawElements(GLenum m, GLsizei c, GLenum t, const void *i) { (void)m; (void)c; (void)t; (void)i; }
static GLuint m_CreateShader(GLenum t) { (void)t; return g_gl.next_id++; }
static void m_ShaderSource(GLuint s, GLsizei c, const GLchar *const *str, const GLint *l) { (void)s; (void)c; (void)str; (void)l; }
static void m_CompileShader(GLuint s) { (void)s; }
static void m_GetShaderiv(GLuint s, GLenum p, GLint *v) { (void)s; (void)p; if (v) *v = 1; }
static void m_GetShaderInfoLog(GLuint s, GLsizei m, GLsizei *l, GLchar *b) { (void)s; (void)m; if (l) *l = 0; if (b && m > 0) b[0] = 0; }
static void m_DeleteShader(GLuint s) { (void)s; }
static GLuint m_CreateProgram(void) { return g_gl.next_id++; }
static void m_AttachShader(GLuint p, GLuint s) { (void)p; (void)s; }
static void m_LinkProgram(GLuint p) { (void)p; }
static void m_GetProgramiv(GLuint p, GLenum pn, GLint *v) { (void)p; (void)pn; if (v) *v = 1; }
static void m_GetProgramInfoLog(GLuint p, GLsizei m, GLsizei *l, GLchar *b) { (void)p; (void)m; if (l) *l = 0; if (b && m > 0) b[0] = 0; }
static void m_UseProgram(GLuint p) { g_cnt.use_program++; g_gl.cur_prog = p; }
static GLint m_GetUniformLocation(GLuint p, const GLchar *name) {
    (void)p;
    if (!name) return -1;
    /* Return deterministic non-negative locations so upload_uniforms & fraglight_upload run fully */
    if (!strcmp(name, "c")) return 1;
    if (!strcmp(name, "b")) return 2;
    if (!strcmp(name, "tev_const")) return 3;
    if (!strcmp(name, "tev_bufcol")) return 4;
    if (!strcmp(name, "alpha_test")) return 5;
    if (!strcmp(name, "tex0")) return 6;
    if (!strcmp(name, "tex1")) return 7;
    if (!strcmp(name, "tex2")) return 8;
    if (!strcmp(name, "fl_l")) return 9;
    if (!strcmp(name, "fl_cfg")) return 10;
    if (!strcmp(name, "fl_in")) return 11;
    if (!strcmp(name, "fl_lut")) return 12;
    if (!strcmp(name, "fog")) return 13;
    if (!strcmp(name, "fog_color")) return 14;
    if (!strcmp(name, "fog_lut")) return 15;
    return -1;
}
static void m_Uniform2f(GLint l, GLfloat a, GLfloat b) { (void)l; (void)a; (void)b; }
static void m_Uniform3f(GLint l, GLfloat a, GLfloat b, GLfloat c) {
    if (l == 14) { g_gl.last_fog_color[0] = a; g_gl.last_fog_color[1] = b; g_gl.last_fog_color[2] = c; g_gl.fog_u3f_calls++; }
}
static void m_Uniform1i(GLint l, GLint a) { (void)l; (void)a; }
static void m_Uniform1f(GLint l, GLfloat a) { (void)l; (void)a; }
static void m_Uniform4fv(GLint l, GLsizei c, const GLfloat *v) { (void)l; (void)c; (void)v; }
static void m_UniformMatrix4fv(GLint l, GLsizei c, GLboolean t, const GLfloat *v) { (void)l; (void)c; (void)t; (void)v; }
static void m_GenFramebuffers(GLsizei n, GLuint *ids) { for (GLsizei i = 0; i < n; i++) ids[i] = g_gl.next_id++; }
static void m_BindFramebuffer(GLenum target, GLuint fbo) {
    if (target == GL_FRAMEBUFFER) { g_cnt.bind_fbo++; g_gl.cur_fbo = fbo; g_read_fbo = fbo; }
    else if (target == 0x8CA8 /* GL_READ_FRAMEBUFFER */) { g_cnt.bind_fbo_read++; g_read_fbo = fbo; }
    else if (target == 0x8CA9 /* GL_DRAW_FRAMEBUFFER */) { g_cnt.bind_fbo_draw++; g_gl.cur_fbo = fbo; }
}
static void m_FramebufferTexture2D(GLenum t, GLenum a, GLenum tt, GLuint tex, GLint l) { (void)t; (void)a; (void)tt; (void)tex; (void)l; }
static GLenum m_CheckFramebufferStatus(GLenum t) { (void)t; return GL_FRAMEBUFFER_COMPLETE; }
static void m_GenRenderbuffers(GLsizei n, GLuint *ids) { for (GLsizei i = 0; i < n; i++) ids[i] = g_gl.next_id++; }
static void m_BindRenderbuffer(GLenum t, GLuint r) { (void)t; (void)r; }
static void m_RenderbufferStorage(GLenum t, GLenum f, GLsizei w, GLsizei h) { (void)t; (void)f; (void)w; (void)h; }
static void m_FramebufferRenderbuffer(GLenum t, GLenum a, GLenum rt, GLuint r) { (void)t; (void)a; (void)rt; (void)r; }
static void m_DeleteFramebuffers(GLsizei n, const GLuint *ids) { (void)n; (void)ids; }
static void m_DeleteRenderbuffers(GLsizei n, const GLuint *ids) { (void)n; (void)ids; }

/* Define the global GL function pointers declared in platform/gl.h */
#define GL_DEF(ret, name, args) ret (GLPCS *name) args = NULL;
GL_FUNCS(GL_DEF)
#undef GL_DEF

/* Extra RGL proc-address mocks */
static void m_BlitFramebuffer(GLint a, GLint b, GLint c, GLint d, GLint e, GLint f, GLint g, GLint h, GLbitfield m, GLenum fl) {
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)m; (void)fl;
}
static void m_ColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) { (void)r; (void)g; (void)b; (void)a; g_cnt.color_mask++; }
static void m_ColorMaski(GLuint i, GLboolean r, GLboolean g, GLboolean b, GLboolean a) { (void)i; (void)r; (void)g; (void)b; (void)a; }
static void m_StencilFunc(GLenum f, GLint r, GLuint m) { (void)f; (void)r; (void)m; g_cnt.stencil_func++; }
static void m_StencilOp(GLenum a, GLenum b, GLenum c) { (void)a; (void)b; (void)c; g_cnt.stencil_op++; }
static void m_StencilMask(GLuint m) { (void)m; g_cnt.stencil_mask++; }
static void m_BlendFuncSeparate(GLenum a, GLenum b, GLenum c, GLenum d) { (void)a; (void)b; (void)c; (void)d; g_cnt.blend_func++; }
static void m_BlendEquationSeparate(GLenum a, GLenum b) { (void)a; (void)b; g_cnt.blend_eq++; }
static void m_BlendColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) { (void)r; (void)g; (void)b; (void)a; g_cnt.blend_color++; }
static void m_CullFace(GLenum m) { (void)m; g_cnt.cull_face++; }
static void m_FrontFace(GLenum m) { (void)m; g_cnt.front_face++; }
static void m_PolygonOffset(GLfloat f, GLfloat u) { (void)f; (void)u; g_cnt.poly_offset++; }
static void m_DepthRange(double n, double f) { (void)n; (void)f; g_cnt.depth_range++; }
static void m_LogicOp(GLenum o) { (void)o; g_cnt.logic_op++; }
static void m_ClearBufferfv(GLenum b, GLint i, const GLfloat *v) { (void)b; (void)i; (void)v; }
static void m_ClearBufferfi(GLenum b, GLint i, GLfloat d, GLint s) { (void)b; (void)i; (void)d; (void)s; }
static void m_Uniform1iv(GLint l, GLsizei c, const GLint *v) { (void)l; (void)c; (void)v; }
static void m_Uniform4iv(GLint l, GLsizei c, const GLint *v) { (void)l; (void)c; (void)v; }
static void m_Uniform2i(GLint l, GLint a, GLint b) {
    if (l == 13) { g_gl.last_fog[0] = a; g_gl.last_fog[1] = b; g_gl.fog_u2i_calls++; }
}
static void m_Uniform4f(GLint l, GLfloat a, GLfloat b, GLfloat c, GLfloat d) { (void)l; (void)a; (void)b; (void)c; (void)d; }
static void m_VertexAttrib4f(GLuint i, GLfloat a, GLfloat b, GLfloat c, GLfloat d) {
    g_cnt.attrib4f++;
    if (i < 16) { g_gl.attrib4f_val[i][0] = a; g_gl.attrib4f_val[i][1] = b; g_gl.attrib4f_val[i][2] = c; g_gl.attrib4f_val[i][3] = d; }
}
static void m_DisableVertexAttribArray(GLuint i) {
    g_cnt.disable_attrib++;
    if (i < 16) g_gl.rvao_enabled[i] = false;
}
static void m_TexParameterfv(GLenum t, GLenum p, const GLfloat *v) { (void)t; (void)p; (void)v; g_cnt.tex_param_fv++; }
static void m_TexParameterf(GLenum t, GLenum p, GLfloat v) { (void)t; (void)p; (void)v; g_cnt.tex_param_f++; }
static void m_DrawElementsBaseVertex(GLenum m, GLsizei c, GLenum t, const void *i, GLint b) {
    (void)m; (void)c; (void)t; (void)i; g_cnt.draw_elements_bv++; g_gl.last_basevertex = b;
}
static void m_BindAttribLocation(GLuint p, GLuint i, const GLchar *n) { (void)p; (void)i; (void)n; }
static void m_BindFragDataLocation(GLuint p, GLuint i, const GLchar *n) { (void)p; (void)i; (void)n; }
static void m_DrawBuffers(GLsizei n, const GLenum *b) { (void)n; (void)b; }
static void m_GetBooleanv(GLenum p, GLboolean *v) { (void)p; if (v) *v = 0; }
static void m_GetFloatv(GLenum p, GLfloat *v) { (void)p; if (v) *v = 0.0f; }
static GLboolean m_IsEnabled(GLenum c) { (void)c; return 0; }

/* ================================================================== SDL3 / platform / texpack stubs */

void *SDL_GL_GetCurrentContext(void) { return (void *)(uintptr_t)1; }
static uint64_t mock_clock = 1000000;
static uint64_t mock_end_hook_ns;
long g_plat_frames;
void plat_frame_end_hook(void) { mock_clock += mock_end_hook_ns; }
uint64_t SDL_GetTicksNS(void) { mock_clock += 1000; return mock_clock; }
uint64_t plat_ticks_ns(void) { return SDL_GetTicksNS(); }
int plat_prewarm_progress(int done, int total) { (void)done; (void)total; return 0; }
void plat_screen_size(int screen, int *w, int *h) { *w = screen == 0 ? 400 : 320; *h = 240; }
const char *layout_default_path(void) { return "/tmp/w1_b_mock_layout.cfg"; }

/* texpack stubs: off unless a T2-4 test turns them on. The async entry points are weak in render.c, so these
 * strong definitions switch the renderer onto its asynchronous path when g_tp.async is set. */
static struct {
    int active, async;
    int request_ret;                 /* TEXPACK_QUEUED / TEXPACK_SYNC */
    int load_calls, load_w, load_h;  /* texpack_load: a load_w x load_h replacement when load_w > 0 */
    int nreq;
    struct { int fmt, w, h; size_t n; uint64_t tag; uint32_t seq; uint8_t head[16]; } req[64];
    int nready;
    TexpackResult ready[16];
} g_tp = { .request_ret = TEXPACK_QUEUED };

int texpack_active(void) { return g_tp.active; }
uint8_t *texpack_load(int fmt, int w, int h, const void *src, size_t bytes, int *out_w, int *out_h) {
    (void)fmt; (void)w; (void)h; (void)src; (void)bytes;
    g_tp.load_calls++;
    if (g_tp.load_w <= 0) return NULL;
    *out_w = g_tp.load_w;
    *out_h = g_tp.load_h;
    return calloc((size_t)g_tp.load_w * (size_t)g_tp.load_h, 4);
}
int texpack_async_enabled(void) { return g_tp.active && g_tp.async; }
int texpack_request(int fmt, int w, int h, const void *raw, size_t rawsize, uint64_t tag, uint32_t seq) {
    if (g_tp.request_ret != TEXPACK_QUEUED || g_tp.nreq >= 64) return TEXPACK_SYNC;
    int k = g_tp.nreq++;
    g_tp.req[k].fmt = fmt; g_tp.req[k].w = w; g_tp.req[k].h = h; g_tp.req[k].n = rawsize;
    g_tp.req[k].tag = tag; g_tp.req[k].seq = seq;
    memcpy(g_tp.req[k].head, raw, rawsize < 16 ? rawsize : 16);
    return TEXPACK_QUEUED;
}
int texpack_poll(TexpackResult *out) {
    if (!g_tp.nready) return 0;
    *out = g_tp.ready[0];
    memmove(g_tp.ready, g_tp.ready + 1, (size_t)(--g_tp.nready) * sizeof g_tp.ready[0]);
    return 1;
}
static void tp_inject(uint64_t tag, uint32_t seq, int w, int h) {
    TexpackResult r = { tag, seq, w, h, calloc((size_t)w * (size_t)h, 4) };
    g_tp.ready[g_tp.nready++] = r;
}

/* render.c test hooks and counters (not in render.h) */
size_t render_debug_tex_count(void);
int render_debug_tex_info(size_t i, uintptr_t *addr, int *w, int *h, int *fmt, int *cube, int *dirty);
void render_debug_tex_set_dirty(int dirty);
extern unsigned long render_texhash_checked, render_texhash_skipped, render_texidx_queries, render_texidx_scans;
extern unsigned long render_vtx_uploads, render_vtx_uploads_saved;
extern unsigned long render_texpack_queued, render_texpack_applied, render_texpack_dropped, render_texpack_kept;

GLuint gl_program(const char *vs, const char *fs) { (void)vs; (void)fs; return g_gl.next_id++; }
int gl_program_binary_supported(void) { return 0; }
int gl_load_program_binary(GLuint p, GLenum f, const void *d, GLsizei l) { (void)p; (void)f; (void)d; (void)l; return 0; }
int gl_get_program_binary(GLuint p, GLsizei cap, GLsizei *len, GLenum *fmt, void *out) { (void)p; (void)cap; (void)len; (void)fmt; (void)out; return 0; }
void gl_delete_program(GLuint p) { (void)p; }
int gl_has_parallel_compile(void) { return g_gl.parallel_compile; }
GLuint gl_shader_start(GLenum type, const char *src) { (void)type; (void)src; g_cnt.shader_start++; return g_gl.next_id++; }
int gl_shader_finish(GLuint s, const char *src, int fatal) { (void)s; (void)src; (void)fatal; return 1; }
GLuint gl_program_start(GLuint vs, GLuint fs, int retrievable) {
    (void)vs; (void)fs; (void)retrievable;
    g_cnt.prog_start++;
    g_gl.last_spec_prog = g_gl.next_id++;
    return g_gl.last_spec_prog;
}
int gl_program_poll_ready(GLuint p) { (void)p; return g_gl.poll_ready; }
int gl_program_finish(GLuint p, GLuint vs, GLuint fs, int fatal) { (void)p; (void)vs; (void)fs; (void)fatal; return 1; }

typedef void (*VoidFn)(void);
VoidFn SDL_GL_GetProcAddress(const char *name) {
#define PROC(n) if (!strcmp(name, "gl" #n)) return (VoidFn)m_##n;
    PROC(BlitFramebuffer) PROC(ColorMask) PROC(ColorMaski) PROC(StencilFunc) PROC(StencilOp)
    PROC(StencilMask) PROC(BlendFuncSeparate) PROC(BlendEquationSeparate) PROC(BlendColor)
    PROC(CullFace) PROC(FrontFace) PROC(PolygonOffset) PROC(DepthRange) PROC(LogicOp)
    PROC(ClearBufferfv) PROC(ClearBufferfi) PROC(Uniform1iv) PROC(Uniform4iv) PROC(Uniform2i)
    PROC(Uniform3f) PROC(Uniform4f) PROC(VertexAttrib4f) PROC(DisableVertexAttribArray)
    PROC(TexParameterfv) PROC(TexParameterf) PROC(DeleteFramebuffers) PROC(ReadPixels)
    PROC(DrawElementsBaseVertex) PROC(BindAttribLocation) PROC(BindFragDataLocation)
    PROC(DrawBuffers) PROC(GetBooleanv) PROC(GetFloatv) PROC(IsEnabled)
#undef PROC
    return NULL;
}

static void init_mock_gl(void) {
#define ASSIGN(ret, name, args) name = m_##name;
#define m_glClear m_Clear
#define m_glFlush m_Flush
#define m_glReadPixels m_ReadPixels
#define m_glClearColor m_ClearColor
#define m_glViewport m_Viewport
#define m_glScissor m_Scissor
#define m_glEnable m_Enable
#define m_glDisable m_Disable
#define m_glBlendFunc m_BlendFunc
#define m_glDepthFunc m_DepthFunc
#define m_glDepthMask m_DepthMask
#define m_glGetString m_GetString
#define m_glGetError m_GetError
#define m_glGetIntegerv m_GetIntegerv
#define m_glPixelStorei m_PixelStorei
#define m_glGenTextures m_GenTextures
#define m_glDeleteTextures m_DeleteTextures
#define m_glBindTexture m_BindTexture
#define m_glActiveTexture m_ActiveTexture
#define m_glTexImage2D m_TexImage2D
#define m_glTexSubImage2D m_TexSubImage2D
#define m_glTexParameteri m_TexParameteri
#define m_glGenBuffers m_GenBuffers
#define m_glDeleteBuffers m_DeleteBuffers
#define m_glBindBuffer m_BindBuffer
#define m_glBufferData m_BufferData
#define m_glBufferSubData m_BufferSubData
#define m_glGenVertexArrays m_GenVertexArrays
#define m_glBindVertexArray m_BindVertexArray
#define m_glVertexAttribPointer m_VertexAttribPointer
#define m_glEnableVertexAttribArray m_EnableVertexAttribArray
#define m_glDrawArrays m_DrawArrays
#define m_glDrawElements m_DrawElements
#define m_glCreateShader m_CreateShader
#define m_glShaderSource m_ShaderSource
#define m_glCompileShader m_CompileShader
#define m_glGetShaderiv m_GetShaderiv
#define m_glGetShaderInfoLog m_GetShaderInfoLog
#define m_glDeleteShader m_DeleteShader
#define m_glCreateProgram m_CreateProgram
#define m_glAttachShader m_AttachShader
#define m_glLinkProgram m_LinkProgram
#define m_glGetProgramiv m_GetProgramiv
#define m_glGetProgramInfoLog m_GetProgramInfoLog
#define m_glUseProgram m_UseProgram
#define m_glGetUniformLocation m_GetUniformLocation
#define m_glUniform2f m_Uniform2f
#define m_glUniform3f m_Uniform3f
#define m_glUniform1i m_Uniform1i
#define m_glUniform1f m_Uniform1f
#define m_glUniform4fv m_Uniform4fv
#define m_glUniformMatrix4fv m_UniformMatrix4fv
#define m_glGenFramebuffers m_GenFramebuffers
#define m_glBindFramebuffer m_BindFramebuffer
#define m_glFramebufferTexture2D m_FramebufferTexture2D
#define m_glCheckFramebufferStatus m_CheckFramebufferStatus
#define m_glGenRenderbuffers m_GenRenderbuffers
#define m_glBindRenderbuffer m_BindRenderbuffer
#define m_glRenderbufferStorage m_RenderbufferStorage
#define m_glFramebufferRenderbuffer m_FramebufferRenderbuffer
#define m_glDeleteFramebuffers m_DeleteFramebuffers
#define m_glDeleteRenderbuffers m_DeleteRenderbuffers
    GL_FUNCS(ASSIGN)
#undef ASSIGN
}

/* ================================================================== test data & helpers */

static uint8_t g_color1[240 * 400 * 4];
static uint8_t g_color2[128 * 128 * 4];
static uint8_t g_color3[128 * 128 * 4];
static uint8_t g_depth1[240 * 400 * 4];
static uint8_t g_tex1[16 * 16 * 4];
static uint8_t g_tex2[16 * 16 * 4];
static float g_vtx_pos[3 * 3] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
static float g_vtx_col[3 * 4] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};

static void mock_h3d_defines(int variant, char *out, size_t n) {
    snprintf(out, n, "#define MOCK_VAR %d\n", variant);
}
static const char MOCK_H3D_VS[] = "void main(){ gl_Position = vec4(0.0); }\n";

static RTexUnit make_tex_unit(const void *addr, int w, int h) {
    RTexUnit u;
    memset(&u, 0, sizeof u);
    u.addr = (uintptr_t)addr;
    u.w = (uint16_t)w;
    u.h = (uint16_t)h;
    u.fmt = 0; /* RGBA8 */
    u.min = 3; /* GL_LINEAR */
    u.mag = 1; /* GL_LINEAR */
    u.wrap_s = 0; /* CLAMP_TO_EDGE */
    u.wrap_t = 0; /* CLAMP_TO_EDGE */
    return u;
}

/* ================================================================== tests */

static void test_fbo_tex_vao_and_frag_shadows(void) {
    render_set_target((uintptr_t)g_color1, RFMT_RGBA8, (uintptr_t)g_depth1, RDEPTH_D24S8, 240, 400);
    render_set_viewport(0, 0, 240, 400);
    render_set_program(RPROG_CLIP);
    render_set_texconfig(1, 0);
    RTexUnit u0 = make_tex_unit(g_tex1, 16, 16);
    render_set_texunit(0, &u0);
    render_disable_attribs();
    render_set_attrib(0, g_vtx_pos, RATTR_FLOAT, 3, 12);
    render_set_attrib(1, g_vtx_col, RATTR_FLOAT, 4, 16);

    /* Draw 1: populates shadows */
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.draw_arrays == 1);
    CHECK(g_cnt.bind_vao == 1);      /* bound R.vao once, NO glBindVertexArray(0) unbind! */
    CHECK(g_cnt.enable_attrib == 2);
    CHECK(g_cnt.disable_attrib == RENDER_MAX_ATTRIBS - 2);
    CHECK(g_cnt.attrib4f == RENDER_MAX_ATTRIBS - 2);
    CHECK(g_cnt.bind_tex2d >= 3);    /* unit 0 tex1 + unit 1/2 bind(0) */

    /* Draw 2: identical state -> ZERO redundant FBO / VAO / attrib / tex / frag GL calls! */
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.draw_arrays == 1);
    CHECK(g_cnt.bind_fbo == 0);
    CHECK(g_cnt.active_tex == 0);
    CHECK(g_cnt.bind_tex2d == 0);
    CHECK(g_cnt.tex_param_i == 0);
    CHECK(g_cnt.tex_param_f == 0);
    CHECK(g_cnt.bind_vao == 0);
    CHECK(g_cnt.enable_attrib == 0);
    CHECK(g_cnt.disable_attrib == 0);
    CHECK(g_cnt.attrib4f == 0);
    CHECK(g_cnt.gl_enable == 0);
    CHECK(g_cnt.gl_disable == 0);
    CHECK(g_cnt.viewport == 0);

    /* Draw 3: change 1 constant attrib -> ONLY 1 VertexAttrib4f, 0 VAO / enable / disable */
    float k5[4] = {0.25f, 0.5f, 0.75f, 1.0f};
    render_set_attrib_const(5, k5);
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.attrib4f == 1);
    CHECK(g_cnt.bind_vao == 0);
    CHECK(g_cnt.enable_attrib == 0);
    CHECK(g_cnt.disable_attrib == 0);

    /* Draw 4: change ONLY wrap_s on unit 0 while unit 2 was previously active -> must call ActiveTexture(0)
     * BEFORE glTexParameteri, while STILL skipping glBindTexture! */
    u0.wrap_s = 2; /* GL_REPEAT */
    render_set_texunit(0, &u0);
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.bind_tex2d == 0);
    CHECK(g_cnt.tex_param_i == 1);
    CHECK(g_gl.last_param_unit == 0);
    CHECK(g_gl.last_param_pname == GL_TEXTURE_WRAP_S);

    /* Draw 5: external draw (render_draw_bind / render_draw_done) mutates VAO & global attribs */
    counts_reset();
    CHECK(render_draw_bind() == 1);
    CHECK(g_cnt.bind_fbo == 0);
    g_gl.cur_vao = 999; /* simulate h3d binding its own VAO */
    render_draw_done();
    CHECK(g_cnt.bind_vao == 0); /* render_draw_done skips redundant glBindVertexArray(0) */

    /* Draw 6: render_draw after external draw MUST re-bind R.vao, re-sync R.vao enables,
     * and re-upload constant attribs (defensive invalidation in render_draw_bind)! */
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.bind_vao == 1);
    CHECK(g_cnt.attrib4f == RENDER_MAX_ATTRIBS - 2);
    CHECK(g_cnt.enable_attrib == 2);
    CHECK(g_cnt.disable_attrib == RENDER_MAX_ATTRIBS - 2);

    /* Draw 6b (Finding #5): array -> constant transition on attrib 1 MUST re-upload VertexAttrib4f
     * even when the constant value matches what attrib 1 held before it was an array! */
    float k1[4] = {0.1f, 0.2f, 0.3f, 0.4f};
    render_set_attrib_const(1, k1);
    render_draw(RPRIM_TRIANGLES, 0, 3); /* attrib 1 is now constant k1, shadowed */
    render_set_attrib(1, g_vtx_col, RATTR_FLOAT, 4, 16);
    render_draw(RPRIM_TRIANGLES, 0, 3); /* attrib 1 becomes array -> clears g_gl_attr_val_valid bit 1 */
    render_set_attrib_const(1, k1);
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3); /* back to constant k1 -> MUST re-issue VertexAttrib4f! */
    CHECK(g_cnt.attrib4f == 1);
    CHECK(g_cnt.disable_attrib == 1);
    /* Restore attrib 1 as array for subsequent assertions */
    render_set_attrib(1, g_vtx_col, RATTR_FLOAT, 4, 16);
    render_draw(RPRIM_TRIANGLES, 0, 3);

    /* Draw 7: apply_frag single-field update (cull only) -> skips all other ~22 GL calls */
    render_frag_state()->cull = 1;
    render_frag_dirty(); /* outside external draw: shadow stays valid */
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.gl_enable == 1);
    CHECK(g_cnt.gl_disable == 0);
    CHECK(g_cnt.front_face == 1);
    CHECK(g_cnt.cull_face == 1);
    CHECK(g_cnt.blend_func == 0);
    CHECK(g_cnt.depth_func == 0);
    CHECK(g_cnt.depth_mask == 0);
    CHECK(g_cnt.color_mask == 0);
    CHECK(g_cnt.viewport == 0);

    /* Draw 8: render_frag_dirty() INSIDE external draw (h3d debug override mutating raw GL state)
     * MUST invalidate g_frag_gl so the next draw re-syncs all frag state! */
    CHECK(render_draw_bind() == 1);
    render_frag_dirty();
    render_draw_done();
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.viewport == 1);
    CHECK(g_cnt.color_mask == 1);
    CHECK(g_cnt.depth_mask == 1);
    CHECK(g_cnt.depth_range == 1);

    /* Draw 9: render_draw_behind only updates polygon offset; next draw restores ONLY polygon offset */
    CHECK(render_draw_bind() == 1);
    counts_reset();
    render_draw_behind(500.0f);
    CHECK(g_cnt.gl_enable == 1);
    CHECK(g_cnt.poly_offset == 1);
    render_draw_done();
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.gl_disable == 1);
    CHECK(g_cnt.gl_enable == 0);
    CHECK(g_cnt.viewport == 0);
    CHECK(g_cnt.color_mask == 0);

    /* Draw 10: render_frame_end() invalidates FBO, tex, VAO, R.vao enables, attribs, and frag shadow */
    render_frame_end();
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.bind_fbo == 1);
    CHECK(g_cnt.bind_vao == 1);
    CHECK(g_cnt.enable_attrib == 2);
    CHECK(g_cnt.disable_attrib == RENDER_MAX_ATTRIBS - 2);
    CHECK(g_cnt.attrib4f == RENDER_MAX_ATTRIBS - 2);
    CHECK(g_cnt.bind_tex2d == 3);
    CHECK(g_cnt.viewport == 1);
}

static void test_rt_sampler_shadow(void) {
    /* Create a second colour surface g_color2 (128x128), then sample it on unit 0 while drawing to g_color1 */
    render_set_target((uintptr_t)g_color2, RFMT_RGBA8, 0, 0, 128, 128);
    render_set_target((uintptr_t)g_color1, RFMT_RGBA8, (uintptr_t)g_depth1, RDEPTH_D24S8, 240, 400);
    render_set_program(RPROG_CLIP);
    render_set_texconfig(1, 0);
    RTexUnit rt = make_tex_unit(g_color2, 128, 128);
    render_set_texunit(0, &rt);

    /* First sample of RT with CLAMP_TO_EDGE + LINEAR matches surface_alloc defaults:
     * surface_alloc just bound g_color2->tex on unit 0 so bind_tex2d skips re-binding (0 binds),
     * 0 glTexParameteri calls, 1 glTexParameterf (LOD_BIAS). */
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.bind_tex2d == 0);
    CHECK(g_cnt.tex_param_i == 0);
    CHECK(g_cnt.tex_param_f == 1);

    /* Second sample of same RT with identical params: 0 bind, 0 active_tex, 0 param calls! */
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.bind_tex2d == 0);
    CHECK(g_cnt.active_tex == 0);
    CHECK(g_cnt.tex_param_i == 0);
    CHECK(g_cnt.tex_param_f == 0);

    /* Switch unit 0 away to g_tex1 and back to RT g_color2: 1 bind, 0 param calls! */
    RTexUnit t1 = make_tex_unit(g_tex1, 16, 16);
    render_set_texunit(0, &t1);
    render_draw(RPRIM_TRIANGLES, 0, 3);
    render_set_texunit(0, &rt);
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.bind_tex2d == 1);
    CHECK(g_cnt.tex_param_i == 0);
    CHECK(g_cnt.tex_param_f == 0);

    /* Change ONLY wrap_t on RT: 1 glTexParameteri, 0 bind, 0 LOD_BIAS */
    rt.wrap_t = 2; /* GL_REPEAT */
    render_set_texunit(0, &rt);
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.bind_tex2d == 0);
    CHECK(g_cnt.tex_param_i == 1);
    CHECK(g_cnt.tex_param_f == 0);
    CHECK(g_gl.last_param_pname == GL_TEXTURE_WRAP_T);

    /* Recreate RT surface with new format -> must forget old sampler shadow and re-apply wrap_t=REPEAT */
    render_set_target((uintptr_t)g_color2, RFMT_RGB8, 0, 0, 128, 128);
    render_set_target((uintptr_t)g_color1, RFMT_RGBA8, (uintptr_t)g_depth1, RDEPTH_D24S8, 240, 400);
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.bind_tex2d == 0); /* surface_alloc bound the newly created RT texture on unit 0 */
    CHECK(g_cnt.tex_param_i == 1); /* wrap_t = REPEAT differs from surface_alloc's CLAMP_TO_EDGE */
    CHECK(g_cnt.tex_param_f == 1); /* lod_bias re-initialized */
}

static void test_eft_stencil_and_env_cache(void) {
    /* T1-5: set ALBW_EFT_FRAG BEFORE first RPROG_EFT draw, verify cached once */
    setenv("ALBW_EFT_FRAG", "b", 1);

    render_set_target((uintptr_t)g_color1, RFMT_RGBA8, (uintptr_t)g_depth1, RDEPTH_D24S8, 240, 400);
    render_frag_state()->stencil_test = 1;
    render_frag_state()->blend_enable = 1;
    render_frag_dirty();
    render_set_program(RPROG_CLIP);
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_gl.enabled_stencil == true);
    CHECK(g_gl.enabled_blend == true);

    /* EFT draw 1: disables stencil AND blend (from cached ALBW_EFT_FRAG="b") */
    render_set_program(RPROG_EFT);
    counts_reset();
    CHECK(render_draw_bind() == 1);
    CHECK(g_gl.enabled_stencil == false);
    CHECK(g_gl.enabled_blend == false);
    render_draw_done();

    /* Now mutate env to "" -> cached eft_frag_mask() must STILL hold "b" (no per-draw getenv!) */
    setenv("ALBW_EFT_FRAG", "", 1);

    /* Consecutive EFT draw 2: ZERO frag GL state calls (no enable/disable ping-pong!) */
    counts_reset();
    CHECK(render_draw_bind() == 1);
    CHECK(g_gl.enabled_stencil == false);
    CHECK(g_gl.enabled_blend == false);
    CHECK(g_cnt.gl_enable == 0);
    CHECK(g_cnt.gl_disable == 0);
    CHECK(g_cnt.viewport == 0);
    render_draw_done();

    /* Next non-EFT draw: restores ONLY stencil + blend (2 glEnable calls, 0 viewport/colormask/etc.) */
    render_set_program(RPROG_CLIP);
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_gl.enabled_stencil == true);
    CHECK(g_gl.enabled_blend == true);
    CHECK(g_cnt.gl_enable == 2);
    CHECK(g_cnt.gl_disable == 0);
    CHECK(g_cnt.viewport == 0);
    CHECK(g_cnt.color_mask == 0);

    /* Clean up frag state */
    render_frag_state()->stencil_test = 0;
    render_frag_state()->blend_enable = 0;
    render_frag_dirty();
}

/* Two isolated sessions using the production key recorder and startup
 * prewarmer. A new state must draw without any GL compile/link call, persist
 * exactly one lossless key, and resolve to the warmed specialization on the
 * next process. Repeated and alternating keys exercise both memo tiers. */
static int run_spec_startup_only_child(const char *path, int warm) {
    setenv("ALBW_DVR_VR", "1", 1);
    unsetenv("ALBW_DVR_SPEC_STARTUP_ONLY");
    setenv("ALBW_PROGRAM_CACHE", path, 1);
    setenv("ALBW_NO_PROGRAM_BIN", "1", 1);
    unsetenv("ALBW_NO_PROGRAM_CACHE");
    unsetenv("ALBW_NO_PREWARM");
    unsetenv("ALBW_NO_STARTUP_PREWARM");
    unsetenv("ALBW_NO_SPEC");
    init_mock_gl();
    CHECK(render_ready() == 1);
    g_gl.parallel_compile = 1;
    g_gl.poll_ready = 1;
    render_set_target((uintptr_t)g_color1, RFMT_RGBA8, (uintptr_t)g_depth1, RDEPTH_D24S8, 240, 400);
    render_set_viewport(0, 0, 240, 400);
    render_set_program(RPROG_GR_DEFAULT);
    render_set_texconfig(1, 0);
    RTexUnit u0 = make_tex_unit(g_tex2, 16, 16);
    render_set_texunit(0, &u0);
    render_disable_attribs();
    render_set_attrib(0, g_vtx_pos, RATTR_FLOAT, 3, 12);
    RTev tev = {0};
    for (int i = 0; i < 6; i++) tev.stage[i].src_rgb[0] = tev.stage[i].src_a[0] = i ? 15 : 3;
    GLuint resolved[2] = {0};
    for (int i = 0; i < 8; i++) {
        int k = i & 1;
        render_set_tev(&tev);
        render_texunit(0)->type = k ? 3 : 0;
        counts_reset();
        render_draw(RPRIM_TRIANGLES, 0, 3);
        CHECK(g_cnt.draw_arrays == 1);
        CHECK(g_cnt.shader_start == 0 && g_cnt.prog_start == 0);
        CHECK(g_gl.cur_prog != 0);
        if (i < 2) resolved[k] = g_gl.cur_prog;
        else CHECK(g_gl.cur_prog == resolved[k]);
        counts_reset();
        render_frame_end();
        CHECK(g_cnt.shader_start == 0 && g_cnt.prog_start == 0);
    }
    if (warm) CHECK(resolved[0] != resolved[1]);
    else CHECK(resolved[0] == resolved[1]);
    SpecKey *keys = NULL;
    size_t n = 0;
    CHECK(spec_cache_load(path, RPROG_COUNT, RENDER_PROG_VARIANTS, 1, 0, &keys, &n, NULL) == 1);
    CHECK(n == 2);
    free(keys);
    return g_failures ? 1 : 0;
}

static void test_spec_startup_only(void) {
    char path[] = "/tmp/dvr-spec-startup-only-XXXXXX";
    int fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd < 0) return;
    close(fd);
    for (int warm = 0; warm < 2; warm++) {
        pid_t pid = fork();
        CHECK(pid >= 0);
        if (pid == 0) _exit(run_spec_startup_only_child(path, warm));
        if (pid < 0) break;
        int status = 0;
        CHECK(waitpid(pid, &status, 0) == pid);
        CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    }
    unlink(path);
}

/* Verify the production slow-frame record, including the previous-present
 * identity and accounting for the platform hook before the renderer lock. */
static void test_frame_end_trace(void) {
    pid_t pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        setenv("ALBW_DVR_FRAME_END_TRACE", "1", 1);
        setenv("ALBW_NO_PROGRAM_CACHE", "1", 1);
        setenv("ALBW_NO_PROGRAM_BIN", "1", 1);
        setenv("ALBW_NO_PREWARM", "1", 1);
        init_mock_gl();
        CHECK(render_ready() == 1);
        FILE *capture = tmpfile();
        CHECK(capture != NULL);
        if (!capture) _exit(1);
        fflush(stderr);
        int saved = dup(STDERR_FILENO);
        CHECK(saved >= 0 && dup2(fileno(capture), STDERR_FILENO) >= 0);
        if (saved < 0) _exit(1);
        g_plat_frames = 123;
        mock_end_hook_ns = 0;
        render_frame_end();
        g_plat_frames = 124;
        mock_end_hook_ns = 9000000;
        render_frame_end();
        mock_end_hook_ns = 0;
        fflush(stderr);
        CHECK(dup2(saved, STDERR_FILENO) >= 0);
        close(saved);
        rewind(capture);
        char line[512];
        int found = 0;
        while (fgets(line, sizeof line, capture)) {
            if (!strstr(line, "DVR_FRAME_END:")) continue;
            unsigned long long total, hook, view, lock_ns, setup, shader, pack, prewarm, dead, retire, gc, unlock_ns;
            long prior;
            int n = sscanf(line, "DVR_FRAME_END: prior=%ld total_ns=%llu hook=%llu view=%llu lock=%llu setup=%llu shader=%llu pack=%llu prewarm=%llu dead=%llu retire=%llu gc=%llu unlock=%llu", &prior, &total, &hook, &view, &lock_ns, &setup, &shader, &pack, &prewarm, &dead, &retire, &gc, &unlock_ns);
            CHECK(n == 13);
            if (n == 13) {
                CHECK(prior == 124 && hook == 9001000);
                CHECK(total == hook + view + lock_ns + setup + shader + pack + prewarm + dead + retire + gc + unlock_ns);
            }
            found++;
        }
        CHECK(found == 1);
        fclose(capture);
        _exit(g_failures ? 1 : 0);
    }
    if (pid < 0) return;
    int status = 0;
    CHECK(waitpid(pid, &status, 0) == pid);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

static void test_spec_memo_and_async_activation(void) {
    /* Enable parallel compile with poll_ready=0 so first draw queues async spec */
    g_gl.parallel_compile = 1;
    g_gl.poll_ready = 0;

    render_set_target((uintptr_t)g_color1, RFMT_RGBA8, (uintptr_t)g_depth1, RDEPTH_D24S8, 240, 400);
    render_set_program(RPROG_GR_DEFAULT);
    render_set_texconfig(1, 0);
    RTexUnit u0 = make_tex_unit(g_tex2, 16, 16);
    render_set_texunit(0, &u0);
    RTev tev;
    memset(&tev, 0, sizeof tev);
    for (int i = 0; i < 6; i++) tev.stage[i].src_rgb[0] = tev.stage[i].src_a[0] = (i == 0) ? 3 : 15;
    render_set_tev(&tev);

    /* Draw 1: queues async spec compile, returns base program */
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.prog_start == 1);
    GLuint queued_prog = g_gl.last_spec_prog;
    GLuint base_prog = g_gl.cur_prog;
    CHECK(base_prog != 0 && base_prog != queued_prog);

    /* Draw 2 (same state): Tier 1 memo hit -> returns base immediately, 0 compiles, 0 glUseProgram */
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.prog_start == 0);
    CHECK(g_cnt.use_program == 0);
    CHECK(g_gl.cur_prog == base_prog);

    /* Async compile finishes -> render_frame_end() calls spec_poll_pending() -> bumps g_spec_cache_gen! */
    g_gl.poll_ready = 1;
    render_frame_end();

    /* Draw 3 (same state): memo invalidated by spec_poll_pending() -> activates specialized program! */
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.prog_start == 0);
    CHECK(g_gl.cur_prog == queued_prog);

    /* Draw 4: tev_const change ONLY (uniform, not SpecKey) -> Tier 1 memo hit, stays on queued_prog! */
    uint8_t krgba[4] = {10, 20, 30, 40};
    render_set_tev_const(1, krgba);
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.prog_start == 0);
    CHECK(g_cnt.use_program == 0);
    CHECK(g_gl.cur_prog == queued_prog);

    /* Draw 5: direct mutation of render_texunit(0)->type = 3 (like h3d.c H3D_TEXPARAM) -> tc2 changed!
     * Must NOT hit stale Tier 1 memo; must trigger a new specialized program! */
    g_gl.parallel_compile = 0; /* sync compile for immediate switch */
    render_texunit(0)->type = 3; /* projective */
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.prog_start == 1);
    GLuint proj_prog = g_gl.last_spec_prog;
    CHECK(proj_prog != queued_prog);
    CHECK(g_gl.cur_prog == proj_prog);

    /* Draw 6a: texconfig change on unused units (t1/t2 dead in TEV) -> canonicalizes identically ->
     * Tier 2 memo hit (0 compiles, stays on proj_prog)! */
    render_set_texconfig(3, 1);
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.prog_start == 0);
    CHECK(g_gl.cur_prog == proj_prog);

    /* Draw 6b: live t1 in TEV + texconfig toggle -> g_spec_state_gen bumped -> compiles new specialized program */
    tev.stage[1].src_rgb[0] = 15; /* prev */
    tev.stage[1].src_rgb[1] = 4;  /* t1 */
    tev.stage[1].combine_rgb = 1; /* modulate */
    render_set_tev(&tev);
    render_set_texconfig(1, 0);
    render_draw(RPRIM_TRIANGLES, 0, 3);
    GLuint t1_off_prog = g_gl.cur_prog;
    render_set_texconfig(3, 0);
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.prog_start == 1);
    CHECK(g_gl.cur_prog != t1_off_prog);

    /* Restore stage 1 pass-through */
    tev.stage[1].src_rgb[1] = 0;
    tev.stage[1].combine_rgb = 0;

    /* Draw 7: ROP_FL (FL_ENV) on an FL H3D variant -> g_spec_state_gen bumped -> switches spec program! */
    RenderExt ext;
    memset(&ext, 0, sizeof ext);
    ext.h3d_vs_body = MOCK_H3D_VS;
    ext.h3d_defines = mock_h3d_defines;
    render_set_ext(&ext);
    render_set_program_variant(RPROG_H3D_DEFAULT, 0);
    render_set_texconfig(1, 0);
    render_texunit(0)->type = 0;
    /* Stage 0 reads fprim (src 1) so fragment lighting is live in canonicalized SpecKey */
    tev.stage[0].src_rgb[0] = 1;
    render_set_tev(&tev);

    /* FL off draw */
    render_draw(RPRIM_TRIANGLES, 0, 3);
    GLuint fl_off_prog = g_gl.cur_prog;
    CHECK(fl_off_prog != 0);

    /* Enable FL via ROP_FL(FL_ENV) -> must invalidate spec memo and build/switch to FL_ON spec! */
    FLEnv env;
    memset(&env, 0, sizeof env);
    env.enable = 1;
    env.nlights = 1;
    ROp flop = fraglight_op(FL_ENV, &env, sizeof env);
    render_exec_op(&flop);
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.prog_start == 1);
    GLuint fl_on_prog = g_gl.cur_prog;
    CHECK(fl_on_prog != fl_off_prog);

    /* Finding #7: identical ROP_TEV / ROP_TEV_STAGES (and konst/buf_color-only updates) must NOT
     * trigger recompiles or lose the memoized specialized program! */
    ROp tev_op;
    memset(&tev_op, 0, sizeof tev_op);
    tev_op.type = ROP_TEV;
    tev_op.u.tev = tev;
    render_exec_op(&tev_op);
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.prog_start == 0);
    CHECK(g_cnt.use_program == 0);
    CHECK(g_gl.cur_prog == fl_on_prog);

    /* Konst-only / buf_color-only ROP_TEV_STAGES keeps same specialized program */
    tev.stage[0].konst[0] = 77;
    tev.buf_color[1] = 88;
    ROp st_op;
    memset(&st_op, 0, sizeof st_op);
    st_op.type = ROP_TEV_STAGES;
    st_op.flags = 0x3F;
    st_op.unit = 3; /* flags: buf_update + buf_color */
    st_op.u.tev = tev;
    render_exec_op(&st_op);
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.prog_start == 0);
    CHECK(g_cnt.use_program == 0);
    CHECK(g_gl.cur_prog == fl_on_prog);

    /* Identical ROP_TEV_STAGES again: no-op */
    render_exec_op(&st_op);
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.prog_start == 0);
    CHECK(g_cnt.use_program == 0);
    CHECK(g_gl.cur_prog == fl_on_prog);

    /* Actual topology change via ROP_TEV_STAGES DOES bump g_spec_state_gen and compiles a new spec */
    st_op.u.tev.stage[0].combine_rgb = 1; /* modulate */
    st_op.u.tev.stage[0].src_rgb[1] = 3;  /* t0 */
    render_exec_op(&st_op);
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.prog_start == 1);
    CHECK(g_gl.cur_prog != fl_on_prog);
}

static void test_external_gl_invalidation_between_cmds_and_fill(void) {
    /* Finding #1: simulate plat_poll() -> Qt fegl_rebind() / SDL plat_screenshot_now()
     * issuing raw glBindFramebuffer + glViewport between command lists and before render_fill/transfer/copy. */
    render_set_target((uintptr_t)g_color1, RFMT_RGBA8, (uintptr_t)g_depth1, RDEPTH_D24S8, 240, 400);
    render_set_viewport(0, 0, 240, 400);
    render_set_program(RPROG_CLIP);
    render_set_texconfig(0, 0);

    /* render_exec_cmds requires command buffer addresses < 4 GiB */
    uint32_t *cmd = NULL;
    bool cmd_mapped = false;
#if defined(__x86_64__) && defined(MAP_32BIT)
    void *m = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    if (m != MAP_FAILED) { cmd = (uint32_t *)m; cmd_mapped = true; }
#endif
    static uint32_t cmd_fallback[8];
    if (!cmd) cmd = cmd_fallback;
    ROp draw_op;
    memset(&draw_op, 0, sizeof draw_op);
    draw_op.type = ROP_DRAW;
    draw_op.u.draw.prim = RPRIM_TRIANGLES;
    draw_op.u.draw.first = 0;
    draw_op.u.draw.count = 3;
    uint32_t *end = render_rec(cmd, &draw_op);
    uint32_t cmd_bytes = (uint32_t)((uint8_t *)end - (uint8_t *)cmd);

    /* Command list #1: draws with FBO = R.cur_fbo and viewport = (0,0,240,400) */
    CHECK(render_exec_cmds(cmd, cmd_bytes) == 1);
    GLuint expected_fbo = g_gl.cur_fbo;
    CHECK(expected_fbo != 0);
    CHECK(g_gl.last_vp[2] == 240 && g_gl.last_vp[3] == 400);

    /* External raw GL mutation between command lists (Qt fegl_rebind / SDL screenshot) */
    glBindFramebuffer(GL_FRAMEBUFFER, 777);
    glViewport(0, 0, 1280, 720);

    /* Command list #2 (NO new TARGET or VIEWPORT op!): MUST re-bind expected_fbo AND restore viewport! */
    counts_reset();
    CHECK(render_exec_cmds(cmd, cmd_bytes) == 1);
    CHECK(g_cnt.bind_fbo >= 1);
    CHECK(g_gl.cur_fbo == expected_fbo);
    CHECK(g_cnt.viewport >= 1);
    CHECK(g_gl.last_vp[0] == 0 && g_gl.last_vp[1] == 0 && g_gl.last_vp[2] == 240 && g_gl.last_vp[3] == 400);
    if (cmd_mapped) munmap(cmd, 4096);

    /* External raw glBindFramebuffer before render_fill: MUST re-bind surface FBO (not clear 888!) */
    glBindFramebuffer(GL_FRAMEBUFFER, 888);
    counts_reset();
    CHECK(render_fill(g_color1, sizeof g_color1, 0x112233FFu, 32) == 1);
    CHECK(g_cnt.bind_fbo >= 2); /* bind s->fbo + restore R.cur_fbo */
    CHECK(g_gl.cur_fbo == expected_fbo);

    /* External raw glBindFramebuffer before render_transfer & render_block_copy: MUST restore expected_fbo */
    glBindFramebuffer(GL_FRAMEBUFFER, 889);
    counts_reset();
    CHECK(render_transfer(g_color1, 128, 128, RFMT_RGBA8, g_color2, 128, 128, RFMT_RGBA8, 0, 0) == 1);
    CHECK(g_cnt.bind_fbo >= 1);
    CHECK(g_gl.cur_fbo == expected_fbo);

    glBindFramebuffer(GL_FRAMEBUFFER, 890);
    counts_reset();
    render_block_copy(g_color2, g_color3, sizeof g_color2);
    CHECK(g_cnt.bind_fbo >= 1);
    CHECK(g_gl.cur_fbo == expected_fbo);
}

static void test_dropped_h3d_draw_vao_invalidation(void) {
    /* Finding #3: h3d ibuf_upload/vtx_upload binds VAO 0 before render_draw_bind(), then
     * render_draw_bind() returns 0 because there is no render target. Next draw MUST re-bind R.vao! */
    render_set_target((uintptr_t)g_color1, RFMT_RGBA8, (uintptr_t)g_depth1, RDEPTH_D24S8, 240, 400);
    render_set_viewport(0, 0, 240, 400);
    render_set_program(RPROG_CLIP);
    render_draw(RPRIM_TRIANGLES, 0, 3);
    GLuint r_vao = g_gl.cur_vao;
    CHECK(r_vao != 0);

    /* Clear R.cur_c / R.cur_d / R.cur_fbo via invalid target dimensions (surface_get returns NULL) */
    render_set_target(1, RFMT_RGBA8, 1, RDEPTH_D24S8, 9999, 9999);

    /* Simulate h3d ibuf_upload/vtx_upload leaving VAO 0 bound, then early-returning render_draw_bind() */
    glBindVertexArray(0);
    CHECK(g_gl.cur_vao == 0);
    CHECK(render_draw_bind() == 0);

    /* Restore valid render target and issue a core draw -> MUST re-bind R.vao! */
    render_set_target((uintptr_t)g_color1, RFMT_RGBA8, (uintptr_t)g_depth1, RDEPTH_D24S8, 240, 400);
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.bind_vao == 1);
    CHECK(g_gl.cur_vao == r_vao);
}

static int run_no_glshadow_child(void) {
    /* Finding #4: ALBW_NO_GLSHADOW=1 must be a complete kill-switch for T1-6 */
    setenv("ALBW_NO_PROGRAM_CACHE", "1", 1);
    setenv("ALBW_NO_PROGRAM_BIN", "1", 1);
    setenv("ALBW_NO_PREWARM", "1", 1);
    setenv("ALBW_NO_GLSHADOW", "1", 1);
    unsetenv("ALBW_EFT_FRAG");

    init_mock_gl();
    CHECK(render_ready() == 1);

    /* Set up RT g_color2 + main target g_color1 */
    render_set_target((uintptr_t)g_color2, RFMT_RGBA8, 0, 0, 128, 128);
    render_set_target((uintptr_t)g_color1, RFMT_RGBA8, (uintptr_t)g_depth1, RDEPTH_D24S8, 240, 400);
    render_set_viewport(0, 0, 240, 400);
    render_set_program(RPROG_CLIP);
    render_set_texconfig(1, 0);
    RTexUnit rt = make_tex_unit(g_color2, 128, 128);
    render_set_texunit(0, &rt);
    render_disable_attribs();
    render_set_attrib(0, g_vtx_pos, RATTR_FLOAT, 3, 12);

    /* Draw 1 */
    render_draw(RPRIM_TRIANGLES, 0, 3);

    /* Draw 2 (identical state): with ALBW_NO_GLSHADOW=1, EVERY shadowed call must still run:
     * FBO bind, tex binds + RT sampler params (4 glTexParameteri + 1 LOD bias),
     * VAO bind + unbind(0) = 2 bind_vao calls, and all attrib enables/disables/4f! */
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.bind_fbo == 1);
    CHECK(g_cnt.bind_tex2d == 3);
    CHECK(g_cnt.tex_param_i == 4);
    CHECK(g_cnt.tex_param_f == 1);
    CHECK(g_cnt.bind_vao == 2); /* R.vao + unbind(0) */
    CHECK(g_gl.cur_vao == 0);
    CHECK(g_cnt.enable_attrib == 1);
    CHECK(g_cnt.disable_attrib == RENDER_MAX_ATTRIBS - 1);
    CHECK(g_cnt.attrib4f == RENDER_MAX_ATTRIBS - 1);

    /* EFT draw with stencil_test == 0: ALBW_NO_GLSHADOW=1 must still re-arm R.frag_dirty=1
     * unconditionally AND render_draw_done() must unbind VAO 0! */
    render_frag_state()->stencil_test = 0;
    render_frag_dirty();
    render_draw(RPRIM_TRIANGLES, 0, 3);

    render_set_program(RPROG_EFT);
    counts_reset();
    CHECK(render_draw_bind() == 1);
    g_gl.cur_vao = 555;
    render_draw_done();
    CHECK(g_cnt.bind_vao == 1);
    CHECK(g_gl.cur_vao == 0);

    /* Next non-EFT draw: because EFT unconditionally re-armed R.frag_dirty, apply_frag() runs full state! */
    render_set_program(RPROG_CLIP);
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.viewport == 1);
    CHECK(g_cnt.color_mask == 1);
    CHECK(g_cnt.depth_mask == 1);
    CHECK(g_cnt.depth_range == 1);

    return g_failures ? 1 : 0;
}

static void test_no_glshadow_kill_switch(void) {
    pid_t pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) _exit(run_no_glshadow_child());
    int status = 0;
    CHECK(waitpid(pid, &status, 0) == pid);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

/* ================================================================== Wave 2 (T2-1 / T2-2 / T2-4) */

static uint8_t g_texpool[1u << 20] __attribute__((aligned(16)));
static uint8_t g_btex[16 * 16 * 4];
static uint8_t g_ptex[16 * 16 * 4];
typedef struct { float pos[3]; uint8_t col[4]; float uv[2]; } IlVtx;   /* 24-byte interleaved record */
static IlVtx g_il[8];
static float g_sep[8 * 4];
static uint16_t g_idx16[6];

static void w2_target(void) {
    render_set_target((uintptr_t)g_color1, RFMT_RGBA8, (uintptr_t)g_depth1, RDEPTH_D24S8, 240, 400);
    render_set_viewport(0, 0, 240, 400);
    render_set_program(RPROG_CLIP);
    render_disable_attribs();
    render_set_attrib(0, g_vtx_pos, RATTR_FLOAT, 3, 12);
}
static void draw_with_tex(const void *addr, int w, int h) {
    render_set_texconfig(1, 0);
    RTexUnit u = make_tex_unit(addr, w, h);
    render_set_texunit(0, &u);
    render_draw(RPRIM_TRIANGLES, 0, 3);
}
static int tex_index_of(uintptr_t addr) {
    for (size_t i = 0; i < render_debug_tex_count(); i++) {
        uintptr_t a;
        if (render_debug_tex_info(i, &a, NULL, NULL, NULL, NULL, NULL) && a == addr) return (int)i;
    }
    return -1;
}
static int tex_dirty(uintptr_t addr) {
    int i = tex_index_of(addr), d = -1;
    if (i >= 0) render_debug_tex_info((size_t)i, NULL, NULL, NULL, NULL, NULL, &d);
    return d;
}

/* every texture's dirty flag after render_mem_written(a, sz) must equal the linear scan's test */
static int range_mismatches(uintptr_t a, size_t sz) {
    render_debug_tex_set_dirty(0);
    render_mem_written((const void *)a, sz);
    int bad = 0;
    uintptr_t e = a + sz;
    for (size_t i = 0; i < render_debug_tex_count(); i++) {
        uintptr_t ta; int w, h, fmt, cube, dirty;
        render_debug_tex_info(i, &ta, &w, &h, &fmt, &cube, &dirty);
        if (cube) { bad++; continue; }   /* no cube textures in this harness */
        size_t bytes = texfmt_size(fmt, w, h) * 2;
        int expect = ta < e && ta + bytes > a;
        if (expect != dirty) bad++;
    }
    return bad;
}
static void make_textures_in_pool(void) {
    for (int k = 0; k < 48; k++) draw_with_tex(g_texpool + (size_t)k * 16384 + (size_t)(k % 3) * 512, 16, 16);
    for (int k = 0; k < 6; k++) draw_with_tex(g_texpool + 0x10000 * (size_t)(k + 1) - 0x2000 + 64 * (size_t)k, 64, 64);   /* across pages */
}
static int random_range_mismatches(int iters, uint32_t seed) {
    int bad = 0;
    for (int it = 0; it < iters; it++) {
        seed = seed * 1103515245u + 12345u;
        size_t off = (seed >> 8) % sizeof g_texpool;
        seed = seed * 1103515245u + 12345u;
        size_t sz = 1 + (seed >> 8) % (it % 4 == 0 ? 200000u : 3000u);
        bad += range_mismatches((uintptr_t)g_texpool + off, sz);
    }
    /* boundaries: one byte before / at / after a 16x16 texture's 2 KiB span */
    uintptr_t t0 = (uintptr_t)g_texpool + 16384;   /* k = 1: +512 */
    bad += range_mismatches(t0 + 512 - 1, 1);
    bad += range_mismatches(t0 + 512, 1);
    bad += range_mismatches(t0 + 512 + 2047, 1);
    bad += range_mismatches(t0 + 512 + 2048, 1);
    return bad;
}

static void test_texhash_range_index(void) {
    w2_target();
    make_textures_in_pool();
    CHECK(render_debug_tex_count() >= 54);
    unsigned long q0 = render_texidx_queries, s0 = render_texidx_scans;
    CHECK(random_range_mismatches(400, 12345u) == 0);
    CHECK(render_texidx_queries - q0 == 404);
    CHECK(render_texidx_scans == s0);

    /* a write over more than RNG_QUERY_MAX_PAGES pages takes the linear scan (same result) */
    CHECK(range_mismatches((uintptr_t)g_texpool, (size_t)80 << 20) == 0);
    CHECK(render_texidx_scans == s0 + 1);
    CHECK(tex_dirty((uintptr_t)g_texpool) == 1);

    /* a texture created after the index was built is indexed incrementally */
    draw_with_tex(g_texpool + 0x7F000, 16, 16);
    render_debug_tex_set_dirty(0);
    render_mem_written(g_texpool + 0x7F000 + 100, 4);
    CHECK(tex_dirty((uintptr_t)(g_texpool + 0x7F000)) == 1);
    CHECK(tex_dirty((uintptr_t)g_texpool) == 0);

    /* a state load rebuilds the index: still exact */
    render_ss_loaded();
    CHECK(random_range_mismatches(64, 777u) == 0);

    /* overflow-safe span check: a write whose (addr + size) wraps past UINTPTR_MAX still marks dirty */
    render_debug_tex_set_dirty(0);
    render_mem_written(g_texpool + 0x7F000, (size_t)0 - (uintptr_t)(g_texpool + 0x7F000) + 64u);
    CHECK(tex_dirty((uintptr_t)(g_texpool + 0x7F000)) == 1);
    render_debug_tex_set_dirty(1);   /* re-upload everything at its next use */
}

static void test_texhash_backoff(void) {
    w2_target();
    const char *env = getenv("ALBW_TEXHASH_BACKOFF");
    int mx = env ? atoi(env) : 1;
    if (mx < 1) mx = 1;
    if (mx > 60) mx = 60;
    memset(g_btex, 0x11, sizeof g_btex);
    draw_with_tex(g_btex, 16, 16);
    render_frame_end();
    unsigned long c0 = render_texhash_checked, k0 = render_texhash_skipped;
    for (int f = 0; f < 200; f++) { draw_with_tex(g_btex, 16, 16); render_frame_end(); }
    unsigned long checked = render_texhash_checked - c0, skipped = render_texhash_skipped - k0;
    CHECK(checked + skipped == 200);
    if (mx == 1) {
        CHECK(checked == 200);
        CHECK(skipped == 0);
    } else {
        CHECK(checked >= 90 && checked <= 115);   /* 30 every frame, 60 every 2nd, then every mx-th */
        CHECK(skipped >= 85);
    }

    /* an unannounced CPU write to the texture is picked up immediately at default (1) or within ALBW_TEXHASH_BACKOFF */
    g_btex[5] ^= 0xFF;
    int frames = 0;
    counts_reset();
    while (g_cnt.tex_image == 0 && frames < 10) { draw_with_tex(g_btex, 16, 16); render_frame_end(); frames++; }
    CHECK(g_cnt.tex_image == 1);
    CHECK(frames >= 1 && frames <= mx);

    /* changed once by the CPU: volatile, checked every frame from now on */
    k0 = render_texhash_skipped;
    for (int f = 0; f < 120; f++) { draw_with_tex(g_btex, 16, 16); render_frame_end(); }
    CHECK(render_texhash_skipped == k0);
    g_btex[6] ^= 0xFF;
    counts_reset();
    draw_with_tex(g_btex, 16, 16);
    CHECK(g_cnt.tex_image == 1);
    render_frame_end();

    /* an announced write re-uploads at the next draw whatever the backoff (fresh static texture) */
    uint8_t *s = g_texpool + 0x90000;
    draw_with_tex(s, 16, 16);
    for (int f = 0; f < 150; f++) { draw_with_tex(s, 16, 16); render_frame_end(); }
    s[0] ^= 0x5A;
    render_mem_written(s, 1);
    counts_reset();
    draw_with_tex(s, 16, 16);
    CHECK(g_cnt.tex_image == 1);
    render_frame_end();
}

static void il_fill(void) {
    uint8_t *b = (uint8_t *)g_il;
    for (size_t i = 0; i < sizeof g_il; i++) b[i] = (uint8_t)(i * 7 + 3);
    for (size_t i = 0; i < sizeof g_sep / sizeof g_sep[0]; i++) g_sep[i] = (float)i * 0.5f;
}
/* the bytes attribute `reg` reads for vertices vmin.. vmin+nv-1 match the game's */
static int attr_bytes_ok(int reg, const void *ptr, int esz, int stride, uint32_t vmin, uint32_t nv) {
    for (uint32_t k = 0; k < nv; k++) {
        const uint8_t *gpu = g_vbo_mem + g_gl.attr_off[reg] + (size_t)k * (size_t)stride;
        const uint8_t *src = (const uint8_t *)ptr + (size_t)(vmin + k) * (size_t)stride;
        if (memcmp(gpu, src, (size_t)esz)) return 0;
    }
    return g_gl.attr_stride[reg] == stride;
}

/* `opt`: the T2-2 paths are on (else ALBW_NO_VTX_OPT=1) */
static void check_vtx_and_idx(int opt) {
    w2_target();
    il_fill();
    render_set_texconfig(0, 0);
    render_disable_attribs();
    render_set_attrib(0, g_il[0].pos, RATTR_FLOAT, 3, 24);
    render_set_attrib(1, g_il[0].col, RATTR_UBYTE, 4, 24);
    render_set_attrib(2, g_il[0].uv, RATTR_FLOAT, 2, 24);

    /* one interleaved record: one upload instead of three */
    unsigned long saved0 = render_vtx_uploads_saved;
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 2, 4);
    CHECK(g_cnt.buf_subdata == (opt ? 1u : 3u));
    CHECK(g_cnt.attrib_ptr == 3);
    CHECK(render_vtx_uploads_saved - saved0 == (opt ? 2u : 0u));
    CHECK(attr_bytes_ok(0, g_il[0].pos, 12, 24, 2, 4));
    CHECK(attr_bytes_ok(1, g_il[0].col, 4, 24, 2, 4));
    CHECK(attr_bytes_ok(2, g_il[0].uv, 8, 24, 2, 4));

    /* + a separate array and a float misaligned inside the record: own uploads, same bytes */
    render_set_attrib(3, g_sep, RATTR_FLOAT, 4, 16);
    render_set_attrib(4, (const uint8_t *)g_il + 13, RATTR_FLOAT, 1, 24);
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 1, 5);
    CHECK(g_cnt.buf_subdata == (opt ? 4u : 5u));   /* {pos,col} {+13} {uv} {sep} */
    CHECK(attr_bytes_ok(0, g_il[0].pos, 12, 24, 1, 5));
    CHECK(attr_bytes_ok(1, g_il[0].col, 4, 24, 1, 5));
    CHECK(attr_bytes_ok(2, g_il[0].uv, 8, 24, 1, 5));
    CHECK(attr_bytes_ok(3, g_sep, 16, 16, 1, 5));
    CHECK(attr_bytes_ok(4, (const uint8_t *)g_il + 13, 4, 24, 1, 5));
    /* nv == 1: a gap between attributes is never bridged/read across; touching attributes still coalesce */
    static uint8_t gap_vtx[32];
    for (size_t i = 0; i < sizeof gap_vtx; i++) gap_vtx[i] = (uint8_t)(0x40 + i);
    render_disable_attribs();
    render_set_attrib(0, gap_vtx, RATTR_FLOAT, 3, 24);
    render_set_attrib(1, gap_vtx + 16, RATTR_UBYTE, 4, 24);   /* 4-byte gap [12..16) with nv == 1 */
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 1);
    CHECK(g_cnt.buf_subdata == 2u);
    CHECK(attr_bytes_ok(0, gap_vtx, 12, 24, 0, 1));
    CHECK(attr_bytes_ok(1, gap_vtx + 16, 4, 24, 0, 1));
    render_set_attrib(1, gap_vtx + 12, RATTR_UBYTE, 4, 24);   /* touching [0..12) + [12..16) */
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 1);
    CHECK(g_cnt.buf_subdata == (opt ? 1u : 2u));
    CHECK(attr_bytes_ok(0, gap_vtx, 12, 24, 0, 1));
    CHECK(attr_bytes_ok(1, gap_vtx + 12, 4, 24, 0, 1));

    render_disable_attribs();
    render_set_attrib(0, g_il[0].pos, RATTR_FLOAT, 3, 24);
    render_set_attrib(1, g_il[0].col, RATTR_UBYTE, 4, 24);

    /* index min / max: always matches live index bytes, including unannounced rewrites in one frame */
    static const uint16_t a[6] = {0, 1, 2, 2, 1, 3}, b[6] = {2, 3, 4, 4, 3, 5};
    memcpy(g_idx16, a, sizeof a);
    render_frame_end();
    counts_reset();
    render_draw_indexed(RPRIM_TRIANGLES, g_idx16, 1, 6);
    CHECK(g_cnt.draw_elements_bv == 1 && g_gl.last_basevertex == 0);
    CHECK(attr_bytes_ok(0, g_il[0].pos, 12, 24, 0, 4));
    render_draw_indexed(RPRIM_TRIANGLES, g_idx16, 1, 6);
    CHECK(g_gl.last_basevertex == 0);
    memcpy(g_idx16, b, sizeof b);   /* unannounced rewrite in the same frame */
    render_draw_indexed(RPRIM_TRIANGLES, g_idx16, 1, 6);
    CHECK(g_gl.last_basevertex == -2);
    CHECK(attr_bytes_ok(0, g_il[0].pos, 12, 24, 2, 4));
    render_mem_written(g_idx16, sizeof g_idx16);
    render_draw_indexed(RPRIM_TRIANGLES, g_idx16, 1, 6);
    CHECK(g_gl.last_basevertex == -2);
    CHECK(attr_bytes_ok(0, g_il[0].pos, 12, 24, 2, 4));
    memcpy(g_idx16, a, sizeof a);
    render_frame_end();   /* frame boundary */
    render_draw_indexed(RPRIM_TRIANGLES, g_idx16, 1, 6);
    CHECK(g_gl.last_basevertex == 0);
    /* same address read as u8 indices: its own entry (bytes 0,0,1,0,2,0 -> 0..2) */
    render_draw_indexed(RPRIM_TRIANGLES, g_idx16, 0, 6);
    CHECK(g_gl.last_basevertex == 0);
    memcpy(g_idx16, b, sizeof b);
    render_ss_loaded();
    render_draw_indexed(RPRIM_TRIANGLES, g_idx16, 1, 6);
    CHECK(g_gl.last_basevertex == -2);
    render_frame_end();
    w2_target();
}

static void test_texpack_async_renderer(void) {
    w2_target();
    for (size_t i = 0; i < sizeof g_ptex; i++) g_ptex[i] = (uint8_t)(i * 13 + 1);
    g_tp.active = 1;
    g_tp.async = 1;
    g_tp.request_ret = TEXPACK_QUEUED;
    g_tp.load_w = 0;
    g_tp.nreq = g_tp.nready = g_tp.load_calls = 0;
    unsigned long q0 = render_texpack_queued, a0 = render_texpack_applied, d0 = render_texpack_dropped, k0 = render_texpack_kept;

    /* miss in the cache: the lookup is queued (with the game's bytes) and the game's texture drawn meanwhile */
    counts_reset();
    draw_with_tex(g_ptex, 16, 16);
    CHECK(g_tp.nreq == 1 && g_tp.load_calls == 0);
    CHECK(g_tp.req[0].w == 16 && g_tp.req[0].h == 16 && g_tp.req[0].fmt == 0 && g_tp.req[0].n == sizeof g_ptex);
    CHECK(!memcmp(g_tp.req[0].head, g_ptex, 16));
    CHECK(g_cnt.tex_image == 1 && g_gl.last_teximg_w == 16);
    CHECK(render_texpack_queued - q0 == 1);
    int ti = tex_index_of((uintptr_t)g_ptex);
    CHECK(ti >= 0 && g_tp.req[0].tag == (uint64_t)ti);

    /* the worker's result is uploaded at frame end */
    tp_inject(g_tp.req[0].tag, g_tp.req[0].seq, 64, 64);
    counts_reset();
    render_frame_end();
    CHECK(g_cnt.tex_image == 1 && g_gl.last_teximg_w == 64 && g_gl.last_teximg_h == 64);
    CHECK(render_texpack_applied - a0 == 1);

    /* drawn again, and re-uploaded after a write of the same bytes: the replacement stays, no new lookup */
    counts_reset();
    draw_with_tex(g_ptex, 16, 16);
    render_mem_written(g_ptex, sizeof g_ptex);
    draw_with_tex(g_ptex, 16, 16);
    CHECK(g_cnt.tex_image == 0 && g_tp.nreq == 1);
    CHECK(render_texpack_kept - k0 == 1);
    render_ss_loaded();   /* a state load with the same bytes: still kept */
    draw_with_tex(g_ptex, 16, 16);
    CHECK(g_cnt.tex_image == 0 && g_tp.nreq == 1);
    render_frame_end();

    /* new bytes: a new lookup; the stale result of the old one is dropped, the new one applied */
    g_ptex[0] ^= 0xFF;
    render_mem_written(g_ptex, 4);
    counts_reset();
    draw_with_tex(g_ptex, 16, 16);
    CHECK(g_tp.nreq == 2 && g_tp.req[1].seq != g_tp.req[0].seq && g_tp.req[1].head[0] == g_ptex[0]);
    CHECK(g_cnt.tex_image == 1 && g_gl.last_teximg_w == 16);
    tp_inject(g_tp.req[0].tag, g_tp.req[0].seq, 64, 64);   /* stale seq */
    tp_inject(999999, 1, 8, 8);                            /* unknown texture */
    counts_reset();
    render_frame_end();
    CHECK(g_cnt.tex_image == 0);
    CHECK(render_texpack_dropped - d0 == 2);
    tp_inject(g_tp.req[1].tag, g_tp.req[1].seq, 32, 32);
    render_frame_end();
    CHECK(g_cnt.tex_image == 1 && g_gl.last_teximg_w == 32);

    /* a result that arrives after its texture went dirty again is dropped (the next upload asks again) */
    g_ptex[1] ^= 0xFF;
    render_mem_written(g_ptex, 4);
    draw_with_tex(g_ptex, 16, 16);
    CHECK(g_tp.nreq == 3);
    render_mem_written(g_ptex, 4);
    tp_inject(g_tp.req[2].tag, g_tp.req[2].seq, 32, 32);
    counts_reset();
    render_frame_end();
    CHECK(g_cnt.tex_image == 0 && render_texpack_dropped - d0 == 3);
    draw_with_tex(g_ptex, 16, 16);   /* same bytes as req 2, re-requested */
    CHECK(g_tp.nreq == 4);
    render_frame_end();

    /* unannounced in-place rewrite while lookup is in flight: tp_drain re-hashes live bytes and drops it */
    g_ptex[4] ^= 0x55;
    tp_inject(g_tp.req[3].tag, g_tp.req[3].seq, 32, 32);
    counts_reset();
    render_frame_end();
    CHECK(g_cnt.tex_image == 0 && render_texpack_dropped - d0 == 4 && tex_dirty((uintptr_t)g_ptex) == 1);
    draw_with_tex(g_ptex, 16, 16);
    CHECK(g_tp.nreq == 5);
    render_frame_end();

    /* queue full: synchronous texpack_load, replacement uploaded at once */
    g_tp.request_ret = TEXPACK_SYNC;
    g_tp.load_w = g_tp.load_h = 32;
    g_ptex[2] ^= 0xFF;
    render_mem_written(g_ptex, 4);
    counts_reset();
    draw_with_tex(g_ptex, 16, 16);
    CHECK(g_tp.load_calls == 1 && g_cnt.tex_image == 1 && g_gl.last_teximg_w == 32);
    render_frame_end();

    /* ALBW_NO_ASYNC_TEXPACK=1 (texpack_async_enabled() == 0): the synchronous path, no request */
    g_tp.async = 0;
    g_tp.request_ret = TEXPACK_QUEUED;
    int nreq = g_tp.nreq;
    g_ptex[3] ^= 0xFF;
    render_mem_written(g_ptex, 4);
    counts_reset();
    draw_with_tex(g_ptex, 16, 16);
    CHECK(g_tp.nreq == nreq && g_tp.load_calls == 2 && g_cnt.tex_image == 1 && g_gl.last_teximg_w == 32);
    render_mem_written(g_ptex, 4);   /* same bytes: decoded again, as before */
    draw_with_tex(g_ptex, 16, 16);
    CHECK(g_tp.load_calls == 3 && g_cnt.tex_image == 2);
    render_frame_end();

    while (g_tp.nready) { TexpackResult r; texpack_poll(&r); free(r.rgba); }
    g_tp.active = g_tp.async = 0;
    g_tp.load_w = g_tp.load_h = 0;
}

/* ALBW_NO_TEXHASH_OPT=1 + ALBW_NO_VTX_OPT=1: the baseline hash / per-frame re-hash / linear write scan, one
 * upload per attribute and an index scan per draw */
static int run_no_w2opt_child(void) {
    setenv("ALBW_NO_PROGRAM_CACHE", "1", 1);
    setenv("ALBW_NO_PROGRAM_BIN", "1", 1);
    setenv("ALBW_NO_PREWARM", "1", 1);
    setenv("ALBW_NO_TEXHASH_OPT", "1", 1);
    setenv("ALBW_NO_VTX_OPT", "1", 1);
    unsetenv("ALBW_NO_GLSHADOW");
    init_mock_gl();
    CHECK(render_ready() == 1);
    w2_target();
    memset(g_btex, 0x22, sizeof g_btex);
    draw_with_tex(g_btex, 16, 16);
    render_frame_end();
    unsigned long c0 = render_texhash_checked;
    for (int f = 0; f < 200; f++) { draw_with_tex(g_btex, 16, 16); render_frame_end(); }
    CHECK(render_texhash_checked - c0 == 200);
    CHECK(render_texhash_skipped == 0);
    make_textures_in_pool();
    CHECK(random_range_mismatches(100, 4242u) == 0);
    CHECK(render_texidx_queries == 0 && render_texidx_scans == 104);
    check_vtx_and_idx(0);
    return g_failures ? 1 : 0;
}
static void test_no_w2opt_kill_switches(void) {
    pid_t pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) _exit(run_no_w2opt_child());
    int status = 0;
    CHECK(waitpid(pid, &status, 0) == pid);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

static int near_f(float a, float b) {
    float d = a - b;
    return d < 1e-4f && d > -1e-4f;
}

static void test_fog_partial_and_ss_reset(void) {
    w2_target();
    render_set_texconfig(0, 0);
    render_set_program(RPROG_GR_DEFAULT);
    render_draw(RPRIM_TRIANGLES, 0, 3);

    float lut1[128][2], lut2[128][2], lut3[128][2];
    for (int i = 0; i < 128; i++) {
        lut1[i][0] = 0.5f; lut1[i][1] = 0.0f;
        lut2[i][0] = 0.25f; lut2[i][1] = 0.01f;
        lut3[i][0] = 0.75f; lut3[i][1] = -0.01f;
    }
    render_fog_lut_set(0x11111111u, lut1);
    render_fog_lut_set(0x22222222u, lut2);

    /* Legacy full write (flags == 0): sets mode, flip, rgb, and LUT key */
    ROp full = {0};
    full.type = ROP_FOG;
    full.u.fog.mode = 5;
    full.u.fog.flip = 1;
    full.u.fog.rgb[0] = 220; full.u.fog.rgb[1] = 43; full.u.fog.rgb[2] = 0;
    full.u.fog.key = 0x11111111u;
    render_exec_op(&full);
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_gl.last_fog[0] == 5 && g_gl.last_fog[1] == 1);
    CHECK(near_f(g_gl.last_fog_color[0], 220.f / 255.f) &&
          near_f(g_gl.last_fog_color[1], 43.f / 255.f) &&
          near_f(g_gl.last_fog_color[2], 0.f));
    CHECK(g_cnt.tex_image == 1 && g_gl.last_teximg_w == 128 && g_gl.last_teximg_h == 1);

    /* Partial mode-only off: preserves flip, rgb, and LUT key */
    ROp op = {0};
    op.type = ROP_FOG;
    op.flags = RFOG_MODE;
    op.u.fog.mode = 0;
    render_exec_op(&op);
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_gl.last_fog[0] == 0 && g_gl.last_fog[1] == 1);
    CHECK(g_cnt.tex_image == 0);

    /* Partial B-only while off, then mode-only back on: preserves R, G, flip, LUT */
    memset(&op, 0, sizeof op);
    op.type = ROP_FOG;
    op.flags = RFOG_B;
    op.u.fog.rgb[2] = 55;
    render_exec_op(&op);
    memset(&op, 0, sizeof op);
    op.type = ROP_FOG;
    op.flags = RFOG_MODE;
    op.u.fog.mode = 5;
    render_exec_op(&op);
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_gl.last_fog[0] == 5 && g_gl.last_fog[1] == 1);
    CHECK(near_f(g_gl.last_fog_color[0], 220.f / 255.f) &&
          near_f(g_gl.last_fog_color[1], 43.f / 255.f) &&
          near_f(g_gl.last_fog_color[2], 55.f / 255.f));
    CHECK(g_cnt.tex_image == 0);

    /* Partial flip-only: preserves mode, rgb, LUT */
    memset(&op, 0, sizeof op);
    op.type = ROP_FOG;
    op.flags = RFOG_FLIP;
    op.u.fog.flip = 0;
    render_exec_op(&op);
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_gl.last_fog[0] == 5 && g_gl.last_fog[1] == 0);
    CHECK(near_f(g_gl.last_fog_color[0], 220.f / 255.f) &&
          near_f(g_gl.last_fog_color[1], 43.f / 255.f) &&
          near_f(g_gl.last_fog_color[2], 55.f / 255.f));

    /* Partial G-only: preserves mode, flip, R, B, LUT */
    memset(&op, 0, sizeof op);
    op.type = ROP_FOG;
    op.flags = RFOG_G;
    op.u.fog.rgb[1] = 102;
    render_exec_op(&op);
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(near_f(g_gl.last_fog_color[0], 220.f / 255.f) &&
          near_f(g_gl.last_fog_color[1], 102.f / 255.f) &&
          near_f(g_gl.last_fog_color[2], 55.f / 255.f));

    /* Partial LUT-only: uploads new LUT, preserves mode, flip, rgb */
    memset(&op, 0, sizeof op);
    op.type = ROP_FOG;
    op.flags = RFOG_LUT;
    op.u.fog.key = 0x22222222u;
    render_exec_op(&op);
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.tex_image == 1 && g_gl.last_teximg_w == 128 && g_gl.last_teximg_h == 1);
    CHECK(g_gl.last_fog[0] == 5 && g_gl.last_fog[1] == 0);
    CHECK(near_f(g_gl.last_fog_color[0], 220.f / 255.f) &&
          near_f(g_gl.last_fog_color[1], 102.f / 255.f) &&
          near_f(g_gl.last_fog_color[2], 55.f / 255.f));

    /* Save-state load: clears active fog state & tex_key and arms one-shot reseed */
    render_ss_loaded();
    CHECK(render_fog_take_reseed() == 1);
    CHECK(render_fog_take_reseed() == 0);
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_gl.last_fog[0] == 0 && g_gl.last_fog[1] == 0);

    /* Mode-only enable with no LUT after load stays off (never leaks previous room's LUT) */
    memset(&op, 0, sizeof op);
    op.type = ROP_FOG;
    op.flags = RFOG_MODE;
    op.u.fog.mode = 5;
    render_exec_op(&op);
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_gl.last_fog[0] == 0);

    /* Re-registering any LUT clears reseed; setting an existing key re-uploads the GL LUT texture */
    render_ss_loaded();
    render_fog_lut_set(0x33333333u, lut3);
    CHECK(render_fog_take_reseed() == 0);
    memset(&op, 0, sizeof op);
    op.type = ROP_FOG;
    op.flags = RFOG_MODE | RFOG_LUT;
    op.u.fog.mode = 5;
    op.u.fog.key = 0x11111111u;
    render_exec_op(&op);
    counts_reset();
    render_draw(RPRIM_TRIANGLES, 0, 3);
    CHECK(g_cnt.tex_image == 1 && g_gl.last_teximg_w == 128 && g_gl.last_teximg_h == 1);
    CHECK(g_gl.last_fog[0] == 5);

    /* Clean up fog off */
    memset(&op, 0, sizeof op);
    op.type = ROP_FOG;
    render_exec_op(&op);
}

/* save states: the LUT registry section. A state written before the sign-magnitude LUT delta fix
 * (tag FLR1, two's-complement deltas) loads with its entries repaired; the current tag is FLR2 and
 * round-trips unchanged; an unknown tag is refused. */
/* the delta field of entry i: -0 (0x800), the largest fall / rise, else a spread of both signs */
static uint32_t lut_fixture_delta(int i) {
    static const uint32_t edge[4] = {0x000, 0x800, 0xFFF, 0x7FF};
    return i < 4 ? edge[i] : (uint32_t)(i * 37) & 0xFFF;
}

static void test_fraglight_ss_lut_repair(void) {
    const uintptr_t key = 0x5A5A1234u;
    float good[256][2];
    for (int i = 0; i < 256; i++) {   /* falling and rising steps, including -0 and the extremes */
        uint32_t d = lut_fixture_delta(i);
        fraglight_lut_word((uint32_t)(4095 - i * 16) | d << 12, good[i]);
    }
    fraglight_lut_set(key, (const float(*)[2])good);
    void *blob = NULL;
    size_t n = fraglight_export(&blob);
    CHECK(n > 12 && blob && !memcmp(blob, "FLR2", 4));
    if (!blob || n <= 12) return;
    uint8_t *b = blob;
    uint32_t nl;
    memcpy(&nl, b + 4, 4);
    const size_t lsz = sizeof(uintptr_t) + sizeof good;
    uint8_t *ent = NULL;
    for (uint32_t i = 0; i < nl; i++) {
        uintptr_t k;
        memcpy(&k, b + 12 + i * lsz, sizeof k);
        if (k == key) ent = b + 12 + i * lsz + sizeof(uintptr_t);
    }
    CHECK(ent != NULL);
    if (!ent) { free(blob); return; }
    uint8_t *cur = malloc(n);
    memcpy(cur, blob, n);
    CHECK(fraglight_import(cur, n) == 0);   /* FLR2: unchanged */
    void *again = NULL;
    CHECK(fraglight_export(&again) == n && again && !memcmp(again, cur, n));
    free(again);
    /* the same section as an older build wrote it: tag FLR1, deltas read as two's complement */
    memcpy(b, "FLR1", 4);
    for (int i = 0; i < 256; i++) {
        uint32_t v = (uint32_t)(4095 - i * 16), d = lut_fixture_delta(i);
        float old[2] = {(float)v / 4095.0f, (float)((int32_t)(d << 20) >> 20) / 2047.0f};
        memcpy(ent + (size_t)i * sizeof old, old, sizeof old);
    }
    CHECK(fraglight_import(b, n) == 0);
    again = NULL;
    CHECK(fraglight_export(&again) == n && again && !memcmp(again, cur, n));   /* repaired, re-tagged FLR2 */
    free(again);
    memcpy(b, "FLR9", 4);
    CHECK(fraglight_import(b, n) == -1);
    CHECK(fraglight_import(cur, n) == 0);   /* leave the registry as it was */
    free(cur);
    free(blob);
}

/* save states: LUT / material counts whose size product wraps size_t (32-bit) are refused before anything
 * is allocated or written (Codex review of PR #112, F1) */
static void test_fraglight_ss_count_overflow(void) {
    static const uint32_t counts[][2] = {{0x40000000u, 0}, {0, 0x40000000u}, {0xFFFFFFFFu, 0}, {1, 0xFFFFFFFFu}};
    for (size_t k = 0; k < sizeof counts / sizeof counts[0]; k++) {
        uint8_t b[12];
        memcpy(b, "FLR2", 4);
        memcpy(b + 4, &counts[k][0], 4);
        memcpy(b + 8, &counts[k][1], 4);
        CHECK(fraglight_import(b, sizeof b) == -1);
        memcpy(b, "FLR1", 4);
        CHECK(fraglight_import(b, sizeof b) == -1);
    }
}

int main(void) {
    /* Existing desktop/legacy assertions exercise the explicit control. */
    setenv("ALBW_DVR_SPEC_STARTUP_ONLY", "0", 1);
    /* Run ALBW_NO_GLSHADOW=1 kill-switch suite in an isolated forked child BEFORE init */
    test_no_glshadow_kill_switch();
    test_no_w2opt_kill_switches();
    test_spec_startup_only();
    test_frame_end_trace();

    /* Ensure clean env (no disk cache I/O, specialization enabled) */
    setenv("ALBW_NO_PROGRAM_CACHE", "1", 1);
    setenv("ALBW_NO_PROGRAM_BIN", "1", 1);
    setenv("ALBW_NO_PREWARM", "1", 1);
    unsetenv("ALBW_NO_SPEC");
    unsetenv("ALBW_NO_ASYNC_SPEC");
    setenv("ALBW_DVR_SPEC_STARTUP_ONLY", "0", 1);
    unsetenv("ALBW_NO_GLSHADOW");

    init_mock_gl();
    CHECK(render_ready() == 1);

    test_fbo_tex_vao_and_frag_shadows();
    test_rt_sampler_shadow();
    test_eft_stencil_and_env_cache();
    test_spec_memo_and_async_activation();
    test_external_gl_invalidation_between_cmds_and_fill();
    test_dropped_h3d_draw_vao_invalidation();
    test_texhash_range_index();
    test_texhash_backoff();
    check_vtx_and_idx(1);
    test_texpack_async_renderer();
    test_fog_partial_and_ss_reset();
    test_fraglight_ss_lut_repair();
    test_fraglight_ss_count_overflow();

    if (g_failures) {
        fprintf(stderr, "render_shadow_test (%zu-bit): %d FAILED\n", sizeof(void *) * 8, g_failures);
        return 1;
    }
    printf("render_shadow_test (%zu-bit): ALL PASSED\n", sizeof(void *) * 8);
    return 0;
}
