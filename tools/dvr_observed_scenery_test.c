/* Real production registry, original stage BYAML, and controlled live model
 * and flag-bank inputs. No game constructor, GL, or save writes. */
#define main sign_registry_main
#include "dvr_sign_registry_test.c"
#undef main

static const char *family_name(int family){
    switch(family){
        case DVR_OBS_GRASS:return "GrassLight";
        case DVR_OBS_LAWN:return "LawnLight";
        case DVR_OBS_ROCK:return "RockSLight";
        default:assert(0);return NULL;
    }
}
static uint32_t scenery_model(unsigned slot,const char *name,const float home[3]){
    DvrSignPlacement p={.pos={home[0],home[1],home[2]}};
    uint32_t value=model(fixture.signs+slot,&p,277,1);
    strcpy(fixture.signs[slot].name,name);
    return value;
}
static void reset_registry(void){
    memset(&fixture,0,sizeof fixture);
    memset(g_sc_record,0,sizeof g_sc_record);
    memset(sc_model_slot,0,sizeof sc_model_slot);
    g_sc_count=g_sc_copy_count=g_sc_epoch=g_sc_authored_count=0;
    g_sc_course_read=-1;g_sc_course_sign_seen=g_sc_conditional_course_seen=0;
    g_sc_sign_events_valid=g_sc_wall_flags_valid=0;
    g_nt_coverage_probe=0;g_full_course=0;
    sc_identity_clear();
    uint32_t event=GPTR_OF(fixture.events),scene=GPTR_OF(fixture.scene),map=GPTR_OF(fixture.map);
    memcpy(data_0070B728,&event,4);memcpy(data_00709DF8,&scene,4);memcpy(data_0070C8E0,&map,4);
    RF(fixture.scene,SM_COURSE,int8_t)=0;RF(fixture.scene,SM_PENDING,int8_t)=-1;
    RSETP(fixture.map,0x40,fixture.map+0x44);
}
static void flags(const DvrObservedScenery *p,int allowed){
    if(p->scene==1){bit(173,allowed);course_bit(138,0);}
    else if(p->scene==5)bit(269,!allowed);
    else if(p->scene==13)bit(685,!allowed);
    else assert(0);
}
static void exact_home(unsigned key){
    const DvrObservedScenery *p=dvr_observed_scenery_get(key);
    assert(p);
    reset_registry();
    uint32_t native=scenery_model(0,family_name(p->family),p->home);
    float *w=(float *)(fixture.signs[0].model+M_WORLD);
    int kind=sc_kind(family_name(p->family)),area=find_area(0,p->scene);
    assert(sc_conditional_family(kind)==p->family);
    assert(dvr_observed_scenery_match(0,p->scene,p->family,w)==key);
    assert(!dvr_observed_scenery_match(1,p->scene,p->family,w));
    assert(!dvr_observed_scenery_match(0,26,p->family,w));
    assert(!dvr_observed_scenery_match(0,p->scene,0,w));
    w[7]+=.5f;assert(!dvr_observed_scenery_match(0,p->scene,p->family,w));w[7]-=.5f;
    flags(p,0);sign_frame(p->scene);
    FakeSign blocked=fixture.signs[0];
    sc_note(native,1,0);assert(g_sc_count==0); /* native remains authoritative */
    assert(!memcmp(&blocked,&fixture.signs[0],sizeof blocked));
    flags(p,1);sign_frame(26);
    sc_note(native,1,0);assert(g_sc_count==0); /* outgoing cannot admit */
    sign_frame(p->scene);
    sc_note(native,0,1);assert(g_sc_count==0); /* no speculative optical admission */
    FakeSign before=fixture.signs[0];
    sc_note(native,1,0);
    assert(!memcmp(&before,&fixture.signs[0],sizeof before));
    assert(g_sc_count==1&&g_sc_record[0].conditional_key==key&&g_sc_record[0].observed&&
           !g_sc_record[0].authored&&g_sc_record[0].enabled);
    assert(g_sc_record[0].mask_bytes==1&&g_sc_record[0].mask[0]==1&&g_sc_record[0].pass_mask==1);
    assert(sc_find_home(area,kind,w,1)==g_sc_count&&sc_find_home(area,kind,w,0)==g_sc_count);
    copy(0,2);uint32_t resident=g_sc_record[0].copy;
    assert(sc_candidate(resident,NULL)==0);
    /* The same exact home is not a second snapshot if a source is observed
     * again during this submission epoch. A foreign zero-draw observation
     * cannot erase the positive native source. */
    uint32_t other=scenery_model(1,family_name(p->family),p->home);
    RF(fixture.signs[1].model,0x30,uint8_t)=0;
    sc_note(other,0,0);assert(g_sc_count==1&&g_sc_record[0].source==native&&g_sc_record[0].enabled);
    sc_identity_clear(); /* append-only index rebuild, never a second copy */
    sc_note(native,1,0);assert(g_sc_count==1);
    sign_frame(26);sc_finish();assert(sc_candidate(resident,NULL)==1);
    flags(p,0);sign_frame(26);
    assert(!sc_candidate(resident,NULL));sc_finish();assert(!g_sc_record[0].enabled);
    flags(p,1);sign_frame(26);sc_finish();assert(!sc_candidate(resident,NULL));
    /* Neither a non-draw observation nor an outgoing positive draw can
     * resurrect a retired copy. A fresh native current-area draw can. */
    sc_note(native,1,0);assert(!g_sc_record[0].enabled);
    sign_frame(p->scene);sc_note(native,0,1);assert(!g_sc_record[0].enabled);
    sc_note(native,1,0);assert(g_sc_count==1&&g_sc_record[0].enabled);
    fixture.signs[0].mask[0]=0;
    sc_note(native,0,0);assert(g_sc_record[0].mask[0]==0); /* exact native node state, no substitute mask */
    fixture.signs[0].mask[0]=1;
    sc_note(native,1,0);assert(g_sc_record[0].mask[0]==1);
    RF(fixture.signs[0].model,0x30,uint8_t)=0;
    sc_note(native,0,0);assert(!g_sc_record[0].enabled); /* explicit native state wins */
    RF(fixture.signs[0].model,0x30,uint8_t)=1;
    sc_note(native,1,0);assert(g_sc_count==1&&g_sc_record[0].enabled);
    sign_frame(26);sc_finish();assert(sc_candidate(resident,NULL)==1);
    /* No event owner: fail closed, including a recovered owner on the next
     * frame. The original sampled bits must never serve as a stale grant. */
    uint32_t event=GPTR_OF(fixture.events);memset(data_0070B728,0,4);
    sign_frame(26);sc_finish();assert(!sc_candidate(resident,NULL));
    memcpy(data_0070B728,&event,4);sign_frame(26);sc_finish();assert(!sc_candidate(resident,NULL));
    sign_frame(p->scene);sc_note(native,1,0);assert(g_sc_record[0].enabled);
    if(p->scene==1){
        assert(g_sc_conditional_course_seen&&g_sc_wall_flags_valid);
        /* Distinct original domains; neighbouring bits are not substitutes. */
        bit(138,1);bit(172,1);bit(174,1);course_bit(173,1);
        course_bit(137,1);course_bit(139,1);sign_frame(26);sc_finish();assert(sc_candidate(resident,NULL)==1);
        course_bit(138,1);sign_frame(26);sc_finish();assert(!sc_candidate(resident,NULL));
        course_bit(138,0);sign_frame(26);sc_finish();assert(!sc_candidate(resident,NULL));
        sign_frame(1);sc_note(native,1,0);assert(g_sc_record[0].enabled);
        RSETP(fixture.map,0x40,fixture.map+0x48);sign_frame(26);sc_finish();
        assert(!g_sc_wall_flags_valid&&!sc_candidate(resident,NULL));
        RSETP(fixture.map,0x40,fixture.map+0x44);sign_frame(26);sc_finish();assert(!sc_candidate(resident,NULL));
        sign_frame(1);sc_note(native,1,0);assert(g_sc_record[0].enabled);
        RF(fixture.scene,SM_PENDING,int8_t)=1;sign_frame(26);sc_finish();
        assert(!g_sc_wall_flags_valid&&!sc_candidate(resident,NULL));
        RF(fixture.scene,SM_PENDING,int8_t)=-1;sign_frame(26);sc_finish();assert(!sc_candidate(resident,NULL));
    }else assert(!g_sc_conditional_course_seen&&!g_sc_wall_flags_valid);
}
static void original_seeding(void){
    reset_registry();g_sc_authored=1;g_sc_wall_enabled=0;sc_course_origins();
    for(int scene=1;scene<=13;scene+=scene==1?4:8){
        int a=find_area(0,scene);DvrByaml b;size_t n=0;
        uint8_t *bytes=sc_byaml_read(field_areas[a].archive,"stage",&n);
        assert(bytes&&g_sc_origin_valid[a]&&dby_open(&b,bytes,n));
        sc_seed_records(&b,dby_get(&b,b.root,"System"),a,1);
        sc_seed_records(&b,dby_get(&b,b.root,"Objs"),a,0);free(bytes);
        for(unsigned i=0;i<g_sc_count;i++){
            ScRecord *s=g_sc_record+i;
            assert(s->authored&&!s->conditional_key);
            assert(!dvr_observed_scenery_match(0,field_areas[s->area].scene,sc_conditional_family(s->kind),s->world));
        }
    }
    assert(g_sc_count>0&&g_sc_flagged>=DVR_OBS_SCENERY_COUNT);
    printf("Original stage seeding: %u unconditional records, no conditional homes\n",g_sc_count);
}
static void ownership(void){
    reset_registry();const DvrObservedScenery *p=dvr_observed_scenery_get(1);
    assert(p->scene==1);flags(p,1);
    uint32_t native=scenery_model(0,family_name(p->family),p->home);
    sign_frame(1);sc_note(native,1,0);assert(g_sc_count==1);copy(0,2);
    uint32_t resident=g_sc_record[0].copy;
    /* Continuous source moved from exact home. Do not promote the new pose
     * to a flag-independent snapshot; even a positive native draw is not
     * proof that it is a distinct authored placement. */
    sign_frame(1);RF(fixture.signs[0].model,M_WORLD+3*4,float)+=2.25f;
    sc_note(native,1,0);assert(g_sc_count==1&&!g_sc_record[0].enabled);
    sign_frame(1);sc_note(native,1,0);assert(g_sc_count==1&&!g_sc_record[0].enabled);
    RF(fixture.signs[0].model,M_WORLD+3*4,float)=p->home[0];
    sc_note(native,1,0);assert(g_sc_count==1&&g_sc_record[0].enabled);
    /* A distinct unconditional native owner at another home remains
     * independent, including when the original pointer is recycled in a
     * different scene. No cross-area retirement or conditional takeover. */
    float new_home[]={-16,0,-48};
    sign_frame(10);assert(scenery_model(0,"RockSLight",new_home)==native);
    sc_note(native,1,0);assert(g_sc_count==2&&!g_sc_record[1].conditional_key&&g_sc_record[0].enabled);
    copy(1,3);uint32_t other=g_sc_record[1].copy;
    sign_frame(26);sc_finish();assert(sc_candidate(resident,NULL)==1&&sc_candidate(other,NULL)==1);
    flags(p,0);sign_frame(26);sc_finish();assert(!sc_candidate(resident,NULL)&&sc_candidate(other,NULL)==1);
    flags(p,1);sign_frame(26);sc_finish();assert(!sc_candidate(resident,NULL)&&sc_candidate(other,NULL)==1);

    /* An already observed ordinary home in the same area retains native
     * precedence even if the old conditional pointer is now reused there. */
    reset_registry();flags(p,1);native=scenery_model(0,"RockSLight",p->home);
    sign_frame(1);sc_note(native,1,0);assert(g_sc_count==1);copy(0,2);
    float same_area_home[]={p->home[0]+2.25f,p->home[1],p->home[2]};
    uint32_t ordinary=scenery_model(1,"RockSLight",same_area_home);
    sc_note(ordinary,1,0);assert(g_sc_count==2&&!g_sc_record[1].conditional_key);copy(1,3);
    sign_frame(1);assert(scenery_model(0,"RockSLight",same_area_home)==native);
    sc_note(native,1,0);
    assert(g_sc_count==2&&!g_sc_record[0].enabled&&g_sc_record[1].source==native&&g_sc_record[1].enabled);
    assert(!sc_candidate(g_sc_record[1].copy,NULL));
    flags(p,0);sign_frame(26);sc_finish();
    assert(!sc_candidate(g_sc_record[0].copy,NULL)&&sc_candidate(g_sc_record[1].copy,NULL)==1);
}
static void rock_roles(unsigned key){
    const DvrObservedScenery *p=dvr_observed_scenery_get(key);
    assert(p&&p->family==DVR_OBS_ROCK);
    reset_registry();
    uint32_t a=scenery_model(0,"RockSLight",p->home),b=scenery_model(1,"RockSLightB",p->home);
    int area=find_area(0,p->scene),ka=sc_kind("RockSLight"),kb=sc_kind("RockSLightB");
    assert(sc_conditional_family(kb)==DVR_OBS_ROCK&&sc_conditional_role(kb)==1);
    flags(p,0);sign_frame(p->scene);sc_note(b,1,0);assert(!g_sc_count);
    flags(p,1);sign_frame(p->scene);sc_note(b,0,1);assert(!g_sc_count);
    /* Both orders occur; a positive observation of one role cannot admit
     * its sibling, even though the stage identity and predicate agree. */
    int reverse=key&1;
    uint32_t first=reverse?b:a,second=reverse?a:b;
    int kfirst=reverse?kb:ka,ksecond=reverse?ka:kb;
    sc_note(first,1,0);assert(g_sc_count==1&&sc_find_conditional(area,kfirst,key)==0);
    assert(sc_find_conditional(area,ksecond,key)==g_sc_count);
    sc_note(second,1,0);assert(g_sc_count==2&&sc_find_conditional(area,ksecond,key)==1);
    sc_identity_clear();
    unsigned ia=sc_find_conditional(area,ka,key),ib=sc_find_conditional(area,kb,key);
    assert(ia<2&&ib<2&&ia!=ib&&g_sc_record[ia].source==a&&g_sc_record[ib].source==b);
    copy(ia,2);copy(ib,3);
    uint32_t ca=g_sc_record[ia].copy,cb=g_sc_record[ib].copy;
    assert(!sc_candidate(ca,NULL)&&!sc_candidate(cb,NULL));
    sign_frame(26);sc_finish();assert(sc_candidate(ca,NULL)==1&&sc_candidate(cb,NULL)==1);
    if(key==1){
        g_nt_coverage_probe=1;g_sc_drawn=g_sc_elements=0;
        albw_neighbour_note_resident_submission(ca,1);
        albw_neighbour_note_resident_submission(cb,1);
        assert(g_sc_drawn==2&&g_sc_elements==2);
        g_nt_coverage_probe=0;
    }
    sign_frame(p->scene);sc_note(a,1,0);
    RF(fixture.signs[1].model,0x30,uint8_t)=0;sc_note(b,0,0);
    assert(g_sc_record[ia].enabled&&!g_sc_record[ib].enabled);
    RF(fixture.signs[1].model,0x30,uint8_t)=1;sc_note(b,1,0);
    flags(p,0);sign_frame(26);sc_finish();assert(!sc_candidate(ca,NULL)&&!sc_candidate(cb,NULL));
    flags(p,1);sign_frame(26);sc_finish();assert(!sc_candidate(ca,NULL)&&!sc_candidate(cb,NULL));
    sign_frame(p->scene);sc_note(b,1,0);sc_note(a,0,1);
    assert(!g_sc_record[ia].enabled&&g_sc_record[ib].enabled&&g_sc_count==2);
    sign_frame(26);sc_finish();assert(!sc_candidate(ca,NULL)&&sc_candidate(cb,NULL)==1);
}
int main(int argc,char **argv){
    assert(sign_registry_main(argc,argv)==0); /* existing accepted sign behavior */
    g_sc_flagged=g_sc_unsupported_srt=0;
    original_seeding();
    for(unsigned key=1;key<=DVR_OBS_SCENERY_COUNT;key++)exact_home(key);
    unsigned rocks=0;
    for(unsigned key=1;key<=DVR_OBS_SCENERY_COUNT;key++)
        if(dvr_observed_scenery_get(key)->family==DVR_OBS_ROCK){rock_roles(key);rocks++;}
    assert(rocks==40);
    ownership();romfs_close();
    puts("PASS: all 72 exact original homes, observed-only admission, native precedence, explicit state, flag/owner retirement, fresh reactivation, and source reuse");
    puts("PASS: both original MassRock model roles at all 40 conditional rock homes, independent admission and lifetime");
    return 0;
}
