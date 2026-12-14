/* Explicit diagnostic-only context. The caller is an independent guest
 * pthread, not the SDL/native GL owner. No shared object namespace or swap. */
typedef struct {
    HMODULE lib;
    HWND window;
    HDC dc;
    HGLRC context;
    BOOL (WINAPI *make)(HDC,HGLRC);
    BOOL (WINAPI *destroy)(HGLRC);
    PROC (WINAPI *get)(LPCSTR);
} DvrPrivateGl;
static __thread DvrPrivateGl dvr_private_gl;
static int dvr_private_proc_valid(void *p) {
    return (uintptr_t)p>3 && (uintptr_t)p!=UINTPTR_MAX;
}
static void lx_dvr_private_gl_close(void) {
    DvrPrivateGl *c=&dvr_private_gl;
    if(c->context) {
        c->make(NULL,NULL);
        c->destroy(c->context);
    }
    if(c->dc) ReleaseDC(c->window,c->dc);
    if(c->window) DestroyWindow(c->window);
    if(c->lib) FreeLibrary(c->lib);
    memset(c,0,sizeof *c);
}
static int lx_dvr_private_gl_open(void) {
    DvrPrivateGl *c=&dvr_private_gl;
    /* First live diagnostic is the system-GL desktop control; do not silently
     * choose a different GL implementation from SDL's configured renderer. */
    const char *custom=getenv("SDL_OPENGL_LIBRARY");
    if(c->lib || (custom && *custom)) return 0;
    c->lib=LoadLibraryA("opengl32.dll");
    if(!c->lib) return 0;
    HGLRC (WINAPI *legacy)(HDC)=(void *)GetProcAddress(c->lib,"wglCreateContext");
    c->make=(void *)GetProcAddress(c->lib,"wglMakeCurrent");
    c->destroy=(void *)GetProcAddress(c->lib,"wglDeleteContext");
    c->get=(void *)GetProcAddress(c->lib,"wglGetProcAddress");
    if(!legacy || !c->make || !c->destroy || !c->get) goto fail;
    c->window=CreateWindowA("STATIC","",WS_POPUP,0,0,16,16,NULL,NULL,GetModuleHandleA(NULL),NULL);
    c->dc=c->window?GetDC(c->window):NULL;
    PIXELFORMATDESCRIPTOR pfd={sizeof pfd,1,PFD_DRAW_TO_WINDOW|PFD_SUPPORT_OPENGL|PFD_DOUBLEBUFFER,PFD_TYPE_RGBA,32};
    pfd.cDepthBits=24; pfd.cStencilBits=8;
    int pf=c->dc?ChoosePixelFormat(c->dc,&pfd):0;
    if(!pf || !SetPixelFormat(c->dc,pf,&pfd)) goto fail;
    c->context=legacy(c->dc);
    if(!c->context || !c->make(c->dc,c->context)) goto fail;
    void *p=(void *)c->get("wglCreateContextAttribsARB");
    if(!dvr_private_proc_valid(p)) goto fail;
    HGLRC (WINAPI *create)(HDC,HGLRC,const int *)=(void *)p;
    const int attrs[]={0x2091,3,0x2092,3,0x9126,1,0};
    HGLRC core=create(c->dc,NULL,attrs);
    if(!core) goto fail;
    if(!c->make(c->dc,core)) { c->destroy(core); goto fail; }
    c->destroy(c->context); c->context=core;
    return 1;
fail:
    lx_dvr_private_gl_close();
    return 0;
}
static void *lx_dvr_private_gl_get_proc(const char *name) {
    DvrPrivateGl *c=&dvr_private_gl;
    if(!c->context) return NULL;
    void *p=(void *)c->get(name);
    if(!dvr_private_proc_valid(p)) p=(void *)GetProcAddress(c->lib,name);
    return dvr_private_proc_valid(p)?gl_thunk(p):NULL;
}
