/* Included after scenery producers, once per translation unit. The host
 * fixture includes this same scheduler with controlled constructor/clock
 * boundaries. Placement, resource selection and lifetime remain in the
 * existing producers. */
static void sc_frame(double residency_start,double residency_limit){
    if(!g_sc_enabled||g_full_course<0||g_sc_current<0)return;
    sc_seed_frame();
    unsigned created=0,attempted=0,urgent=0;
    int deferred=0;
    int budgeted=residency_limit>0.0&&g_sc_authored;
    unsigned budget=g_sc_authored?12:4;
    const DvrVisibility *v=g_sc_have_view?&g_sc_view:NULL;
    /* Construction is course-lifetime: only an initially copy-free record
     * can need admission after this frame's seed. Collect those slots while
     * refreshing existing copies in the original order. There are no saved
     * host pointers or persistent queue state, and retry/enable/priority
     * are still evaluated live for each candidate in each pass. */
    /* When most slots are still cold, the original sequential walk can
     * reach its admission cap before it would benefit from an index. */
    int indexed=g_sc_copy_count>g_sc_count/2;
    uint32_t pending[(sizeof g_sc_record/sizeof *g_sc_record+31)/32];
    unsigned words=0;
    if(indexed)memset(pending,0,sizeof pending);
    int timed=env_int("ALBW_DVR_TRANSITION_PROFILE",0)>0;
    DvrScApplyProfile apply={0};
    double apply_start=timed?now_ms():0.;
    for(unsigned i=0;i<g_sc_count;i++){
        ScRecord *s=g_sc_record+i;
        if(s->copy)sc_apply(s,timed?&apply:NULL);
        else if(indexed){pending[i>>5]|=UINT32_C(1)<<(i&31);words=(i>>5)+1;}
    }
    if(timed){
        double elapsed=now_ms()-apply_start;
        if(apply.light_calls||elapsed>=1.||g_plat_frames%600==0)
            fprintf(stderr,"DVR_TRANSITION_SCENERY_APPLY: f=%ld visited=%u dirty_only=%u light_only=%u both=%u light_calls=%u ms=%.3f\n",
                g_plat_frames,apply.visited,apply.dirty_only,apply.light_only,apply.both,apply.light_calls,elapsed);
    }
    /* Warm active scenery before the transition, then retain previously
     * observed scenery. No player distance test; registry headroom is a
     * safety constraint, not a visibility criterion. */
    for(int pass=0;(!indexed||words)&&pass<(budgeted?4:3)&&attempted<budget&&!deferred;pass++)
        for(unsigned i=0;i<g_sc_count&&attempted<budget;i++){
            if(indexed){
                unsigned word=i>>5;
                if(word>=words)break;
                uint32_t bits=pending[word]&(UINT32_MAX<<(i&31));
                while(!bits&&++word<words)bits=pending[word];
                if(!bits)break;
                i=(word<<5)+(unsigned)__builtin_ctz(bits);
            }
            ScRecord *s=g_sc_record+i;
            if(s->copy||!s->enabled||s->retry>g_plat_frames)continue;
            if(budgeted){
                int current=s->area==g_sc_current;
                if(current!=(pass<2))continue;
                int priority=dvr_scenery_load_priority(s->authored,current,s->seen==g_sc_epoch,
                                                      !current&&sc_intersects(s,v));
                if(priority!=pass)continue;
                if(!dvr_scenery_load_admit(priority,attempted,now_ms()-residency_start,residency_limit)){
                    deferred=1;break;
                }
                if(priority==0)urgent++;
            }else{
                if(pass==0&&s->area!=g_sc_current)continue;
                if(pass==1&&(s->area==g_sc_current||!sc_intersects(s,v)))continue;
                if(pass==2&&(!g_sc_authored||sc_intersects(s,v)))continue;
            }
            if(!g_sc_authored&&(g_sc_copy_count>=SC_LEGACY_COPIES||
               g_sc_registry_cap<=SC_NATIVE_RESERVE||
               g_sc_registry_count+(int)created>=g_sc_registry_cap-SC_NATIVE_RESERVE)){
                static long reported=-1000;
                if(g_plat_frames-reported>600){
                    reported=g_plat_frames;
                    fprintf(stderr,"DVR_SCENERY_CAPACITY: f=%ld records=%u copies=%u models=%d/%d\n",
                        g_plat_frames,g_sc_count,g_sc_copy_count,g_sc_registry_count,g_sc_registry_cap);
                }
                return;
            }
            ++attempted;
            if(sc_create(s)){
                created++;
                if(indexed)pending[i>>5]&=~(UINT32_C(1)<<(i&31));
            }
            else{s->retry=g_plat_frames+600;fprintf(stderr,"DVR_SCENERY_MISSING: %s %s\n",
                     field_areas[s->area].archive,sc_names[s->kind]);}
        }
    if(deferred){
        char receipt[192];
        int n=snprintf(receipt,sizeof receipt,"DVR_SCENERY_SCHEDULE: f=%ld attempted=%u created=%u urgent=%u elapsed_ms=%.3f limit_ms=%.3f\n",
            g_plat_frames,attempted,created,urgent,now_ms()-residency_start,residency_limit);
        if(n>0&&(size_t)n<sizeof receipt)fwrite(receipt,1,(size_t)n,stderr);
    }
    if(g_plat_frames%600==0){
        if(nt_periodic_detail()){
            unsigned visible=0;
            for(unsigned i=0;i<g_sc_count;i++)if(g_sc_record[i].copy&&sc_candidate(g_sc_record[i].copy,v)>0)visible++;
            fprintf(stderr,"DVR_SCENERY: f=%ld scene=%d records=%u copies=%u visible_candidates=%u drawn=%u elements=%u authored=%u areas=%u\n",
                g_plat_frames,field_areas[g_sc_current].scene,g_sc_count,g_sc_copy_count,visible,g_sc_drawn,g_sc_elements,
                g_sc_authored_count,g_sc_authored_areas);
        }else fprintf(stderr,"DVR_SCENERY_HEALTH: f=%ld scene=%d records=%u copies=%u drawn=%u elements=%u authored=%u areas=%u\n",
                g_plat_frames,field_areas[g_sc_current].scene,g_sc_count,g_sc_copy_count,g_sc_drawn,g_sc_elements,
                g_sc_authored_count,g_sc_authored_areas);
        if(g_sc_tree_compat)
            fprintf(stderr,"DVR_SCENERY_TREE: f=%ld course=%d scene=%d area_offscreen_records=%u total_offscreen_records=%u boundary_reuses=%u\n",
                    g_plat_frames,g_full_course,field_areas[g_sc_current].scene,g_sc_tree_area_offscreen[g_sc_current],
                    g_sc_tree_offscreen_records,g_sc_tree_boundary_reuses);
    }
}
