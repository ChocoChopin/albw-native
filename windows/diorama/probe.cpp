#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <GL/gl.h>
#include "bridge.h"
#include <cstdio>
#include <cstring>
#include <cmath>
namespace {
struct Window {
    HWND w=nullptr;HDC dc=nullptr;HGLRC gl=nullptr;
    ~Window(){wglMakeCurrent(nullptr,nullptr);if(gl)wglDeleteContext(gl);if(dc&&w)ReleaseDC(w,dc);if(w)DestroyWindow(w);}
    bool open(bool core){
        WNDCLASSA c{};c.lpfnWndProc=DefWindowProcA;c.hInstance=GetModuleHandleA(nullptr);c.lpszClassName="DvrNativeProbe";c.style=CS_OWNDC;
        if(!RegisterClassA(&c))return false;
        w=CreateWindowA(c.lpszClassName,"DioramaVR native GL probe",WS_OVERLAPPEDWINDOW,0,0,320,240,nullptr,nullptr,c.hInstance,nullptr);
        if(!w)return false;dc=GetDC(w);
        PIXELFORMATDESCRIPTOR p{};p.nSize=sizeof p;p.nVersion=1;p.dwFlags=PFD_DRAW_TO_WINDOW|PFD_SUPPORT_OPENGL|PFD_DOUBLEBUFFER;
        p.iPixelType=PFD_TYPE_RGBA;p.cColorBits=32;p.cDepthBits=24;p.iLayerType=PFD_MAIN_PLANE;
        int n=ChoosePixelFormat(dc,&p);
        if(!n||!SetPixelFormat(dc,n,&p))return false;
        gl=wglCreateContext(dc);
        if(!gl||!wglMakeCurrent(dc,gl))return false;
        if(core){
            using Create=HGLRC(WINAPI*)(HDC,HGLRC,const int*);
            auto create=reinterpret_cast<Create>(wglGetProcAddress("wglCreateContextAttribsARB"));
            const int attr[]={0x2091,4,0x2092,5,0x9126,1,0};
            if(!create)return false;
            HGLRC next=create(dc,nullptr,attr);
            if(!next)return false;
            wglMakeCurrent(nullptr,nullptr);wglDeleteContext(gl);gl=next;
            if(!wglMakeCurrent(dc,gl))return false;
        }
        return true;
    }
};
template<class T>T proc(const char *n){return reinterpret_cast<T>(wglGetProcAddress(n));}
bool matrix_test(){
    DvrGlEye e{};float source[16]{},out[16]{};
    for(int i=0;i<4;++i)source[i*5]=e.projection[i*5]=e.world_to_eye[i*5]=1.f;
    e.world_to_eye[12]=.2f;
    if(!dvr_gl_xr_rebase(source,&e,out)||std::fabs(out[12]-.2f)>1e-6f)return false;
    for(int i=0;i<16;++i)if(i!=12&&std::fabs(out[i]-source[i])>1e-6f)return false;
    std::memset(source,0,sizeof source);
    return !dvr_gl_xr_rebase(source,&e,out);
}
}
LONG CALLBACK fault(EXCEPTION_POINTERS *p){
    if(p&&p->ExceptionRecord&&p->ExceptionRecord->ExceptionCode==EXCEPTION_ACCESS_VIOLATION){
        auto *a=p->ExceptionRecord->ExceptionAddress;
        HMODULE mod=nullptr;char path[MAX_PATH]={0};
        if(GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCSTR>(a),&mod))GetModuleFileNameA(mod,path,MAX_PATH);
        std::fprintf(stderr,"DVR_GL: access violation at %p (%s + 0x%lx), fault address %p\n",
            a,path,(unsigned long)(uintptr_t(a)-uintptr_t(mod)),
            reinterpret_cast<void*>(p->ExceptionRecord->ExceptionInformation[1]));
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
int main(int argc,char **argv){
    AddVectoredExceptionHandler(1,fault);
    std::setvbuf(stdout,nullptr,_IONBF,0);
    if(!matrix_test()){std::puts("FAIL: ABI/rebase");return 2;}
    std::printf("PASS: %u-bit ABI and geometry rebase\n",unsigned(sizeof(void*)*8));
    if(argc>1&&!std::strcmp(argv[1],"--matrix"))return 0;
    if(argc>1&&!std::strcmp(argv[1],"--probe"))return dvr_gl_xr_probe()?0:3;
    std::puts("DVR_GL: create WGL window");
    Window w;if(!w.open(argc>1&&!std::strcmp(argv[1],"--core-session"))){std::puts("FAIL: WGL context");return 4;}
    std::printf("DVR_GL: WGL ready %s / %s\n",glGetString(GL_VERSION),glGetString(GL_RENDERER));
    if(!dvr_gl_xr_open()){std::puts("FAIL: GL XR session");return 5;}
    std::puts("PASS: GL XR session and both eye swapchains");
    if(argc>1&&!std::strcmp(argv[1],"--frames")){
        using Gen=void(APIENTRY*)(GLsizei,GLuint*);
        using Del=void(APIENTRY*)(GLsizei,const GLuint*);
        using Bind=void(APIENTRY*)(GLenum,GLuint);
        using Attach=void(APIENTRY*)(GLenum,GLenum,GLenum,GLuint,GLint);
        using Status=GLenum(APIENTRY*)(GLenum);
        auto gen=proc<Gen>("glGenFramebuffers");auto del=proc<Del>("glDeleteFramebuffers");
        auto bind=proc<Bind>("glBindFramebuffer");auto attach=proc<Attach>("glFramebufferTexture2D");
        auto status=proc<Status>("glCheckFramebufferStatus");
        if(!gen||!del||!bind||!attach||!status){dvr_gl_xr_close();return 6;}
        GLuint fbo=0;gen(1,&fbo);
        DvrGlPlacement p{DVR_GL_ABI,sizeof(DvrGlPlacement),{0,0,0},{0,-.1f,-1.2f},{0,0,0,1},1,.025f,20};
        DvrGlFrame f{};f.abi=DVR_GL_ABI;f.size=sizeof f;
        unsigned submitted=0,attempts=0;bool failed=false;
        ULONGLONG start=GetTickCount64();
        while(GetTickCount64()-start<5000&&submitted<180){
            ++attempts;int ready=dvr_gl_xr_begin(&p,&f);
            if(ready<0){failed=true;break;}
            if(!ready){Sleep(5);continue;}
            bool ok=true;
            for(auto &e:f.eyes){
                bind(0x8D40,fbo);attach(0x8D40,0x8CE0,GL_TEXTURE_2D,e.texture,0);
                if(status(0x8D40)!=0x8CD5){ok=false;break;}
                glViewport(0,0,e.width,e.height);
                glDisable(GL_SCISSOR_TEST);glDisable(GL_DEPTH_TEST);
                glClearColor(.04f,.05f,.08f,1);glClear(GL_COLOR_BUFFER_BIT);
                glMatrixMode(GL_PROJECTION);glLoadMatrixf(e.projection);
                glMatrixMode(GL_MODELVIEW);glLoadMatrixf(e.world_to_eye);
                glBegin(GL_TRIANGLES);
                glColor3f(1,0,0);glVertex3f(-.22f,-.15f,0);
                glColor3f(0,1,0);glVertex3f(.22f,-.15f,0);
                glColor3f(0,0,1);glVertex3f(0,.2f,0);
                glEnd();
                ok=ok&&glGetError()==GL_NO_ERROR;
                attach(0x8D40,0x8CE0,GL_TEXTURE_2D,0,0);
            }
            bind(0x8D40,0);
            int result=dvr_gl_xr_end(ok);
            if(!ok||result!=1){failed=true;break;}
            ++submitted;
        }
        del(1,&fbo);
        std::printf("DVR_GL: synthetic frame attempts=%u submitted=%u\n",attempts,submitted);
        dvr_gl_xr_close();
        return failed?7:0;
    }
    dvr_gl_xr_close();return 0;
}
