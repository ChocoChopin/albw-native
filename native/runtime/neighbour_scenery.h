/* Included by neighbour_terrain.c: render-only copies of native overworld
 * scenery. No actor, collision, event, resource-manager or dying-scene
 * pointer is retained by a copy. All resources are independently loaded
 * from the ROM; transforms and mesh visibility are value snapshots.
 *
 * Native scene objects always own gameplay and rendering while their
 * area is active. On a scroll, use the resident copy as soon as the
 * outgoing native object stops submitting. Keep the snapshots for all
 * visited tiles; select draw instances by the binocular optical packet,
 * never by distance to Link.
 */
#include "dvr_tree_scenery_policy.h"
#include "dvr_authored_stage.h"
#include "dvr_sign_scenery_policy.h"
#include "dvr_breakwall_policy.h"
#include "dvr_observed_scenery_policy.h"
#include "dvr_residency_budget.h"
enum { SC_MAX_RECORDS=4096, SC_LEGACY_COPIES=192, SC_MAX_RESOURCES=256,
       SC_HEAP_SIZE=32*1024*1024, SC_NATIVE_RESERVE=128, SC_MASK_BYTES=32,
       SC_GRASS_LIGHT=0,SC_LAWN_LIGHT=2,SC_ROCK_LIGHT=18,SC_ROCK_LIGHT_B=19,
       SC_SIGN_UPPER=29,SC_SIGN_LOWER=30,SC_RENTAL_UPPER=34,SC_RENTAL_LOWER=35,
       SC_BREAKWALL_FIRST=36 };
static const char *const sc_names[]={
    "GrassLight","GrassDark","LawnLight","LawnDark","ShrubLight","ShrubDark",
    "TileTornado","YukaPeraWind","YukaPeraDark",
    "TreeLight","TreeDark","TreeSmall","TreeApple",
    "TreeStumpLight","TreeStumpDark","TreeLightYellow","TreeDarkYellow","TreeDarkRed",
    "RockSLight","RockSLightB","RockLLight","RockLLightB",
    "RockSDark","RockSDarkB","RockLDark","RockLDarkB",
    "HammerStopLight","HammerStopDark","Scarecrow","Signboard_Upper","Signboard_Lower",
    /* BCH model names (distinct from the corresponding actor names).
     * Append rather than renumber existing saved ScRecord.kind values. */
    "TreeLight_Yellow","TreeDark_Yellow","TreeDark_Red",
    /* Separate resource-cache identity despite identical model names. */
    "Signboard_Upper","Signboard_Lower",
    "WallBreakO33A","WallBreakO33B","WallBreakFieldLight"
};
_Static_assert(sizeof sc_names/sizeof *sc_names==SC_BREAKWALL_FIRST+DVR_BREAKWALL_COUNT,"scenery kind ordering");
typedef struct {
    int area,kind;
    uint32_t source,seen,copy;
    unsigned submitted,enabled,mask_bytes,pass_mask;
    unsigned authored,observed,dirty,detached,batch_ok;
    float home[3],world[12];
    uint8_t mask[SC_MASK_BYTES];
    long retry;
    unsigned sign_key,conditional_key;
} ScRecord;
typedef struct {int kind,area;uint32_t res,mres;int batch_ok;} ScResource;
static ScRecord g_sc_record[SC_MAX_RECORDS];
static ScResource g_sc_resource[SC_MAX_RESOURCES];
static unsigned g_sc_count,g_sc_res_count,g_sc_copy_count,g_sc_epoch,g_sc_drawn,g_sc_elements;
static uint32_t g_sc_block,g_sc_heap;
static int g_sc_current=-1,g_sc_registry_count,g_sc_registry_cap;
static DvrVisibility g_sc_view;
static int g_sc_have_view,g_sc_enabled,g_sc_tree_compat,g_sc_authored;
/* Synchronous model construction only. Never make a concurrent native
 * constructor inherit the detached render-only registration policy. */
static _Thread_local int g_sc_build_detached;
static unsigned char g_sc_seeded[NT_SLOTS],g_sc_origin_valid[NT_SLOTS];
static float g_sc_origin[NT_SLOTS][3];
static int g_sc_course_read=-1;
static uint8_t g_sc_sign_events[DVR_SIGN_EVENT_BYTES];
static int g_sc_sign_events_valid;
static int g_sc_course_sign_seen,g_sc_conditional_course_seen;
/* The validated course bank also supplies the exact FieldLight35 sign
 * predicate; its lifetime is independent of the wall rendering toggle. */
static uint8_t g_sc_wall_flags[DVR_COURSE_FLAG_BYTES];
static int g_sc_wall_flags_valid,g_sc_wall_enabled;
static uint32_t g_sc_wall_common;
/* Exact private resource under synchronous native setup. Publish only the
 * resource identity; an unrelated native model/file pair cannot match. */
static uint32_t g_sc_wall_bind_res;
static int g_sc_wall_common_tried,g_sc_wall_common_valid;
static unsigned g_sc_authored_count,g_sc_authored_areas,g_sc_flagged,g_sc_unsupported_srt;
int albw_dvr_scenery_detached_build(void){return g_sc_build_detached;}
static unsigned sc_model_slot[8192]; /* open-addressed copy identity -> record + 1 */
static unsigned sc_hash(uint32_t model){return ((model>>4)*2654435761u)&8191u;}
static void sc_index_copy(unsigned i){
    unsigned slot=sc_hash(g_sc_record[i].copy);
    while(sc_model_slot[slot])slot=(slot+1)&8191u;
    sc_model_slot[slot]=i+1;
}
static unsigned g_sc_tree_offscreen_records,g_sc_tree_boundary_reuses;
static unsigned g_sc_tree_area_offscreen[NT_SLOTS];

/* Records are append-only until sc_clear; area and kind are assigned once.
 * Keep both orders because continuous tree identity may span two area
 * rectangles, while ordinary observations and authored placement lookup
 * can only match their own area. Indices are 1-based, never guest pointers.
 * Appending preserves the original first-match choice even for duplicates. */
enum { SC_KINDS=sizeof sc_names/sizeof *sc_names };
_Static_assert(SC_MAX_RECORDS<UINT16_MAX,"scenery identity index width");
typedef struct {uint16_t first,last;} ScIdentityList;
static ScIdentityList g_sc_kind_list[SC_KINDS],g_sc_area_kind_list[NT_SLOTS][SC_KINDS];
static uint16_t g_sc_kind_next[SC_MAX_RECORDS],g_sc_area_kind_next[SC_MAX_RECORDS];
/* Original conditional key and native model role -> append-only slot.
 * MassRock owns two distinct resources at the same System child pose;
 * neither one's observation authorizes the other. */
static uint16_t g_sc_conditional_slot[2][DVR_OBS_SCENERY_COUNT];
static unsigned sc_conditional_role(int kind){return kind==SC_ROCK_LIGHT_B;}
static unsigned g_sc_identity_count;
static void sc_identity_clear(void){
    memset(g_sc_kind_list,0,sizeof g_sc_kind_list);
    memset(g_sc_area_kind_list,0,sizeof g_sc_area_kind_list);
    memset(g_sc_kind_next,0,sizeof g_sc_kind_next);
    memset(g_sc_area_kind_next,0,sizeof g_sc_area_kind_next);
    memset(g_sc_conditional_slot,0,sizeof g_sc_conditional_slot);
    g_sc_identity_count=0;
}
static void sc_identity_append(ScIdentityList *list,uint16_t *next,unsigned i){
    uint16_t entry=(uint16_t)(i+1);
    next[i]=0;
    if(list->last)next[list->last-1]=entry;else list->first=entry;
    list->last=entry;
}
static void sc_identity_sync(void){
    if(g_sc_identity_count>g_sc_count)sc_identity_clear();
    while(g_sc_identity_count<g_sc_count){
        unsigned i=g_sc_identity_count++;
        const ScRecord *s=g_sc_record+i;
        if((unsigned)s->kind>=SC_KINDS)continue;
        if(s->conditional_key&&s->conditional_key<=DVR_OBS_SCENERY_COUNT){
            uint16_t *slot=&g_sc_conditional_slot[sc_conditional_role(s->kind)][s->conditional_key-1];
            if(!*slot)*slot=(uint16_t)(i+1);
        }
        sc_identity_append(&g_sc_kind_list[s->kind],g_sc_kind_next,i);
        if((unsigned)s->area<NT_SLOTS)
            sc_identity_append(&g_sc_area_kind_list[s->area][s->kind],g_sc_area_kind_next,i);
    }
}
static unsigned sc_find_kind(int kind,int authored){
    sc_identity_sync();
    for(unsigned entry=g_sc_kind_list[kind].first;entry;entry=g_sc_kind_next[entry-1]){
        unsigned i=entry-1;
        if(!authored||g_sc_record[i].authored)return i;
    }
    return g_sc_count;
}
static unsigned sc_find_native(uint32_t model,int kind,int *area,unsigned sign_key,int tree_compat,const float *w){
    sc_identity_sync();
    int across=sign_key||tree_compat;
    const uint16_t *next=across?g_sc_kind_next:g_sc_area_kind_next;
    unsigned entry=across?g_sc_kind_list[kind].first:g_sc_area_kind_list[*area][kind].first;
    for(;entry;entry=next[entry-1]){
        unsigned i=entry-1;
        const ScRecord *s=g_sc_record+i;
        if(sign_key){if(s->sign_key==sign_key)return i;continue;}
        if(s->sign_key||s->conditional_key)continue;
        if(s->source==model&&s->seen+1==g_sc_epoch&&s->area==*area)return i;
        if(tree_compat&&s->source==model&&s->area>=0&&s->area<NT_SLOTS){
            const FieldArea *old=field_areas+s->area;
            int inside=old->course==g_full_course&&
                fabsf(w[3]-old->x)<=old->half_x+.25f&&
                fabsf(w[11]-old->z)<=old->half_z+.25f;
            if(dvr_tree_scenery_keep_area(s->source,s->seen,g_sc_epoch,model,
                                         1,inside,s->home,w)){
                if(*area!=s->area)g_sc_tree_boundary_reuses++;
                *area=s->area;
                return i;
            }
        }
    }
    return g_sc_count;
}
static unsigned sc_find_home(int area,int kind,const float *w,int seeding){
    sc_identity_sync();
    for(unsigned entry=g_sc_area_kind_list[area][kind].first;entry;entry=g_sc_area_kind_next[entry-1]){
        unsigned i=entry-1;
        const ScRecord *s=g_sc_record+i;
        if(s->conditional_key)continue; /* never become an unconditional authored/home match */
        if(seeding){
            if(fabsf(s->home[0]-w[3])<.08f&&fabsf(s->home[2]-w[11])<.08f)return i;
        }else if(s->seen!=g_sc_epoch&&fabsf(s->home[0]-w[3])<.12f&&
                 (s->authored||fabsf(s->home[1]-w[7])<.2f)&&fabsf(s->home[2]-w[11])<.12f)return i;
    }
    return g_sc_count;
}

static int sc_kind(const char *name){
    if(!name)return -1;
    for(unsigned i=0;i<sizeof sc_names/sizeof *sc_names;i++)
        if(!strcmp(name,sc_names[i]))return (int)i;
    return -1;
}
static int sc_sign_profile(int kind){
    return kind==SC_SIGN_UPPER||kind==SC_SIGN_LOWER?DVR_SIGN_NORMAL:
           kind==SC_RENTAL_UPPER||kind==SC_RENTAL_LOWER?DVR_SIGN_RENTAL:0;
}
/* Both original assets have one mesh/material, no bones, and different
 * exact texture-name references in the relocated material resource. */
static int sc_live_sign_kind(const char *m,int kind){
    const uint8_t *r=nt_trace_guest(RF(m,0x50,uint32_t),12);
    const uint8_t *mr=r?nt_trace_guest(RF(r,8,uint32_t),0x88):NULL;
    if(!mr||RF(mr,0x38,uint32_t)!=1||RF(mr,0x44,uint32_t)!=1||RF(mr,0x74,uint32_t)!=0)return -1;
    const uint8_t *mat=nt_trace_guest(RF(mr,0x34,uint32_t),0x2c);
    if(!mat)return -1;
    uint32_t tex=RF(mat,0x1c,uint32_t);
    const uint8_t *name=nt_trace_guest(tex,sizeof "Signboard");
    int profile=dvr_sign_texture_profile(name,sizeof "Signboard");
    if(!profile){
        name=nt_trace_guest(tex,sizeof "SignboardRental");
        profile=dvr_sign_texture_profile(name,sizeof "SignboardRental");
    }
    if(profile==DVR_SIGN_NORMAL)return kind;
    if(profile==DVR_SIGN_RENTAL)return kind==SC_SIGN_UPPER?SC_RENTAL_UPPER:SC_RENTAL_LOWER;
    return -1;
}
static int sc_sign_allowed(unsigned key){
    return dvr_sign_allowed(key,g_sc_sign_events_valid?g_sc_sign_events:NULL,
                            g_sc_wall_flags_valid?g_sc_wall_flags:NULL);
}
static int sc_conditional_allowed(unsigned key){
    return dvr_observed_scenery_allowed(key,g_sc_sign_events_valid?g_sc_sign_events:NULL,
                                         g_sc_wall_flags_valid?g_sc_wall_flags:NULL);
}
static void sc_sign_sample_events(void){
    extern char data_0070B728[];
    uint32_t em=0;memcpy(&em,data_0070B728,4);
    const uint8_t *p=nt_trace_guest(em,0x48+DVR_SIGN_EVENT_BYTES);
    g_sc_sign_events_valid=p!=NULL;
    if(p)memcpy(g_sc_sign_events,p+0x48,DVR_SIGN_EVENT_BYTES);
}
static unsigned sc_wall_key(int kind){
    return kind>=SC_BREAKWALL_FIRST&&kind<SC_BREAKWALL_FIRST+DVR_BREAKWALL_COUNT?(unsigned)(kind-SC_BREAKWALL_FIRST+1):0;
}
/* One read-only bank per submission/maintenance. Validate the original
 * inline course owner, not just a pointer into mapped game memory. */
static void sc_wall_sample_flags(void){
    extern char data_0070C8E0[];
    g_sc_wall_flags_valid=0;
    if(g_full_course!=0)return;
    uint32_t sm=0,map=0;memcpy(&sm,data_00709DF8,4);memcpy(&map,data_0070C8E0,4);
    const uint8_t *s=nt_trace_guest(sm,SM_PENDING+1),*m=nt_trace_guest(map,0x44);
    if(!s||!m)return;
    uint32_t owner=RF(m,0x40,uint32_t);
    if(!dvr_course_flag_owner(map,owner,RF(s,SM_COURSE,int8_t),RF(s,SM_PENDING,int8_t)))return;
    const uint8_t *p=nt_trace_guest(owner,0x11c+DVR_COURSE_FLAG_BYTES);
    if(p){memcpy(g_sc_wall_flags,p+0x11c,DVR_COURSE_FLAG_BYTES);g_sc_wall_flags_valid=1;}
}
/* Owned scenery data is in its own PMEM block, not the native heap regions
 * inspected by nt_trace_guest. All new wall/resource reads are bounded. */
static uint8_t *sc_owned_span(uint32_t ptr,size_t n){
    if(!g_sc_block||ptr<g_sc_block||ptr-g_sc_block>SC_HEAP_SIZE||n>SC_HEAP_SIZE-(ptr-g_sc_block))return NULL;
    return GPTR_TO(uint8_t,ptr);
}
/* Only touch a verified owned copy. Reproduce native 004CEA18's dirty
 * material action for each newly visible named shape, without registering
 * the detached model or touching the native actor. */
static int sc_wall_apply_mask(ScRecord *s,const DvrBreakwall *w,uint8_t wanted){
    if(!s->copy)return 1;
    uint8_t *m=sc_owned_span(s->copy,0x190);
    if(!m)return 0;
    uint8_t *mask=sc_owned_span(RF(m,0x28,uint32_t),1);
    if(!mask)return 0;
    unsigned bits=(1u<<w->nodes)-1u;
    unsigned gain=(wanted&bits)&~*mask;
    if(gain){
        unsigned count=RF(m,0x5c,uint32_t);
        if(!count||count>(unsigned)w->meshes)return 0;
        uint8_t *instances=sc_owned_span(RF(m,0x64,uint32_t),4u*count);
        uint8_t *holder=sc_owned_span(RF(m,0x20,uint32_t),4);
        uint8_t *materials=holder?sc_owned_span(RF(holder,0,uint32_t),(size_t)w->materials*0x154):NULL;
        if(!instances||!materials)return 0;
        unsigned found=0,selected[2]={0,0};
        for(unsigned i=0;i<count;i++){
            uint8_t *instance=sc_owned_span(RF(instances,4*i,uint32_t),0x94);
            uint8_t *mesh=instance?sc_owned_span(RF(instance,0x90,uint32_t),0x38):NULL;
            if(!mesh)return 0;
            unsigned node=RF(mesh,4,uint16_t),mat=RF(mesh,0,uint16_t);
            if(node>=(unsigned)w->nodes||mat>=(unsigned)w->materials)return 0;
            if((gain&(1u<<node))&&!(found&(1u<<node))){found|=1u<<node;selected[node]=mat;}
        }
        if(found!=gain)return 0;
        for(unsigned i=0;i<(unsigned)w->nodes;i++)if(found&(1u<<i)){
            uint8_t *mat=materials+0x154*selected[i];
            if(RF(mat,0,uint16_t)&1)RF(mat,0,uint16_t)|=0x100;
        }
    }
    *mask=(uint8_t)((*mask&~bits)|(wanted&bits));
    return 1;
}
static void sc_wall_refresh(ScRecord *s){
    unsigned key=sc_wall_key(s->kind);
    const DvrBreakwall *w=dvr_breakwall(key);
    if(!w)return;
    uint8_t mask=s->mask[0];
    int valid=g_sc_wall_enabled&&s->authored&&g_sc_wall_flags_valid;
    int enabled=valid&&dvr_breakwall_state(key,g_sc_wall_flags,sizeof g_sc_wall_flags,&mask);
    if(enabled&&!sc_wall_apply_mask(s,w,mask))enabled=0;
    if(s->enabled!=(unsigned)enabled||s->mask[0]!=mask||s->mask_bytes!=1)s->dirty=1;
    s->enabled=enabled;s->mask_bytes=1;s->mask[0]=mask;
}
static int sc_current_area(void){
    char *sm=GPTR_TO(char,*(uint32_t *)data_00709DF8);
    if(!sm)return -1;
    int scene=RF(sm,SM_SCENE,int32_t);
    for(int i=0;i<NT_SLOTS;i++)
        if(field_areas[i].course==g_full_course&&field_areas[i].scene==scene)return i;
    return -1;
}
static int sc_area(float x,float z){
    int best=-1;
    float dist=1e20f;
    for(int a=0;a<NT_SLOTS;a++){
        const FieldArea *f=field_areas+a;
        if(f->course!=g_full_course||fabsf(x-f->x)>f->half_x+.25f||
           fabsf(z-f->z)>f->half_z+.25f)continue;
        float d=(x-f->x)*(x-f->x)+(z-f->z)*(z-f->z);
        if(a==g_sc_current)return a;
        if(d<dist){dist=d;best=a;}
    }
    return best;
}
/* Model resource +0x40/44 is the mesh table, stride 0x38, node index
 * +4. These are the same fields consumed by native 001710CC. Copy
 * only the bytes corresponding to actual mesh nodes. */
static unsigned sc_mask_size(char *m){
    char *r=RP(m,0x50),*mr=r?RP(r,8):NULL;
    if(!mr||!RP(m,0x28))return 0;
    uint32_t count=RF(mr,0x44,uint32_t);
    const char *mesh=RP(mr,0x40);
    if(!mesh||!count||count>4096)return 0;
    unsigned n=0;
    for(uint32_t i=0;i<count;i++){
        unsigned node=RF(mesh+i*0x38,4,uint16_t);
        if(node>=SC_MASK_BYTES*8)return 0;
        unsigned bytes=(node>>3)+1;
        if(bytes>n)n=bytes;
    }
    return n;
}
static int sc_has_enabled_mesh(char *m){
    unsigned bytes=sc_mask_size(m);
    if(!bytes)return 0;
    char *r=RP(m,0x50),*mr=RP(r,8);
    const uint8_t *mask=RP(m,0x28);
    const char *mesh=RP(mr,0x40);
    uint32_t count=RF(mr,0x44,uint32_t);
    for(uint32_t i=0;i<count;i++){
        unsigned node=RF(mesh+i*0x38,4,uint16_t);
        if((node>>3)<bytes&&(mask[node>>3]&(1u<<(node&7))))return 1;
    }
    return 0;
}
static int sc_proxy_index(uint32_t model){
    if(!model||!g_sc_copy_count)return -1;
    for(unsigned slot=sc_hash(model);sc_model_slot[slot];slot=(slot+1)&8191u){
        unsigned i=sc_model_slot[slot]-1;
        if(g_sc_record[i].copy==model)return (int)i;
    }
    return -1;
}
static int sc_intersects(const ScRecord *s,const DvrVisibility *v){
    if(!v||!v->plane_count||v->plane_count>6)return 1;
    /* Conservative model-centred sphere/AABB. The native sphere, when
     * valid, may grow the bounds. Missing bounds never reject scenery. */
    if(!s->copy){
        /* Coarse authored placement bound is only for scheduling loads.
         * Actual draws use the original model's transformed bounds. */
        float r=8.f;
        float b[6]={s->home[0]-r,s->home[1]-r,s->home[2]-r,
                    s->home[0]+r,s->home[1]+r,s->home[2]+r};
        return dvr_visibility_intersects(v,b);
    }
    char *m=GPTR_TO(char,s->copy);
    const float *w=s->world,*c=(const float *)(m+0x140);
    float scale=0,center[3];
    for(int i=0;i<3;i++){
        float len=sqrtf(w[i]*w[i]+w[4+i]*w[4+i]+w[8+i]*w[8+i]);
        scale=fmaxf(scale,len);
        center[i]=w[4*i]*c[0]+w[4*i+1]*c[1]+w[4*i+2]*c[2]+w[4*i+3];
    }
    float r=RF(m,0x14c,float)*scale;
    if(!isfinite(r)||r<=0||r>128||!isfinite(center[0])||!isfinite(center[1])||!isfinite(center[2]))return 1;
    r=fmaxf(1.f,r)+2.f;
    float box[6]={center[0]-r,center[1]-r,center[2]-r,
                  center[0]+r,center[1]+r,center[2]+r};
    return dvr_visibility_intersects(v,box);
}
static void sc_begin(const void *packet,int count,int cap){
    g_sc_enabled=env_int("ALBW_DVR_SCENERY",1)!=0;
    if(!g_sc_enabled)return;
    g_sc_current=sc_current_area();
    g_sc_authored=env_int("ALBW_DVR_AUTHORED_SCENERY",1)!=0;
    /* The precise original-state path is available for isolated fixtures;
     * do not enable it for owner gameplay until its raster receipt exists. */
    g_sc_wall_enabled=g_sc_authored&&env_int("ALBW_DVR_BREAKWALL",0)!=0;
    g_sc_tree_compat=!env_int("ALBW_DVR_TREE_SCENERY_LEGACY",0);
    ++g_sc_epoch;
    if(!g_sc_epoch)++g_sc_epoch;
    g_sc_drawn=g_sc_elements=0;
    g_sc_registry_count=count;
    g_sc_registry_cap=cap;
    g_sc_have_view=packet!=NULL;
    if(packet)memcpy(&g_sc_view,packet,sizeof g_sc_view);
    sc_sign_sample_events();
    /* Avoid course-bank reads until an exact course-dependent sign or
     * observed conditional rock needs them. First observation samples on demand. */
    g_sc_wall_flags_valid=0;
    if(g_sc_wall_enabled||g_sc_course_sign_seen||g_sc_conditional_course_seen)sc_wall_sample_flags();
}
/* Existing sweep-only diagnostics: correlate the observed native tree
 * with its render-only instance and original position across scene exit.
 * These are opaque instance identities, never saved actor dereferences.
 * Normal gameplay does not emit or collect this trace. */
static void sc_trace_tree(const ScRecord *s,const char *event,int added,int optical){
    static int probe=-1;
    if(probe<0)probe=getenv("ALBW_DVR_SWEEP_DRAW_AT")!=NULL;
    if(!probe||strncmp(sc_names[s->kind],"Tree",4))return;
    fprintf(stderr,"DVR_SCENERY_TREE_INSTANCE: f=%ld event=%s area=%s model=%s record=%u source=%#x copy=%#x authored=%u observed=%u enabled=%u added=%d optical=%d pos=%.4f,%.4f,%.4f\n",
        g_plat_frames,event,field_areas[s->area].archive,sc_names[s->kind],
        (unsigned)(s-g_sc_record),s->source,s->copy,s->authored,s->observed,
        s->enabled,added,optical,s->world[3],s->world[7],s->world[11]);
}
static void sc_trace_sign(const ScRecord *s,const char *event,int added){
    const DvrSignPlacement *p=dvr_sign_placement(s->sign_key);
    if(!p||(!getenv("ALBW_DVR_SWEEP_DRAW_AT")&&!dvr_visual_trace_frame(g_plat_frames)))return;
    int current=g_sc_current>=0&&g_sc_current<NT_SLOTS?field_areas[g_sc_current].scene:-1;
    int course_bit=dvr_sign_course_negative(p)&&g_sc_wall_flags_valid?
        (g_sc_wall_flags[171/8]>>(171%8))&1:-1;
    fprintf(stderr,"DVR_SIGN_SCENERY: f=%ld event=%s course=%d scene=%d unq=%d profile=%d model=%s source=%#x copy=%#x enabled=%u added=%d allowed=%d pos=%.4f,%.4f,%.4f current_scene=%d epoch=%u native_submitted=%u flags_valid=%d course_flags_valid=%d course_bit171=%d\n",
        g_plat_frames,event,p->course,p->scene,p->unq,p->profile,sc_names[s->kind],s->source,s->copy,
        s->enabled,added,sc_sign_allowed(s->sign_key),s->world[3],s->world[7],s->world[11],current,g_sc_epoch,
        (unsigned)(s->seen==g_sc_epoch&&s->submitted),g_sc_sign_events_valid,g_sc_wall_flags_valid,course_bit);
}
static void sc_trace_wall(const ScRecord *s,const char *event,int added,uint32_t model,int owned){
    const DvrBreakwall *w=dvr_breakwall(sc_wall_key(s->kind));
    if(!w||(!g_nt_coverage_probe&&!dvr_visual_trace_frame(g_plat_frames)))return;
    const uint8_t *m=owned?sc_owned_span(model,0x31):nt_trace_guest(model,0x31);
    uint32_t ptr=m?RF(m,0x28,uint32_t):0;
    const uint8_t *mask=owned?sc_owned_span(ptr,1):nt_trace_guest(ptr,1);
    int broken=g_sc_wall_flags_valid?(g_sc_wall_flags[w->bit>>3]>>(w->bit&7))&1:-1;
    fprintf(stderr,"DVR_BREAKWALL: f=%ld event=%s course=0 scene=32 unq=%d profile=%d bit=%d broken=%d source=%#x copy=%#x model=%#x enabled=%u observed=%u submitted=%u native_enabled=%d wanted=%u actual=%d added=%d\n",
        g_plat_frames,event,w->unq,w->profile,w->bit,broken,s->source,s->copy,model,s->enabled,s->observed,s->submitted,
        m?(int)RF(m,0x30,uint8_t):-1,s->mask[0],mask?(int)*mask:-1,added);
}
/* A live sign half can lose its original placement or resource identity.
 * Both variants use the same model name: searching only the newly reported
 * variant would leave the old snapshot enabled. Retire only the continuously
 * observed source in its own active area, never a pointer recycled after
 * leaving that area. A fresh valid observation can re-enable the half. */
static void sc_sign_retire_source(uint32_t model,int base_kind,unsigned keep_key,int keep_kind){
    if((unsigned)g_sc_current>=NT_SLOTS)return;
    int kinds[2]={base_kind,base_kind==SC_SIGN_UPPER?SC_RENTAL_UPPER:SC_RENTAL_LOWER};
    sc_identity_sync();
    for(unsigned k=0;k<2;k++){
        int kind=kinds[k];
        for(unsigned entry=g_sc_area_kind_list[g_sc_current][kind].first;entry;entry=g_sc_area_kind_next[entry-1]){
            ScRecord *s=g_sc_record+entry-1;
            if(s->sign_key&&s->source==model&&(s->seen==g_sc_epoch||s->seen+1==g_sc_epoch)&&
               (s->sign_key!=keep_key||kind!=keep_kind)){
                s->enabled=0;
                sc_trace_sign(s,"source_reject",0);
            }
        }
    }
}
static int sc_conditional_family(int kind){
    switch(kind){
        case SC_GRASS_LIGHT:return DVR_OBS_GRASS;
        case SC_LAWN_LIGHT:return DVR_OBS_LAWN;
        case SC_ROCK_LIGHT:case SC_ROCK_LIGHT_B:return DVR_OBS_ROCK;
        default:return 0;
    }
}
static unsigned sc_find_conditional(int area,int kind,unsigned key){
    sc_identity_sync();
    if(!key||key>DVR_OBS_SCENERY_COUNT)return g_sc_count;
    unsigned entry=g_sc_conditional_slot[sc_conditional_role(kind)][key-1];
    if(entry&&entry<=g_sc_count){
        const ScRecord *s=g_sc_record+entry-1;
        if(s->conditional_key==key&&s->area==area&&s->kind==kind)return entry-1;
    }
    return g_sc_count;
}
static void sc_trace_conditional(const ScRecord *s,const char *event,int added){
    const DvrObservedScenery *p=dvr_observed_scenery_get(s->conditional_key);
    if(!p||(!g_nt_coverage_probe&&!dvr_visual_trace_frame(g_plat_frames)))return;
    int current=(unsigned)g_sc_current<NT_SLOTS?field_areas[g_sc_current].scene:-1;
    unsigned event_bit=p->scene==1?173:p->scene==5?269:685;
    int event_value=g_sc_sign_events_valid?(g_sc_sign_events[event_bit/8]>>(event_bit%8))&1:-1;
    int course_value=p->scene==1&&g_sc_wall_flags_valid?(g_sc_wall_flags[138/8]>>(138%8))&1:-1;
    fprintf(stderr,"DVR_SCENERY_CONDITIONAL: f=%ld event=%s scene=%d family=%d unq=%d group=%d model=%s role=%u source=%#x copy=%#x enabled=%u observed=%u submitted=%u added=%d allowed=%d events_valid=%d course_valid=%d event_bit=%u event_value=%d course_bit138=%d current_scene=%d epoch=%u pos=%.4f,%.4f,%.4f\n",
            g_plat_frames,event,p->scene,p->family,p->unq,p->group,sc_names[s->kind],sc_conditional_role(s->kind),s->source,s->copy,
            s->enabled,s->observed,(unsigned)(s->seen==g_sc_epoch&&s->submitted),added,sc_conditional_allowed(s->conditional_key),
            g_sc_sign_events_valid,g_sc_wall_flags_valid,event_bit,event_value,course_value,current,g_sc_epoch,
            s->world[3],s->world[7],s->world[11]);
}
/* A continuous source moving away from its original home cannot transfer
 * the conditional copy to a different placement. Hold no guest pointer
 * authority across area changes or an observation gap. The live native
 * draw is never altered. */
static int sc_conditional_retire_moved(uint32_t model,int kind,unsigned keep_key){
    if(g_full_course!=0||(unsigned)g_sc_current>=NT_SLOTS)return 0;
    int scene=field_areas[g_sc_current].scene;
    if(scene!=1&&scene!=5&&scene!=13)return 0;
    if(scene!=13&&sc_conditional_family(kind)!=DVR_OBS_ROCK)return 0;
    sc_identity_sync();
    uint32_t previous=g_sc_epoch==1?UINT32_MAX:g_sc_epoch-1;
    int moved=0;
    for(unsigned k=dvr_observed_scenery_begin(scene);k<dvr_observed_scenery_end(scene);k++){
        unsigned entry=g_sc_conditional_slot[sc_conditional_role(kind)][k];
        if(!entry||entry>g_sc_count)continue;
        ScRecord *s=g_sc_record+entry-1;
        if(s->conditional_key!=k+1||s->conditional_key==keep_key||s->kind!=kind||s->area!=g_sc_current||s->source!=model||
           (s->seen!=previous&&s->seen!=g_sc_epoch))continue;
        s->enabled=0;s->seen=g_sc_epoch;s->submitted=0;
        moved=1;sc_trace_conditional(s,"source_reject",0);
    }
    return moved;
}
static void sc_note(uint32_t model,int added,int optical_rejected){
    if(!g_sc_enabled||g_sc_current<0||!model)return;
    char *m=GPTR_TO(char,model);
    int kind=sc_kind(nt_model_name(m));
    if(kind<0)return;
    unsigned wall_key=sc_wall_key(kind);
    if(wall_key){
        if(!g_sc_wall_enabled||!dvr_breakwall_match(wall_key,g_full_course,(const float *)(m+M_WORLD)))return;
        /* Only the verified authored record may have a resident backup.
         * Native state/transform remains untouched, even when hidden or
         * rejected by the native optical pass. */
        unsigned i=sc_find_kind(kind,1);
        if(i<g_sc_count){
            ScRecord *s=g_sc_record+i;
            s->submitted=(s->seen==g_sc_epoch&&s->submitted)||added>0;
            s->seen=g_sc_epoch;s->source=model;s->observed=1;
            sc_trace_wall(s,"native",added,model,0);
        }
        return;
    }
    int tree_compat=g_sc_tree_compat&&!strncmp(sc_names[kind],"Tree",4);
    const float *w=(const float *)(m+M_WORLD);
    for(int k=0;k<12;k++)if(!isfinite(w[k])||fabsf(w[k])>512.f)return;
    if(fabsf(w[0])+fabsf(w[1])+fabsf(w[2])<.001f)return;
    int area=sc_area(w[3],w[11]);
    unsigned sign_key=0;
    int course_sign=0,base_sign_kind=-1;
    if(sc_sign_profile(kind)){
        base_sign_kind=kind;
        kind=sc_live_sign_kind(m,kind);
        if(kind<0){sc_sign_retire_source(model,base_sign_kind,0,-1);return;}
        sign_key=dvr_sign_match(g_full_course,sc_sign_profile(kind),w);
        const DvrSignPlacement *p=dvr_sign_placement(sign_key);
        if(!p){
            /* A moving/broken half observed in its active stage invalidates
             * its original snapshot. Don't mistake a later pointer reuse
             * in another stage for a state change of the old sign. */
            sc_sign_retire_source(model,base_sign_kind,0,-1);
            return;
        }
        area=-1;
        for(int a=0;a<NT_SLOTS;a++)if(field_areas[a].course==p->course&&field_areas[a].scene==p->scene){area=a;break;}
        course_sign=dvr_sign_course_negative(p);
        if(course_sign&&!g_sc_wall_enabled&&!g_sc_course_sign_seen&&!g_sc_wall_flags_valid)
            sc_wall_sample_flags();
        if(!sc_sign_allowed(sign_key))return;
    }
    if(area<0)return;
    int enabled=RF(m,0x30,uint8_t)!=0&&!(RF(m,M_FLAGS,uint32_t)&M_FLAG_HIDDEN);
    int family=sc_conditional_family(kind);
    unsigned conditional_key=family?dvr_observed_scenery_match(g_full_course,field_areas[area].scene,family,w):0;
    int moved_conditional=family&&sc_conditional_retire_moved(model,kind,conditional_key);
    /* First use a continuously observed live identity. Never dereference
     * a saved source pointer: allocator reuse after teardown is normal. */
    unsigned i=conditional_key?sc_find_conditional(area,kind,conditional_key):
        sc_find_native(model,kind,&area,sign_key,tree_compat,w);
    if(sign_key&&(i==g_sc_count||g_sc_record[i].source!=model))
        sc_sign_retire_source(model,base_sign_kind,sign_key,kind);
    if(!sign_key&&!conditional_key&&i==g_sc_count)i=sc_find_home(area,kind,w,0);
    /* A moved conditional source must not create a new unguarded snapshot.
     * Existing unrelated home records still receive their native precedence. */
    if(moved_conditional&&!conditional_key&&i==g_sc_count)return;
    if(conditional_key){
        /* No flag-derived first admission, including zero draws and optical
         * rejection. Only a current-area positive native observation may
         * create or reactivate this exact original record. */
        int fresh=area==g_sc_current&&enabled&&added>0;
        if(i==g_sc_count&&!fresh)return;
        if(field_areas[area].scene==1&&!g_sc_conditional_course_seen){
            g_sc_conditional_course_seen=1;
            if(!g_sc_wall_flags_valid)sc_wall_sample_flags();
        }
        if(!sc_conditional_allowed(conditional_key)){
            if(i<g_sc_count){g_sc_record[i].enabled=0;sc_trace_conditional(g_sc_record+i,"predicate_reject",added);}
            return;
        }
        if(i<g_sc_count){
            const ScRecord *s=g_sc_record+i;
            if(!s->enabled&&!fresh)return;
            /* A different source's non-draw cannot erase the positive
             * native owner in this epoch. An explicit same-source state
             * change is still recorded below. */
            if(s->seen==g_sc_epoch&&s->submitted&&s->source!=model&&added<=0)return;
        }
    }
    if(i==g_sc_count){
        /* A verified optical rejection also proves that an enabled tree
         * exists. Otherwise an offscreen tree can vanish forever after
         * leaving its stage, because no snapshot was ever made. */
        int retain_offscreen=tree_compat||sign_key;
        int node_enabled=retain_offscreen&&optical_rejected&&area==g_sc_current&&enabled&&sc_has_enabled_mesh(m);
        if(!dvr_tree_scenery_seed(enabled,added,retain_offscreen,optical_rejected,
                                 area==g_sc_current,node_enabled)||
           g_sc_count==SC_MAX_RECORDS)return;
        if(added==0&&tree_compat){g_sc_tree_offscreen_records++;g_sc_tree_area_offscreen[area]++;}
        ScRecord *s=g_sc_record+g_sc_count++;
        memset(s,0,sizeof *s);s->area=area;s->kind=kind;
        s->sign_key=sign_key;
        s->conditional_key=conditional_key;
        s->home[0]=w[3];s->home[1]=w[7];s->home[2]=w[11];
        s->enabled=1;
    }
    ScRecord *s=g_sc_record+i;
    if(course_sign)g_sc_course_sign_seen=1;
    int already_submitted=(tree_compat||sign_key||conditional_key)&&s->seen==g_sc_epoch&&s->submitted;
    if(sign_key&&already_submitted&&added<=0)return;
    int first_observation=!s->observed||s->source!=model;
    s->source=model;s->seen=g_sc_epoch;s->submitted=already_submitted||added>0;
    /* At teardown the game disables its old actors. That is a lifetime
     * operation, not a cut/break event. Keep the last real state outside
     * the active area unless the native object actually drew again. */
    if(area==g_sc_current||added>0){
        unsigned pass=RF(m,M_FLAGS,uint32_t)&0x7f,n=sc_mask_size(m);
        if(!s->observed||s->enabled!=(unsigned)enabled||s->pass_mask!=pass||
           memcmp(s->world,w,sizeof s->world)||s->mask_bytes!=n||
           (n&&memcmp(s->mask,RP(m,0x28),n)))s->dirty=1;
        s->observed=1;
        s->enabled=enabled;
        memcpy(s->world,w,sizeof s->world);
        s->pass_mask=pass;
        s->mask_bytes=n;
        if(n)memcpy(s->mask,RP(m,0x28),n);
        if(first_observation)sc_trace_tree(s,"observe",added,optical_rejected);
        if(sign_key&&(first_observation||g_nt_coverage_probe))sc_trace_sign(s,"observe",added);
        if(conditional_key&&(first_observation||g_nt_coverage_probe))sc_trace_conditional(s,"observe",added);
    }
}
static void sc_finish(void){
    if(!g_sc_enabled)return;
    /* Missing in the still-active area is a genuine native removal.
     * Never resurrect it on a later scroll. */
    for(unsigned i=0;i<g_sc_count;i++){
        ScRecord *s=g_sc_record+i;
        if(sc_wall_key(s->kind)){sc_wall_refresh(s);continue;}
        /* Invalidated conditions do not resurrect an old broken/intact
         * observation if the flag returns. Require a fresh native state. */
        if(s->sign_key&&!sc_sign_allowed(s->sign_key))s->enabled=0;
        if(s->conditional_key&&s->enabled&&!sc_conditional_allowed(s->conditional_key)){
            s->enabled=0;sc_trace_conditional(s,"retire",0);
        }
        /* Authored records are not a side effect of visibility: never
         * interpret absence from a render registry as actor destruction.
         * Explicit native node/enable state above still wins. */
        if(!s->authored&&s->area==g_sc_current&&s->seen!=g_sc_epoch&&
           (uint32_t)(g_sc_epoch-s->seen)>2)s->enabled=0;
        if(s->sign_key&&(g_nt_coverage_probe||dvr_visual_trace_frame(g_plat_frames)))
            sc_trace_sign(s,"state",0);
    }
}
static int sc_candidate(uint32_t model,const void *packet){
    int i=sc_proxy_index(model);
    if(i<0)return -1;
    ScRecord *s=g_sc_record+i;
    if(sc_wall_key(s->kind)&&(!g_sc_wall_enabled||!g_sc_wall_flags_valid))return 0;
    if(!g_sc_enabled||!s->enabled||
       (s->sign_key&&!sc_sign_allowed(s->sign_key))||
       (s->conditional_key&&!sc_conditional_allowed(s->conditional_key))||
       (s->seen==g_sc_epoch&&s->submitted))return 0;
    if(s->area==g_sc_current&&(!s->authored||s->seen==g_sc_epoch))return 0;
    return sc_intersects(s,packet);
}
/* Inspect only the original unrelocated BCH model-name dictionary. Do
 * not guess by substring in texture/material/animation names. */
static uint32_t sc_u32(const uint8_t *b){uint32_t v;memcpy(&v,b,4);return v;}
static int sc_range(size_t n,uint64_t at,uint64_t len){return at<=n&&len<=n-at;}
static int sc_bch_has_model(const uint8_t *b,size_t n,const char *name){
    if(n<0x44||memcmp(b,"BCH",4)||b[4]!=0x21)return 0;
    uint64_t c=sc_u32(b+8),str=sc_u32(b+12);
    if(!sc_range(n,c,8)||str>=n)return 0;
    uint64_t table=c+sc_u32(b+c),count=sc_u32(b+c+4);
    if(count>4096||!sc_range(n,table,count*4))return 0;
    size_t len=strlen(name)+1;
    for(uint64_t i=0;i<count;i++){
        uint64_t m=c+sc_u32(b+table+4*i);
        if(!sc_range(n,m,0x88))continue;
        uint64_t p=str+sc_u32(b+m+0x84);
        if(sc_range(n,p,len)&&!memcmp(b+p,name,len))return 1;
    }
    return 0;
}
typedef struct {double read_ms,decompress_ms,parse_ms;unsigned attempts,cache_hits;} ScArchiveProfile;
static void sc_cache_terrain_scarecrow(const FieldArea *a,const Sarc *s){
    if(a->course!=0||strcmp(a->archive,"FieldLight18")||!env_int("ALBW_DVR_SCARECROW_CACHE",1))return;
    int timed=env_int("ALBW_DVR_TRANSITION_PROFILE",0)>0;
    double started=timed?now_ms():0.;
    const SarcFile *f=sarc_find(s,"World/Actor/Scarecrow.bch");
    if(f&&f->size==ROMFS_SCARECROW_BYTES&&sc_bch_has_model(f->data,f->size,"Scarecrow")){
        int stored=romfs_scarecrow_store(f->data,f->size);
        if(timed&&stored==1)
            fprintf(stderr,"DVR_TRANSITION_SCENERY_CACHE_SEED: f=%ld area=%s model=Scarecrow bytes=%u ms=%.3f\n",
                g_plat_frames,a->archive,ROMFS_SCARECROW_BYTES,now_ms()-started);
    }
}
static uint8_t *sc_read_archive_profiled(const char *archive,const char *name,int sign_profile,unsigned wall_key,size_t *size,ScArchiveProfile *profile){
    double started=profile?now_ms():0.;
    if(profile)++profile->attempts;
    if(romfs_open(albw_rom_path())!=0){if(profile)profile->read_ms+=now_ms()-started;return NULL;}
    if(!sign_profile&&!wall_key&&!strcmp(archive,"FieldLight18")&&!strcmp(name,"Scarecrow")&&
       env_int("ALBW_DVR_SCARECROW_CACHE",1)>0){
        size_t n=0;
        uint8_t *raw=romfs_scarecrow_copy(&n);
        if(raw&&sc_bch_has_model(raw,n,name)){
            *size=n;
            if(profile){++profile->cache_hits;profile->read_ms+=now_ms()-started;}
            return raw;
        }
        free(raw); /* original archive lookup remains the fallback */
    }
    char path[96];
    snprintf(path,sizeof path,"Archive/%s.szs",archive);
    size_t zn=0,n=0;
    int cache_enabled=!strcmp(archive,"ActorCommon")&&env_int("ALBW_DVR_ACTORCOMMON_CACHE",1)>0;
    const uint8_t *arc=cache_enabled?romfs_actorcommon_cached(&n):NULL;
    uint8_t *owned_arc=NULL;
    if(arc){
        if(profile){++profile->cache_hits;profile->read_ms+=now_ms()-started;}
    }else{
        uint8_t *z=romfs_read(path,&zn);
        if(profile)profile->read_ms+=now_ms()-started;
        if(!z)return NULL;
        started=profile?now_ms():0.;
        owned_arc=yaz0_decompress_alloc(z,zn,&n);free(z);
        arc=owned_arc;
        if(profile)profile->decompress_ms+=now_ms()-started;
    }
    if(!arc)return NULL;
    started=profile?now_ms():0.;
    uint8_t *out=NULL;Sarc sarc;
    if(sarc_open(&sarc,arc,n)==0){
        const SarcFile *f=NULL;
        if(wall_key){
            const DvrBreakwall *w=dvr_breakwall(wall_key);
            if(w&&!strcmp(archive,"FieldLight33")&&!strcmp(name,w->name))f=sarc_find(&sarc,w->path);
            if(f&&(!dvr_breakwall_asset(wall_key,f->data,f->size)||!sc_bch_has_model(f->data,f->size,name)))f=NULL;
        }else if(sign_profile){
            const char *exact=dvr_sign_asset_path(sign_profile);
            f=exact?sarc_find(&sarc,exact):NULL;
            if(f&&(!dvr_sign_asset_guard(sign_profile,f->data,f->size)||!sc_bch_has_model(f->data,f->size,name)))f=NULL;
        }else{
            snprintf(path,sizeof path,"World/Actor/%s.bch",name);
            f=sarc_find(&sarc,path);
            if(!f){
                snprintf(path,sizeof path,"Actor/%s.bch",name);
                f=sarc_find(&sarc,path);
            }
            if(f&&!sc_bch_has_model(f->data,f->size,name))f=NULL;
            if(!f)for(size_t i=0;i<sarc.count;i++)
                if(sc_bch_has_model(sarc.files[i].data,sarc.files[i].size,name)){
                    f=sarc.files+i;break;
                }
        }
        if(f&&(out=malloc(f->size))!=NULL){memcpy(out,f->data,f->size);*size=f->size;}
        sarc_close(&sarc);
    }
    /* Keep only a successfully parsed, demanded archive. Model bytes are
     * already copied and every subsequent hit still runs SARC validation. */
    if(out&&owned_arc&&cache_enabled&&romfs_actorcommon_adopt_validated(owned_arc,n))owned_arc=NULL;
    free(owned_arc);
    if(profile)profile->parse_ms+=now_ms()-started;
    return out;
}
static uint8_t *sc_read_archive_checked(const char *archive,const char *name,int sign_profile,unsigned wall_key,size_t *size){
    return sc_read_archive_profiled(archive,name,sign_profile,wall_key,size,NULL);
}
static uint8_t *sc_read_archive_kind(const char *archive,const char *name,int sign_profile,size_t *size){
    return sc_read_archive_checked(archive,name,sign_profile,0,size);
}
static uint8_t *sc_read_archive(const char *archive,const char *name,size_t *size){
    return sc_read_archive_kind(archive,name,0,size);
}
/* Original Light sign assets are byte-identical within each profile.
 * These are the smallest original compressed archives for each profile;
 * keep the guarded owner archive lookup if the preferred read fails. */
static uint8_t *sc_read_sign_resource(const char *owner,int course,const char *name,int profile,size_t *size,ScArchiveProfile *timing){
    const char *preferred=course==0?(profile==DVR_SIGN_NORMAL?"FieldLight15":
                                      profile==DVR_SIGN_RENTAL?"FieldLight19":NULL):NULL;
    if(preferred&&strcmp(preferred,owner)){
        uint8_t *raw=sc_read_archive_profiled(preferred,name,profile,0,size,timing);
        if(raw)return raw;
    }
    return sc_read_archive_profiled(owner,name,profile,0,size,timing);
}
/* Exact original BCH copies with all material textures embedded.
 * The scenery owner is a spatial tile, not necessarily the archive which
 * supplied the native actor. If the normal owner/common lookup fails,
 * these audited original resources can preserve an already observed tree
 * without inventing an asset or borrowing a different color variant.
 * Ordinary green and apple trees have external textures and are excluded.
 * See tools/dvr_tree_resource_audit.py. */
typedef struct {
    const char *name,*archive;
    int course;
    size_t bytes;
    uint64_t fingerprint;
} ScTreeFallback;
static const ScTreeFallback sc_tree_fallbacks[]={
    {"TreeStumpDark","FieldDark1",1,15348,UINT64_C(0x6d0d7e5846752a46)},
    {"TreeDark_Red","FieldDark11",1,93792,UINT64_C(0x15c861361b4270f8)},
    {"TreeDark_Yellow","FieldDark20",1,93792,UINT64_C(0x8319b6635eac1006)},
    {"TreeStumpLight","FieldLight1",0,23740,UINT64_C(0x74a29fe4bce8b420)},
    {"TreeLight_Yellow","FieldLight20",0,90120,UINT64_C(0xf7ab93369dafd7fc)}
};
static uint8_t *sc_read_tree_fallback(const char *name,int area,size_t *size,ScArchiveProfile *profile){
    if(!g_sc_tree_compat||area<0||area>=NT_SLOTS)return NULL;
    for(unsigned i=0;i<sizeof sc_tree_fallbacks/sizeof *sc_tree_fallbacks;i++){
        const ScTreeFallback *r=sc_tree_fallbacks+i;
        if(r->course!=field_areas[area].course||strcmp(r->name,name)||
           !strcmp(r->archive,field_areas[area].archive))continue;
        size_t n=0;
        uint8_t *bch=sc_read_archive_profiled(r->archive,name,0,0,&n,profile);
        if(!bch)return NULL;
        uint64_t h=UINT64_C(14695981039346656037);
        if(n==r->bytes)for(size_t j=0;j<n;j++)h=(h^bch[j])*UINT64_C(1099511628211);
        if(n!=r->bytes||h!=r->fingerprint){
            fprintf(stderr,"DVR_SCENERY_TREE_RESOURCE_REJECT: area=%s model=%s archive=%s\n",
                    field_areas[area].archive,name,r->archive);
            free(bch);
            return NULL;
        }
        *size=n;
        fprintf(stderr,"DVR_SCENERY_TREE_RESOURCE: area=%s model=%s archive=%s bytes=%zu\n",
                field_areas[area].archive,name,r->archive,n);
        return bch;
    }
    return NULL;
}
static int sc_common(int kind){
    const char *n=sc_names[kind];
    return !strncmp(n,"Grass",5)||!strncmp(n,"Rock",4);
}
/* These exact model files are byte-identical in the original field
 * archives. Share one relocated resource per name, not a copy per tile.
 * Other actor assets retain their area-specific resource key. */
static int sc_shared_field(int kind){
    const char *n=sc_names[kind];
    return !strcmp(n,"LawnLight")||!strcmp(n,"LawnDark")||
           !strcmp(n,"TileTornado")||!strcmp(n,"TreeLight")||!strcmp(n,"TreeDark")||sc_sign_profile(kind);
}
/* Only verified static, unskinned authored meshes may share a draw.
 * The native resource and all non-translation state must agree. */
static int sc_batch_resource_ok(const uint8_t *raw,size_t n,const char *name){
    if(strcmp(name,"GrassLight")&&strcmp(name,"LawnLight")&&strcmp(name,"RockSLight")&&strcmp(name,"TileTornado")&&strcmp(name,"TreeLight"))return 0;
    BchFile f;int ok=0;
    if(!bch_load(&f,raw,n)){
        for(int j=0;j<f.model_count;j++){
            BchModel *m=f.models+j;
            if(!m->name||strcmp(m->name,name))continue;
            ok=m->bone_count==0&&m->mesh_count>0;
            for(int k=0;k<m->mesh_count;k++){
                BchMesh *mesh=m->meshes+k;
                if(mesh->material>=m->material_count){ok=0;break;}
                BchMaterial *mat=m->materials+mesh->material;
                int opaque=!mat->blend_enable||(mat->blend_eq_rgb==0&&mat->blend_eq_a==0&&mat->blend_src_rgb==1&&mat->blend_dst_rgb==0&&mat->blend_src_a==1&&mat->blend_dst_a==0);
                if(!mat->shader_ref||!strstr(mat->shader_ref,"@DefaultShader")||!mat->depth_test||!mat->depth_write||!opaque||mesh->layer!=0)ok=0;
            }
            break;
        }
    }
    bch_free(&f);
    fprintf(stderr,"DVR_SCENERY_BATCH_RESOURCE: model=%s eligible=%d\n",name,ok);
    return ok;
}
/* The original wall A/B files contain no local textures. Load the exact
 * fld_o_Common resource in the same owned heap, and bind through the
 * native loader's explicit common-resource argument (Res+0xe0). No
 * borrowed native stage/common texture may qualify the detached model. */
static const uint8_t *sc_wall_texture_table(uint32_t res,unsigned count){
    const uint8_t *r=sc_owned_span(res,0xc8);
    const uint8_t *file=r?sc_owned_span(RF(r,0xc4,uint32_t),0x34):NULL;
    const uint8_t *contents=file?sc_owned_span(RF(file,0x30,uint32_t),0x30):NULL;
    if(!contents||RF(contents,0x28,uint16_t)!=count)return NULL;
    return sc_owned_span(RF(contents,0x24,uint32_t),4u*count);
}
static const char *sc_owned_string(uint32_t ptr){
    /* All audited wall texture names are shorter than 64 bytes. */
    const uint8_t *p=sc_owned_span(ptr,1);
    if(!p)return NULL;
    size_t n=SC_HEAP_SIZE-(ptr-g_sc_block);if(n>64)n=64;
    return memchr(p,0,n)?(const char *)p:NULL;
}
static int sc_wall_texture_bound(const uint8_t *table,unsigned count,uint32_t tex,const char *name){
    if(!table||!tex||!name||!*name)return 0;
    for(unsigned i=0;i<count;i++)if(RF(table,4*i,uint32_t)==tex){
        const uint8_t *t=sc_owned_span(tex,0x20);
        const char *n=t?sc_owned_string(RF(t,0x1c,uint32_t)):NULL;
        return n&&!strcmp(n,name);
    }
    return 0;
}
/* Original 0023387C tries the local and global ResFiles before its explicit
 * common fallback; 003FC460 only binds empty slots. Resolve the nine exact
 * cliff texture slots from our own common file on the FIRST native binding
 * pass. Leave the native shader/LUT lookup order and sampler writer intact. */
uint32_t albw_dvr_wall_texture_file(uint32_t model,uint32_t file){
    static const char *const names[4][3]={
        {"o_cliffA","o_cliffA_nrm",NULL},
        {"o_cliffAcave","o_cliffAcave_nrm",NULL},
        {"o_grassA","o_grassA_nrm",NULL},
        {"o_grassA_nrm","o_grassA","grassmask"}
    };
    uint32_t res=__atomic_load_n(&g_sc_wall_bind_res,__ATOMIC_ACQUIRE);
    if(!res)return 0;
    const uint8_t *r=sc_owned_span(res,0xc8);
    if(!r||RF(r,0xc4,uint32_t)!=file)return 0;
    const uint8_t *f=sc_owned_span(file,0x34);
    const uint8_t *c=f?sc_owned_span(RF(f,0x30,uint32_t),8):NULL;
    const uint8_t *models=c&&RF(c,4,uint16_t)==1?sc_owned_span(RF(c,0,uint32_t),4):NULL;
    const uint8_t *m=sc_owned_span(model,0x98);
    if(!models||RF(models,0,uint32_t)!=model||!m)return 0;
    unsigned key=dvr_breakwall_name(sc_owned_string(RF(m,0x84,uint32_t)));
    const DvrBreakwall *w=dvr_breakwall(key);
    if(!w||w->nodes!=2||RF(r,R_SIZE,uint32_t)!=w->bytes||RF(m,0x38,uint32_t)!=4||
       RF(m,0x44,uint32_t)!=7||RF(m,0x74,uint32_t)||RF(m,0x80,uint32_t)!=2)return 0;
    const uint8_t *mat=sc_owned_span(RF(m,0x34,uint32_t),4*0x2c);
    const uint8_t *table=g_sc_wall_common_valid?sc_wall_texture_table(g_sc_wall_common,40):NULL;
    const uint8_t *common=sc_owned_span(g_sc_wall_common,0xc8);
    if(!mat||!table||!common)return 0;
    for(unsigned i=0;i<4;i++)for(unsigned j=0;j<3;j++){
        const uint8_t *a=mat+i*0x2c;
        uint32_t ptr=RF(a,0x1c+4*j,uint32_t);
        const char *name=ptr?sc_owned_string(ptr):NULL,*want=names[i][j];
        /* The first pass must see the original zero texture bindings. */
        if(RF(a,4+4*j,uint32_t)||(!want&&ptr)||
           (want&&(!name||strcmp(name,want))))return 0;
        if(want){
            unsigned matches=0;
            for(unsigned k=0;k<40;k++)
                matches+=sc_wall_texture_bound(table,40,RF(table,4*k,uint32_t),want);
            if(matches!=1)return 0;
        }
    }
    uint32_t result=RF(common,0xc4,uint32_t);
    fprintf(stderr,"DVR_BREAKWALL_BIND_FILE: f=%ld unq=%d model=%#x local=%#x common=%#x refs=9\n",
            g_plat_frames,w->unq,model,file,result);
    return result;
}
static uint32_t sc_wall_load_common(void){
    if(g_sc_wall_common_tried)return g_sc_wall_common_valid?g_sc_wall_common:0;
    g_sc_wall_common_tried=1;
    if(romfs_open(albw_rom_path())!=0)return 0;
    size_t n=0;uint8_t *raw=romfs_read("World/Course/fld_o_Common.bch",&n);
    if(!dvr_breakwall_common_asset(raw,n)){free(raw);return 0;}
    void *heap=GPTR_TO(void,g_sc_heap);
    uint8_t *data=func_0010CF28((uint32_t)n,heap,0x80);
    char *res=data?func_006893EC(NULL,heap,4):NULL;
    if(!res){free(raw);return 0;}
    memcpy(data,raw,n);free(raw);
    RF(res,R_DATA,uint32_t)=GPTR_OF(data);
    RF(res,R_SIZE,uint32_t)=RF(res,R_BUFSIZE,uint32_t)=(uint32_t)n;
    RF(res,R_FLAGS,uint32_t)&=~1u;
    RVFN(vfn_do_create,res,0x18)(res,data,(uint32_t)n,heap);
    func_0023387C(res,heap);
    g_sc_wall_common=GPTR_OF(res);
    g_sc_wall_common_valid=sc_wall_texture_table(g_sc_wall_common,40)!=NULL;
    fprintf(stderr,"DVR_BREAKWALL_COMMON: f=%ld bytes=%zu owned=%#x valid=%d\n",g_plat_frames,n,g_sc_wall_common,g_sc_wall_common_valid);
    return g_sc_wall_common_valid?g_sc_wall_common:0;
}
static int sc_wall_bound_asset(unsigned key,uint32_t res,uint32_t mres){
    const DvrBreakwall *w=dvr_breakwall(key);
    const uint8_t *holder=sc_owned_span(mres,12);
    const uint8_t *m=holder?sc_owned_span(RF(holder,8,uint32_t),0x98):NULL;
    if(!w||!m||RF(m,0x38,uint32_t)!=(unsigned)w->materials||RF(m,0x44,uint32_t)!=(unsigned)w->meshes||
       RF(m,0x74,uint32_t)||RF(m,0x80,uint32_t)!=(unsigned)w->nodes)return 0;
    const uint8_t *materials=sc_owned_span(RF(m,0x34,uint32_t),(size_t)w->materials*0x2c);
    if(!materials)return 0;
    unsigned count=w->nodes==2?40:2;
    const uint8_t *table=sc_wall_texture_table(w->nodes==2?g_sc_wall_common:res,count);
    if(!table)return 0;
    unsigned bound=0;
    for(int i=0;i<w->materials;i++)for(unsigned j=0;j<3;j++){
        const uint8_t *mat=materials+0x2c*i;
        uint32_t ptr=RF(mat,0x1c+4*j,uint32_t),tex=RF(mat,4+4*j,uint32_t);
        const char *name=ptr?sc_owned_string(ptr):NULL;
        if(ptr&&!name)return 0;
        if(!name||!*name){if(tex)return 0;continue;}
        if(!sc_wall_texture_bound(table,count,tex,name))return 0;
        bound++;
    }
    return bound==(w->nodes==2?9u:2u);
}
/* An original BCH fingerprint before relocation is not proof of the
 * model/texture selected by the native resource lookup afterwards. Signs
 * share both model names, so authenticate the holder and the texture
 * against the exact independently owned file, once at admission. */
static const uint8_t *sc_sign_payload(uint32_t data,uint32_t size,uint32_t p,size_t n){
    if(p<data||p-data>size||n>size-(p-data))return NULL;
    return sc_owned_span(p,n);
}
static int sc_sign_payload_name(uint32_t data,uint32_t size,uint32_t p,const char *want){
    size_t n=strlen(want)+1;
    const uint8_t *s=sc_sign_payload(data,size,p,n);
    return s&&!memcmp(s,want,n);
}
static int sc_sign_bound_asset(int kind,uint32_t res,uint32_t mres){
    int profile=sc_sign_profile(kind);
    if(!profile)return 0;
    const uint8_t *r=sc_owned_span(res,0xc8),*holder=sc_owned_span(mres,12);
    if(!r||!holder)return 0;
    uint32_t data=RF(r,R_DATA,uint32_t),size=RF(r,R_SIZE,uint32_t);
    if(size!=(profile==DVR_SIGN_NORMAL?22564u:24960u))return 0;
    const uint8_t *raw=sc_owned_span(data,size);
    const uint8_t *file=sc_owned_span(RF(r,0xc4,uint32_t),0x34);
    if(!raw||memcmp(raw,"BCH",4)||raw[4]!=0x21||!file||RF(file,0x2c,uint32_t)!=data)return 0;
    uint32_t c=RF(file,0x30,uint32_t),off=RF(raw,8,uint32_t);
    if(c<data||c-data!=off)return 0;
    const uint8_t *contents=sc_sign_payload(data,size,c,0x30);
    if(!contents||RF(contents,4,uint32_t)!=2||RF(contents,0x28,uint32_t)!=1)return 0;
    const uint8_t *models=sc_sign_payload(data,size,RF(contents,0,uint32_t),8);
    const uint8_t *textures=sc_sign_payload(data,size,RF(contents,0x24,uint32_t),4);
    uint32_t model=RF(holder,8,uint32_t);
    if(!models||!textures||RF(models,0,uint32_t)==RF(models,4,uint32_t)||
       (model!=RF(models,0,uint32_t)&&model!=RF(models,4,uint32_t)))return 0;
    const uint8_t *m=sc_sign_payload(data,size,model,0x98);
    const char *want=profile==DVR_SIGN_NORMAL?"Signboard":"SignboardRental";
    if(!m||RF(m,0x38,uint32_t)!=1||RF(m,0x44,uint32_t)!=1||RF(m,0x74,uint32_t)||
       RF(m,0x80,uint32_t)!=1||!sc_sign_payload_name(data,size,RF(m,0x84,uint32_t),sc_names[kind]))return 0;
    const uint8_t *mat=sc_sign_payload(data,size,RF(m,0x34,uint32_t),0x2c);
    const uint8_t *mesh=sc_sign_payload(data,size,RF(m,0x40,uint32_t),0x38);
    uint32_t tex=RF(textures,0,uint32_t);
    const uint8_t *t=sc_sign_payload(data,size,tex,0x20);
    return mat&&mesh&&t&&!RF(mesh,0,uint16_t)&&RF(mesh,0x2c,uint32_t)==model&&
        sc_sign_payload_name(data,size,RF(mat,0x28,uint32_t),"mtSignboard")&&
        sc_sign_payload_name(data,size,RF(mat,0x1c,uint32_t),want)&&
        !RF(mat,0x20,uint32_t)&&!RF(mat,0x24,uint32_t)&&
        RF(mat,4,uint32_t)==tex&&!RF(mat,8,uint32_t)&&!RF(mat,12,uint32_t)&&
        sc_sign_payload_name(data,size,RF(t,0x1c,uint32_t),want);
}
/* Both exact sign BCH variants contain two independent named model holders.
 * The owner entry is kept until every copy is destroyed by sc_clear. An
 * alias owns no Res object; its holder lives in that same course heap. */
static uint32_t sc_sign_resource_alias(ScRecord *s){
    int profile=sc_sign_profile(s->kind);
    if(!profile||g_sc_res_count>=SC_MAX_RESOURCES)return 0;
    for(unsigned i=0;i<g_sc_res_count;i++){
        const ScResource *r=g_sc_resource+i;
        if(r->kind==s->kind||sc_sign_profile(r->kind)!=profile||r->area!=-2||!r->res||!r->mres)continue;
        void *res=sc_owned_span(r->res,0xd4);
        if(!res||!sc_owned_span(r->mres,12))continue;
        route_safestr key=route_safestr_make(sc_names[s->kind]);
        uint32_t mr=func_00533400(res,&key);
        if(!mr||mr==r->mres||!sc_sign_bound_asset(s->kind,r->res,mr))continue;
        s->batch_ok=0;
        g_sc_resource[g_sc_res_count++]=(ScResource){s->kind,-2,0,mr,0};
        return mr;
    }
    return 0;
}
typedef struct {
    int cache; /* 0=cold, 1=exact cached model, 2=sibling holder */
    double read_ms,alloc_ms,relocate_ms,lookup_ms;
    ScArchiveProfile archive;
} ScCreateProfile;
static uint32_t sc_resource(ScRecord *s,ScCreateProfile *profile){
    int common=sc_common(s->kind);
    int area=common?-1:sc_shared_field(s->kind)?-2:s->area;
    /* Positive shared resources are course-lifetime entries; a missing
     * archive member is not. Search all successful entries before honoring
     * a local failure, so a later successful load repairs earlier misses. */
    int miss_area=dvr_scenery_miss_area(area,s->area),missed=0;
    for(unsigned i=0;i<g_sc_res_count;i++){
        ScResource *r=g_sc_resource+i;
        if(r->kind!=s->kind)continue;
        int match=dvr_scenery_resource_match(area,s->area,r->area,r->mres);
        if(match>0){if(profile)profile->cache=1;s->batch_ok=r->batch_ok;return r->mres;}
        if(match<0)missed=1;
    }
    if(missed||g_sc_res_count==SC_MAX_RESOURCES)return 0;
    size_t n=0;
    const char *name=sc_names[s->kind];
    int sign_profile=sc_sign_profile(s->kind);
    if(sign_profile){
        double started=profile?now_ms():0.;
        uint32_t alias=sc_sign_resource_alias(s);
        if(profile)profile->lookup_ms+=now_ms()-started;
        if(alias){if(profile)profile->cache=2;return alias;}
    }
    unsigned wall_key=sc_wall_key(s->kind);
    uint32_t wall_common=0;
    if(wall_key&&dvr_breakwall(wall_key)->nodes==2){
        wall_common=sc_wall_load_common();
        if(!wall_common)return 0;
    }
    double read_started=profile?now_ms():0.;
    ScArchiveProfile *archive_profile=profile?&profile->archive:NULL;
    uint8_t *bch=sign_profile?sc_read_sign_resource(field_areas[s->area].archive,field_areas[s->area].course,name,sign_profile,&n,archive_profile):
        sc_read_archive_profiled(common?"ActorCommon":field_areas[s->area].archive,name,0,wall_key,&n,archive_profile);
    if(!sign_profile&&!wall_key){
        if(!bch&&!common)bch=sc_read_archive_profiled("ActorCommon",name,0,0,&n,archive_profile);
        if(!bch)bch=sc_read_tree_fallback(name,s->area,&n,archive_profile);
    }
    if(profile)profile->read_ms=now_ms()-read_started;
    if(!bch||!n||n>2u*1024*1024){
        free(bch);
        g_sc_resource[g_sc_res_count++]=(ScResource){s->kind,miss_area,0,0};
        fprintf(stderr,"DVR_SCENERY_RESOURCE: ROM model unavailable %s area=%d\n",name,miss_area);
        return 0;
    }
    double alloc_started=profile?now_ms():0.;
    void *heap=GPTR_TO(void,g_sc_heap);
    uint8_t *data=func_0010CF28((uint32_t)n,heap,0x80);
    char *res=data?func_006893EC(NULL,heap,4):NULL;
    if(!res){free(bch);return 0;}
    s->batch_ok=sc_batch_resource_ok(bch,n,name);
    memcpy(data,bch,n);free(bch);
    RF(res,R_DATA,uint32_t)=GPTR_OF(data);
    RF(res,R_SIZE,uint32_t)=(uint32_t)n;
    RF(res,R_BUFSIZE,uint32_t)=(uint32_t)n;
    RF(res,R_FLAGS,uint32_t)&=~1u;
    if(profile)profile->alloc_ms=now_ms()-alloc_started;
    double relocate_started=profile?now_ms():0.;
    RVFN(vfn_do_create,res,0x18)(res,data,(uint32_t)n,heap);
    if(wall_common){
        RF(res,0xe0,uint32_t)=wall_common;
        __atomic_store_n(&g_sc_wall_bind_res,GPTR_OF(res),__ATOMIC_RELEASE);
    }
    func_0023387C(res,heap);
    if(wall_common)__atomic_store_n(&g_sc_wall_bind_res,0,__ATOMIC_RELEASE);
    if(profile)profile->relocate_ms=now_ms()-relocate_started;
    double lookup_started=profile?now_ms():0.;
    route_safestr key=route_safestr_make(name);
    uint32_t mr=func_00533400(res,&key);
    if(sign_profile){
        int bound=mr&&sc_sign_bound_asset(s->kind,GPTR_OF(res),mr);
        fprintf(stderr,"DVR_SIGN_RESOURCE: f=%ld model=%s profile=%d bytes=%zu owned=%#x holder=%#x bound=%d\n",
                g_plat_frames,name,sign_profile,n,GPTR_OF(res),mr,bound);
        if(!bound)mr=0;
    }
    if(wall_key){
        int bound=mr&&sc_wall_bound_asset(wall_key,GPTR_OF(res),mr);
        fprintf(stderr,"DVR_BREAKWALL_RESOURCE: f=%ld unq=%d model=%s bytes=%zu owned=%#x common=%#x bound=%d\n",g_plat_frames,dvr_breakwall(wall_key)->unq,name,n,GPTR_OF(res),wall_common,bound);
        if(!bound)mr=0;
    }
    g_sc_resource[g_sc_res_count++]=(ScResource){s->kind,mr?area:miss_area,GPTR_OF(res),mr,s->batch_ok};
    if(!mr)fprintf(stderr,"DVR_SCENERY_RESOURCE: missing model %s\n",name);
    if(profile)profile->lookup_ms+=now_ms()-lookup_started;
    return mr;
}
#include "dvr_scenery_apply_profile.h"
static void sc_apply(ScRecord *s,DvrScApplyProfile *profile){
    char *m=GPTR_TO(char,s->copy);
    int light_mismatch=g_nt_light_id!=RF(m,0x15c,int32_t);
    dvr_sc_apply_note(profile,s->dirty,light_mismatch);
    if(!s->dirty&&!light_mismatch)return;
    if(memcmp(m+M_LOCAL,s->world,sizeof s->world)){
        memcpy(m+M_LOCAL,s->world,sizeof s->world);
        RF(m,0x74,float)=RF(m,0x78,float)=RF(m,0x7c,float)=1.f;
        RF(m,M_FLAGS,uint32_t)|=M_FLAG_DIRTY;
        func_004CEAF0((int)s->copy);
    }
    unsigned n=sc_mask_size(m);
    if(!sc_wall_key(s->kind)&&n&&n==s->mask_bytes)memcpy(RP(m,0x28),s->mask,n);
    RF(m,M_FLAGS,uint32_t)=(RF(m,M_FLAGS,uint32_t)&~0x7fu)|s->pass_mask;
    if(g_nt_light_id>=0&&RF(m,0x15c,int32_t)!=g_nt_light_id){
        if(profile)++profile->light_calls;
        func_004CE804((int)s->copy,g_nt_light_id,0,0,0.f);
    }
    s->dirty=0;
}
static void sc_initial_state(ScRecord *s){
    char *m=GPTR_TO(char,s->copy);
    s->pass_mask=RF(m,M_FLAGS,uint32_t)&0x7f;
    unsigned n=sc_mask_size(m);
    if(!n)return;
    s->mask_bytes=n;
    memcpy(s->mask,RP(m,0x28),n);
    const char *name=sc_names[s->kind];
    /* The native mass grass/lawn actors select mesh 1 (intact);
     * mesh 0 is the cut/broken alternative. Resolve its node index
     * from the resource instead of assuming mesh == node. */
    if(!strncmp(name,"Grass",5)||!strncmp(name,"Lawn",4)){
        char *r=RP(m,0x50),*mr=RP(r,8),*mesh=RP(mr,0x40);
        if(RF(mr,0x44,uint32_t)>=2){
            unsigned a=RF(mesh,4,uint16_t),b=RF(mesh+0x38,4,uint16_t);
            if(a!=b&&(a>>3)<n&&(b>>3)<n){
                s->mask[a>>3]&=(uint8_t)~(1u<<(a&7));
                s->mask[b>>3]|=(uint8_t)(1u<<(b&7));
            }
        }
    }
}
static int sc_create(ScRecord *s){
    int timed=env_int("ALBW_DVR_TRANSITION_PROFILE",0)>0;
    ScCreateProfile profile={0};
    double started=timed?now_ms():0.,construct_ms=0.,apply_ms=0.,receipt_ms=0.;
    if(!g_sc_heap){
        void *block=pmem_try_alloc(SC_HEAP_SIZE,40u<<20);
        if(!block)return 0;
        route_safestr name=route_safestr_make("DvrScenery");
        void *heap=func_0010CC7C(block,SC_HEAP_SIZE,&name,0);
        if(!heap){pmem_free(block);return 0;}
        g_sc_block=GPTR_OF(block);g_sc_heap=GPTR_OF(heap);
    }
    void *heap=GPTR_TO(void,g_sc_heap);
    void *prev=func_0010983C(heap_mgr(),heap);
    double resource_started=timed?now_ms():0.;
    uint32_t mr=sc_resource(s,timed?&profile:NULL);
    double resource_ms=timed?now_ms()-resource_started:0.;
    if(mr){
        static const char empty[]="";
        uint32_t arg[16]={0};
        route_safestr e=route_safestr_make(empty);
        memcpy(arg,&e,8);memcpy(arg+2,&e,8);
        arg[4]=mr;arg[6]=1;
        arg[8]=arg[9]=arg[10]=arg[11]=g_sc_heap;
        RF(arg,0x38,uint8_t)=1;RF(arg,0x39,uint8_t)=0xc4;
        g_sc_build_detached=g_sc_authored;
        double construct_started=timed?now_ms():0.;
        s->copy=func_002C2D00(arg);
        if(timed)construct_ms=now_ms()-construct_started;
        g_sc_build_detached=0;
        if(s->copy){
            double apply_started=timed?now_ms():0.;
            s->detached=g_sc_authored;
            /* Wall observations convey precedence, not material/pass state. */
            if(s->authored&&(!s->observed||sc_wall_key(s->kind)))sc_initial_state(s);
            if(sc_wall_key(s->kind))sc_wall_refresh(s);
            s->dirty=1;
            sc_apply(s,NULL);
            sc_index_copy((unsigned)(s-g_sc_record));
            ++g_sc_copy_count;
            if(timed)apply_ms=now_ms()-apply_started;
            double receipt_started=timed?now_ms():0.;
            /* Preserve the individual receipt, but avoid a byte-at-a-time
             * fprintf through the Windows loader's unbuffered stderr. */
            char receipt[256];
            int n=snprintf(receipt,sizeof receipt,"DVR_SCENERY_CREATE: f=%ld area=%s model=%s count=%u\n",
                g_plat_frames,field_areas[s->area].archive,sc_names[s->kind],g_sc_copy_count);
            if(n>0&&(size_t)n<sizeof receipt)fwrite(receipt,1,(size_t)n,stderr);
            else fprintf(stderr,"DVR_SCENERY_CREATE: f=%ld area=%s model=%s count=%u\n",
                g_plat_frames,field_areas[s->area].archive,sc_names[s->kind],g_sc_copy_count);
            sc_trace_tree(s,"copy",0,0);
            sc_trace_sign(s,"copy",0);
            sc_trace_wall(s,"copy",0,s->copy,1);
            if(s->conditional_key)sc_trace_conditional(s,"copy",0);
            if(timed)receipt_ms=now_ms()-receipt_started;
        }
    }
    func_0010983C(heap_mgr(),prev);
    if(timed){
        double total=now_ms()-started;
        if(total>=1.||!s->authored)
            fprintf(stderr,"DVR_TRANSITION_SCENERY_CREATE: f=%ld area=%s model=%s authored=%u cache=%d ok=%d total_ms=%.3f resource_ms=%.3f archive_ms=%.3f archive_attempts=%u archive_hits=%u read_ms=%.3f decompress_ms=%.3f parse_ms=%.3f alloc_ms=%.3f relocate_ms=%.3f lookup_ms=%.3f construct_ms=%.3f apply_ms=%.3f receipt_ms=%.3f\n",
                g_plat_frames,field_areas[s->area].archive,sc_names[s->kind],s->authored,profile.cache,s->copy!=0,total,resource_ms,
                profile.read_ms,profile.archive.attempts,profile.archive.cache_hits,profile.archive.read_ms,profile.archive.decompress_ms,profile.archive.parse_ms,
                profile.alloc_ms,profile.relocate_ms,profile.lookup_ms,construct_ms,apply_ms,receipt_ms);
    }
    return s->copy!=0;
}
/* The resident representation reads the course and stage data directly.
 * Verified Hyrule profiles and both authored stump variants match native
 * model identity and placement, including grouped System placements.
 * See tools/dvr_tree_resource_audit.py for the embedded-texture archive checks.
 * No story-conditioned record is guessed: the active game's observed
 * state can supplement those until its flag evaluator is separated. */
static const char *sc_authored_name(int course,int type,int id){
    /* Regular Dark tree: original unconditional grouped placements and
     * course-common material bindings verified in both producer roles. */
    if(type==9&&course==1&&id==111)return "TreeDark";
    if(type==9&&course==0&&id==122)return "TreeStumpLight";
    if(type==9&&course==1&&id==123)return "TreeStumpDark";
    if(type==9&&course==1&&id==546)return "TreeDark_Red";
    if(type==9&&course==0&&id==251)return "TreeLight_Yellow";
    if(type==9&&course==1&&id==545)return "TreeDark_Yellow";
    if(course!=0)return NULL;
    if(type==1&&id==303)return "TileTornado";
    if(type!=9)return NULL;
    switch(id){
        case 51:return "GrassLight";
        case 69:return "RockSLight";
        case 110:return "TreeLight";
        case 118:return "LawnLight";
        default:return NULL;
    }
}
static uint8_t *sc_byaml_read(const char *archive,const char *suffix,size_t *n){
    if(romfs_open(albw_rom_path())!=0)return NULL;
    char path[96];
    snprintf(path,sizeof path,"World/Byaml/%s_%s.byaml",archive,suffix);
    return romfs_read(path,n);
}
static void sc_course_origins(void){
    if(g_sc_course_read==g_full_course)return;
    g_sc_course_read=g_full_course;
    size_t n=0;DvrByaml b;
    uint8_t *bytes=sc_byaml_read(g_full_course==0?"FieldLight":"FieldDark","course",&n);
    if(bytes&&dby_open(&b,bytes,n)){
        DvrByValue set=dby_get(&b,b.root,"SET");
        for(unsigned i=0;i<dby_count(&b,set);i++){
            DvrByValue e=dby_at(&b,set,i),name=dby_get(&b,e.value,"NME");
            const char *s=name.type==0xa0?dby_str(&b,b.strings,name.value):NULL;
            if(!s||e.type!=0xc1)continue;
            for(int a=0;a<NT_SLOTS;a++)
                if(field_areas[a].course==g_full_course&&!strcmp(s,field_areas[a].archive))
                    g_sc_origin_valid[a]=dby_floats(&b,dby_get(&b,e.value,"POS"),g_sc_origin[a],3);
        }
    }
    free(bytes);
}
static void sc_seed_records(const DvrByaml *b,DvrByValue list,int a,int system){
    for(unsigned i=0;i<dby_count(b,list);i++){
        DvrByValue e=dby_at(b,list,i);
        if(e.type!=0xc1)continue;
        int type=dby_int(dby_get(b,e.value,"TYP"),-1),id=dby_int(dby_get(b,e.value,"ID"),-1);
        /* The mass actor is a group controller. Its linked System list
         * contains the individual authored instances, including the first. */
        if((type==9)!=system)continue;
        if(g_sc_wall_enabled&&!system&&type==1&&field_areas[a].course==0&&field_areas[a].scene==32){
            float world[12];
            unsigned key=dvr_breakwall_authored(b,e,field_areas[a].course,field_areas[a].scene,g_sc_origin[a],world);
            if(key){
                int kind=SC_BREAKWALL_FIRST+(int)key-1;
                unsigned j=sc_find_kind(kind,0);
                if(j==g_sc_count){
                    if(g_sc_count==SC_MAX_RECORDS)return;
                    ScRecord *s=g_sc_record+g_sc_count++;
                    memset(s,0,sizeof *s);
                    s->area=a;s->kind=kind;s->authored=1;s->dirty=1;
                    s->home[0]=world[3];s->home[1]=world[7];s->home[2]=world[11];
                    memcpy(s->world,world,sizeof s->world);
                    sc_wall_refresh(s);++g_sc_authored_count;
                }
                continue;
            }
        }
        const char *name=sc_authored_name(g_full_course,type,id);
        int kind=sc_kind(name);
        if(kind<0)continue;
        DvrByValue flags=dby_get(b,e.value,"FLG");
        int conditional=dby_count(b,flags)!=4;
        for(unsigned k=0;k<dby_count(b,flags);k++)
            if(dby_int(dby_at(b,flags,k),-1))conditional=1;
        if(conditional){++g_sc_flagged;continue;}
        float srt[9],world[12];
        if(!dby_floats(b,dby_get(b,e.value,"SRT"),srt,9)||
           !dvr_authored_matrix(srt,g_sc_origin[a],world)){++g_sc_unsupported_srt;continue;}
        unsigned j=sc_find_home(a,kind,world,1);
        if(j==g_sc_count){
            if(g_sc_count==SC_MAX_RECORDS)return;
            ScRecord *s=g_sc_record+g_sc_count++;
            memset(s,0,sizeof *s);
            s->area=a;s->kind=kind;s->enabled=1;s->dirty=1;
            s->home[0]=world[3];s->home[1]=world[7];s->home[2]=world[11];
            memcpy(s->world,world,sizeof s->world);
        }
        if(!g_sc_record[j].authored){
            g_sc_record[j].authored=1;++g_sc_authored_count;
        }
    }
}
static void sc_seed_frame(void){
    if(!g_sc_authored)return;
    if(g_sc_wall_enabled)sc_wall_sample_flags();
    for(unsigned i=0;i<g_sc_count;i++)if(sc_wall_key(g_sc_record[i].kind))sc_wall_refresh(g_sc_record+i);
    sc_course_origins();
    int a=-1;
    if(g_sc_current>=0&&!g_sc_seeded[g_sc_current])a=g_sc_current;
    if(a<0)for(int i=0;i<NT_SLOTS;i++)
        if(field_areas[i].course==g_full_course&&!g_sc_seeded[i]){a=i;break;}
    if(a<0)return;
    g_sc_seeded[a]=1;
    size_t n=0;DvrByaml b;
    uint8_t *bytes=sc_byaml_read(field_areas[a].archive,"stage",&n);
    unsigned before=g_sc_authored_count;
    if(bytes&&g_sc_origin_valid[a]&&dby_open(&b,bytes,n)){
        sc_seed_records(&b,dby_get(&b,b.root,"System"),a,1);
        sc_seed_records(&b,dby_get(&b,b.root,"Objs"),a,0);
        ++g_sc_authored_areas;
    }
    free(bytes);
    fprintf(stderr,"DVR_AUTHORED_STAGE: f=%ld area=%s new=%u total=%u areas=%u conditional=%u unsupported_srt=%u\n",
        g_plat_frames,field_areas[a].archive,g_sc_authored_count-before,g_sc_authored_count,
        g_sc_authored_areas,g_sc_flagged,g_sc_unsupported_srt);
}
typedef struct {unsigned rep,count,offset,write;} ScBatchGroup;
typedef struct {
    unsigned epoch,n;
    unsigned group[SC_MAX_RECORDS];
    ScBatchGroup groups[SC_MAX_RECORDS];
    float delta[SC_MAX_RECORDS][3];
} ScBatchFrame;
/* The command stream consumes these immutable translation lists. Rotate
 * the backing store so the next submission cannot overwrite a live list. */
static ScBatchFrame g_sc_batches[4];
static unsigned g_sc_batch_prepared;
static int sc_batch_equal(const ScRecord *a,const ScRecord *b){
    if(a->kind!=b->kind||a->mask_bytes!=b->mask_bytes||a->pass_mask!=b->pass_mask||
       memcmp(a->mask,b->mask,a->mask_bytes))return 0;
    char *am=GPTR_TO(char,a->copy),*bm=GPTR_TO(char,b->copy);
    char *ar=RP(am,0x50),*br=RP(bm,0x50);
    if(!ar||!br||RP(ar,8)!=RP(br,8)||RF(am,0x15c,int32_t)!=RF(bm,0x15c,int32_t))return 0;
    const float *aw=(const float *)(am+M_WORLD),*bw=(const float *)(bm+M_WORLD);
    for(unsigned j=0;j<12;j++)if(j%4!=3&&aw[j]!=bw[j])return 0;
    return 1;
}
void albw_neighbour_detached_prepare(const void *packet){
    ScBatchFrame *f=g_sc_batches+(g_sc_epoch&3);
    g_sc_batch_prepared=0;
    if(!g_sc_enabled||!g_sc_authored||!env_int("ALBW_DVR_SCENERY_BATCH",1)||
       !env_int("ALBW_DVR_NATIVE_STEREO",0))return;
    f->epoch=g_sc_epoch;f->n=0;
    memset(f->group,0,sizeof f->group);
    for(unsigned i=0;i<g_sc_count;i++){
        ScRecord *s=g_sc_record+i;
        if(!s->copy||!s->authored||!s->detached||!s->batch_ok||
           RF(GPTR_TO(char,s->copy),0x16b,uint8_t)||sc_candidate(s->copy,packet)<=0)continue;
        /* The inclination adaptation must be identical to the unbatched
         * path. Restrict batching to upright transforms; tilted authored
         * objects stay individual even when their rotation matrices match. */
        const float *w=(const float *)(GPTR_TO(char,s->copy)+M_WORLD);
        if(w[1]!=0.f||w[9]!=0.f||w[5]<=0.f)continue;
        unsigned g;
        for(g=0;g<f->n;g++)if(sc_batch_equal(s,g_sc_record+f->groups[g].rep))break;
        if(g==f->n){f->groups[g]=(ScBatchGroup){i,0,0,0};f->n++;}
        f->group[i]=g+1;
        f->groups[g].count++;
    }
    unsigned offset=0,batches=0,instances=0;
    for(unsigned g=0;g<f->n;g++){
        ScBatchGroup *p=f->groups+g;p->offset=offset;offset+=p->count;
        if(p->count>1){batches++;instances+=p->count;}
    }
    for(unsigned i=0;i<g_sc_count;i++){
        unsigned g=f->group[i];if(!g)continue;
        ScBatchGroup *p=f->groups+g-1;
        const float *w=(const float *)(GPTR_TO(char,g_sc_record[i].copy)+M_WORLD);
        const float *r=(const float *)(GPTR_TO(char,g_sc_record[p->rep].copy)+M_WORLD);
        float *d=f->delta[p->offset+p->write++];
        for(unsigned k=0;k<3;k++)d[k]=w[4*k+3]-r[4*k+3];
    }
    g_sc_batch_prepared=1;
    if(g_plat_frames%600==0)fprintf(stderr,"DVR_SCENERY_BATCH: f=%ld batches=%u instances=%u saved_submissions=%u\n",g_plat_frames,batches,instances,instances-batches);
}
unsigned albw_dvr_scenery_batch(uint32_t model,const float **offsets){
    if(offsets)*offsets=NULL;
    ScBatchFrame *f=g_sc_batches+(g_sc_epoch&3);
    if(!g_sc_batch_prepared||f->epoch!=g_sc_epoch)return 0;
    int i=sc_proxy_index(model);
    if(i<0||!f->group[i])return 0;
    ScBatchGroup *p=f->groups+f->group[i]-1;
    if(p->rep!=(unsigned)i||p->count<2)return 0;
    if(offsets)*offsets=f->delta[p->offset];
    return p->count;
}
unsigned albw_neighbour_detached_count(void){return g_sc_enabled?g_sc_count:0;}
uint32_t albw_neighbour_detached_at(unsigned i,const void *packet){
    if(i>=g_sc_count)return 0;
    ScRecord *s=g_sc_record+i;
    if(!s->copy||!s->detached||sc_candidate(s->copy,packet)<=0)return 0;
    ScBatchFrame *f=g_sc_batches+(g_sc_epoch&3);
    if(g_sc_batch_prepared&&f->epoch==g_sc_epoch&&f->group[i]&&
       f->groups[f->group[i]-1].rep!=i)return 0;
    return s->copy;
}
#include "dvr_scenery_schedule.h"
static void sc_clear(void){
    g_sc_batch_prepared=0;
    romfs_actorcommon_cache_clear();
    if(g_sc_heap){
        void *prev=func_0010983C(heap_mgr(),GPTR_TO(void,g_sc_heap));
        for(unsigned i=0;i<g_sc_count;i++)if(g_sc_record[i].copy){
            char *m=GPTR_TO(char,g_sc_record[i].copy);
            RVFN(vfn_self,m,0)(m);
        }
        for(unsigned i=0;i<g_sc_res_count;i++)if(g_sc_resource[i].res){
            char *r=GPTR_TO(char,g_sc_resource[i].res);
            RVFN(vfn_self,r,0x0c)(r);
        }
        /* Common texture objects outlive every dependent wall resource. */
        if(g_sc_wall_common){
            char *r=GPTR_TO(char,g_sc_wall_common);
            RVFN(vfn_self,r,0x0c)(r);
        }
        func_0010983C(heap_mgr(),prev);
        pmem_free(GPTR_TO(void,g_sc_block));
    }
    g_sc_count=g_sc_res_count=g_sc_copy_count=g_sc_epoch=0;
    sc_identity_clear();
    g_sc_heap=g_sc_block=0;g_sc_current=-1;g_sc_enabled=0;
    g_sc_have_view=0;g_sc_registry_count=g_sc_registry_cap=0;
    g_sc_tree_compat=0;g_sc_tree_offscreen_records=g_sc_tree_boundary_reuses=0;
    memset(g_sc_tree_area_offscreen,0,sizeof g_sc_tree_area_offscreen);
    g_sc_authored=g_sc_build_detached=0;g_sc_course_read=-1;
    g_sc_sign_events_valid=0;
    g_sc_course_sign_seen=g_sc_conditional_course_seen=0;
    g_sc_wall_enabled=g_sc_wall_flags_valid=0;
    g_sc_wall_common=0;g_sc_wall_common_tried=g_sc_wall_common_valid=0;
    g_sc_authored_count=g_sc_authored_areas=g_sc_flagged=g_sc_unsupported_srt=0;
    memset(g_sc_seeded,0,sizeof g_sc_seeded);
    memset(g_sc_origin_valid,0,sizeof g_sc_origin_valid);
    memset(sc_model_slot,0,sizeof sc_model_slot);
}
