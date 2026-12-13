/* Windows mixer settings are distinct from ALBW's native volume slider.
 * Gate the paused SDL stream until the saved Windows session level has been
 * restored. Subsequent slider changes are observed, not overridden.
 * No endpoint settings or other applications' sessions are modified. */
#pragma once
#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <stdbool.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>
typedef bool (__cdecl *DvrStreamGain)(void *,float);
static SRWLOCK dvr_mix_lock=SRWLOCK_INIT;
static void *dvr_mix_stream;
static DvrStreamGain dvr_mix_gain;
static HANDLE dvr_mix_worker;
static char dvr_mix_path[2048];
static int dvr_mix_loaded,dvr_mix_have,dvr_mix_gate,dvr_mix_warned;
static float dvr_mix_volume=1.f;
static BOOL dvr_mix_mute=FALSE;
static wchar_t dvr_mix_id[2048];
static void dvr_mix_load(void){
    if(dvr_mix_loaded)return;
    dvr_mix_loaded=1;
    const char *dir=getenv("ALBW_DATA_DIR");
    if(!dir||!*dir)return;
    int n=snprintf(dvr_mix_path,sizeof dvr_mix_path,"%s/dvr-windows-mixer.cfg",dir);
    if(n<1||n>=(int)sizeof dvr_mix_path){dvr_mix_path[0]=0;return;}
    FILE *f=fopen(dvr_mix_path,"r");
    if(f){
        unsigned v=0,m=0;
        if(fscanf(f,"volume_millionths %u mute %u",&v,&m)==2&&v<=1000000&&m<=1){
            dvr_mix_have=1;dvr_mix_volume=v/1000000.f;dvr_mix_mute=(BOOL)m;
        }
        fclose(f);
    }
}
static void dvr_mix_save(void){
    if(!dvr_mix_path[0])return;
    char tmp[2100];int n=snprintf(tmp,sizeof tmp,"%s.tmp.%lu",dvr_mix_path,(unsigned long)GetCurrentProcessId());
    if(n<1||n>=(int)sizeof tmp)return;
    FILE *f=fopen(tmp,"w");
    if(!f)return;
    fprintf(f,"volume_millionths %u mute %u\n",(unsigned)(dvr_mix_volume*1000000.f+.5f),(unsigned)!!dvr_mix_mute);
    int bad=ferror(f);
    if(fflush(f))bad=1;
    else if(_commit(_fileno(f)))bad=1;
    bad|=fclose(f);
    if(bad||!MoveFileExA(tmp,dvr_mix_path,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){
        DeleteFileA(tmp);fprintf(stderr,"DVR_MIXER: save failed\n");
    }
}
static int dvr_mix_scan(IMMDeviceEnumerator *en){
    IMMDeviceCollection *ds=NULL;
    if(FAILED(IMMDeviceEnumerator_EnumAudioEndpoints(en,eRender,DEVICE_STATE_ACTIVE,&ds)))return 0;
    UINT n=0;IMMDeviceCollection_GetCount(ds,&n);
    int found=0;
    for(UINT i=0;i<n&&!found;i++){
        IMMDevice *d=NULL;IAudioSessionManager2 *sm=NULL;IAudioSessionEnumerator *se=NULL;
        if(FAILED(IMMDeviceCollection_Item(ds,i,&d)))continue;
        if(SUCCEEDED(IMMDevice_Activate(d,&IID_IAudioSessionManager2,CLSCTX_ALL,NULL,(void**)&sm))&&
           SUCCEEDED(IAudioSessionManager2_GetSessionEnumerator(sm,&se))){
            int count=0;IAudioSessionEnumerator_GetCount(se,&count);
            for(int j=0;j<count&&!found;j++){
                IAudioSessionControl *ctl=NULL;IAudioSessionControl2 *c2=NULL;ISimpleAudioVolume *v=NULL;
                LPWSTR id=NULL;DWORD pid=0;AudioSessionState state=AudioSessionStateInactive;
                if(SUCCEEDED(IAudioSessionEnumerator_GetSession(se,j,&ctl))&&
                   SUCCEEDED(IAudioSessionControl_QueryInterface(ctl,&IID_IAudioSessionControl2,(void**)&c2))&&
                   SUCCEEDED(IAudioSessionControl2_GetProcessId(c2,&pid))&&pid==GetCurrentProcessId()&&
                   SUCCEEDED(IAudioSessionControl_GetState(ctl,&state))&&state==AudioSessionStateActive&&
                   SUCCEEDED(IAudioSessionControl2_GetSessionInstanceIdentifier(c2,&id))&&id&&wcslen(id)<2048&&
                   SUCCEEDED(IAudioSessionControl_QueryInterface(ctl,&IID_ISimpleAudioVolume,(void**)&v))){
                    float level=-1;BOOL mute=FALSE;
                    int fresh=wcscmp(dvr_mix_id,id)!=0;
                    int ok=1;
                    if(fresh&&dvr_mix_have){
                        ok=SUCCEEDED(ISimpleAudioVolume_SetMasterVolume(v,dvr_mix_volume,NULL))&&
                           SUCCEEDED(ISimpleAudioVolume_SetMute(v,dvr_mix_mute,NULL));
                    }
                    ok=ok&&SUCCEEDED(ISimpleAudioVolume_GetMasterVolume(v,&level))&&
                        SUCCEEDED(ISimpleAudioVolume_GetMute(v,&mute))&&isfinite(level)&&level>=0&&level<=1;
                    if(ok&&fresh&&dvr_mix_have)
                        ok=fabsf(level-dvr_mix_volume)<.0001f&&!!mute==!!dvr_mix_mute;
                    if(ok){
                        if(fresh){
                            wcscpy(dvr_mix_id,id);
                            fprintf(stderr,"DVR_MIXER: session %s volume=%.6f mute=%d\n",dvr_mix_have?"restored":"observed",level,(int)!!mute);
                        }
                        if(!dvr_mix_have||fabsf(level-dvr_mix_volume)>.0000005f||!!mute!=!!dvr_mix_mute){
                            dvr_mix_have=1;dvr_mix_volume=level;dvr_mix_mute=mute;dvr_mix_save();
                        }
                        if(dvr_mix_gate&&dvr_mix_gain(dvr_mix_stream,1.f)){
                            dvr_mix_gate=0;
                            fprintf(stderr,"DVR_MIXER: startup gate released; stream gain=1.000\n");
                        }
                        found=1;
                    }
                }
                if(v)ISimpleAudioVolume_Release(v);
                if(id)CoTaskMemFree(id);
                if(c2)IAudioSessionControl2_Release(c2);
                if(ctl)IAudioSessionControl_Release(ctl);
            }
        }
        if(se)IAudioSessionEnumerator_Release(se);
        if(sm)IAudioSessionManager2_Release(sm);
        IMMDevice_Release(d);
    }
    IMMDeviceCollection_Release(ds);
    return found;
}
static DWORD WINAPI dvr_mix_thread(void *unused){
    (void)unused;
    HRESULT hr=CoInitializeEx(NULL,COINIT_MULTITHREADED);
    if(FAILED(hr)){fprintf(stderr,"DVR_MIXER: COM init failed %#lx\n",(unsigned long)hr);return 1;}
    IMMDeviceEnumerator *en=NULL;
    hr=CoCreateInstance(&CLSID_MMDeviceEnumerator,NULL,CLSCTX_ALL,&IID_IMMDeviceEnumerator,(void**)&en);
    if(FAILED(hr)){fprintf(stderr,"DVR_MIXER: enumeration failed %#lx\n",(unsigned long)hr);CoUninitialize();return 1;}
    unsigned misses=0;
    for(;;){
        AcquireSRWLockExclusive(&dvr_mix_lock);
        if(dvr_mix_stream){
            if(dvr_mix_scan(en))misses=0;
            else if(dvr_mix_gate&&++misses>=50&&!dvr_mix_warned){
                dvr_mix_warned=1;
                fprintf(stderr,"DVR_MIXER: awaiting own active session; startup remains silent\n");
            }
        }else misses=0;
        int gate=dvr_mix_gate;
        ReleaseSRWLockExclusive(&dvr_mix_lock);
        Sleep(gate?100:400);
    }
}
static int dvr_mix_attach(void *stream,DvrStreamGain gain){
    if(!stream||!getenv("ALBW_DVR_RING_PID"))return 1;
    AcquireSRWLockExclusive(&dvr_mix_lock);
    dvr_mix_load();
    int ok=1;
    if(dvr_mix_path[0]){
        dvr_mix_stream=stream;dvr_mix_gain=gain;dvr_mix_id[0]=0;dvr_mix_warned=0;
        dvr_mix_gate=dvr_mix_have;
        if(!gain||(dvr_mix_gate&&!gain(stream,0.f)))ok=0;
        if(ok&&!dvr_mix_worker){
            dvr_mix_worker=CreateThread(NULL,0,dvr_mix_thread,NULL,0,NULL);
            if(!dvr_mix_worker)ok=0;
        }
        if(!ok){dvr_mix_stream=NULL;dvr_mix_gate=0;}
    }
    ReleaseSRWLockExclusive(&dvr_mix_lock);
    return ok;
}
static void dvr_mix_detach(void *stream){
    AcquireSRWLockExclusive(&dvr_mix_lock);
    if(dvr_mix_stream==stream){
        /* Sample once more before the session ceases to be active. */
        HRESULT hr=CoInitializeEx(NULL,COINIT_MULTITHREADED);
        if(SUCCEEDED(hr)||hr==RPC_E_CHANGED_MODE){
            IMMDeviceEnumerator *en=NULL;
            if(SUCCEEDED(CoCreateInstance(&CLSID_MMDeviceEnumerator,NULL,CLSCTX_ALL,&IID_IMMDeviceEnumerator,(void**)&en))){
                dvr_mix_scan(en);IMMDeviceEnumerator_Release(en);
            }
            if(SUCCEEDED(hr))CoUninitialize();
        }
        dvr_mix_stream=NULL;dvr_mix_gate=0;dvr_mix_id[0]=0;
    }
    ReleaseSRWLockExclusive(&dvr_mix_lock);
}
