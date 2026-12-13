/* ROM-free control for the 32-bit Oculus GL-session crash.
   Does not change the game's renderer or use D3D as an assumed solution. */
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <unknwn.h>
#include <dxgi1_2.h>
#include <d3d11.h>
#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <cstdio>
#include <cstring>
#include <vector>
struct Control {
    XrInstance instance=XR_NULL_HANDLE;
    XrSession session=XR_NULL_HANDLE;
    ID3D11Device *device=nullptr;
    ID3D11DeviceContext *context=nullptr;
    IDXGIFactory1 *factory=nullptr;
    IDXGIAdapter1 *adapter=nullptr;
    ~Control(){
        if(session!=XR_NULL_HANDLE)xrDestroySession(session);
        if(instance!=XR_NULL_HANDLE)xrDestroyInstance(instance);
        if(context)context->Release();
        if(device)device->Release();
        if(adapter)adapter->Release();
        if(factory)factory->Release();
    }
};
bool xr(XrResult r,const char *stage){
    if(XR_SUCCEEDED(r))return true;
    std::printf("DVR_DX_CONTROL: %s failed %d\n",stage,int(r));return false;
}
int main(){
    std::setvbuf(stdout,nullptr,_IONBF,0);
    Control c;
    const char *names[]={XR_KHR_D3D11_ENABLE_EXTENSION_NAME};
    XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};
    std::strncpy(ci.applicationInfo.applicationName,"DioramaVR DX11 control",XR_MAX_APPLICATION_NAME_SIZE-1);
    ci.applicationInfo.apiVersion=XR_MAKE_VERSION(1,0,0);
    ci.enabledExtensionCount=1;ci.enabledExtensionNames=names;
    if(!xr(xrCreateInstance(&ci,&c.instance),"instance"))return 2;
    XrSystemId system=XR_NULL_SYSTEM_ID;
    XrSystemGetInfo si{XR_TYPE_SYSTEM_GET_INFO};si.formFactor=XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    if(!xr(xrGetSystem(c.instance,&si,&system),"system"))return 3;
    PFN_xrGetD3D11GraphicsRequirementsKHR req=nullptr;
    if(!xr(xrGetInstanceProcAddr(c.instance,"xrGetD3D11GraphicsRequirementsKHR",reinterpret_cast<PFN_xrVoidFunction*>(&req)),"requirements proc")||!req)return 4;
    XrGraphicsRequirementsD3D11KHR r{XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR};
    if(!xr(req(c.instance,system,&r),"requirements"))return 5;
    if(FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1),reinterpret_cast<void**>(&c.factory))))return 6;
    for(UINT i=0;;++i){
        IDXGIAdapter1 *a=nullptr;
        if(c.factory->EnumAdapters1(i,&a)!=S_OK)break;
        DXGI_ADAPTER_DESC1 desc{};
        if(SUCCEEDED(a->GetDesc1(&desc))&&desc.AdapterLuid.LowPart==r.adapterLuid.LowPart&&desc.AdapterLuid.HighPart==r.adapterLuid.HighPart){
            c.adapter=a;break;
        }
        a->Release();
    }
    if(!c.adapter)return 7;
    D3D_FEATURE_LEVEL level{};
    const D3D_FEATURE_LEVEL supported[]={D3D_FEATURE_LEVEL_11_1,D3D_FEATURE_LEVEL_11_0};
    if(FAILED(D3D11CreateDevice(c.adapter,D3D_DRIVER_TYPE_UNKNOWN,nullptr,0,supported,2,D3D11_SDK_VERSION,&c.device,&level,&c.context))||level<r.minFeatureLevel)return 8;
    std::printf("DVR_DX_CONTROL: %u-bit device ready, feature 0x%x; creating XR session\n",unsigned(sizeof(void*)*8),unsigned(level));
    XrGraphicsBindingD3D11KHR bind{XR_TYPE_GRAPHICS_BINDING_D3D11_KHR};bind.device=c.device;
    XrSessionCreateInfo sc{XR_TYPE_SESSION_CREATE_INFO};sc.next=&bind;sc.systemId=system;
    if(!xr(xrCreateSession(c.instance,&sc,&c.session),"session"))return 9;
    std::puts("PASS: native Oculus D3D11 session");
    return 0;
}
