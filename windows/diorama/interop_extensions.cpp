#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <cstdio>
#include <cstring>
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
}
int main(){
    Window w;
    if(!w.open(true))return 1;
    auto str=proc<PFNGLGETSTRINGIPROC>("glGetStringi");
    if(!str)return 2;
    GLint n=0;glGetIntegerv(GL_NUM_EXTENSIONS,&n);
    const char *required[]={"GL_EXT_memory_object","GL_EXT_memory_object_win32","GL_EXT_win32_keyed_mutex","GL_EXT_semaphore_win32"};
    for(auto name:required){
        bool found=false;
        for(GLint i=0;i<n;++i)if(!std::strcmp(name,reinterpret_cast<const char*>(str(GL_EXTENSIONS,i))))found=true;
        std::printf("%u-bit %s=%d\n",unsigned(sizeof(void*)*8),name,int(found));
    }
    std::printf("GL %s / %s\n",glGetString(GL_VERSION),glGetString(GL_RENDERER));
}
