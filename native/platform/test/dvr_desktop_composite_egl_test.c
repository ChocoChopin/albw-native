/* Real software OpenGL test for the production LCD compositor. */
#include "../dvr_desktop_composite.h"
#include "../gl.h"
#include <EGL/egl.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define TEST_GL(X) \
 X(void, GenTextures, (GLsizei,GLuint *)) \
 X(void, BindTexture, (GLenum,GLuint)) \
 X(void, TexImage2D, (GLenum,GLint,GLint,GLsizei,GLsizei,GLint,GLenum,GLenum,const void *)) \
 X(void, TexParameteri, (GLenum,GLenum,GLint)) \
 X(void, GetTexParameteriv, (GLenum,GLenum,GLint *)) \
 X(void, DeleteTextures, (GLsizei,const GLuint *)) \
 X(void, GenFramebuffers, (GLsizei,GLuint *)) \
 X(void, BindFramebuffer, (GLenum,GLuint)) \
 X(void, FramebufferTexture2D, (GLenum,GLenum,GLenum,GLuint,GLint)) \
 X(GLenum, CheckFramebufferStatus, (GLenum)) \
 X(void, DeleteFramebuffers, (GLsizei,const GLuint *)) \
 X(void, ReadPixels, (GLint,GLint,GLsizei,GLsizei,GLenum,GLenum,void *)) \
 X(void, ColorMask, (GLboolean,GLboolean,GLboolean,GLboolean)) \
 X(void, Enable, (GLenum)) \
 X(void, Scissor, (GLint,GLint,GLsizei,GLsizei))
#define DECL(ret,n,args) static ret (*p_##n) args;
TEST_GL(DECL)
#undef DECL
static void *proc(const char *name) { return (void *)eglGetProcAddress(name); }
static void image(GLuint id, int w, int h, const void *bytes) {
    p_BindTexture(GL_TEXTURE_2D,id);
    p_TexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,w,h,0,GL_RGBA,GL_UNSIGNED_BYTE,bytes);
    p_TexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
    p_TexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
}
static unsigned char pixels[8*8*4];
static void capture(void) { p_ReadPixels(0,0,8,8,GL_RGBA,GL_UNSIGNED_BYTE,pixels); }
static void check(int x,int y,int r,int g,int b) {
    const unsigned char *p = &pixels[(y*8+x)*4];
    assert(p[0]==r && p[1]==g && p[2]==b && p[3]==255);
}
int main(void) {
    EGLDisplay d=eglGetDisplay(EGL_DEFAULT_DISPLAY);
    assert(d!=EGL_NO_DISPLAY && eglInitialize(d,NULL,NULL));
    assert(eglBindAPI(EGL_OPENGL_API));
    EGLint cfgattr[]={EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_BIT,EGL_NONE};
    EGLConfig cfg; EGLint count=0;
    assert(eglChooseConfig(d,cfgattr,&cfg,1,&count) && count==1);
    EGLint ctxattr[]={EGL_CONTEXT_MAJOR_VERSION,3,EGL_CONTEXT_MINOR_VERSION,3,EGL_CONTEXT_OPENGL_PROFILE_MASK,EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,EGL_NONE};
    EGLContext ctx=eglCreateContext(d,cfg,EGL_NO_CONTEXT,ctxattr);
    EGLint pbattr[]={EGL_WIDTH,8,EGL_HEIGHT,8,EGL_NONE};
    EGLSurface surface=eglCreatePbufferSurface(d,cfg,pbattr);
    assert(ctx!=EGL_NO_CONTEXT && surface!=EGL_NO_SURFACE && eglMakeCurrent(d,surface,surface,ctx));
#define LOAD(ret,n,args) p_##n=(ret (*)args)proc("gl" #n); assert(p_##n);
    TEST_GL(LOAD)
#undef LOAD
    DvrDesktopComposite *c=dvr_desktop_composite_create(proc); assert(c);
    GLuint tex[3], fbo;
    p_GenTextures(3,tex);
    const unsigned char top[]={255,0,0,255, 0,255,0,255, 0,0,255,255, 255,255,0,255};
    const unsigned char bottom[]={0,255,255,255};
    image(tex[0],2,2,top); image(tex[1],1,1,bottom); image(tex[2],8,8,NULL);
    p_GenFramebuffers(1,&fbo); p_BindFramebuffer(GL_FRAMEBUFFER,fbo);
    p_FramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,tex[2],0);
    assert(p_CheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE);
    LayoutConfig lc; layout_defaults(&lc); lc.linear_filter=0; lc.brightness=100; lc.contrast=100; lc.cvd=0;
    Layout l={.ww=8,.wh=8,.r={{0,0,4,4},{0,4,4,4}},.visible={1,1},.order={0,1}};
    p_ColorMask(GL_FALSE,GL_FALSE,GL_FALSE,GL_FALSE); p_Enable(GL_SCISSOR_TEST); p_Scissor(0,0,1,1);
    assert(dvr_desktop_composite_draw(c,fbo,&l,&lc,tex)); capture();
    check(0,4,255,0,0); check(3,4,0,255,0); check(0,7,0,0,255); check(3,7,255,255,0);
    check(0,0,0,255,255); check(7,7,0,0,0);
    GLint filter=0; p_BindTexture(GL_TEXTURE_2D,tex[0]); p_GetTexParameteriv(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,&filter);
    assert(filter==GL_LINEAR); /* presenter never mutates leased source texture */
    l.r[1]=l.r[0]; assert(dvr_desktop_composite_draw(c,fbo,&l,&lc,tex)); capture(); check(0,7,0,255,255);
    l.order[0]=1; l.order[1]=0; assert(dvr_desktop_composite_draw(c,fbo,&l,&lc,tex)); capture(); check(0,7,0,0,255);
    l.visible[0]=0; assert(dvr_desktop_composite_draw(c,fbo,&l,&lc,tex)); capture(); check(0,7,0,255,255); check(7,0,0,0,0);
    l.order[1]=1; assert(!dvr_desktop_composite_draw(c,fbo,&l,&lc,tex)); capture(); check(0,7,0,255,255);
    dvr_desktop_composite_destroy(c); p_DeleteFramebuffers(1,&fbo); p_DeleteTextures(3,tex);
    eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT); eglDestroySurface(d,surface); eglDestroyContext(d,ctx); eglTerminate(d);
    puts("desktop LCD compositor: exact orientation, layer order, hide, private sampler, inherited-state and invalid-layout checks PASS");
    return 0;
}
