/* Read only the native camera producer's live fields. The caller supplies
 * the same checked guest-memory accessor used by the route player probe.
 * No virtual methods are invoked and no camera/gameplay state is changed. */
#ifndef ALBW_DVR_CAMERA_CONTEXT_H
#define ALBW_DVR_CAMERA_CONTEXT_H
#include "../render/dvr_camera.h"

typedef const uint8_t *(*DvrCameraGuestRead)(uint32_t,size_t);

static inline uint32_t dvr_camera_word(const uint8_t *p,size_t offset){
    uint32_t v;
    memcpy(&v,p+offset,sizeof v);
    return v;
}

static inline int dvr_camera_context(DvrCameraGuestRead read,uint32_t player_data,
                                    uint32_t camera_mgr,uint32_t follow_vtable,
                                    DvrDialogueCamera *out){
    memset(out,0,sizeof *out);
    if(!player_data || !camera_mgr || !follow_vtable) return 0;
    const uint8_t *p=read(player_data,0x20),*m=read(camera_mgr,0x1c);
    if(!p || !m) return 0;
    uint32_t ctrl=dvr_camera_word(m,0x18);
    const uint8_t *c=read(ctrl,0x1cc),*a=read(dvr_camera_word(p,0x14),0x44);
    if(!c || !a || !ctrl) return 0;
    int16_t action;
    memcpy(&action,a+0x42,sizeof action);
    if(action<0 || action>=178) return 0;
    uint32_t stack=dvr_camera_word(c,0x1c8);
    const uint8_t *s=read(stack,0xe38);
    if(!s || !stack) return 0;
    /* 001E8DA8: five embedded 0x2d0 slots at stack+0x14.
     * 001E81A8 pushes the follow camera (00351964); 001E804C pushes
     * authored retarget cameras (002E1A5C); 001E8660 pops/reselects. */
    uint32_t ring=dvr_camera_word(s,0xe24),cap=dvr_camera_word(s,0xe28);
    uint32_t head=dvr_camera_word(s,0xe2c),count=dvr_camera_word(s,0xe30);
    uint32_t active=dvr_camera_word(s,0xe34);
    if((uint64_t)stack+0xe38u>UINT32_MAX || ring!=stack+0x14u ||
       cap!=5 || head>=cap || !count || count>cap ||
       active!=ring+((head+count-1)%cap)*0x2d0u) return 0;
    uint32_t follow=ring+head*0x2d0u;
    const uint8_t *f=read(follow,0x21),*v=read(active,8);
    /* 0034DF14 reads +8 as pitch (00351964's normal follow subtype),
     * +0x20 distinguishes wall/fixed modes. 00115154 uses a 32-bit turn. */
    if(!f || !v || dvr_camera_word(f,0)!=follow_vtable || f[0x20]) return 0;
    int32_t angle;
    memcpy(&angle,f+8,sizeof angle);
    float elevation=(float)((double)angle*(6.2831853071795864769/4294967296.0));
    if(elevation<=.01f || elevation>=1.5607963f) return 0;
    int32_t blend;
    memcpy(&blend,c+0x10c,sizeof blend);
    *out=(DvrDialogueCamera){ctrl,dvr_camera_word(f,4),dvr_camera_word(v,4),
                             elevation,action,follow==active,blend>=0};
    return 1;
}
#endif
