/* compilefix: asm-verified rewrite taken from native/route/alt/func_001312BC.c (route scout), preferred over
 * the compile-fixed Ghidra text this folder had (see README.md). */
/* USA 001312BC (EU 001312BC): TaskRender per-frame scene/camera update (called by the
 * TaskRender calc 0014B610 every frame): updates the 2x3 render-view objects at this+0x28D0
 * (vt+0x10, and vt+0x14 with their partner unless this+0x2C1F bit 0), builds the two eye/view
 * matrices from the main camera (vt+0x18 / vt+0x20, 0011558C), offsets them along their z axis
 * by this+0x29F4 (the stereo/parallax distance) and sets up the two views (003FB1D0) at
 * this+0x28F0 and this+0x296C, then either (param_2 or this+0x2C1F bit 1) hands the camera to
 * 0016AAAC and returns, or: computes the camera speed from the look-at point (30 units ahead,
 * this+0x29E8 history) into the 3D-depth factor this+0x29F4, runs the frustum test 00232D34,
 * walks the model list (PtrArray at this+0x5C, erasing dead entries into the free list +0x68)
 * submitting every visible model (004CEF4C, shadow/occlusion registration 002330A4 / 002333F4
 * or 002331F0 / 00233450, 004D033C draw), collects the draw-list nodes (this+0x288C list) into
 * the array at this+0x1870 under the lock this+0x2BC8, builds the projection matrix of the
 * render manager (*data_0070BB18)+0x50 from the camera's fovy (data_0070B960+0x1C) and
 * near/far, then 0016AAAC, 00503F50, and tail-calls 002709CC.
 * Route: TaskRender calc, every frame from the first rendered frame on (title screen included).
 * Bug: the converted Ghidra source did not compile (float/pointer confusions in the stack
 * temporaries), so the link has a tripwire stub: the first TaskRender calc stops the boot.
 * Also restored: the r2 argument of 002330A4 / 002333F4 / 002331F0 / 00233450 (= model+0x13C,
 * the value just tested >= 0; live-in of all four callees).  004D033C reads s2 which the ARM
 * leaves as dead scratch here (passed 0).
 * Verified instruction by instruction against EU 001312BC..00132194: the stack frame is kept at
 * the ARM sp offsets (matrices sp+8/sp+0x98 resp. sp+0x10/sp+0x40, 00115D70 results at
 * sp+0x54 / sp+0x94), the signed bit compare `cmp r2, #0x3F000000; movgt r0, #0` of the speed,
 * `bls` / `vmovge; bge` NaN behaviour of the speed curve (13 * (v - 0.12) / 0.38 + 2, clamps 2
 * and 15), the four list-walk variants (frustum flag x r8; the two "not visible" variants call
 * 004CEF4C and ignore its result), `ldrhi` unsigned element reads, the one-shot free-list push
 * before PtrArray::erase 0048C320(arr, i, 1) without i++, signed `bge` capacity test of the
 * collected nodes, vdiv order of the projection (tan = s/c; 1/tan; /1.6667).
 * Confidence: high (flow), medium (role names). */
#pragma STDC FP_CONTRACT OFF
#include "../route/route.h"
float albw_ws_factor(void);   /* render.c: widescreen factor (1 = off) */
float albw_view_zoom(void);   /* platform.c: zoom out (1 = off) */
#include "../render/dvr_visibility.h"
#include "../runtime/dvr_terrain_draw_trace.h"
#include "../runtime/dvr_indoor_actor_view.h"
#include "../runtime/dvr_visual_trace.h"
#include "dvr_indoor_world_view.h"
int albw_dvr_draw_visibility(void *packet,const float *left,const float *right,void *optical);
extern int albw_neighbour_draw_candidate(uint32_t,const void*) __attribute__((weak));
extern void albw_neighbour_begin_submission(const void *,int,int) __attribute__((weak));
extern void albw_neighbour_note_native_submission(uint32_t,int) __attribute__((weak));
extern void albw_neighbour_note_native_submission_optical(uint32_t,int,int) __attribute__((weak));
extern void albw_neighbour_finish_native_submission(void) __attribute__((weak));
extern void albw_neighbour_note_resident_submission(uint32_t,int) __attribute__((weak));
extern void albw_neighbour_trace_draw_submission(uint32_t,const void *,int,int,const DvrTerrainSubmitDecision *) __attribute__((weak));
extern void albw_neighbour_detached_prepare(const void *) __attribute__((weak));
extern unsigned albw_neighbour_detached_count(void) __attribute__((weak));
extern uint32_t albw_neighbour_detached_at(unsigned,const void *) __attribute__((weak));
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

extern uint32_t data_00712468[], data_0070BB18[], data_007A9248[], data_0070B928[],
    data_0070B960[], data_0070B9E8[], data_0070BB80[];
int *func_0057D5C4(int *p);
void func_0011558C(float *out, float *in);
void func_003FB1D0(float *p1, int p2, int p3, float *p4, float *p5, float f0, float f1);
int func_00115D70(float *out, float *v, float s);
int func_00115CA8(float *out, float *m, float *v);
uint64_t func_00232D34(int p1, uint32_t *p2, int p3);
int func_0010C0B8(int p);
int func_0010EEE0(int p);
int func_0048C320(int *arr, int idx, int n);
uint8_t func_004CEF4C(int *p, int a);
int func_002330A4(int a, int b, uint32_t c);
int func_002333F4(int a, int b, uint32_t c);
int func_002331F0(int a, int b, uint32_t c);
void func_00233450(int a, int b, uint32_t c);
int func_004D033C(int p1, float *p2, float *p3, int p4, float f0, float f1, float f2);
void func_00233828(int p);
int func_003E183C(float *out_s, float *out_c, float a);
void func_0016AAAC(int p1, uint32_t p2, uint32_t p3);
int func_00503F50(int p);
int func_002709CC(int p);

#define F32(off) RF(sp, off, float)
#define U32(off) RF(sp, off, uint32_t)

typedef int (*vfn_i)(char *, int);
typedef void (*vfn_v)(char *);
typedef void (*vfn_vw)(char *, uint32_t);

static void update_views(char *sb)
{
    char *sl = sb + 0x28D0;
    for (int r6 = 0; r6 < 2; r6++) {
        uint32_t *e = (uint32_t *)(sl + r6 * 12);
        char *o = GPTR_TO(char, e[0]);
        RVFN(vfn_v, o, 0x10)(o);
        if ((RF(sb, 0x2C1F, uint8_t) & 1) == 0) {
            o = GPTR_TO(char, e[0]);
            RVFN(vfn_vw, o, 0x14)(o, e[1]);
        }
        o = GPTR_TO(char, e[1]);
        RVFN(vfn_v, o, 0x10)(o);
        o = GPTR_TO(char, e[2]);
        RVFN(vfn_v, o, 0x10)(o);
    }
}

static char *cam_get(char *cam, int which)          /* vt+0x18 */
{
    return GPTR_TO(char, RVFN(vfn_i, cam, 0x18)(cam, which));
}

static int cam_view(char *cam, int which)           /* 0057D5C4(vt+0x20(i)) */
{
    return (int)GPTR_OF(func_0057D5C4(GPTR_TO(int, RVFN(vfn_i, cam, 0x20)(cam, which))));
}

/* translation column += z column * k  (matrix at sp+m) */
static void push_along_z(char *sp, int m, int tmp_in, int tmp_out, float k)
{
    U32(tmp_in) = U32(m + 8);
    U32(tmp_in + 4) = U32(m + 0x18);
    U32(tmp_in + 8) = U32(m + 0x28);
    func_00115D70((float *)(sp + tmp_out), (float *)(sp + tmp_in), k);
    F32(m + 0xC) = F32(m + 0xC) + F32(tmp_out);
    F32(m + 0x1C) = F32(m + 0x1C) + F32(tmp_out + 4);
    F32(m + 0x2C) = F32(m + 0x2C) + F32(tmp_out + 8);
}

static void model_erase(char *sb, int32_t i)
{
    extern void interp_model_retire(uint32_t node);
    char *arr = sb + 0x5C;
    int32_t ip = i + 1;
    if (RF(arr, 0, int32_t) >= ip) {
        int32_t j = i;
        do {
            uint32_t node = GPTR_TO(uint32_t, RF(arr, 8, uint32_t))[j];
            j++;
            interp_model_retire(node);
            RF(GPTR_TO(char, node), 0, uint32_t) = RF(arr, 0xC, uint32_t); /* vldr/vstr: bit copy */
            RF(arr, 0xC, uint32_t) = node;
        } while (ip > j);
    }
    func_0048C320((int *)arr, i, 1);
}

enum { DVR_DRAW_QUEUE_MAX=4096 };
static uint32_t dvr_draw_nodes[DVR_DRAW_QUEUE_MAX];
static uint32_t dvr_draw_owner,dvr_draw_original;
static int dvr_draw_original_cap;
extern int albw_neighbour_full_course_active(void) __attribute__((weak));
static void prepare_draw_queue(char *sb)
{
    char *r6 = sb + 0x1870;
    int full=albw_neighbour_full_course_active&&albw_neighbour_full_course_active();
    uint32_t own=GPTR_OF(sb),side=GPTR_OF(dvr_draw_nodes),ptr=RF(r6,8,uint32_t);
    int cap=RF(r6,4,int32_t);
    /* The stock PtrArray is embedded in TaskRender, and draw consumers
     * follow its data pointer (00130334). No overwrite past its storage.
     * Keep one fixed guest-addressable sidecar and restore stock header
     * when leaving full-course mode. Select storage BEFORE submit_models:
     * 0012F880 appends through this header during model submission.
     * Redirecting afterward loses the already-submitted entries. */
    if(ptr==side&&own==dvr_draw_owner&&!full){
        RF(r6,8,uint32_t)=dvr_draw_original;
        RF(r6,4,int32_t)=dvr_draw_original_cap;
    }else if(full&&cap==512&&ptr>=own+0x187c&&ptr+512*4<=own+0x207c){
        dvr_draw_owner=own;dvr_draw_original=ptr;dvr_draw_original_cap=cap;
        RF(r6,8,uint32_t)=side;RF(r6,4,int32_t)=DVR_DRAW_QUEUE_MAX;
        fprintf(stderr,"DVR_DRAW_QUEUE: expanded embedded 512 -> %d owner=%08x\n",DVR_DRAW_QUEUE_MAX,own);
    }
}

static void collect_nodes(char *sb)
{
    char *r6 = sb + 0x1870;
    char *head = sb + 0x288C;
    char *n = RP(sb, 0x2890);
    unsigned dropped=0;
    while (n != head) {
        int32_t cnt = RF(r6, 0, int32_t), cap = RF(r6, 4, int32_t);
        uint32_t v = RF(n, 8, uint32_t);
        if (cnt < cap) {
            GPTR_TO(uint32_t, RF(r6, 8, uint32_t))[cnt] = v;
            RF(r6, 0, int32_t) = RF(r6, 0, int32_t) + 1;
        }else dropped++;
        n = RP(n, 4);
    }
    extern long g_plat_frames;
    static unsigned last_dropped;
    if(dropped!=last_dropped||g_plat_frames%600==0)
        fprintf(stderr,"DVR_DRAW_CAPACITY: f=%ld model_count=%d model_cap=%d nodes=%d capacity=%d dropped=%u\n",
            g_plat_frames,RF(sb,0x5C,int32_t),RF(sb,0x60,int32_t),RF(r6,0,int32_t),RF(r6,4,int32_t),dropped);
    last_dropped=dropped;
}

/* Actor-owned draw selection must not depend on the authored camera's
 * delayed room/mesh visibility caches. 004CEF4C still establishes native
 * model eligibility, including live actor ownership, enable and scale;
 * only its render-frustum result is replaced. 001710CC is called solely
 * by 004D033C during this same submission, so scope the mesh override to
 * that exact model. No new TLS or change to actor/simulation state. */
static uint32_t dvr_actor_mesh_model;
static DvrWorldRangeTicket dvr_world_mesh_ticket;
DvrWorldRangeTicket albw_dvr_indoor_world_mesh_ticket(uint32_t model){
    return dvr_world_take_ticket(&dvr_world_mesh_ticket,model);
}
int albw_dvr_actor_mesh_optical(uint32_t model){
    return model!=0&&model==dvr_actor_mesh_model;
}
static int dvr_actor_owned(char *m){
    char *owner=RP(m,0x54);
    return owner&&RF(owner,0,uint32_t)!=0;
}
static int dvr_actor_view_enabled(void){
    const char *e=getenv("ALBW_DVR_ACTOR_VIEW");
    return !e||strcmp(e,"0");
}
static int dvr_actor_in_view(char *m,const DvrVisibility *v){
    /* A stale transform must not cause one-frame disappearing actors.
     * The world matrix is computed in 004CEAF0; fail open while dirty. */
    return dvr_model_sphere_in_view(m,v);
}

/* CPU wall time on the render-command producer, not GPU completion time.
 * Sample whole phases rather than taking a clock reading per model. */
static double dvr_submit_clock_ms(void){
    struct timespec t;
    if(clock_gettime(CLOCK_MONOTONIC,&t)!=0)return -1.;
    return (double)t.tv_sec*1000.+(double)t.tv_nsec/1000000.;
}

/* the model submission loop; visible: frustum flag of 00232D34; shadow: r8 */
static void submit_models(char *sb, int visible, int shadow, float *mtx, float *pos, int mgr,const void *packet)
{
    int32_t r5 = 0;
    unsigned static_drawn=0,static_culled=0,native_models=0;
    unsigned resident_queued=0,resident_elements=0;
    static int vt = -1; int n_tot = 0, n_ok = 0;
    if (vt < 0) vt = getenv("ALBW_VIS_TRACE") != NULL;
    int indoor_view=albw_dvr_indoor_actor_packet(packet!=NULL);
    if (RF(sb, 0x5C, int32_t) <= 0)
        return;
    /* A resident tile must be selected after its native counterpart has
     * actually submitted this frame, not by the order in the model list.
     * Keep the original single pass outside full-course mode. */
    int full=albw_neighbour_full_course_active&&albw_neighbour_full_course_active()
        &&albw_neighbour_draw_candidate&&albw_neighbour_begin_submission
        &&albw_neighbour_note_native_submission&&albw_neighbour_finish_native_submission;
    extern long g_plat_frames;
    int sample=full&&g_plat_frames%120==0;
    double start=sample?dvr_submit_clock_ms():-1.,native_done=-1.;
    if(full)albw_neighbour_begin_submission(packet,RF(sb,0x5c,int32_t),RF(sb,0x60,int32_t));
    int actor_view=(full||indoor_view)&&dvr_actor_view_enabled();
    unsigned actor_tested=0,actor_recovered=0,actor_culled=0,actor_ineligible=0;
    const char *world_off=packet&&!full?getenv("ALBW_DVR_INDOOR_WORLD_VIEW"):NULL;
    int world_view=packet&&!full&&(!world_off||strcmp(world_off,"0"))&&albw_dvr_indoor_scope_active();
    int world_trace=world_view&&dvr_visual_trace_frame(g_plat_frames);
    unsigned world_spheres=0,world_recovered=0,world_culled=0,world_ranges=0;
    for(int pass=0;pass<(full?2:1);pass++){
    r5=0;
    if(RF(sb,0x5C,int32_t)<=0)break;
    do {
        char *e = (uint32_t)RF(sb, 0x5C, int32_t) > (uint32_t)r5
                      ? GPTR_TO(char, GPTR_TO(uint32_t, RF(sb, 0x64, uint32_t))[r5])
                      : 0;
        uint8_t dead = RF(e, 4, uint8_t);
        char *m = RP(e, 0);
        if(pass==1&&(dead||!m)){r5++;continue;}
        if (dead) {
            if (m)
                RF(m, 0x4C, uint32_t) = 0;
            model_erase(sb, r5);
        } else if (!m) {
            model_erase(sb, r5);
        } else {
            if(full){
                int resident=albw_neighbour_draw_candidate(GPTR_OF(m),NULL)>=0;
                if(resident!=(pass==1)){r5++;continue;}
            }
            uint8_t ok = func_004CEF4C((int *)m, (int)RF(sb, 0x28CC, uint32_t));
            n_tot++; n_ok += ok != 0;
            int resident=albw_neighbour_draw_candidate?albw_neighbour_draw_candidate(GPTR_OF(m),packet):-1;
            DvrTerrainSubmitDecision trace={.native_flags=RF(m,0x164,uint32_t),
                .native_passes=RF(m,0x168,uint8_t),.native_ok=ok,.resident=resident};
            if(resident==0){
                /* An invisible or duplicate STATIC terrain instance owns no
                 * gameplay state. Keep its native frame bookkeeping above,
                 * but omit registration and expensive draw-element traversal. */
                RF(m,0x168,uint8_t)=0;
                static_culled++;r5++;continue;
            }
            if(resident>0)static_drawn++;else native_models++;
            int indoor_decision=(!full&&pass==0&&resident<0&&ok&&dvr_actor_owned(m))?
                albw_dvr_indoor_actor_draw(GPTR_OF(m),indoor_view):0;
            if (visible && ok && indoor_decision>=0 && RF(m, 0x13C, int32_t) >= 0 && (RF(m, 0x164, uint32_t) & 0x1000) == 0) {
                uint32_t fl = RF(m, 0x164, uint32_t), a = RF(m, 0x13C, uint32_t);
                if (fl & 0x2000000) {
                    if (shadow) func_002330A4(mgr, (int)GPTR_OF(m), a);
                    else func_002331F0(mgr, (int)GPTR_OF(m), a);
                } else if (fl & 0x4000000) {
                    if (shadow) func_002333F4(mgr, (int)GPTR_OF(m), a);
                    else func_00233450(mgr, (int)GPTR_OF(m), a);
                }
            }
            /* 004CEF4C sets seven draw-pass bits at +0x168 from the
             * native eligibility and the old room visibility result.
             * Preserve explicit per-pass disables in +0x164. A missing
             * pose fails open, rather than reverting to the 3DS view. */
            dvr_actor_mesh_model=0;
            dvr_world_mesh_ticket=(DvrWorldRangeTicket){0};
            int optical_rejected=0;
            if(indoor_decision<0){
                RF(m,0x168,uint8_t)=0;
                RF(m,0x164,uint32_t)|=0x20000u;
                optical_rejected=1;
            }else if(actor_view&&pass==0&&resident<0&&dvr_actor_owned(m)&&(full||indoor_decision>0)){
                uint32_t flags=RF(m,0x164,uint32_t);
                if(ok&&!(flags&0x1000u)){
                    ++actor_tested;
                    if(dvr_actor_in_view(m,packet)){
                        uint8_t passes=(uint8_t)(~flags&0x7fu);
                        if(passes&&!RF(m,0x168,uint8_t))++actor_recovered;
                        RF(m,0x168,uint8_t)=passes;
                        RF(m,0x164,uint32_t)=flags&~0x20000u;
                        if(passes)dvr_actor_mesh_model=GPTR_OF(m);
                    }else{
                        RF(m,0x168,uint8_t)=0;
                        RF(m,0x164,uint32_t)=flags|0x20000u;
                        ++actor_culled;
                        optical_rejected=1;
                    }
                }else ++actor_ineligible;
            }else if(world_view&&pass==0&&resident<0){
                uint32_t flags=RF(m,0x164,uint32_t);
                unsigned kind=dvr_world_cull_kind(world_view,ok,indoor_decision,RF(m,0x13c,int32_t),flags);
                if(kind&DVR_WORLD_SPHERE){
                    unsigned before=RF(m,0x168,uint8_t);
                    ++world_spheres;
                    int in_view=dvr_world_apply_sphere(m,packet);
                    unsigned after=RF(m,0x168,uint8_t);
                    world_recovered+=!before&&after;
                    world_culled+=!in_view;
                    if(world_trace&&before!=after)
                        fprintf(stderr,"DVR_INDOOR_WORLD_SPHERE: f=%ld model=%08x before=%02x after=%02x\n",
                                g_plat_frames,GPTR_OF(m),before,after);
                }
                if((kind&DVR_WORLD_RANGE)&&RF(m,0x168,uint8_t)){
                    ++world_ranges;
                    dvr_world_mesh_ticket=(DvrWorldRangeTicket){GPTR_OF(m),packet,visible&&!shadow,world_trace};
                }
            }
            int before=RF(sb,0x1870,int32_t);
            trace.optical_flags=RF(m,0x164,uint32_t);
            trace.optical_passes=RF(m,0x168,uint8_t);
            trace.optical_rejected=optical_rejected;
            func_004D033C((int)GPTR_OF(m), mtx, pos, RF(sb, 0x2C1D, uint8_t) == 0 ? 1 : 0, 0.0f, 0.0f, 0.0f);
            dvr_actor_mesh_model=0;
            dvr_world_mesh_ticket=(DvrWorldRangeTicket){0};
            int added=RF(sb,0x1870,int32_t)-before;
            if(full&&albw_neighbour_trace_draw_submission)
                albw_neighbour_trace_draw_submission(GPTR_OF(m),sb,before,pass,&trace);
            if(resident>0&&added>0){resident_queued++;resident_elements+=(unsigned)added;}
            if(full&&pass==0){
                if(albw_neighbour_note_native_submission_optical)
                    albw_neighbour_note_native_submission_optical(GPTR_OF(m),added,optical_rejected);
                else albw_neighbour_note_native_submission(GPTR_OF(m),added);
            }
            else if(full&&albw_neighbour_note_resident_submission)
                albw_neighbour_note_resident_submission(GPTR_OF(m),added);
            r5++;
        }
    } while (RF(sb, 0x5C, int32_t) > r5);
    if(full&&pass==0){
        albw_neighbour_finish_native_submission();
        if(sample)native_done=dvr_submit_clock_ms();
    }
    }
    double terrain_done=sample?dvr_submit_clock_ms():-1.;
    double batch_done=terrain_done,detached_done=terrain_done;
    /* The persistent visual stage owns its own models. It never occupies
     * one of the 512 gameplay registration nodes. Submit it through the
     * ordinary native draw producer after the native ownership decision. */
    if(full&&albw_neighbour_detached_count&&albw_neighbour_detached_at){
        if(albw_neighbour_detached_prepare)albw_neighbour_detached_prepare(packet);
        if(sample)batch_done=dvr_submit_clock_ms();
        unsigned n=albw_neighbour_detached_count();
        for(unsigned i=0;i<n;i++){
            uint32_t model=albw_neighbour_detached_at(i,packet);
            if(!model)continue;
            char *m=GPTR_TO(char,model);
            if(!func_004CEF4C((int *)m,(int)RF(sb,0x28CC,uint32_t)))continue;
            RF(m,0x168,uint8_t)=(uint8_t)(~RF(m,0x164,uint32_t)&0x7fu);
            RF(m,0x164,uint32_t)&=~0x20000u;
            dvr_actor_mesh_model=model;
            int before=RF(sb,0x1870,int32_t);
            func_004D033C((int)model,mtx,pos,RF(sb,0x2C1D,uint8_t)==0?1:0,0.f,0.f,0.f);
            dvr_actor_mesh_model=0;
            if(albw_neighbour_note_resident_submission)
                albw_neighbour_note_resident_submission(model,RF(sb,0x1870,int32_t)-before);
        }
        if(sample)detached_done=dvr_submit_clock_ms();
    }
    if(sample&&start>=0.&&native_done>=start&&terrain_done>=native_done&&
       batch_done>=terrain_done&&detached_done>=batch_done)
        fprintf(stderr,"DVR_WORLD_TIMING: f=%ld optical=%d native_ms=%.3f terrain_ms=%.3f batch_ms=%.3f detached_ms=%.3f total_ms=%.3f\n",
            g_plat_frames,packet!=NULL,native_done-start,terrain_done-native_done,
            batch_done-terrain_done,detached_done-batch_done,detached_done-start);
    if (vt) { extern long g_plat_frames __attribute__((weak));
              fprintf(stderr, "vis: f=%ld visible=%d models %d ok %d\n", &g_plat_frames ? g_plat_frames : 0L, visible, n_tot, n_ok); }
    if(actor_view&&g_plat_frames%120==0)
        fprintf(stderr,"DVR_ACTOR_VIS: f=%ld optical=%d tested=%u recovered=%u culled=%u ineligible=%u indoor=%d\n",
            g_plat_frames,packet!=NULL,actor_tested,actor_recovered,actor_culled,actor_ineligible,indoor_view);
    if(world_view&&(world_trace||g_plat_frames%120==0))
        fprintf(stderr,"DVR_INDOOR_WORLD_VIS: f=%ld spheres=%u recovered=%u culled=%u range_models=%u\n",
            g_plat_frames,world_spheres,world_recovered,world_culled,world_ranges);
    if((static_drawn||static_culled)&&g_plat_frames%600==0)
        fprintf(stderr,"DVR_WORLD_SUBMIT: f=%ld resident_drawn=%u resident_culled=%u native_models=%u resident_queued=%u resident_elements=%u\n",
            g_plat_frames,static_drawn,static_culled,native_models,resident_queued,resident_elements);
}

int func_001312BC(char *sb, int param_2)
{
    _Alignas(8) char sp[0xD8];
    memset(sp, 0, sizeof sp);
    char *sl = sb + 0x28D0;
    char *fpp = sb + 0x2C00;
    float *view0 = (float *)(sb + 0x28F0), *view1 = (float *)(sb + 0x296C);
    float *depth = (float *)(sb + 0x2800 + 0x1F4);
    RF(sb, 0x2C1D, uint8_t) = RF(GPTR_TO(char, data_00712468[0]), 0x22, uint8_t);

    if (param_2 != 0 || (RF(sb, 0x2C1F, uint8_t) & 2) != 0) {
        update_views(sb);
        char *cam = RP(sl, 0);
        int v1 = cam_view(cam, 1), v0 = cam_view(cam, 0);
        func_0011558C((float *)(sp + 0x98), (float *)(cam_get(cam, 1) + 4));
        func_0011558C((float *)(sp + 8), (float *)(cam_get(cam, 0) + 4));
        RF(sb, 0x2969, uint8_t) = 4;
        func_003FB1D0(view0, v1, v0, (float *)(sp + 0x98), (float *)(sp + 8),
                      RF(fpp, 0x10, float), RF(fpp, 0x14, float));
        push_along_z(sp, 0x98, 0x48, 0x54, *depth);
        push_along_z(sp, 8, 0x48, 0x54, *depth);
        RF(sb, 0x29E5, uint8_t) = 4;
        func_003FB1D0(view1, v1, v0, (float *)(sp + 0x98), (float *)(sp + 8),
                      RF(fpp, 0x10, float), RF(fpp, 0x14, float));
        char *g0 = cam_get(RP(sl, 0), 0);
        char *g1 = cam_get(RP(sl, 0), 1);
        func_0016AAAC((int)data_0070BB18[0], GPTR_OF(g1 + 4), GPTR_OF(g0 + 4));
        return 0;
    }

    int moving = RF(fpp, 0x1B, uint8_t) != 0;
    update_views(sb);
    char *cam = RP(sl, 0);
    func_00115D70((float *)(sp + 0x30), (float *)data_007A9248, 30.0f);
    memcpy(sp + 0xC, sp + 0x30, 12);
    func_00115CA8((float *)(sp + 0x24), (float *)(cam + 0x120), (float *)(sp + 0xC));
    float *hist = (float *)(sb + 0x29E8);
    float s2 = F32(0x24);
    float dx = s2 - hist[0], dz = F32(0x2C) - hist[2], dy = F32(0x28) - hist[1];
    float d = dx * dx;
    d = d + dy * dy;
    d = d + dz * dz;
    float v = __builtin_sqrtf(d);
    int32_t vb;
    memcpy(&vb, &v, 4);
    int slow = 1;
    if (vb > 0x3F000000) {
        slow = 0;
    } else {
        float k = 2.0f;
        if (!(v <= 0.12f)) {          /* bls: taken for <= (not for NaN) */
            if (v >= 0.5f) {           /* vmovge; bge */
                k = 15.0f;
            } else {
                float t = 13.0f * (v - 0.12f);
                k = t / 0.38f + 2.0f;
            }
        }
        *depth = k;
    }
    hist[0] = s2;
    RF(hist, 4, uint32_t) = U32(0x28);
    RF(hist, 8, uint32_t) = U32(0x2C);
    int r8 = slow & moving;

    cam = RP(sl, 0);
    U32(0xC) = (uint32_t)cam_view(cam, 1);
    U32(0x7C) = (uint32_t)cam_view(cam, 0);
    func_0011558C((float *)(sp + 0x10), (float *)(cam_get(cam, 1) + 4));
    func_0011558C((float *)(sp + 0x40), (float *)(cam_get(cam, 0) + 4));
    RF(sb, 0x2969, uint8_t) = 4;
    func_003FB1D0(view0, (int)U32(0xC), (int)U32(0x7C), (float *)(sp + 0x10), (float *)(sp + 0x40),
                  RF(fpp, 0x10, float), RF(fpp, 0x14, float));
    push_along_z(sp, 0x10, 0x88, 0x94, *depth);
    push_along_z(sp, 0x40, 0x88, 0x94, *depth);
    RF(sb, 0x29E5, uint8_t) = 4;
    func_003FB1D0(view1, (int)U32(0xC), (int)U32(0x7C), (float *)(sp + 0x10), (float *)(sp + 0x40),
                  RF(fpp, 0x10, float), RF(fpp, 0x14, float));
    if (RF(fpp, 0x1A, uint8_t) == 0)
        RF(sb, 0x29E5, uint8_t) = 0;
    /* Only the DRAW selection packet goes to the room visibility
       manager. Leave view0 and the game-authored camera logic alone. */
    DvrVisibility optical={0};
    int have_optical=albw_dvr_draw_visibility(view1,(const float *)(cam_get(cam,0)+4),
                                  (const float *)(cam_get(cam,1)+4),&optical);
    int visible = (uint32_t)func_00232D34((int)data_0070B928[0], (uint32_t *)view1, r8) != 0;
    RF(RP(sb, 0x28EC), 0x8C, uint8_t) = (uint8_t)r8;
    cam = RP(sl, 0);
    RF(sb, 0x28CC, int32_t) = RF(sb, 0x28CC, int32_t) + 1;
    float *mtx = (float *)(((RF(cam, 0x2C8, uint32_t) & 1) ? cam + 0x190 : cam + 0x10) + 4);
    float *pos = (float *)(cam + 0x120);
    int lock = (int)GPTR_OF(sb + 0x2BC8);
    RF(sb, 0x1870, uint32_t) = 0;
    int mgr = (int)data_0070B928[0];
    func_0010C0B8(lock);
    prepare_draw_queue(sb);
    submit_models(sb, visible, r8, mtx, pos, mgr,have_optical?&optical:NULL);
    collect_nodes(sb);
    func_0010EEE0(lock);

    if (visible & r8)
        func_00233828((int)data_0070B928[0]);
    RF(sb, 0x2C1B, uint8_t) = 1;
    char *pm = RP(GPTR_TO(char, data_0070BB18[0]), 0x50);
    RF(pm, 0x64, uint32_t) = RF(fpp, 0x10, uint32_t);
    RF(pm, 0x68, uint32_t) = RF(fpp, 0x14, uint32_t);
    RF(pm, 0, uint8_t) |= 1;
    RF(pm, 1, uint8_t) = 0;
    cam = RP(sl, 0);
    char *cm = (RF(cam, 0x2C8, uint32_t) & 1) ? cam + 0x190 : cam + 0x10;
    memcpy(pm + 0x34, cm + 4, 0x30);
    const char *g = (const char *)data_0070B960;
    float s19 = RF(g, 0x30, float), s20 = RF(g, 0x34, float);
    float s21 = RF(g, 0x38, float), s22 = RF(g, 0x3C, float);
    float a = RF(g, 0x1C, float) * 0.5f;
    a = a * 0x1.45f306p+5f; /* 0x4222F983 (128/pi) */
    func_003E183C((float *)(sp + 8), (float *)(sp + 0xC), a);
    float t = F32(8) / F32(0xC);
    float c = 1.0f / t;
    c = c / albw_view_zoom();   /* zoom out: the same wider view as the drawn one (view_projection.c) */
    float w = c / (1.66666663f * albw_ws_factor()); /* 0x3FD55555; widescreen: the wider top screen */
    float h = c * s20;
    w = w * s19;
    float *P = (float *)(pm + 4);
    P[0] = w; P[1] = 0.0f; P[2] = -s21; P[3] = 0.0f;
    P[4] = 0.0f; P[5] = h; P[6] = -s22; P[7] = 0.0f;
    P[8] = 0.0f; P[9] = 0.0f; P[10] = -1.0f; P[11] = 0.0f;
    char *g0 = cam_get(RP(sl, 0), 0);
    char *g1 = cam_get(RP(sl, 0), 1);
    func_0016AAAC((int)data_0070BB18[0], GPTR_OF(g1 + 4), GPTR_OF(g0 + 4));
    func_00503F50((int)data_0070B9E8[0]);
    return func_002709CC((int)data_0070BB80[0]);
}
