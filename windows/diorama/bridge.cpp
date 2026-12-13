#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <unknwn.h>
#include <GL/gl.h>
#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_OPENGL
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include "bridge.h"
#include "spatial.h"
#include "diorama.h"
#include "seated_origin.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

namespace {
constexpr int64_t srgb8_alpha8=0x8C43, rgba8=0x8058;
bool check(XrResult r,const char *where){
    if(XR_SUCCEEDED(r))return true;
    std::fprintf(stderr,"DVR_GL: %s failed (%d)\n",where,int(r));
    return false;
}
struct Eye {
    XrSwapchain chain=XR_NULL_HANDLE;
    std::vector<XrSwapchainImageOpenGLKHR> images;
    uint32_t width=0,height=0,index=0;
    bool acquired=false,ready=false;
};
struct Session {
    XrInstance instance=XR_NULL_HANDLE;
    XrSystemId system=XR_NULL_SYSTEM_ID;
    XrSession session=XR_NULL_HANDLE;
    XrSpace local=XR_NULL_HANDLE,head=XR_NULL_HANDLE;
    XrSessionState state=XR_SESSION_STATE_UNKNOWN;
    XrTime display=0,origin_change=0;
    dvr::SeatedOrigin seated;
    std::array<Eye,2> eyes;
    std::array<XrView,2> views{{{XR_TYPE_VIEW},{XR_TYPE_VIEW}}};
    DWORD thread=0;
    HGLRC context=nullptr;
    bool running=false,exiting=false,fatal=false,begun=false,srgb=false;
    ~Session(){
        for(auto &e:eyes)if(e.chain!=XR_NULL_HANDLE)xrDestroySwapchain(e.chain);
        if(head!=XR_NULL_HANDLE)xrDestroySpace(head);
        if(local!=XR_NULL_HANDLE)xrDestroySpace(local);
        if(session!=XR_NULL_HANDLE)xrDestroySession(session);
        if(instance!=XR_NULL_HANDLE)xrDestroyInstance(instance);
    }
    bool owner()const{
        return thread==GetCurrentThreadId()&&context&&context==wglGetCurrentContext();
    }
    bool discover(){
        uint32_t n=0;
        if(!check(xrEnumerateInstanceExtensionProperties(nullptr,0,&n,nullptr),"enumerate extensions"))return false;
        std::vector<XrExtensionProperties> ext(n,{XR_TYPE_EXTENSION_PROPERTIES});
        if(!check(xrEnumerateInstanceExtensionProperties(nullptr,n,&n,ext.data()),"read extensions"))return false;
        if(std::none_of(ext.begin(),ext.end(),[](const auto &e){
            return std::strcmp(e.extensionName,XR_KHR_OPENGL_ENABLE_EXTENSION_NAME)==0;
        })){
            std::fputs("DVR_GL: runtime lacks XR_KHR_opengl_enable\n",stderr);
            return false;
        }
        const char *extensions[]={XR_KHR_OPENGL_ENABLE_EXTENSION_NAME};
        XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};
        std::strncpy(ci.applicationInfo.applicationName,"DioramaVR ALBW",XR_MAX_APPLICATION_NAME_SIZE-1);
        std::strncpy(ci.applicationInfo.engineName,"DioramaVR",XR_MAX_ENGINE_NAME_SIZE-1);
        ci.applicationInfo.applicationVersion=1;
        ci.applicationInfo.engineVersion=1;
        ci.applicationInfo.apiVersion=XR_MAKE_VERSION(1,0,0);
        ci.enabledExtensionCount=1;ci.enabledExtensionNames=extensions;
        if(!check(xrCreateInstance(&ci,&instance),"create instance"))return false;
        XrSystemGetInfo si{XR_TYPE_SYSTEM_GET_INFO};si.formFactor=XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
        if(!check(xrGetSystem(instance,&si,&system),"get HMD"))return false;
        XrSystemProperties p{XR_TYPE_SYSTEM_PROPERTIES};
        XrInstanceProperties ip{XR_TYPE_INSTANCE_PROPERTIES};
        if(!check(xrGetSystemProperties(instance,system,&p),"system properties")||
           !check(xrGetInstanceProperties(instance,&ip),"instance properties"))return false;
        std::printf("DVR_GL: %u-bit %s %u.%u.%u / %s / position=%u orientation=%u\n",
            unsigned(sizeof(void*)*8),ip.runtimeName,
            XR_VERSION_MAJOR(ip.runtimeVersion),XR_VERSION_MINOR(ip.runtimeVersion),XR_VERSION_PATCH(ip.runtimeVersion),
            p.systemName,p.trackingProperties.positionTracking,p.trackingProperties.orientationTracking);
        return true;
    }
    bool open(){
        thread=GetCurrentThreadId();context=wglGetCurrentContext();
        HDC dc=wglGetCurrentDC();
        if(!context||!dc){std::fputs("DVR_GL: no current WGL context\n",stderr);return false;}
        if(!discover())return false;
        PFN_xrGetOpenGLGraphicsRequirementsKHR requirements=nullptr;
        if(!check(xrGetInstanceProcAddr(instance,"xrGetOpenGLGraphicsRequirementsKHR",
               reinterpret_cast<PFN_xrVoidFunction*>(&requirements)),"GL requirements proc")||!requirements)return false;
        XrGraphicsRequirementsOpenGLKHR req{XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_KHR};
        if(!check(requirements(instance,system,&req),"GL requirements"))return false;
        int major=0,minor=0;
        const auto *v=reinterpret_cast<const char*>(glGetString(GL_VERSION));
        if(!v||std::sscanf(v,"%d.%d",&major,&minor)!=2)return false;
        const auto minimum=XR_MAKE_VERSION(XR_VERSION_MAJOR(req.minApiVersionSupported),XR_VERSION_MINOR(req.minApiVersionSupported),0);
        std::printf("DVR_GL: GL %s; minimum %u.%u\n",v,XR_VERSION_MAJOR(minimum),XR_VERSION_MINOR(minimum));
        if(XR_MAKE_VERSION(major,minor,0)<minimum)return false;
        XrGraphicsBindingOpenGLWin32KHR bind{XR_TYPE_GRAPHICS_BINDING_OPENGL_WIN32_KHR};
        bind.hDC=dc;bind.hGLRC=context;
        XrSessionCreateInfo sc{XR_TYPE_SESSION_CREATE_INFO};sc.next=&bind;sc.systemId=system;
        std::puts("DVR_GL: creating session");
        if(!check(xrCreateSession(instance,&sc,&session),"create GL session"))return false;
        std::puts("DVR_GL: session created");
        XrReferenceSpaceCreateInfo rs{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
        rs.referenceSpaceType=XR_REFERENCE_SPACE_TYPE_LOCAL;rs.poseInReferenceSpace.orientation.w=1;
        if(!check(xrCreateReferenceSpace(session,&rs,&local),"local space"))return false;
        rs.referenceSpaceType=XR_REFERENCE_SPACE_TYPE_VIEW;
        if(!check(xrCreateReferenceSpace(session,&rs,&head),"head space"))return false;
        uint32_t n=0;
        if(!check(xrEnumerateViewConfigurationViews(instance,system,XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,0,&n,nullptr),"view count")||n!=2)return false;
        std::array<XrViewConfigurationView,2> cfg{{{XR_TYPE_VIEW_CONFIGURATION_VIEW},{XR_TYPE_VIEW_CONFIGURATION_VIEW}}};
        if(!check(xrEnumerateViewConfigurationViews(instance,system,XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,2,&n,cfg.data()),"views")||n!=2)return false;
        if(!check(xrEnumerateEnvironmentBlendModes(instance,system,XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,0,&n,nullptr),"blend count"))return false;
        std::vector<XrEnvironmentBlendMode> modes(n);
        if(!check(xrEnumerateEnvironmentBlendModes(instance,system,XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,n,&n,modes.data()),"blend modes")||
           std::find(modes.begin(),modes.end(),XR_ENVIRONMENT_BLEND_MODE_OPAQUE)==modes.end())return false;
        if(!check(xrEnumerateSwapchainFormats(session,0,&n,nullptr),"format count"))return false;
        std::vector<int64_t> formats(n);
        if(!check(xrEnumerateSwapchainFormats(session,n,&n,formats.data()),"formats"))return false;
        int64_t format=0;
        for(auto preferred:{srgb8_alpha8,rgba8})if(std::find(formats.begin(),formats.end(),preferred)!=formats.end()){
            format=preferred;break;
        }
        if(!format)return false;
        srgb=format==srgb8_alpha8;
        for(unsigned i=0;i<2;++i){
            Eye &e=eyes[i];
            e.width=cfg[i].recommendedImageRectWidth;e.height=cfg[i].recommendedImageRectHeight;
            XrSwapchainCreateInfo sw{XR_TYPE_SWAPCHAIN_CREATE_INFO};
            sw.usageFlags=XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;sw.format=format;sw.sampleCount=1;
            sw.width=e.width;sw.height=e.height;sw.faceCount=1;sw.arraySize=1;sw.mipCount=1;
            if(!check(xrCreateSwapchain(session,&sw,&e.chain),"create swapchain"))return false;
            if(!check(xrEnumerateSwapchainImages(e.chain,0,&n,nullptr),"image count")||!n)return false;
            e.images.assign(n,{XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_KHR});
            if(!check(xrEnumerateSwapchainImages(e.chain,n,&n,reinterpret_cast<XrSwapchainImageBaseHeader*>(e.images.data())),"images"))return false;
            std::printf("DVR_GL: eye %u %ux%u / %u images / format 0x%llx\n",
                i,e.width,e.height,n,static_cast<unsigned long long>(format));
        }
        return true;
    }
    bool poll(){
        for(;;){
            XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
            XrResult r=xrPollEvent(instance,&ev);
            if(r==XR_EVENT_UNAVAILABLE)return true;
            if(!check(r,"poll events"))return false;
            if(ev.type==XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING){exiting=true;return true;}
            if(ev.type==XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING){
                auto &c=*reinterpret_cast<const XrEventDataReferenceSpaceChangePending*>(&ev);
                if(c.session==session&&c.referenceSpaceType==XR_REFERENCE_SPACE_TYPE_LOCAL)origin_change=c.changeTime;
            }
            if(ev.type!=XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED)continue;
            auto &c=*reinterpret_cast<const XrEventDataSessionStateChanged*>(&ev);
            if(c.session!=session)continue;
            state=c.state;std::printf("DVR_GL: state %d\n",int(state));
            if(state==XR_SESSION_STATE_READY&&!running){
                XrSessionBeginInfo b{XR_TYPE_SESSION_BEGIN_INFO};b.primaryViewConfigurationType=XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                if(!check(xrBeginSession(session,&b),"begin session"))return false;
                running=true;
            }else if(state==XR_SESSION_STATE_STOPPING&&running){
                if(!check(xrEndSession(session),"end session"))return false;
                running=false;
            }else if(state==XR_SESSION_STATE_EXITING||state==XR_SESSION_STATE_LOSS_PENDING){
                exiting=true;return true;
            }
        }
    }
    bool acquire(Eye &e){
        XrSwapchainImageAcquireInfo a{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        if(!check(xrAcquireSwapchainImage(e.chain,&a,&e.index),"acquire"))return false;
        e.acquired=true;
        XrSwapchainImageWaitInfo w{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};w.timeout=XR_INFINITE_DURATION;
        if(xrWaitSwapchainImage(e.chain,&w)!=XR_SUCCESS)return false;
        e.ready=true;
        return e.index<e.images.size();
    }
    int end(bool submit){
        if(!owner()||!begun)return -1;
        bool complete=submit;
        for(auto &e:eyes)complete=complete&&e.ready;
        if(eyes[0].ready||eyes[1].ready)glFlush();
        bool released=true;
        for(auto &e:eyes)if(e.acquired){
            if(!e.ready){released=false;continue;}
            XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
            if(!check(xrReleaseSwapchainImage(e.chain,&ri),"release"))released=false;
            else e.acquired=e.ready=false;
        }
        std::array<XrCompositionLayerProjectionView,2> pv{{{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW},{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}}};
        XrCompositionLayerProjection layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
        if(complete&&released){
            for(unsigned i=0;i<2;++i){
                pv[i].pose=views[i].pose;pv[i].fov=views[i].fov;
                pv[i].subImage.swapchain=eyes[i].chain;
                pv[i].subImage.imageRect.extent={int32_t(eyes[i].width),int32_t(eyes[i].height)};
            }
            layer.space=local;layer.viewCount=2;layer.views=pv.data();
        }
        const XrCompositionLayerBaseHeader *layers[]={reinterpret_cast<const XrCompositionLayerBaseHeader*>(&layer)};
        XrFrameEndInfo e{XR_TYPE_FRAME_END_INFO};e.displayTime=display;e.environmentBlendMode=XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        e.layerCount=complete&&released?1:0;e.layers=e.layerCount?layers:nullptr;
        begun=false;
        if(!check(xrEndFrame(session,&e),"end frame")||!released){fatal=true;return -1;}
        return complete?1:0;
    }
    int begin(const DvrGlPlacement &p,DvrGlFrame &out,const DvrGlSpatial *sp=nullptr,float (*hud)[2][16]=nullptr){
        if(!owner()||begun||fatal||exiting)return -1;
        if(!poll()){fatal=true;return -1;}
        if(exiting)return -1;
        if(!running)return 0;
        XrFrameWaitInfo w{XR_TYPE_FRAME_WAIT_INFO};
        XrFrameState fs{XR_TYPE_FRAME_STATE};
        if(!check(xrWaitFrame(session,&w,&fs),"wait frame")){fatal=true;return -1;}
        XrFrameBeginInfo b{XR_TYPE_FRAME_BEGIN_INFO};
        if(!check(xrBeginFrame(session,&b),"begin frame")){fatal=true;return -1;}
        display=fs.predictedDisplayTime;begun=true;
        if(!fs.shouldRender)return end(false);
        XrViewLocateInfo li{XR_TYPE_VIEW_LOCATE_INFO};li.viewConfigurationType=XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        li.displayTime=display;li.space=local;
        XrViewState vs{XR_TYPE_VIEW_STATE};uint32_t n=0;
        constexpr auto valid=XR_VIEW_STATE_ORIENTATION_VALID_BIT|XR_VIEW_STATE_POSITION_VALID_BIT;
        if(!check(xrLocateViews(session,&li,&vs,2,&n,views.data()),"locate eyes")||n!=2||(vs.viewStateFlags&valid)!=valid)return end(false);
        if(origin_change&&display>=origin_change){seated.request();origin_change=0;}
        if(seated.pending()){
            XrSpaceLocation h{XR_TYPE_SPACE_LOCATION};
            constexpr auto tracked=XR_SPACE_LOCATION_POSITION_VALID_BIT|XR_SPACE_LOCATION_ORIENTATION_VALID_BIT|
                XR_SPACE_LOCATION_POSITION_TRACKED_BIT|XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT;
            if(XR_SUCCEEDED(xrLocateSpace(head,local,display,&h))){
                auto &q=h.pose.orientation;auto &v=h.pose.position;
                seated.update({{v.x,v.y,v.z},{q.x,q.y,q.z,q.w}},(h.locationFlags&tracked)==tracked);
            }
        }
        if(!seated.initialized())return end(false);
        dvr_placement placement{{p.world_anchor[0],p.world_anchor[1],p.world_anchor[2]},
            {{p.stage_position[0],p.stage_position[1],p.stage_position[2]},
             {p.stage_orientation[0],p.stage_orientation[1],p.stage_orientation[2],p.stage_orientation[3]}},
             p.metres_per_world_unit};
        if(sp&&!albw_dvr::apply_world(*sp,placement))return end(false);
        auto &a=placement.stage_anchor;
        auto placed=seated.place({{a.position.x,a.position.y,a.position.z},{a.orientation.x,a.orientation.y,a.orientation.z,a.orientation.w}});
        a={{float(placed.position.x),float(placed.position.y),float(placed.position.z)},
           {float(placed.orientation.x),float(placed.orientation.y),float(placed.orientation.z),float(placed.orientation.w)}};
        dvr_eye eye[2]{};
        for(unsigned i=0;i<2;++i){
            auto &v=views[i];auto &q=v.pose.orientation;auto &t=v.pose.position;
            eye[i]={{{t.x,t.y,t.z},{q.x,q.y,q.z,q.w}},
                    {v.fov.angleLeft,v.fov.angleRight,v.fov.angleDown,v.fov.angleUp},i};
        }
        dvr_stereo_frame f{};
        if(dvr_build_frame(&placement,eye,p.near_metres,p.far_metres,DVR_GL_NEG_ONE_TO_ONE,uint64_t(display),&f)!=DVR_OK)return end(false);
        if(sp&&(!hud||!albw_dvr::hud_matrices(*sp,seated,eye,p.near_metres,p.far_metres,uint64_t(display),*hud)))return end(false);
        for(auto &e:eyes)if(!acquire(e)){end(false);fatal=true;return -1;}
        DvrGlFrame packet{};packet.abi=DVR_GL_ABI;packet.size=sizeof packet;
        packet.display_time_lo=uint32_t(display);packet.display_time_hi=uint32_t(uint64_t(display)>>32);
        for(unsigned i=0;i<2;++i){
            auto &e=eyes[i];auto &o=packet.eyes[i];
            o.texture=e.images[e.index].image;o.width=e.width;o.height=e.height;o.srgb=srgb;
            std::memcpy(o.world_to_eye,f.eyes[i].world_to_eye.m,sizeof o.world_to_eye);
            std::memcpy(o.projection,f.eyes[i].projection.m,sizeof o.projection);
        }
        out=packet;return 1;
    }
};
std::unique_ptr<Session> rt;
}
extern "C" int dvr_gl_xr_probe(void){Session test;return test.discover()?1:0;}
extern "C" int dvr_gl_xr_open(void){
    std::setvbuf(stdout,nullptr,_IONBF,0);
    if(rt)return 0;
    auto s=std::make_unique<Session>();
    if(!s->open())return 0;
    rt=std::move(s);return 1;
}
extern "C" int dvr_gl_xr_begin(const DvrGlPlacement *p,DvrGlFrame *f){
    if(!rt||!p||!f||p->abi!=DVR_GL_ABI||p->size!=sizeof *p||
       f->abi!=DVR_GL_ABI||f->size!=sizeof *f)return -1;
    return rt->begin(*p,*f);
}
extern "C" int dvr_gl_xr_begin_spatial(const DvrGlPlacement *p,const DvrGlSpatial *sp,DvrGlSpatialFrame *f){
    if(!rt||!p||!sp||!f||p->abi!=DVR_GL_ABI||p->size!=sizeof *p||
       f->world.abi!=DVR_GL_ABI||f->world.size!=sizeof f->world||!albw_dvr::valid(*sp))return -1;
    return rt->begin(*p,f->world,sp,&f->hud_raw_clip_to_eye_clip);
}
extern "C" int dvr_gl_xr_end(int submit){return rt?rt->end(submit!=0):-1;}
extern "C" void dvr_gl_xr_recenter(void){if(rt&&rt->owner())rt->seated.request();}
extern "C" void dvr_gl_xr_close(void){
    if(!rt||!rt->owner())return;
    if(rt->begun)rt->end(false);
    rt.reset();
}
extern "C" int dvr_gl_xr_rebase(const float source[16],const DvrGlEye *eye,float out[16]){
    if(!source||!eye||!out)return 0;
    dvr_mat4 a{},b{},r{};
    std::memcpy(a.m,source,sizeof a.m);
    for(unsigned c=0;c<4;++c)for(unsigned row=0;row<4;++row){
        double v=0;
        for(unsigned k=0;k<4;++k)v+=double(eye->projection[k*4+row])*eye->world_to_eye[c*4+k];
        b.m[c*4+row]=float(v);
    }
    if(dvr_clip_rebase(&a,&b,&r)!=DVR_OK)return 0;
    std::memcpy(out,r.m,sizeof r.m);return 1;
}
