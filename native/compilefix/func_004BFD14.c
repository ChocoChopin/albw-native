/* USA 004BFD14 (EU 004BFCEC): update the common actor's model registration
 * from the authored camera range/room test. Derived from the linked
 * build/decomp/ghidra_fallback/ghidra_analyzed5_v4/004/func_004BFD14.c.
 *
 * 0014F794 combines a camera-relative squared XY range (0051D588) with
 * 00581C9C room eligibility. 00324A1C also writes the original result
 * into actor+0x471. Keep that result, the return value, and the original
 * actor+0x915 cull state: 004BC9E8 consumes that state for later actor
 * updates. Only separate the primary/secondary model registration.
 * 004BC7BC/004BCAD8 explicitly hide/show the models using +0x860; retain
 * that guard, +0x85e, and the secondary-model suppression at +0x919.
 */
#include "../route/route.h"
#include <stdlib.h>
#include <stdio.h>

int func_00324A1C(int actor);
int func_004CF478(int model,int enabled);
int func_00151148(uint32_t object,int enabled);
int func_00581C9C(int manager,int room);
int albw_neighbour_full_course_active(void);
int albw_neighbour_local_bounds(float box[6]);
extern uint32_t data_0070C8E0;
extern long g_plat_frames;

int func_004BFD14(int actor)
{
    char *a=GPTR_TO(char,(uint32_t)actor);
    int result=func_00324A1C(actor);
    if(RF(a,0x860,uint8_t)||RF(a,0x85e,uint8_t)){
        if(actor!=-0x410)RF(a,0x471,uint8_t)=0;
        return result;
    }

    int native_visible=result!=0;
    int native_changed=(RF(a,0x915,uint8_t)!=0)==native_visible;
    int render_visible=native_visible;
    const char *off=getenv("ALBW_DVR_ACTOR_VIEW");
    float local[6];
    /* Full-course mode may remain set briefly during actual scene
     * teardown. Require a valid currently loaded overworld area. */
    int vr=(!off||strcmp(off,"0"))&&albw_neighbour_full_course_active()
        &&albw_neighbour_local_bounds(local);
    if(vr&&!native_visible&&RF(a,0x3ac,float)>=0.f&&data_0070C8E0){
        /* Do not relax the native room/stage check. If it passes, the
         * failure was only the old camera-plane range. Registered models
         * subsequently use the actual binocular selection in 001312BC. */
        render_visible=func_00581C9C((int)data_0070C8E0,
                                    RF(a,0x54,int16_t))!=0;
    }

    if(native_changed)RF(a,0x915,uint8_t)=!native_visible;
    if(native_changed||(vr&&!native_visible)){
        uint32_t primary=RF(a,0x7a0,uint32_t);
        uint32_t secondary=RF(a,0x7a4,uint32_t);
        /* While the native range flag is hidden, room eligibility can
         * change without a native range transition. Reconcile through
         * the original idempotent model registration method, within
         * the exact same explicit-hide guards as the native gate. */
        if(primary){
            char *m=GPTR_TO(char,primary);
            int was=RF(m,0x30,uint8_t)!=0;
            if(native_changed||was!=render_visible)
                func_004CF478((int)primary,render_visible);
            if(vr&&render_visible&&!native_visible&&(native_changed||!was))
                fprintf(stderr,"DVR_ACTOR_GATE: f=%ld actor=%08x model=%08x room=%d native=0 render=1\n",
                        g_plat_frames,(unsigned)actor,primary,(int)RF(a,0x54,int16_t));
        }
        if(secondary&&!RF(a,0x919,uint8_t)){
            char *m=GPTR_TO(char,secondary);
            if(native_changed||(RF(m,0x30,uint8_t)!=0)!=render_visible)
                func_004CF478((int)secondary,render_visible);
        }
    }
    /* The shadow object has its own native update/list semantics. Keep
     * those unchanged; this correction is only to model registration. */
    if(native_changed&&RF(a,0x78c,uint32_t))
        func_00151148(RF(a,0x78c,uint32_t),native_visible);
    return result;
}
