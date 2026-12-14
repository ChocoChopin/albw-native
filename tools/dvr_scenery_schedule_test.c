/* Compile the production sc_frame body against deterministic boundaries.
 * This checks scheduling, not the native model/resource constructor. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../native/runtime/dvr_residency_budget.h"

enum { SC_LEGACY_COPIES=192, SC_NATIVE_RESERVE=128, N=48 };
typedef struct { unsigned visible; } DvrVisibility;
typedef struct {
    int area,kind;
    uint32_t copy,seen;
    unsigned enabled,authored,visible,applied;
    long retry;
} ScRecord;
static ScRecord g_sc_record[N];
static const struct { int scene; const char *archive; } field_areas[]={{17,"current"},{18,"neighbour"}};
static const char *sc_names[]={"fixture"};
static long g_plat_frames;
static int g_sc_enabled,g_full_course,g_sc_current,g_sc_authored,g_sc_have_view;
static int g_sc_registry_cap,g_sc_registry_count,g_sc_tree_compat;
static unsigned g_sc_count,g_sc_epoch,g_sc_copy_count,g_sc_drawn,g_sc_elements;
static unsigned g_sc_authored_count,g_sc_authored_areas,g_sc_tree_area_offscreen[2];
static unsigned g_sc_tree_offscreen_records,g_sc_tree_boundary_reuses;
static DvrVisibility g_sc_view;
static unsigned order[N],attempts,seeds,applies;
static int fail_index;
static double clock_ms;

static double now_ms(void){return clock_ms;}
static void sc_seed_frame(void){seeds++;}
static void sc_apply(ScRecord *s){assert(s->copy);s->applied++;applies++;}
static int sc_intersects(const ScRecord *s,const DvrVisibility *v){return !v||s->visible;}
static int sc_candidate(uint32_t copy,const DvrVisibility *v){
    assert(copy>0&&copy<=N);return sc_intersects(&g_sc_record[copy-1],v);
}
static int sc_create(ScRecord *s){
    unsigned i=(unsigned)(s-g_sc_record);
    assert(i<N&&attempts<N&&!s->copy&&s->enabled&&s->retry<=g_plat_frames);
    order[attempts++]=i;
    clock_ms+=2.0;
    if((int)i==fail_index){fail_index=-1;return 0;}
    s->copy=i+1;g_sc_copy_count++;
    return 1;
}
#include "../native/runtime/dvr_scenery_schedule.h"

static void reset(unsigned n,int authored){
    memset(g_sc_record,0,sizeof g_sc_record);
    g_sc_enabled=1;g_full_course=0;g_sc_current=0;g_sc_authored=authored;
    g_sc_have_view=1;g_sc_epoch=10;g_sc_count=n;g_sc_copy_count=0;
    g_sc_registry_cap=512;g_sc_registry_count=0;
    g_plat_frames=101;fail_index=-1;seeds=applies=attempts=0;clock_ms=0;
    for(unsigned i=0;i<n;i++)g_sc_record[i]=(ScRecord){.area=1,.enabled=1,.authored=1,.visible=1};
}
static void frame(double spent,double limit){
    attempts=0;clock_ms=spent;sc_frame(0.0,limit);
}

int main(void){
    reset(11,1);
    /* An existing copy is refreshed before construction; the current-area
     * authored unseen records beat an earlier observed backup in the queue. */
    g_sc_record[0].area=0;g_sc_record[0].seen=g_sc_epoch;
    g_sc_record[1].area=0;g_sc_record[1].visible=0;
    g_sc_record[2].area=0;
    g_sc_record[4].visible=0;
    g_sc_record[5].enabled=0;
    g_sc_record[6].retry=g_plat_frames+600;
    g_sc_record[7].copy=8;g_sc_copy_count=1;
    g_sc_record[8].authored=0;
    g_sc_record[9].authored=0;g_sc_record[9].visible=0;
    g_sc_record[10].area=0;fail_index=10;
    frame(20.0,4.0);
    assert(attempts==3&&order[0]==1&&order[1]==2&&order[2]==10);
    assert(g_sc_record[1].copy&&g_sc_record[2].copy&&!g_sc_record[10].copy);
    assert(g_sc_record[10].retry==701&&seeds==1&&applies==1);
    assert(g_sc_record[7].applied==1&&!g_sc_record[0].copy&&!g_sc_record[3].copy);
    /* With the terrain phase over budget every time, one speculative job
     * still advances. Failure, disabled and future-retry entries stay intact. */
    const unsigned next[]={0,3,8,4,9};
    for(unsigned i=0;i<sizeof next/sizeof *next;i++){
        g_plat_frames++;frame(20.0,4.0);
        assert(attempts==1&&order[0]==next[i]);
    }
    g_plat_frames++;frame(20.0,4.0);
    assert(!attempts&&g_sc_copy_count==8&&!g_sc_record[5].copy);
    assert(!g_sc_record[6].copy&&!g_sc_record[10].copy);
    g_plat_frames=701;frame(20.0,4.0);
    assert(attempts==1&&order[0]==10&&g_sc_record[10].copy);
    g_plat_frames++;frame(20.0,4.0);
    assert(attempts==1&&order[0]==6&&g_sc_copy_count==10);
    assert(g_sc_record[7].applied==9);

    /* Exact time boundary: the second two-ms job reaches the deadline. */
    reset(40,1);frame(0.0,4.0);
    assert(attempts==2&&order[0]==0&&order[1]==1);
    for(unsigned i=0;i<19;i++){g_plat_frames++;frame(0.0,4.0);assert(attempts==2);}
    assert(g_sc_copy_count==40);

    /* Legacy authored path retains its fixed admission order and 12 cap. */
    reset(20,1);g_sc_record[0].visible=0;g_sc_record[1].area=0;
    g_sc_record[1].seen=g_sc_epoch;g_sc_record[2].area=0;
    frame(20.0,0.0);
    assert(attempts==12&&order[0]==1&&order[1]==2&&order[2]==3);
    assert(!g_sc_record[0].copy);
    /* Non-authored path ignores the opt-in budget and retains native headroom. */
    reset(20,0);g_sc_registry_count=383;
    frame(20.0,4.0);assert(attempts==1&&g_sc_copy_count==1);
    g_sc_registry_count=0;g_plat_frames++;frame(20.0,4.0);
    assert(attempts==4&&g_sc_copy_count==5);
    g_sc_enabled=0;g_plat_frames++;unsigned prior_seeds=seeds,prior_applies=applies;
    frame(0.0,4.0);assert(!attempts&&seeds==prior_seeds&&applies==prior_applies);
    puts("production scenery scheduler: priorities, budget, retry, refresh, legacy cap and 40/40 completion PASS");
    return 0;
}
