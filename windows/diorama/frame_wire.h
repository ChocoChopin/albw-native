/* Fixed-width stereo exchange wire ABI, independent of graphics handles.
   Shared state is accessed ONLY by the platform's atomic operations.
   Matrices are column-major, world->eye->clip, RH Y-up, depth [0,1].
   Native adapter converts its clip and framebuffer conventions. */
#ifndef DVR_FRAME_WIRE_H
#define DVR_FRAME_WIRE_H
#include <stdint.h>
#ifndef DVR_WIRE_VERSION
#define DVR_WIRE_VERSION 5u
#endif
#define DVR_WIRE_SLOTS 3u
#define DVR_WIRE_PLANES 3u
enum DvrWireState {
    DVR_SLOT_FREE=0, DVR_SLOT_REQUESTED=1, DVR_SLOT_RENDERING=2,
    DVR_SLOT_READY=3, DVR_SLOT_CONSUMING=4, DVR_SLOT_FAULT=5
};
enum { DVR_PAIR_COMPLETE=1u, DVR_HUD_VALID=2u, DVR_PANEL_BOTTOM=4u };
enum { DVR_FEATURE_INDEPENDENT=1u };
typedef struct {
    uint32_t epoch, serial, time_lo, time_hi;
} DvrWireTicket;
typedef struct {
    DvrWireTicket ticket;
    /* Projection and view are separate to retain the physical pose and
       depth conventions. The HUD is an independently projected plane. */
    float view[2][16], projection[2][16], hud_clip[2][16];
    float eye_pose[2][7], fov[2][4];
#if DVR_WIRE_VERSION >= 4u
    uint32_t display_qpc_lo,display_qpc_hi,qpc_hz_lo,qpc_hz_hi,period_qpc_lo,period_qpc_hi;
#endif
#if DVR_WIRE_VERSION >= 5u
    uint32_t features,pose_qpc_lo,pose_qpc_hi,world_qpc_lo,world_qpc_hi;
#endif
} DvrWireRequest;
/* Sample time and rendered pose are independent of publication order.
   Fixed-width words keep the 32-bit GL / 64-bit Vulkan ABI identical. */
enum { DVR_SAMPLE_UNKNOWN=0,DVR_SAMPLE_NATIVE=1,DVR_SAMPLE_INTERPOLATED=2,DVR_SAMPLE_FALLBACK=3,DVR_SAMPLE_HELD_WORLD=4 };
typedef struct {
    uint32_t prev_tick,curr_tick,alpha_q16,mode;
    int32_t area;
    DvrWireTicket pose;
#if DVR_WIRE_VERSION >= 5u
    uint32_t world_epoch_lo,world_epoch_hi,sample_qpc_lo,sample_qpc_hi;
    uint32_t render_begin_qpc_lo,render_begin_qpc_hi,render_end_qpc_lo,render_end_qpc_hi;
    uint32_t gpu_ready_qpc_lo,gpu_ready_qpc_hi,draws,optical_draws;
#endif
} DvrWireSample;
typedef struct {
    DvrWireTicket ticket;
    uint32_t scene_lo, scene_hi, flags, reserved;
#if DVR_WIRE_VERSION >= 4u
    DvrWireSample sample;
#endif
} DvrWireResult;
typedef struct {
    uint32_t state;
    DvrWireRequest request;
    DvrWireResult result;
} DvrWireSlot;
typedef struct {
    uint32_t memory_handle,bytes_lo,bytes_hi,width,height;
} DvrWirePlane;
typedef struct {
    DvrWirePlane planes[DVR_WIRE_PLANES];
    uint32_t ready_handle,done_handle;
} DvrWireSlotResource;
/* Shared by the host, GL transport and Windows reserved-child loader.
   The loader must never maintain a separate protocol/size constant. */
typedef struct {
    uint32_t abi,size,epoch,producer_pid,consumer_pid,stop;
    uint8_t device_uuid[16],driver_uuid[16];
    DvrWireSlotResource resources[DVR_WIRE_SLOTS];
    DvrWireSlot slots[DVR_WIRE_SLOTS];
#if DVR_WIRE_VERSION >= 3u
    uint32_t panel_control,recenter_serial;
#endif
#if DVR_WIRE_VERSION >= 5u
    uint32_t requested_features,active_features;
#endif
} DvrWireMapping;
static inline uint64_t dvr_wire_u64(uint32_t lo,uint32_t hi){return ((uint64_t)hi<<32)|lo;}
static inline int dvr_wire_child_registration_valid(const DvrWireMapping *m,uint32_t host,uint32_t parent) {
    return m && host && parent && m->abi==DVR_WIRE_VERSION &&
           m->size==sizeof(DvrWireMapping) && m->epoch &&
           m->consumer_pid==host && m->producer_pid==parent && !m->stop;
}
static inline int dvr_ticket_equal(const DvrWireTicket *a,const DvrWireTicket *b) {
    return a->epoch==b->epoch && a->serial==b->serial &&
           a->time_lo==b->time_lo && a->time_hi==b->time_hi;
}
static inline int dvr_sample_valid(const DvrWireSample *s,const DvrWireTicket *t) {
    if(!s||!dvr_ticket_equal(&s->pose,t)||s->area<0||!s->curr_tick)return 0;
    if(s->mode==DVR_SAMPLE_NATIVE||s->mode==DVR_SAMPLE_FALLBACK
#if DVR_WIRE_VERSION >= 5u
       ||(s->mode==DVR_SAMPLE_HELD_WORLD&&s->prev_tick==s->curr_tick)
#endif
       )
        return s->prev_tick==s->curr_tick&&s->alpha_q16==65536u;
    if(s->mode==DVR_SAMPLE_INTERPOLATED
#if DVR_WIRE_VERSION >= 5u
       ||s->mode==DVR_SAMPLE_HELD_WORLD
#endif
       )
        return s->prev_tick&&s->curr_tick>s->prev_tick&&s->curr_tick-s->prev_tick==1&&s->alpha_q16>0&&s->alpha_q16<65536u;
    return 0;
}
static inline uint64_t dvr_sample_time(const DvrWireSample *s) {
    return s->prev_tick!=s->curr_tick?((uint64_t)s->prev_tick<<16)+s->alpha_q16:(uint64_t)s->curr_tick<<16;
}
#if DVR_WIRE_VERSION >= 5u
static inline int dvr_independent_sample_valid(const DvrWireRequest *q,const DvrWireSample *s){
    uint64_t locate=dvr_wire_u64(q->pose_qpc_lo,q->pose_qpc_hi);
    uint64_t begin=dvr_wire_u64(s->render_begin_qpc_lo,s->render_begin_qpc_hi);
    uint64_t end=dvr_wire_u64(s->render_end_qpc_lo,s->render_end_qpc_hi);
    uint64_t ready=dvr_wire_u64(s->gpu_ready_qpc_lo,s->gpu_ready_qpc_hi);
    return q->features==DVR_FEATURE_INDEPENDENT&&dvr_sample_valid(s,&q->ticket)&&
        s->mode!=DVR_SAMPLE_FALLBACK&&dvr_wire_u64(s->world_epoch_lo,s->world_epoch_hi)&&
        dvr_wire_u64(s->sample_qpc_lo,s->sample_qpc_hi)&&dvr_wire_u64(q->world_qpc_lo,q->world_qpc_hi)&&
        dvr_wire_u64(q->qpc_hz_lo,q->qpc_hz_hi)&&locate&&begin>=locate&&end>=begin&&ready>=end&&
        s->optical_draws>=2&&s->draws>=s->optical_draws;
}
#endif
static inline int dvr_wire_complete(const DvrWireRequest *q,const DvrWireResult *r) {
    return dvr_ticket_equal(&q->ticket,&r->ticket) &&
           (r->flags&DVR_PAIR_COMPLETE)!=0 && !(r->flags&~7u) &&
           (!(r->flags&DVR_PANEL_BOTTOM) || (r->flags&DVR_HUD_VALID)) && r->reserved==0
#if DVR_WIRE_VERSION >= 4u
           && (r->sample.mode==DVR_SAMPLE_UNKNOWN || dvr_sample_valid(&r->sample,&q->ticket))
#endif
#if DVR_WIRE_VERSION >= 5u
           && (!q->features || dvr_independent_sample_valid(q,&r->sample))
#endif
           ;
}
#ifdef __cplusplus
static_assert(sizeof(DvrWireTicket)==16,"ticket ABI");
static_assert(sizeof(DvrWireRequest)==(DVR_WIRE_VERSION>=5u?532:DVR_WIRE_VERSION>=4u?512:488),"request ABI");
static_assert(sizeof(DvrWireSample)==(DVR_WIRE_VERSION>=5u?84:36),"sample ABI");
static_assert(sizeof(DvrWireResult)==(DVR_WIRE_VERSION>=5u?116:DVR_WIRE_VERSION>=4u?68:32),"result ABI");
static_assert(sizeof(DvrWireSlot)==(DVR_WIRE_VERSION>=5u?652:DVR_WIRE_VERSION>=4u?584:524),"slot ABI");
static_assert(sizeof(DvrWirePlane)==20,"plane ABI");
static_assert(sizeof(DvrWireSlotResource)==68,"resource ABI");
static_assert(sizeof(DvrWireMapping)==(DVR_WIRE_VERSION>=5u?2232:DVR_WIRE_VERSION>=4u?2020:(DVR_WIRE_VERSION>=3u?1840:1832)),"mapping ABI");
#else
_Static_assert(sizeof(DvrWireTicket)==16,"ticket ABI");
_Static_assert(sizeof(DvrWireRequest)==(DVR_WIRE_VERSION>=5u?532:DVR_WIRE_VERSION>=4u?512:488),"request ABI");
_Static_assert(sizeof(DvrWireSample)==(DVR_WIRE_VERSION>=5u?84:36),"sample ABI");
_Static_assert(sizeof(DvrWireResult)==(DVR_WIRE_VERSION>=5u?116:DVR_WIRE_VERSION>=4u?68:32),"result ABI");
_Static_assert(sizeof(DvrWireSlot)==(DVR_WIRE_VERSION>=5u?652:DVR_WIRE_VERSION>=4u?584:524),"slot ABI");
_Static_assert(sizeof(DvrWirePlane)==20,"plane ABI");
_Static_assert(sizeof(DvrWireSlotResource)==68,"resource ABI");
_Static_assert(sizeof(DvrWireMapping)==(DVR_WIRE_VERSION>=5u?2232:DVR_WIRE_VERSION>=4u?2020:(DVR_WIRE_VERSION>=3u?1840:1832)),"mapping ABI");
#endif
#endif
