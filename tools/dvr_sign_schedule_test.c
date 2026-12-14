/* Composition fixture: production sign recognition, authored placement and
 * eligibility, actual registry candidate path and the extracted production
 * scheduler. Only constructor/seed/clock/apply boundaries are controlled.
 * No GPU, native actor construction or save data. */
#define main sign_registry_main
#include "dvr_sign_registry_test.c"
#undef main
#include "dvr_residency_budget.h"

static double test_clock;
static unsigned test_attempts,test_order[8],test_applies,test_seeds;
static double test_now(void){return test_clock;}
static void test_seed(void){test_seeds++;}
static void test_apply(ScRecord *s,DvrScApplyProfile *profile){assert(s->copy);assert(!profile);test_applies++;}
static int test_create(ScRecord *s){
    unsigned index=(unsigned)(s-g_sc_record);
    assert(test_attempts<8&&index<g_sc_count&&!s->copy&&s->enabled);
    assert(!s->sign_key||sc_sign_allowed(s->sign_key));
    test_order[test_attempts++]=index;
    copy(index,3+g_sc_copy_count);
    test_clock+=2.0;
    return 1;
}
#define sc_frame test_sc_frame
#define sc_seed_frame test_seed
#define sc_create test_create
#define sc_apply test_apply
#define now_ms test_now
#include "dvr_scenery_schedule.h"
#undef now_ms
#undef sc_apply
#undef sc_create
#undef sc_seed_frame
#undef sc_frame

static void schedule_frame(void){
    test_clock=20.;test_attempts=0;
    test_sc_frame(0.,4.);
}

int main(int argc,char **argv){
    assert(sign_registry_main(argc,argv)==0);
    memset(g_sc_record,0,sizeof g_sc_record);
    memset(sc_model_slot,0,sizeof sc_model_slot);
    memset(&fixture,0,sizeof fixture);
    g_sc_count=g_sc_copy_count=0;
    g_sc_enabled=g_sc_authored=1;g_full_course=0;g_sc_epoch=10;
    g_sc_current=find_area(0,9);g_sc_have_view=0;g_plat_frames=101;
    bit(221,1);bit(229,0);
    const DvrSignPlacement *normal=placement(9,80),*rental=placement(9,78);
    uint32_t a=model(&fixture.signs[0],normal,277,1),b=model(&fixture.signs[1],rental,278,1);
    sc_note(a,1,0);sc_note(b,1,0);
    assert(g_sc_count==2&&g_sc_record[0].kind==SC_SIGN_UPPER&&g_sc_record[1].kind==SC_RENTAL_UPPER);
    /* Real condition invalidation, rather than merely a disabled test row. */
    bit(229,1);sc_finish();assert(!g_sc_record[1].enabled);
    /* Controlled authored producer boundary: two current-area uncovered
     * records, deliberately behind observed sign backup work. */
    for(unsigned i=2;i<4;i++){
        g_sc_record[i]=(ScRecord){.area=g_sc_current,.kind=9,.enabled=1,.authored=1};
    }
    g_sc_count=4;
    schedule_frame();
    assert(test_attempts==2&&test_order[0]==2&&test_order[1]==3);
    assert(!g_sc_record[0].copy&&!g_sc_record[1].copy);
    assert(sc_candidate(g_sc_record[2].copy,NULL)==1&&sc_candidate(g_sc_record[3].copy,NULL)==1);
    /* Over-budget speculative progress must not duplicate native sign
     * submission or re-enable the excluded rental variant. */
    ++g_plat_frames;++g_sc_epoch;sc_note(a,1,0);
    schedule_frame();
    assert(test_attempts==1&&test_order[0]==0&&!g_sc_record[1].copy);
    assert(!sc_candidate(g_sc_record[0].copy,NULL));
    g_sc_current=find_area(0,10);++g_sc_epoch;
    assert(sc_candidate(g_sc_record[0].copy,NULL)==1);
    bit(229,0);schedule_frame();assert(!test_attempts&&!g_sc_record[1].enabled);
    /* The positive flag alone cannot resurrect stale state. A fresh
     * native observation permits a later backup of the rental asset. */
    g_sc_current=find_area(0,9);++g_sc_epoch;sc_note(b,1,0);
    schedule_frame();assert(test_attempts==1&&test_order[0]==1);
    assert(g_sc_record[1].enabled&&!sc_candidate(g_sc_record[1].copy,NULL));
    g_sc_current=find_area(0,10);++g_sc_epoch;
    assert(sc_candidate(g_sc_record[1].copy,NULL)==1);
    bit(221,0);sc_finish();
    assert(!sc_candidate(g_sc_record[1].copy,NULL)&&sc_candidate(g_sc_record[0].copy,NULL)==1);
    assert(test_seeds==4&&test_applies==8); /* 0 + 2 + 3 + 3 existing copies */
    puts("PASS: combined production sign registry and scheduler, urgent local coverage, variant identity, native precedence, condition retirement, speculative progression");
    return 0;
}
