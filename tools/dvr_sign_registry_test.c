/* Compile the actual production scenery/terrain translation unit. The
 * game-shaped inputs below are synthetic; the SARC lookup reads the real
 * original ROM. No actor constructor, GPU, or save data is used. */
#include "../native/runtime/neighbour_terrain.c"
#include <assert.h>

typedef struct {
    _Alignas(4) char model[0x190],holder[12],resource[0x88],material[0x2c],mesh[0x38];
    char mask[32],name[32],texture[32];
} FakeSign;
static struct {FakeSign signs[8];_Alignas(4) uint8_t events[0xc8],scene[0x60],map[0x1b0];} fixture;
char data_0070B728[4],data_00709DF8[4],data_0070C8E0[4];
long g_plat_frames;
static const char *rom_path;
const char *albw_rom_path(void){return rom_path;}
int dvr_visual_trace_frame(long frame){(void)frame;return 0;}
int albw_mem_ss_region(int i,uint8_t **base,uint32_t *size){
    if(i!=0)return -1;
    *base=(uint8_t *)&fixture;*size=sizeof fixture;return 0;
}

static int find_area(int course,int scene){
    for(int i=0;i<NT_SLOTS;i++)if(field_areas[i].course==course&&field_areas[i].scene==scene)return i;
    assert(0);return -1;
}
static const DvrSignPlacement *placement(int scene,int unq){
    for(unsigned i=0;i<DVR_SIGN_PLACEMENT_COUNT;i++){
        const DvrSignPlacement *p=dvr_sign_placements+i;
        if(p->course==0&&p->scene==scene&&p->unq==unq)return p;
    }
    assert(0);return NULL;
}
static uint32_t model(FakeSign *m,const DvrSignPlacement *p,int profile,int upper){
    memset(m,0,sizeof *m);
    strcpy(m->name,upper?"Signboard_Upper":"Signboard_Lower");
    strcpy(m->texture,profile==277?"Signboard":"SignboardRental");
    RSETP(m->model,0x50,m->holder);RSETP(m->holder,8,m->resource);
    RSETP(m->resource,0x84,m->name);RSETP(m->resource,0x34,m->material);
    RSETP(m->resource,0x40,m->mesh);RSETP(m->material,0x1c,m->texture);
    RF(m->resource,0x38,uint32_t)=RF(m->resource,0x44,uint32_t)=1;
    RSETP(m->model,0x28,m->mask);m->mask[0]=1;
    RF(m->model,0x30,uint8_t)=1;RF(m->model,M_FLAGS,uint32_t)=1;
    const float w[]={1,0,0,p->pos[0],0,1,0,p->pos[1],0,0,1,p->pos[2]};
    memcpy(m->model+M_WORLD,w,sizeof w);
    return GPTR_OF(m->model);
}
static void copy(unsigned index,unsigned slot){
    assert(index<g_sc_count&&slot<8);
    g_sc_record[index].copy=GPTR_OF(fixture.signs[slot].model);
    sc_index_copy(index);g_sc_copy_count++;
}
static void bit(int n,int value){
    uint8_t *v=fixture.events+0x48+n/8;
    if(value)*v|=(uint8_t)(1u<<(n%8));else *v&=(uint8_t)~(1u<<(n%8));
    sc_sign_sample_events();assert(g_sc_sign_events_valid);
}
static void archive_test(void){
    size_t n=0;uint8_t *raw;
    /* Both original resources expose the same model name; legacy name-only
     * lookup chooses the rental asset in a stage containing both. */
    raw=sc_read_archive("FieldLight10","Signboard_Upper",&n);
    assert(raw&&dvr_sign_asset_guard(278,raw,n));free(raw);
    for(int p=277;p<=278;p++)for(int upper=0;upper<2;upper++){
        raw=sc_read_archive_kind("FieldLight10",upper?"Signboard_Upper":"Signboard_Lower",p,&n);
        assert(raw&&dvr_sign_asset_guard(p,raw,n));free(raw);
    }
    raw=sc_read_archive_kind("FieldLight27","Signboard_Upper",277,&n);
    assert(raw&&dvr_sign_asset_guard(277,raw,n));free(raw);
    assert(!sc_read_archive_kind("FieldLight27","Signboard_Upper",278,&n));
    raw=sc_read_archive_kind("FieldLight35","Signboard_Upper",277,&n);
    assert(raw&&dvr_sign_asset_guard(277,raw,n));free(raw);
    romfs_close();
}
static void course_bit(unsigned n,int value){
    uint8_t *v=fixture.map+0x44+0x11c+n/8;
    if(value)*v|=(uint8_t)(1u<<(n%8));else *v&=(uint8_t)~(1u<<(n%8));
}
static void sign_frame(int scene){
    RF(fixture.scene,SM_SCENE,int32_t)=scene;
    sc_begin(NULL,0,1024);
    assert(g_sc_current==find_area(0,scene)&&!g_sc_wall_enabled);
}
static void course_sign_test(void){
    const DvrSignPlacement *p=placement(34,235);
    unsigned first=g_sc_count;
    assert(first==3&&dvr_sign_course_negative(p));
    uint32_t scene=GPTR_OF(fixture.scene),map=GPTR_OF(fixture.map);
    memcpy(data_00709DF8,&scene,4);memcpy(data_0070C8E0,&map,4);
    RF(fixture.scene,SM_COURSE,int8_t)=0;RF(fixture.scene,SM_PENDING,int8_t)=-1;
    /* Separate native instance slots for the two halves; the previous
     * sign records remain intact. Copy identities may be fake opaque keys. */
    uint32_t upper=model(&fixture.signs[0],p,277,1),lower=model(&fixture.signs[1],p,277,0);
    RSETP(fixture.map,0x40,fixture.map+0x44);sign_frame(32);
    assert(!g_sc_wall_flags_valid&&!g_sc_course_sign_seen); /* unrelated area: no bank read */
    RSETP(fixture.map,0x40,fixture.map+0x48);sign_frame(34);
    assert(!g_sc_wall_flags_valid);sc_note(upper,1,0);sc_note(lower,1,0);assert(g_sc_count==first);
    RSETP(fixture.map,0x40,fixture.map+0x44);
    course_bit(171,1);sign_frame(34);assert(!g_sc_wall_flags_valid);
    sc_note(upper,1,0);sc_note(lower,1,0);assert(g_sc_count==first&&g_sc_wall_flags_valid&&!g_sc_course_sign_seen);
    course_bit(171,0);course_bit(170,1);course_bit(172,1);bit(171,1);
    sign_frame(34);sc_note(upper,1,0);sc_note(lower,1,0);
    assert(g_sc_count==first+2&&g_sc_record[first].sign_key==g_sc_record[first+1].sign_key&&g_sc_course_sign_seen);
    assert(g_sc_record[first].kind==SC_SIGN_UPPER&&g_sc_record[first+1].kind==SC_SIGN_LOWER);
    copy(first,2);copy(first+1,3);
    uint32_t a=g_sc_record[first].copy,b=g_sc_record[first+1].copy;
    assert(!sc_candidate(a,NULL)&&!sc_candidate(b,NULL));
    sign_frame(32);sc_finish();assert(sc_candidate(a,NULL)==1&&sc_candidate(b,NULL)==1);
    course_bit(171,1);sign_frame(32);sc_finish();assert(!sc_candidate(a,NULL)&&!sc_candidate(b,NULL));
    course_bit(171,0);sign_frame(32);sc_finish();assert(!sc_candidate(a,NULL)&&!sc_candidate(b,NULL));
    /* A fresh native observation restores each half independently. */
    sign_frame(34);sc_note(upper,1,0);assert(!sc_candidate(a,NULL)&&!sc_candidate(b,NULL));
    sign_frame(32);sc_finish();assert(sc_candidate(a,NULL)==1&&!sc_candidate(b,NULL));
    sign_frame(34);sc_note(upper,1,0);sc_note(lower,1,0);
    sign_frame(32);sc_finish();assert(sc_candidate(a,NULL)==1&&sc_candidate(b,NULL)==1);
    RF(fixture.scene,SM_PENDING,int8_t)=1;sign_frame(32);sc_finish();
    assert(!g_sc_wall_flags_valid&&!sc_candidate(a,NULL)&&!sc_candidate(b,NULL));
    RF(fixture.scene,SM_PENDING,int8_t)=-1;sign_frame(32);sc_finish();
    assert(g_sc_wall_flags_valid&&!sc_candidate(a,NULL)&&!sc_candidate(b,NULL));
    sign_frame(34);sc_note(upper,1,0);sc_note(lower,1,0);
    RF(fixture.scene,SM_COURSE,int8_t)=1;sign_frame(32);sc_finish();
    assert(!g_sc_wall_flags_valid&&!sc_candidate(a,NULL)&&!sc_candidate(b,NULL));
    RF(fixture.scene,SM_COURSE,int8_t)=0;sign_frame(34);sc_note(upper,1,0);sc_note(lower,1,0);
    sign_frame(32);sc_finish();assert(sc_candidate(a,NULL)==1&&sc_candidate(b,NULL)==1);
    RSETP(fixture.map,0x40,fixture.map+0x48);sign_frame(32);sc_finish();
    assert(!g_sc_wall_flags_valid&&!sc_candidate(a,NULL)&&!sc_candidate(b,NULL));
    RSETP(fixture.map,0x40,fixture.map+0x44);sign_frame(32);sc_finish();
    assert(g_sc_wall_flags_valid&&!sc_candidate(a,NULL)&&!sc_candidate(b,NULL));
    assert(g_sc_count==first+2&&g_sc_record[2].kind==SC_RENTAL_UPPER&&!g_sc_record[2].enabled);
}
int main(int argc,char **argv){
    assert(argc==2);rom_path=argv[1];archive_test();
    uint32_t event=GPTR_OF(fixture.events);memcpy(data_0070B728,&event,4);
    sc_sign_sample_events();assert(g_sc_sign_events_valid);
    g_full_course=0;g_sc_enabled=1;g_sc_epoch=1;g_sc_current=find_area(0,26);
    const DvrSignPlacement *house=placement(26,54),*rental=placement(9,78);
    uint32_t upper=model(&fixture.signs[0],house,277,1),lower=model(&fixture.signs[1],house,277,0);
    uint32_t extra=model(&fixture.signs[2],house,278,1);
    sc_note(upper,1,0);sc_note(lower,1,0);sc_note(extra,1,0);
    assert(g_sc_count==2&&g_sc_record[0].sign_key==g_sc_record[1].sign_key);
    assert(g_sc_record[0].kind==SC_SIGN_UPPER&&g_sc_record[1].kind==SC_SIGN_LOWER);
    uint32_t new_upper=model(&fixture.signs[3],house,277,1);
    sc_note(new_upper,1,0);sc_note(upper,0,0);assert(g_sc_count==2&&g_sc_record[0].source==new_upper);
    copy(0,6);copy(1,7);
    assert(sc_candidate(g_sc_record[0].copy,NULL)==0&&sc_candidate(g_sc_record[1].copy,NULL)==0);
    g_sc_current=find_area(0,25);assert(!sc_candidate(g_sc_record[0].copy,NULL));
    ++g_sc_epoch;assert(sc_candidate(g_sc_record[0].copy,NULL)==1&&sc_candidate(g_sc_record[1].copy,NULL)==1);
    /* Exact post-submission receipt path, separately from allocation and
     * candidate selection. This fixture supplies the synthetic added count. */
    g_nt_coverage_probe=1;g_sc_drawn=g_sc_elements=0;
    sc_finish();
    albw_neighbour_note_resident_submission(g_sc_record[0].copy,1);
    albw_neighbour_note_resident_submission(g_sc_record[1].copy,1);
    assert(g_sc_drawn==2&&g_sc_elements==2);
    g_nt_coverage_probe=0;
    g_sc_current=find_area(0,26);sc_note(new_upper,1,0);sc_note(lower,1,0);
    /* Same continuously observed upper half, but a resource rebind to
     * the other profile. The old ordinary copy must not survive exit. */
    ++g_sc_epoch;strcpy(fixture.signs[3].texture,"SignboardRental");
    sc_note(new_upper,1,0);assert(g_sc_count==2&&!g_sc_record[0].enabled&&g_sc_record[1].enabled);
    g_sc_current=find_area(0,25);++g_sc_epoch;
    assert(!sc_candidate(g_sc_record[0].copy,NULL)&&sc_candidate(g_sc_record[1].copy,NULL)==1);
    g_sc_current=find_area(0,26);strcpy(fixture.signs[3].texture,"Signboard");
    sc_note(new_upper,1,0);sc_note(lower,1,0);assert(g_sc_record[0].enabled);
    /* Unrecognized material and pointer reuse have different meanings.
     * Reuse in another area cannot retire a previous area's snapshot. */
    g_sc_current=find_area(0,25);++g_sc_epoch;strcpy(fixture.signs[3].texture,"unknown");
    sc_note(new_upper,1,0);assert(g_sc_record[0].enabled);
    g_sc_current=find_area(0,26);sc_note(new_upper,1,0);assert(!g_sc_record[0].enabled);
    strcpy(fixture.signs[3].texture,"Signboard");sc_note(new_upper,1,0);sc_note(lower,1,0);
    assert(g_sc_record[0].enabled);
    ++g_sc_epoch;RF(fixture.signs[3].model,M_WORLD+7*4,float)+=1;
    sc_note(new_upper,1,0);assert(g_sc_count==2&&!g_sc_record[0].enabled);
    g_sc_current=find_area(0,25);++g_sc_epoch;
    assert(!sc_candidate(g_sc_record[0].copy,NULL)&&sc_candidate(g_sc_record[1].copy,NULL)==1);

    g_sc_current=find_area(0,9);++g_sc_epoch;
    uint32_t rent=model(&fixture.signs[4],rental,278,1);
    sc_note(rent,1,0);assert(g_sc_count==2); /* flag233 is false */
    bit(221,1);sc_note(rent,1,0);assert(g_sc_count==3&&g_sc_record[2].kind==SC_RENTAL_UPPER);
    copy(2,5);g_sc_current=find_area(0,10);++g_sc_epoch;
    assert(sc_candidate(g_sc_record[2].copy,NULL)==1);
    bit(229,1);assert(!sc_candidate(g_sc_record[2].copy,NULL));sc_finish();
    bit(229,0);assert(!sc_candidate(g_sc_record[2].copy,NULL)); /* never stale resurrection */
    g_sc_current=find_area(0,9);++g_sc_epoch;sc_note(rent,1,0);
    assert(g_sc_count==3&&g_sc_record[2].enabled&&!sc_candidate(g_sc_record[2].copy,NULL));
    g_sc_current=find_area(0,10);++g_sc_epoch;assert(sc_candidate(g_sc_record[2].copy,NULL)==1);
    bit(221,0);sc_finish();assert(!sc_candidate(g_sc_record[2].copy,NULL));
    course_sign_test();
    puts("PASS: actual SARC selection, exact sign registry identity, native precedence, broken half and event/course conditional retirement/reactivation");
    return 0;
}
