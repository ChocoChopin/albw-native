/* Minimal OpenGL 3.3 core loader (no GLEW): function pointers resolved through SDL. */
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef unsigned int GLenum, GLuint, GLbitfield;
typedef int GLint, GLsizei;
typedef float GLfloat, GLclampf;
typedef unsigned char GLboolean, GLubyte;
typedef char GLchar;
typedef ptrdiff_t GLsizeiptr, GLintptr;
typedef void GLvoid;

#define GL_FALSE 0
#define GL_TRUE 1
#define GL_TRIANGLES 0x0004
#define GL_TRIANGLE_STRIP 0x0005
#define GL_UNSIGNED_BYTE 0x1401
#define GL_UNSIGNED_SHORT 0x1403
#define GL_FLOAT 0x1406
#define GL_COLOR_BUFFER_BIT 0x00004000
#define GL_DEPTH_BUFFER_BIT 0x00000100
#define GL_STENCIL_BUFFER_BIT 0x00000400
#define GL_DEPTH_TEST 0x0B71
#define GL_BLEND 0x0BE2
#define GL_CULL_FACE 0x0B44
#define GL_SCISSOR_TEST 0x0C11
#define GL_TEXTURE_2D 0x0DE1
#define GL_RGBA 0x1908
#define GL_RGBA8 0x8058
#define GL_DEPTH24_STENCIL8 0x88F0
#define GL_TEXTURE_MIN_FILTER 0x2801
#define GL_TEXTURE_MAG_FILTER 0x2800
#define GL_TEXTURE_WRAP_S 0x2802
#define GL_TEXTURE_WRAP_T 0x2803
#define GL_NEAREST 0x2600
#define GL_LINEAR 0x2601
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_TEXTURE0 0x84C0
#define GL_ARRAY_BUFFER 0x8892
#define GL_ELEMENT_ARRAY_BUFFER 0x8893
#define GL_STATIC_DRAW 0x88E4
#define GL_DYNAMIC_DRAW 0x88E8
#define GL_STREAM_DRAW 0x88E0
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_VERTEX_SHADER 0x8B31
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_FRAMEBUFFER 0x8D40
#define GL_RENDERBUFFER 0x8D41
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_DEPTH_STENCIL_ATTACHMENT 0x821A
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_VENDOR 0x1F00
#define GL_RENDERER 0x1F01
#define GL_VERSION 0x1F02
#define GL_SRC_ALPHA 0x0302
#define GL_ONE_MINUS_SRC_ALPHA 0x0303
#define GL_LESS 0x0201
#define GL_LEQUAL 0x0203
#define GL_MAJOR_VERSION 0x821B
#define GL_MINOR_VERSION 0x821C
#define GL_UNPACK_ALIGNMENT 0x0CF5
#define GL_PACK_ALIGNMENT 0x0D05

/* X(return type, name, parameters) for every function the port uses */
#define GL_FUNCS(X) \
    X(void, glClear, (GLbitfield)) \
    X(void, glFlush, (void)) \
    X(void, glReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *)) \
    X(void, glClearColor, (GLclampf, GLclampf, GLclampf, GLclampf)) \
    X(void, glViewport, (GLint, GLint, GLsizei, GLsizei)) \
    X(void, glScissor, (GLint, GLint, GLsizei, GLsizei)) \
    X(void, glEnable, (GLenum)) \
    X(void, glDisable, (GLenum)) \
    X(void, glBlendFunc, (GLenum, GLenum)) \
    X(void, glDepthFunc, (GLenum)) \
    X(void, glDepthMask, (GLboolean)) \
    X(const GLubyte *, glGetString, (GLenum)) \
    X(GLenum, glGetError, (void)) \
    X(void, glGetIntegerv, (GLenum, GLint *)) \
    X(void, glPixelStorei, (GLenum, GLint)) \
    X(void, glGenTextures, (GLsizei, GLuint *)) \
    X(void, glDeleteTextures, (GLsizei, const GLuint *)) \
    X(void, glBindTexture, (GLenum, GLuint)) \
    X(void, glActiveTexture, (GLenum)) \
    X(void, glTexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)) \
    X(void, glTexSubImage2D, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *)) \
    X(void, glTexParameteri, (GLenum, GLenum, GLint)) \
    X(void, glGenBuffers, (GLsizei, GLuint *)) \
    X(void, glDeleteBuffers, (GLsizei, const GLuint *)) \
    X(void, glBindBuffer, (GLenum, GLuint)) \
    X(void, glBufferData, (GLenum, GLsizeiptr, const void *, GLenum)) \
    X(void, glBufferSubData, (GLenum, GLintptr, GLsizeiptr, const void *)) \
    X(void, glGenVertexArrays, (GLsizei, GLuint *)) \
    X(void, glBindVertexArray, (GLuint)) \
    X(void, glVertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void *)) \
    X(void, glEnableVertexAttribArray, (GLuint)) \
    X(void, glDrawArrays, (GLenum, GLint, GLsizei)) \
    X(void, glDrawElements, (GLenum, GLsizei, GLenum, const void *)) \
    X(GLuint, glCreateShader, (GLenum)) \
    X(void, glShaderSource, (GLuint, GLsizei, const GLchar *const *, const GLint *)) \
    X(void, glCompileShader, (GLuint)) \
    X(void, glGetShaderiv, (GLuint, GLenum, GLint *)) \
    X(void, glGetShaderInfoLog, (GLuint, GLsizei, GLsizei *, GLchar *)) \
    X(void, glDeleteShader, (GLuint)) \
    X(GLuint, glCreateProgram, (void)) \
    X(void, glAttachShader, (GLuint, GLuint)) \
    X(void, glLinkProgram, (GLuint)) \
    X(void, glGetProgramiv, (GLuint, GLenum, GLint *)) \
    X(void, glGetProgramInfoLog, (GLuint, GLsizei, GLsizei *, GLchar *)) \
    X(void, glUseProgram, (GLuint)) \
    X(GLint, glGetUniformLocation, (GLuint, const GLchar *)) \
    X(void, glUniform2f, (GLint, GLfloat, GLfloat)) \
    X(void, glUniform3f, (GLint, GLfloat, GLfloat, GLfloat)) \
    X(void, glUniform1i, (GLint, GLint)) \
    X(void, glUniform1f, (GLint, GLfloat)) \
    X(void, glUniform4fv, (GLint, GLsizei, const GLfloat *)) \
    X(void, glUniformMatrix4fv, (GLint, GLsizei, GLboolean, const GLfloat *)) \
    X(void, glGenFramebuffers, (GLsizei, GLuint *)) \
    X(void, glBindFramebuffer, (GLenum, GLuint)) \
    X(void, glFramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint)) \
    X(GLenum, glCheckFramebufferStatus, (GLenum)) \
    X(void, glGenRenderbuffers, (GLsizei, GLuint *)) \
    X(void, glBindRenderbuffer, (GLenum, GLuint)) \
    X(void, glRenderbufferStorage, (GLenum, GLenum, GLsizei, GLsizei)) \
    X(void, glFramebufferRenderbuffer, (GLenum, GLenum, GLenum, GLuint)) \
    X(void, glDeleteFramebuffers, (GLsizei, const GLuint *)) \
    X(void, glDeleteRenderbuffers, (GLsizei, const GLuint *))

/* Android build: the game is hard-float, Android's OpenGL ES library soft-float: every GL function
 * pointer is called with the soft-float convention (empty elsewhere: no change) */
#if defined(__ANDROID__) && defined(__ARM_PCS_VFP)
#define GLPCS __attribute__((pcs("aapcs")))
#else
#define GLPCS
#endif
/* Hidden: the pointers are named like the GL functions themselves (glGetString...). tools/link.sh links
 * with -rdynamic, so a default-visibility pointer lands in the executable's .dynsym and interposes the real
 * GL function for every library that calls GL by name: Steam's overlay (gameoverlayrenderer.so, preloaded
 * into a game started from Steam's desktop mode) then calls the pointer variable itself and crashes
 * (GitHub #82, "bad pc" = &glGetString). Hidden, they stay private to the binary while all of its code
 * uses them through this header (native/platform/platform.c defines them with GL_HIDDEN, the Qt frontend's
 * fe_gl.c the same way). tools/link.sh fails the link if a gl* symbol is exported again. */
#ifndef GL_HIDDEN
#if defined(__GNUC__) || defined(__clang__)
#define GL_HIDDEN __attribute__((visibility("hidden")))
#else
#define GL_HIDDEN
#endif
#endif
#define GL_DECLARE(ret, name, args) extern GL_HIDDEN ret (GLPCS *name) args;
GL_FUNCS(GL_DECLARE)
#undef GL_DECLARE

/* OpenGL ES 3.2 instead of desktop 3.3 core: always on Android (ALBW_GLES), else ALBW_GLES=1 at run time.
 * The GLSL stays 330 core text; shaders are given an ES version line and default precisions. */
extern int g_gl_es;

/* GL errors: EVERY glGetError of the renderer and the platform layer goes through these two (tools/run_host_tests.sh
 * fails on any other call in native/render or native/platform). While a frame-interpolation capture window is open
 * (g_gl_err_window: render.c render_cap_entry .. render_cap_end, GL thread only) any error taken - by whichever caller,
 * for whatever purpose - and any other GL failure signal (gl_fault_note: glUnmapBuffer returning GL_FALSE...) is also
 * recorded in the sticky g_gl_err_seen: the capture is then ineligible no matter who drained the error. Callers that
 * check their own commands bracket them: gl_err_drain() before (errors of earlier commands are not theirs),
 * gl_err_take() / gl_err_drain() after. Both variables are defined next to g_gl_es (platform.c, host-test mocks). */
extern int g_gl_err_window;
extern unsigned g_gl_err_seen;
/* Monotonic fault receipt for the original GL owner. Defined by render.c;
 * independent GL dispatch does not use this native error accounting. */
extern unsigned g_dvr_gl_fault_serial;
static inline void gl_fault_note(void) {
    if (g_gl_err_window) g_gl_err_seen = 1;
    __atomic_fetch_add(&g_dvr_gl_fault_serial,1,__ATOMIC_RELAXED);
}
/* the next pending error (0: none) */
static inline GLenum gl_err_take(void) {
    GLenum e = glGetError ? glGetError() : 0;
    if (e) gl_fault_note();
    return e;
}
/* every pending error (bounded: a lost context may report one forever); returns the first (0: none) */
static inline GLenum gl_err_drain(void) {
    GLenum first = 0;
    for (int i = 0; i < 16; i++) {
        GLenum e = gl_err_take();
        if (!e) break;
        if (!first) first = e;
    }
    return first;
}

int gl_load(void *(*get_proc)(const char *));   /* returns number of missing functions */
GLuint gl_program(const char *vs, const char *fs);  /* compile + link, aborts with the log on error */
void gl_enable_debug(void *(*get_proc)(const char *)); /* KHR_debug messages to stderr if available */
