#include "dvr_desktop_composite.h"
#include "screen_blit.h"
#include "gl.h"
#include <math.h>
#include <stdlib.h>

/* The native loader's globals are deliberately not used by this presenter. */
#define COMPOSITE_GL(X) \
 X(void, BindFramebuffer, (GLenum,GLuint)) \
 X(GLboolean, IsFramebuffer, (GLuint)) \
 X(GLenum, CheckFramebufferStatus, (GLenum)) \
 X(void, Viewport, (GLint,GLint,GLsizei,GLsizei)) \
 X(void, Disable, (GLenum)) \
 X(void, ColorMask, (GLboolean,GLboolean,GLboolean,GLboolean)) \
 X(void, ClearColor, (GLfloat,GLfloat,GLfloat,GLfloat)) \
 X(void, Clear, (GLbitfield)) \
 X(GLuint, CreateShader, (GLenum)) \
 X(void, ShaderSource, (GLuint,GLsizei,const GLchar *const *,const GLint *)) \
 X(void, CompileShader, (GLuint)) \
 X(void, GetShaderiv, (GLuint,GLenum,GLint *)) \
 X(void, DeleteShader, (GLuint)) \
 X(GLuint, CreateProgram, (void)) \
 X(void, AttachShader, (GLuint,GLuint)) \
 X(void, LinkProgram, (GLuint)) \
 X(void, GetProgramiv, (GLuint,GLenum,GLint *)) \
 X(void, DeleteProgram, (GLuint)) \
 X(void, UseProgram, (GLuint)) \
 X(GLint, GetUniformLocation, (GLuint,const GLchar *)) \
 X(void, Uniform1i, (GLint,GLint)) \
 X(void, Uniform3f, (GLint,GLfloat,GLfloat,GLfloat)) \
 X(void, Uniform4fv, (GLint,GLsizei,const GLfloat *)) \
 X(void, GenVertexArrays, (GLsizei,GLuint *)) \
 X(void, DeleteVertexArrays, (GLsizei,const GLuint *)) \
 X(void, BindVertexArray, (GLuint)) \
 X(void, GenSamplers, (GLsizei,GLuint *)) \
 X(void, DeleteSamplers, (GLsizei,const GLuint *)) \
 X(void, SamplerParameteri, (GLuint,GLenum,GLint)) \
 X(void, BindSampler, (GLuint,GLuint)) \
 X(void, ActiveTexture, (GLenum)) \
 X(void, BindTexture, (GLenum,GLuint)) \
 X(void, DrawArrays, (GLenum,GLint,GLsizei)) \
 X(GLenum, GetError, (void))

struct DvrDesktopComposite {
#define DECL(ret,name,args) ret (GLPCS *name) args;
    COMPOSITE_GL(DECL)
#undef DECL
    GLuint program, vao, sampler[2];
    GLint rect, pic, tex;
};

static GLuint composite_compile_shader(DvrDesktopComposite *c, GLenum kind, const char *src) {
    GLuint s = c->CreateShader(kind);
    if (!s) return 0;
    c->ShaderSource(s,1,&src,NULL);
    c->CompileShader(s);
    GLint ok = 0;
    c->GetShaderiv(s,GL_COMPILE_STATUS,&ok);
    if (!ok) { c->DeleteShader(s); return 0; }
    return s;
}

DvrDesktopComposite *dvr_desktop_composite_create(void *(*get_proc)(const char *)) {
    if (!get_proc) return NULL;
    DvrDesktopComposite *c = calloc(1,sizeof *c);
    if (!c) return NULL;
#define LOAD(ret,name,args) c->name = (ret (GLPCS *)args)get_proc("gl" #name); if (!c->name) { free(c); return NULL; }
    COMPOSITE_GL(LOAD)
#undef LOAD
    GLuint v = composite_compile_shader(c,GL_VERTEX_SHADER,ALBW_SCREEN_BLIT_VS);
    GLuint f = composite_compile_shader(c,GL_FRAGMENT_SHADER,ALBW_SCREEN_BLIT_FS);
    GLint ok = 0;
    if (v && f) {
        c->program = c->CreateProgram();
        if (c->program) {
            c->AttachShader(c->program,v);
            c->AttachShader(c->program,f);
            c->LinkProgram(c->program);
            c->GetProgramiv(c->program,GL_LINK_STATUS,&ok);
        }
    }
    if (v) c->DeleteShader(v);
    if (f) c->DeleteShader(f);
    if (!ok) goto fail;
    c->rect = c->GetUniformLocation(c->program,"rect");
    c->pic = c->GetUniformLocation(c->program,"pic");
    c->tex = c->GetUniformLocation(c->program,"tex");
    if (c->rect < 0 || c->pic < 0 || c->tex < 0) goto fail;
    c->GenVertexArrays(1,&c->vao);
    c->GenSamplers(2,c->sampler);
    if (!c->vao || !c->sampler[0] || !c->sampler[1]) goto fail;
    for (int i=0;i<2;i++) {
        GLint filter = i ? GL_LINEAR : GL_NEAREST;
        c->SamplerParameteri(c->sampler[i],GL_TEXTURE_MIN_FILTER,filter);
        c->SamplerParameteri(c->sampler[i],GL_TEXTURE_MAG_FILTER,filter);
        c->SamplerParameteri(c->sampler[i],GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
        c->SamplerParameteri(c->sampler[i],GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    }
    if (c->GetError()) goto fail;
    return c;
fail:
    dvr_desktop_composite_destroy(c);
    return NULL;
}

void dvr_desktop_composite_destroy(DvrDesktopComposite *c) {
    if (!c) return;
    c->DeleteSamplers(2,c->sampler);
    if (c->vao) c->DeleteVertexArrays(1,&c->vao);
    if (c->program) c->DeleteProgram(c->program);
    free(c);
}

int dvr_desktop_composite_draw(DvrDesktopComposite *c, unsigned fbo,
    const Layout *l, const LayoutConfig *cfg, const unsigned texture[2]) {
    if (!c || !l || !cfg || !texture || l->ww <= 0 || l->wh <= 0 ||
        (unsigned)l->order[0] > 1 || (unsigned)l->order[1] > 1 || l->order[0] == l->order[1]) return 0;
    for (int i=0;i<2;i++) if (l->visible[i]) {
        const LayoutRect *r = &l->r[i];
        if (!texture[i] || !isfinite(r->x) || !isfinite(r->y) ||
            !isfinite(r->w) || !isfinite(r->h) || r->w <= 0 || r->h <= 0) return 0;
    }
    /* Context-owned state only. Avoid inherited state from other render passes. */
    /* Reject before Clear/Draw: an invalid name can leave the previously
     * bound framebuffer current. Never clear that fallback by accident. */
    if (c->GetError() || (fbo && !c->IsFramebuffer(fbo))) return 0;
    c->BindFramebuffer(GL_FRAMEBUFFER,fbo);
    if (c->GetError() || c->CheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE) return 0;
    c->Viewport(0,0,l->ww,l->wh);
    c->Disable(GL_DEPTH_TEST);
    c->Disable(GL_BLEND);
    c->Disable(GL_SCISSOR_TEST);
    c->Disable(GL_CULL_FACE);
    c->Disable(0x0B90); /* STENCIL_TEST */
    c->Disable(0x0BF2); /* COLOR_LOGIC_OP */
    c->Disable(0x8DB9); /* FRAMEBUFFER_SRGB */
    c->ColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
    c->ClearColor(0,0,0,1);
    c->Clear(GL_COLOR_BUFFER_BIT);
    c->UseProgram(c->program);
    c->Uniform1i(c->tex,0);
    c->Uniform3f(c->pic,cfg->brightness/100.0f-1.0f,cfg->contrast/100.0f-1.0f,
        (float)((unsigned)cfg->cvd < LAYOUT_CVD_COUNT ? cfg->cvd : 0));
    c->BindVertexArray(c->vao);
    c->ActiveTexture(GL_TEXTURE0);
    c->BindSampler(0,c->sampler[!!cfg->linear_filter]);
    for (int k=0;k<2;k++) {
        int i = l->order[k];
        if (!l->visible[i]) continue;
        float rect[4];
        layout_rect_ndc(l,i,rect);
        c->BindTexture(GL_TEXTURE_2D,texture[i]);
        c->Uniform4fv(c->rect,1,rect);
        c->DrawArrays(GL_TRIANGLE_STRIP,0,4);
    }
    c->BindSampler(0,0);
    c->BindTexture(GL_TEXTURE_2D,0);
    return c->GetError() == 0;
}
#undef COMPOSITE_GL
