/* USA 004BFD14 (EU 004BFCEC): update the common actor's model registration
 * from the authored camera range/room test. Derived from the linked
 * build/decomp/ghidra_fallback/ghidra_analyzed5_v4/004/func_004BFD14.c.
 *
 * 0014F794 combines a camera-relative squared XY range (0051D588) with
 * 00581C9C room eligibility. 00324A1C also writes the original result
 * into actor+0x471. Keep that result, the return value, and the original
 * actor+0x915 cull state: 004BC9E8 consumes that state for later actor
 * updates. Separate primary/secondary model and shadow render registration.
 * 004BC7BC/004BCAD8 explicitly hide/show the models using +0x860; retain
 * that guard, +0x85e, and the secondary-model suppression at +0x919.
 */
#include "../route/route.h"
#include <stdlib.h>
#include <stdio.h>
#include "../runtime/dvr_visual_trace.h"
#include "../runtime/dvr_npc_trace.h"

int func_00324A1C(int actor);
int func_004CF478(int model,int enabled);
int func_00151148(uint32_t object,int enabled);
int func_00581C9C(int manager,int room);
int albw_neighbour_full_course_active(void);
int albw_neighbour_local_bounds(float box[6]);
extern uint32_t data_0070C8E0;
extern long g_plat_frames;

static const uint8_t *dvr_npc_read(uint32_t va,size_t bytes){
    extern int albw_mem_ss_region(int,uint8_t **,uint32_t *) __attribute__((weak));
    if(!va||!albw_mem_ss_region)return NULL;
    for(int i=0;i<2;i++){
        uint8_t *base=NULL;uint32_t committed=0;
        if(albw_mem_ss_region(i,&base,&committed)!=0||!base)continue;
        uint64_t start=(uintptr_t)base;
        if(va>=start&&(uint64_t)va-start<=committed&&bytes<=committed-((uint64_t)va-start))return base+((uint64_t)va-start);
    }
    return NULL;
}

void albw_dvr_npc_trace(uint32_t actor,const char *phase,int native_visible,int render_visible){
    if(!dvr_visual_trace_frame(g_plat_frames))return;
    extern char data_00727C28[],data_00709DF8[];
    uint32_t profiles[3],mgr=0;memcpy(&profiles[0],data_00727C28+442*4,4);
    memcpy(&profiles[1],data_00727C28+443*4,4);memcpy(&profiles[2],data_00727C28+403*4,4);
    DvrNpcTrace t;if(!dvr_npc_trace_capture(dvr_npc_read,actor,profiles,&t))return;
    memcpy(&mgr,data_00709DF8,4);const uint8_t *sc=dvr_npc_read(mgr,0x20);
    int course=sc?sc[0x18]:-1,scene=sc?(int)dvr_npc_u32(sc,0x1c):-1;
    fprintf(stderr,"DVR_NPC_STATE: f=%ld phase=%s course=%d scene=%d profile=%u unq=%u ser=%u room=%d actor=%08x handle=%08x gen_selector=%u retiring=%u native=%d render=%d cull=%u hidden=%u secondary_hidden=%u second_active=%u pos_bits=%08x,%08x,%08x primary=%08x secondary=%08x model_mapped=%u owner=%08x owner_mapped=%u pair0=%08x pair1=%08x node=%08x node_mapped=%u registered=%u enabled=%u previous_passes=%02x res=%08x res_mapped=%u skel=%08x bone_count=%u world=%08x pose_mapped=%u pose_hash=%08x model_world_hash=%08x materials=%08x material_table_mapped=%u material_count=%u\n",
        g_plat_frames,phase,course,scene,t.profile,t.unq,t.ser,t.room,t.actor,t.handle,t.generation,t.retiring,native_visible,render_visible,t.native_cull,t.hidden,t.secondary_hidden,t.second_active,t.position[0],t.position[1],t.position[2],t.primary,t.secondary,t.model_mapped,t.owner,t.owner_mapped,t.owner_pair[0],t.owner_pair[1],t.node,t.node_mapped,t.registered,t.enabled,t.passes,t.res,t.res_mapped,t.skeleton,t.bone_count,t.world,t.pose_mapped,t.pose_hash,t.model_world_hash,t.materials,t.material_table_mapped,t.material_count);
    for(unsigned i=0;i<2;i++){
        const DvrNpcAnimTrace *a=&t.anim[i];
        fprintf(stderr,"DVR_NPC_ANIM: f=%ld phase=%s actor=%08x handle=%08x animator=%u ptr=%08x mapped=%u current=%u previous=%u pending=%u blend_bits=%08x listener=%08x bind_count=%u slot=%08x slot_mapped=%u holder=%08x object=%08x object_mapped=%u kind=%u name=%08x name_known=%u wait=%u resource=%08x frame_bits=%08x prev_bits=%08x rate_bits=%08x end_bits=%08x weight_bits=%08x loop=%u bind=%d restarted=%u changed=%u\n",
            g_plat_frames,phase,t.actor,t.handle,i,a->pointer,a->mapped,a->current,a->previous,a->pending,a->blend,a->listener,a->bind_count,a->slot,a->slot_mapped,a->holder,a->object,a->object_mapped,a->kind,a->name,a->name_known,a->wait,a->resource,a->frame,a->prev_frame,a->rate,a->end,a->weight,a->loop,a->bind,a->restarted,a->changed);
    }
}

static void dvr_shadow_gate_trace(char *a,int native_visible,int render_visible,int native_changed,int held){
    if(!dvr_visual_trace_frame(g_plat_frames))return;
    uint32_t shadow=RF(a,0x78c,uint32_t);
    if(!shadow)return;
    char *volume=RP(GPTR_TO(char,shadow),0x1c);
    if(!volume)return;
    fprintf(stderr,"DVR_SHADOW_GATE_STATE: f=%ld actor=%08x model=%08x shadow=%08x volume=%08x room=%d native=%d render=%d transition=%d held=%d listed=%u hide=%u/%u/%u native_cull=%u pos=%g,%g,%g\n",
        g_plat_frames,GPTR_OF(a),RF(a,0x7a0,uint32_t),shadow,GPTR_OF(volume),(int)RF(a,0x54,int16_t),native_visible,render_visible,native_changed,held,
        (unsigned)RF(volume,0xa1,uint8_t),(unsigned)RF(a,0x860,uint8_t),(unsigned)RF(a,0x85e,uint8_t),(unsigned)RF(a,0x919,uint8_t),(unsigned)RF(a,0x915,uint8_t),
        (double)RF(a,0x3d0,float),(double)RF(a,0x3d4,float),(double)RF(a,0x3d8,float));
}

int func_004BFD14(int actor)
{
    char *a=GPTR_TO(char,(uint32_t)actor);
    int result=func_00324A1C(actor);
    if(RF(a,0x860,uint8_t)||RF(a,0x85e,uint8_t)){
        if(actor!=-0x410)RF(a,0x471,uint8_t)=0;
        if(actor!=-0x410)dvr_shadow_gate_trace(a,result!=0,0,0,0);
        if(actor!=-0x410)albw_dvr_npc_trace((uint32_t)actor,"gate",result!=0,0);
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
    /* 00151148 -> 002C34A4 links/unlinks the volume at shadow+0x1c;
     * +0xa1 of that volume is its actual listed state. 00518694's
     * binocular caster path cannot recover a volume already unlinked by
     * the old actor camera range. Keep an already enabled caster through
     * a range-only rejection. Never enable a currently unlisted volume
     * just because its actor is optically eligible: 002CD4E0, for example,
     * explicitly disables the shadow during an authored animation. The
     * original native-visible transition still controls native re-enable.
     * Room loss must still remove the caster, including when +0x915 did
     * not change. Explicit actor hide/show above remains untouched. */
    uint32_t shadow=RF(a,0x78c,uint32_t);
    int held=0;
    if(shadow){
        int extend=vr&&!albw_dvr_shadow_range_legacy();
        if(!extend){
            if(native_changed)func_00151148(shadow,native_visible);
        }else{
            char *volume=RP(GPTR_TO(char,shadow),0x1c);
            int listed=volume&&RF(volume,0xa1,uint8_t)!=0;
            if(native_changed&&native_visible)func_00151148(shadow,1);
            else if(!native_visible&&!render_visible&&listed)
                func_00151148(shadow,0);
            held=!native_visible&&render_visible&&listed;
            if(native_changed&&held)
                fprintf(stderr,"DVR_SHADOW_RANGE_HOLD: f=%ld actor=%08x shadow=%08x volume=%08x room=%d listed=1 pos=%.3f,%.3f,%.3f\n",
                    g_plat_frames,(unsigned)actor,shadow,GPTR_OF(volume),(int)RF(a,0x54,int16_t),
                    (double)RF(a,0x3d0,float),(double)RF(a,0x3d4,float),(double)RF(a,0x3d8,float));
        }
    }
    dvr_shadow_gate_trace(a,native_visible,render_visible,native_changed,held);
    albw_dvr_npc_trace((uint32_t)actor,"gate",native_visible,render_visible);
    return result;
}
