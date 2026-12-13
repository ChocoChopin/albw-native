/* Fixed-width stereo exchange wire ABI, independent of graphics handles.
   Shared state is accessed ONLY by the platform's atomic operations.
   Matrices are column-major, world->eye->clip, RH Y-up, depth [0,1].
   Native adapter converts its clip and framebuffer conventions. */
#ifndef DVR_FRAME_WIRE_H
#define DVR_FRAME_WIRE_H
#include <stdint.h>
#ifndef DVR_WIRE_VERSION
#define DVR_WIRE_VERSION 3u
#endif
#define DVR_WIRE_SLOTS 3u
#define DVR_WIRE_PLANES 3u
enum DvrWireState {
    DVR_SLOT_FREE=0, DVR_SLOT_REQUESTED=1, DVR_SLOT_RENDERING=2,
    DVR_SLOT_READY=3, DVR_SLOT_CONSUMING=4, DVR_SLOT_FAULT=5
};
enum { DVR_PAIR_COMPLETE=1u, DVR_HUD_VALID=2u, DVR_PANEL_BOTTOM=4u };
typedef struct {
    uint32_t epoch, serial, time_lo, time_hi;
} DvrWireTicket;
typedef struct {
    DvrWireTicket ticket;
    /* Projection and view are separate to retain the physical pose and
       depth conventions. The HUD is an independently projected plane. */
    float view[2][16], projection[2][16], hud_clip[2][16];
    float eye_pose[2][7], fov[2][4];
} DvrWireRequest;
typedef struct {
    DvrWireTicket ticket;
    uint32_t scene_lo, scene_hi, flags, reserved;
} DvrWireResult;
typedef struct {
    uint32_t state;
    DvrWireRequest request;
    DvrWireResult result;
} DvrWireSlot;
static inline int dvr_ticket_equal(const DvrWireTicket *a,const DvrWireTicket *b) {
    return a->epoch==b->epoch && a->serial==b->serial &&
           a->time_lo==b->time_lo && a->time_hi==b->time_hi;
}
static inline int dvr_wire_complete(const DvrWireRequest *q,const DvrWireResult *r) {
    return dvr_ticket_equal(&q->ticket,&r->ticket) &&
           (r->flags&DVR_PAIR_COMPLETE)!=0 && !(r->flags&~7u) &&
           (!(r->flags&DVR_PANEL_BOTTOM) || (r->flags&DVR_HUD_VALID)) && r->reserved==0;
}
#ifdef __cplusplus
static_assert(sizeof(DvrWireTicket)==16,"ticket ABI");
static_assert(sizeof(DvrWireRequest)==488,"request ABI");
static_assert(sizeof(DvrWireResult)==32,"result ABI");
static_assert(sizeof(DvrWireSlot)==524,"slot ABI");
#else
_Static_assert(sizeof(DvrWireTicket)==16,"ticket ABI");
_Static_assert(sizeof(DvrWireRequest)==488,"request ABI");
_Static_assert(sizeof(DvrWireResult)==32,"result ABI");
_Static_assert(sizeof(DvrWireSlot)==524,"slot ABI");
#endif
#endif
