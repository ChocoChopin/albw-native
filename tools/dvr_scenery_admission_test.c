/* Compare the production scheduler against its previous linear admission
 * walk, using the original ROM-authored registry and controlled native
 * constructor/clock boundaries. No game launch or save access. */
#define main sign_registry_main
#include "dvr_sign_registry_test.c"
#undef main
#include <time.h>

static ScRecord original_records[SC_MAX_RECORDS], input_records[SC_MAX_RECORDS];
static ScRecord reference_records[SC_MAX_RECORDS];
static unsigned original_count, original_authored, original_areas;
static unsigned create_order[SC_MAX_RECORDS], reference_order[SC_MAX_RECORDS];
static unsigned attempts, applies, seeds, clocks, intersects;
static unsigned fail_mod, create_delay, append_record;
static double test_clock;
static uint8_t visibility[SC_MAX_RECORDS];
static uint32_t rng=0x17b48c2du;
static uint32_t rnd(void){rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;return rng;}

static double test_now(void){++clocks;return test_clock;}
static void test_seed(void){
    ++seeds;
    if(append_record){
        assert(g_sc_count<SC_MAX_RECORDS);
        g_sc_record[g_sc_count++]=(ScRecord){.area=g_sc_current,.kind=9,.enabled=1,.authored=1};
    }
}
static void test_apply(ScRecord *s,DvrScApplyProfile *profile){assert(s->copy);assert(!profile);++applies;}
static int test_intersects(const ScRecord *s,const DvrVisibility *v){
    ++intersects;return !v||visibility[s-g_sc_record];
}
static int test_create(ScRecord *s){
    unsigned i=(unsigned)(s-g_sc_record);
    assert(i<g_sc_count&&attempts<SC_MAX_RECORDS&&!s->copy&&s->enabled&&s->retry<=g_plat_frames);
    create_order[attempts++]=i;test_clock+=create_delay;
    if(fail_mod&&i%fail_mod==0)return 0;
    s->copy=i+1;++g_sc_copy_count;return 1;
}
/* Previous production pass order and eligibility, excluding receipt output.
 * Keep the reference deliberately linear, with a fresh per-pass copy test. */
static void reference_frame(double start,double limit){
    if(!g_sc_enabled||g_full_course<0||g_sc_current<0)return;
    test_seed();
    unsigned created=0,attempted=0;
    int deferred=0,budgeted=limit>0.0&&g_sc_authored;
    unsigned budget=g_sc_authored?12:4;
    const DvrVisibility *v=g_sc_have_view?&g_sc_view:NULL;
    for(unsigned i=0;i<g_sc_count;i++)if(g_sc_record[i].copy)test_apply(g_sc_record+i,NULL);
    for(int pass=0;pass<(budgeted?4:3)&&attempted<budget&&!deferred;pass++)
        for(unsigned i=0;i<g_sc_count&&attempted<budget;i++){
            ScRecord *s=g_sc_record+i;
            if(s->copy||!s->enabled||s->retry>g_plat_frames)continue;
            if(budgeted){
                int current=s->area==g_sc_current;
                if(current!=(pass<2))continue;
                int priority=dvr_scenery_load_priority(s->authored,current,s->seen==g_sc_epoch,
                                                      !current&&test_intersects(s,v));
                if(priority!=pass)continue;
                if(!dvr_scenery_load_admit(priority,attempted,test_now()-start,limit)){
                    deferred=1;break;
                }
            }else{
                if(pass==0&&s->area!=g_sc_current)continue;
                if(pass==1&&(s->area==g_sc_current||!test_intersects(s,v)))continue;
                if(pass==2&&(!g_sc_authored||test_intersects(s,v)))continue;
            }
            if(!g_sc_authored&&(g_sc_copy_count>=SC_LEGACY_COPIES||
               g_sc_registry_cap<=SC_NATIVE_RESERVE||
               g_sc_registry_count+(int)created>=g_sc_registry_cap-SC_NATIVE_RESERVE))return;
            ++attempted;
            if(test_create(s))created++;
            else s->retry=g_plat_frames+600;
        }
    if(deferred)(void)test_now(); /* existing schedule receipt's elapsed read */
}

/* Suppress only printed fixture receipts. Their arguments have already
 * been evaluated (including the extra diagnostic clock read). */
static int quiet_print(FILE *f,const char *fmt,...){(void)f;(void)fmt;return 0;}
static size_t quiet_write(const void *p,size_t size,size_t n,FILE *f){(void)p;(void)size;(void)f;return n;}
#define sc_frame test_sc_frame
#define sc_seed_frame test_seed
#define sc_create test_create
#define sc_apply test_apply
#define sc_intersects test_intersects
#define now_ms test_now
#define fprintf quiet_print
#define fwrite quiet_write
#include "dvr_scenery_schedule.h"
#undef fwrite
#undef fprintf
#undef now_ms
#undef sc_intersects
#undef sc_apply
#undef sc_create
#undef sc_seed_frame
#undef sc_frame

static void seed_original(int course){
    g_sc_count=g_sc_copy_count=g_sc_authored_count=g_sc_flagged=g_sc_unsupported_srt=0;
    g_full_course=course;g_sc_course_read=-1;g_sc_wall_enabled=0;
    memset(g_sc_origin_valid,0,sizeof g_sc_origin_valid);sc_identity_clear();
    sc_course_origins();original_areas=0;
    for(int a=0;a<NT_SLOTS;a++)if(field_areas[a].course==course){
        size_t n=0;DvrByaml b;uint8_t *bytes=sc_byaml_read(field_areas[a].archive,"stage",&n);
        assert(bytes&&g_sc_origin_valid[a]&&dby_open(&b,bytes,n));
        sc_seed_records(&b,dby_get(&b,b.root,"System"),a,1);
        sc_seed_records(&b,dby_get(&b,b.root,"Objs"),a,0);
        free(bytes);++original_areas;
    }
    original_count=g_sc_count;original_authored=g_sc_authored_count;
    memcpy(original_records,g_sc_record,original_count*sizeof *g_sc_record);
    assert(original_count==original_authored&&original_count==(course==0?1121u:34u));
}
static void restore(unsigned n,unsigned copied,double spent){
    memcpy(g_sc_record,input_records,n*sizeof *g_sc_record);
    g_sc_count=n;g_sc_copy_count=copied;
    attempts=applies=seeds=clocks=intersects=0;test_clock=spent;
}
static void compare(unsigned n,unsigned copied,double spent,double limit){
    restore(n,copied,spent);reference_frame(0.0,limit);
    const unsigned ref_n=g_sc_count,ref_copied=g_sc_copy_count,ref_attempts=attempts;
    const unsigned ref_applies=applies,ref_seeds=seeds,ref_intersects=intersects,ref_clocks=clocks;
    const double ref_clock=test_clock;
    memcpy(reference_records,g_sc_record,ref_n*sizeof *g_sc_record);
    memcpy(reference_order,create_order,attempts*sizeof *create_order);
    restore(n,copied,spent);test_sc_frame(0.0,limit);
    assert(g_sc_count==ref_n&&g_sc_copy_count==ref_copied&&attempts==ref_attempts);
    assert(applies==ref_applies&&seeds==ref_seeds&&intersects==ref_intersects&&clocks==ref_clocks&&test_clock==ref_clock);
    assert(!memcmp(reference_records,g_sc_record,ref_n*sizeof *g_sc_record));
    assert(!memcmp(reference_order,create_order,attempts*sizeof *create_order));
}
static void random_cases(int course,unsigned cases){
    seed_original(course);
    for(unsigned k=0;k<cases;k++){
        unsigned n=original_count,copied=0;
        if(k%8==0)n=SC_MAX_RECORDS;
        else if(k%9==0)n=0;
        g_sc_enabled=1;g_full_course=course;g_sc_current=original_records[rnd()%original_count].area;
        g_sc_authored=k%5!=0;g_sc_have_view=k%3!=0;g_sc_epoch=9;g_plat_frames=101;
        g_sc_registry_cap=512;g_sc_registry_count=(int)(rnd()%400);
        fail_mod=k%7?0:17;create_delay=1+rnd()%4;append_record=n<SC_MAX_RECORDS&&k%11==0;
        for(unsigned i=0;i<n;i++){
            ScRecord *s=input_records+i;*s=original_records[i%original_count];
            s->copy=(k%4==0||rnd()%8!=0)?i+1:0;copied+=s->copy!=0;
            s->enabled=rnd()%6!=0;s->authored=rnd()%5!=0;
            s->seen=rnd()%2?g_sc_epoch:g_sc_epoch-1;
            s->retry=rnd()%5?0:g_plat_frames+600;
            visibility[i]=rnd()%2;
        }
        if(append_record)visibility[n]=1;
        compare(n,copied,k%3==0?20.0:0.0,k%4==0?0.0:4.0);
    }
    printf("course %d: %u original areas, %u records; %u exact scheduler parity cases\n",course,original_areas,original_count,cases);
}
static void reset_attempts(unsigned initial_copies){
    for(unsigned j=0;j<attempts;j++)g_sc_record[create_order[j]].copy=0;
    g_sc_copy_count=initial_copies;attempts=0;test_clock=0.;
}
static void bench_pattern(const char *name,unsigned initial_copies,double limit){
    compare(original_count,initial_copies,0.,limit);
    const unsigned repeats=20000;
    restore(original_count,initial_copies,0.);clock_t a=clock();
    for(unsigned k=0;k<repeats;k++){
        reference_frame(0.,limit);reset_attempts(initial_copies);
    }
    clock_t b=clock();unsigned expected=applies;
    restore(original_count,initial_copies,0.);clock_t c=clock();
    for(unsigned k=0;k<repeats;k++){
        test_sc_frame(0.,limit);reset_attempts(initial_copies);
    }
    clock_t d=clock();assert(applies==expected);
    printf("%s %u frames x %u original records, %u initial copies, refresh parity %u; old %.3f ms candidate %.3f ms\n",
           name,repeats,original_count,initial_copies,expected,1000.*(b-a)/CLOCKS_PER_SEC,1000.*(d-c)/CLOCKS_PER_SEC);
}
static void warm_bench(void){
    seed_original(0);
    g_sc_enabled=g_sc_authored=g_sc_have_view=1;g_full_course=0;
    g_sc_current=original_records[0].area;g_sc_epoch=9;g_plat_frames=101;
    g_sc_registry_cap=512;g_sc_registry_count=0;fail_mod=append_record=0;create_delay=2;
    for(unsigned i=0;i<original_count;i++){
        input_records[i]=original_records[i];input_records[i].copy=i+1;
    }
    bench_pattern("warm",original_count,4.);
    input_records[original_count-1].copy=0;
    input_records[original_count-1].enabled=0;
    bench_pattern("warm disabled pending",original_count-1,4.);
    for(unsigned i=0;i<original_count;i++){
        input_records[i]=original_records[i];input_records[i].copy=i+1;
        visibility[i]=1;
    }
    unsigned missing=0;
    for(unsigned i=0;i<original_count&&missing<5;i++)if(input_records[i].area==g_sc_current){
        input_records[i].copy=0;++missing;
    }
    assert(missing==5);
    bench_pattern("warm crossing",original_count-missing,4.);
    for(unsigned i=0;i<original_count;i++)input_records[i].copy=0;
    bench_pattern("cold",0,0.);
}
int main(int argc,char **argv){
    assert(sign_registry_main(argc,argv)==0);
    random_cases(0,1000);random_cases(1,1000);warm_bench();
    puts("PASS: exact original-corpus scheduling and lifecycle parity");return 0;
}
