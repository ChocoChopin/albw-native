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
enum { SC_MAX_RECORDS=4096, SC_MAX_COPIES=192, SC_MAX_RESOURCES=96,
       SC_HEAP_SIZE=16*1024*1024, SC_NATIVE_RESERVE=128, SC_MASK_BYTES=32 };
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
    "TreeLight_Yellow","TreeDark_Yellow","TreeDark_Red"
};
typedef struct {
    int area,kind;
    uint32_t source,seen,copy;
    unsigned submitted,enabled,mask_bytes,pass_mask;
    float home[3],world[12];
    uint8_t mask[SC_MASK_BYTES];
    long retry;
} ScRecord;
typedef struct {int kind,area;uint32_t res,mres;} ScResource;
static ScRecord g_sc_record[SC_MAX_RECORDS];
static ScResource g_sc_resource[SC_MAX_RESOURCES];
static unsigned g_sc_count,g_sc_res_count,g_sc_copy_count,g_sc_epoch,g_sc_drawn,g_sc_elements;
static uint32_t g_sc_block,g_sc_heap;
static int g_sc_current=-1,g_sc_registry_count,g_sc_registry_cap;
static DvrVisibility g_sc_view;
static int g_sc_have_view,g_sc_enabled,g_sc_tree_compat;
static unsigned g_sc_tree_offscreen_records,g_sc_tree_boundary_reuses;
static unsigned g_sc_tree_area_offscreen[NT_SLOTS];

static int sc_kind(const char *name){
    if(!name)return -1;
    for(unsigned i=0;i<sizeof sc_names/sizeof *sc_names;i++)
        if(!strcmp(name,sc_names[i]))return (int)i;
    return -1;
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
    if(!g_sc_copy_count)return -1;
    for(unsigned i=0;i<g_sc_count;i++)if(g_sc_record[i].copy==model&&model)return (int)i;
    return -1;
}
static int sc_intersects(const ScRecord *s,const DvrVisibility *v){
    if(!v||!v->plane_count||v->plane_count>6)return 1;
    /* Conservative model-centred sphere/AABB. The native sphere, when
     * valid, may grow the bounds. Missing bounds never reject scenery. */
    if(!s->copy)return 1;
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
    g_sc_tree_compat=!env_int("ALBW_DVR_TREE_SCENERY_LEGACY",0);
    ++g_sc_epoch;
    if(!g_sc_epoch)++g_sc_epoch;
    g_sc_drawn=g_sc_elements=0;
    g_sc_registry_count=count;
    g_sc_registry_cap=cap;
    g_sc_have_view=packet!=NULL;
    if(packet)memcpy(&g_sc_view,packet,sizeof g_sc_view);
}
static void sc_note(uint32_t model,int added,int optical_rejected){
    if(!g_sc_enabled||g_sc_current<0||!model)return;
    char *m=GPTR_TO(char,model);
    int kind=sc_kind(nt_model_name(m));
    if(kind<0)return;
    int tree_compat=g_sc_tree_compat&&!strncmp(sc_names[kind],"Tree",4);
    const float *w=(const float *)(m+M_WORLD);
    for(int k=0;k<12;k++)if(!isfinite(w[k])||fabsf(w[k])>512.f)return;
    if(fabsf(w[0])+fabsf(w[1])+fabsf(w[2])<.001f)return;
    int area=sc_area(w[3],w[11]);
    if(area<0)return;
    unsigned i;
    /* First use a continuously observed live identity. Never dereference
     * a saved source pointer: allocator reuse after teardown is normal. */
    for(i=0;i<g_sc_count;i++){
        ScRecord *s=g_sc_record+i;
        if(s->source==model&&s->kind==kind&&s->seen+1==g_sc_epoch&&s->area==area)break;
        if(tree_compat&&s->source==model&&s->kind==kind&&s->area>=0&&s->area<NT_SLOTS){
            const FieldArea *old=field_areas+s->area;
            int inside=old->course==g_full_course&&
                fabsf(w[3]-old->x)<=old->half_x+.25f&&
                fabsf(w[11]-old->z)<=old->half_z+.25f;
            if(dvr_tree_scenery_keep_area(s->source,s->seen,g_sc_epoch,model,
                                         s->kind==kind,inside,s->home,w)){
                if(area!=s->area)g_sc_tree_boundary_reuses++;
                area=s->area;
                break;
            }
        }
    }
    if(i==g_sc_count){
        for(i=0;i<g_sc_count;i++){
            ScRecord *s=g_sc_record+i;
            if(s->area==area&&s->kind==kind&&s->seen!=g_sc_epoch&&
               fabsf(s->home[0]-w[3])<.12f&&fabsf(s->home[1]-w[7])<.2f&&
               fabsf(s->home[2]-w[11])<.12f)break;
        }
    }
    int enabled=RF(m,0x30,uint8_t)!=0&&!(RF(m,M_FLAGS,uint32_t)&M_FLAG_HIDDEN);
    if(i==g_sc_count){
        /* A verified optical rejection also proves that an enabled tree
         * exists. Otherwise an offscreen tree can vanish forever after
         * leaving its stage, because no snapshot was ever made. */
        int node_enabled=tree_compat&&optical_rejected&&area==g_sc_current&&enabled&&sc_has_enabled_mesh(m);
        if(!dvr_tree_scenery_seed(enabled,added,tree_compat,optical_rejected,
                                 area==g_sc_current,node_enabled)||
           g_sc_count==SC_MAX_RECORDS)return;
        if(added==0){g_sc_tree_offscreen_records++;g_sc_tree_area_offscreen[area]++;}
        ScRecord *s=g_sc_record+g_sc_count++;
        memset(s,0,sizeof *s);s->area=area;s->kind=kind;
        s->home[0]=w[3];s->home[1]=w[7];s->home[2]=w[11];
        s->enabled=1;
    }
    ScRecord *s=g_sc_record+i;
    int already_submitted=tree_compat&&s->seen==g_sc_epoch&&s->submitted;
    s->source=model;s->seen=g_sc_epoch;s->submitted=already_submitted||added>0;
    /* At teardown the game disables its old actors. That is a lifetime
     * operation, not a cut/break event. Keep the last real state outside
     * the active area unless the native object actually drew again. */
    if(area==g_sc_current||added>0){
        s->enabled=enabled;
        memcpy(s->world,w,sizeof s->world);
        s->pass_mask=RF(m,M_FLAGS,uint32_t)&0x7f;
        s->mask_bytes=sc_mask_size(m);
        if(s->mask_bytes)memcpy(s->mask,RP(m,0x28),s->mask_bytes);
    }
}
static void sc_finish(void){
    if(!g_sc_enabled)return;
    /* Missing in the still-active area is a genuine native removal.
     * Never resurrect it on a later scroll. */
    for(unsigned i=0;i<g_sc_count;i++){
        ScRecord *s=g_sc_record+i;
        if(s->area==g_sc_current&&s->seen!=g_sc_epoch&&
           (uint32_t)(g_sc_epoch-s->seen)>2)s->enabled=0;
    }
}
static int sc_candidate(uint32_t model,const void *packet){
    int i=sc_proxy_index(model);
    if(i<0)return -1;
    ScRecord *s=g_sc_record+i;
    if(!g_sc_enabled||!s->enabled||s->area==g_sc_current||
       (s->seen==g_sc_epoch&&s->submitted))return 0;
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
static uint8_t *sc_read_archive(const char *archive,const char *name,size_t *size){
    if(romfs_open(albw_rom_path())!=0)return NULL;
    char path[96];
    snprintf(path,sizeof path,"Archive/%s.szs",archive);
    size_t zn=0,n=0;
    uint8_t *z=romfs_read(path,&zn);
    if(!z)return NULL;
    uint8_t *arc=yaz0_decompress_alloc(z,zn,&n);free(z);
    if(!arc)return NULL;
    uint8_t *out=NULL;Sarc sarc;
    if(sarc_open(&sarc,arc,n)==0){
        snprintf(path,sizeof path,"World/Actor/%s.bch",name);
        const SarcFile *f=sarc_find(&sarc,path);
        if(!f){
            snprintf(path,sizeof path,"Actor/%s.bch",name);
            f=sarc_find(&sarc,path);
        }
        if(f&&!sc_bch_has_model(f->data,f->size,name))f=NULL;
        if(!f)for(size_t i=0;i<sarc.count;i++)
            if(sc_bch_has_model(sarc.files[i].data,sarc.files[i].size,name)){
                f=sarc.files+i;break;
            }
        if(f&&(out=malloc(f->size))!=NULL){memcpy(out,f->data,f->size);*size=f->size;}
        sarc_close(&sarc);
    }
    free(arc);
    return out;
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
static uint8_t *sc_read_tree_fallback(const char *name,int area,size_t *size){
    if(!g_sc_tree_compat||area<0||area>=NT_SLOTS)return NULL;
    for(unsigned i=0;i<sizeof sc_tree_fallbacks/sizeof *sc_tree_fallbacks;i++){
        const ScTreeFallback *r=sc_tree_fallbacks+i;
        if(r->course!=field_areas[area].course||strcmp(r->name,name)||
           !strcmp(r->archive,field_areas[area].archive))continue;
        size_t n=0;
        uint8_t *bch=sc_read_archive(r->archive,name,&n);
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
static uint32_t sc_resource(const ScRecord *s){
    int area=sc_common(s->kind)?-1:s->area;
    for(unsigned i=0;i<g_sc_res_count;i++){
        ScResource *r=g_sc_resource+i;
        if(r->kind==s->kind&&r->area==area)return r->mres;
    }
    if(g_sc_res_count==SC_MAX_RESOURCES)return 0;
    size_t n=0;
    const char *name=sc_names[s->kind];
    uint8_t *bch=sc_read_archive(area<0?"ActorCommon":field_areas[area].archive,name,&n);
    if(!bch&&area>=0)bch=sc_read_archive("ActorCommon",name,&n);
    if(!bch)bch=sc_read_tree_fallback(name,area,&n);
    if(!bch||!n||n>2u*1024*1024){
        free(bch);
        g_sc_resource[g_sc_res_count++]=(ScResource){s->kind,area,0,0};
        fprintf(stderr,"DVR_SCENERY_RESOURCE: ROM model unavailable %s area=%d\n",name,area);
        return 0;
    }
    void *heap=GPTR_TO(void,g_sc_heap);
    uint8_t *data=func_0010CF28((uint32_t)n,heap,0x80);
    char *res=data?func_006893EC(NULL,heap,4):NULL;
    if(!res){free(bch);return 0;}
    memcpy(data,bch,n);free(bch);
    RF(res,R_DATA,uint32_t)=GPTR_OF(data);
    RF(res,R_SIZE,uint32_t)=(uint32_t)n;
    RF(res,R_BUFSIZE,uint32_t)=(uint32_t)n;
    RF(res,R_FLAGS,uint32_t)&=~1u;
    RVFN(vfn_do_create,res,0x18)(res,data,(uint32_t)n,heap);
    func_0023387C(res,heap);
    route_safestr key=route_safestr_make(name);
    uint32_t mr=func_00533400(res,&key);
    g_sc_resource[g_sc_res_count++]=(ScResource){s->kind,area,GPTR_OF(res),mr};
    if(!mr)fprintf(stderr,"DVR_SCENERY_RESOURCE: missing model %s\n",name);
    return mr;
}
static void sc_apply(ScRecord *s){
    char *m=GPTR_TO(char,s->copy);
    if(memcmp(m+M_LOCAL,s->world,sizeof s->world)){
        memcpy(m+M_LOCAL,s->world,sizeof s->world);
        RF(m,0x74,float)=RF(m,0x78,float)=RF(m,0x7c,float)=1.f;
        RF(m,M_FLAGS,uint32_t)|=M_FLAG_DIRTY;
        func_004CEAF0((int)s->copy);
    }
    unsigned n=sc_mask_size(m);
    if(n&&n==s->mask_bytes)memcpy(RP(m,0x28),s->mask,n);
    RF(m,M_FLAGS,uint32_t)=(RF(m,M_FLAGS,uint32_t)&~0x7fu)|s->pass_mask;
    if(g_nt_light_id>=0&&RF(m,0x15c,int32_t)!=g_nt_light_id)
        func_004CE804((int)s->copy,g_nt_light_id,0,0,0.f);
}
static int sc_create(ScRecord *s){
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
    uint32_t mr=sc_resource(s);
    if(mr){
        static const char empty[]="";
        uint32_t arg[16]={0};
        route_safestr e=route_safestr_make(empty);
        memcpy(arg,&e,8);memcpy(arg+2,&e,8);
        arg[4]=mr;arg[6]=1;
        arg[8]=arg[9]=arg[10]=arg[11]=g_sc_heap;
        RF(arg,0x38,uint8_t)=1;RF(arg,0x39,uint8_t)=0xc4;
        s->copy=func_002C2D00(arg);
        if(s->copy){
            sc_apply(s);
            ++g_sc_copy_count;
            fprintf(stderr,"DVR_SCENERY_CREATE: f=%ld area=%s model=%s count=%u\n",
                g_plat_frames,field_areas[s->area].archive,sc_names[s->kind],g_sc_copy_count);
        }
    }
    func_0010983C(heap_mgr(),prev);
    return s->copy!=0;
}
static void sc_frame(void){
    if(!g_sc_enabled||g_full_course<0||g_sc_current<0)return;
    unsigned created=0,attempted=0;
    const DvrVisibility *v=g_sc_have_view?&g_sc_view:NULL;
    for(unsigned i=0;i<g_sc_count;i++)if(g_sc_record[i].copy)sc_apply(g_sc_record+i);
    /* Warm active scenery before the transition, then retain previously
     * observed scenery. No player distance test; registry headroom is a
     * safety constraint, not a visibility criterion. */
    for(int pass=0;pass<2&&attempted<4;pass++)
        for(unsigned i=0;i<g_sc_count&&attempted<4;i++){
            ScRecord *s=g_sc_record+i;
            if(s->copy||!s->enabled||s->retry>g_plat_frames||
               ((s->area==g_sc_current)!=(pass==0)))continue;
            if(g_sc_copy_count>=SC_MAX_COPIES||
               g_sc_registry_cap<=SC_NATIVE_RESERVE||
               g_sc_registry_count+(int)created>=g_sc_registry_cap-SC_NATIVE_RESERVE){
                static long reported=-1000;
                if(g_plat_frames-reported>600){
                    reported=g_plat_frames;
                    fprintf(stderr,"DVR_SCENERY_CAPACITY: f=%ld records=%u copies=%u models=%d/%d\n",
                        g_plat_frames,g_sc_count,g_sc_copy_count,g_sc_registry_count,g_sc_registry_cap);
                }
                return;
            }
            if(pass==1&&!sc_intersects(s,v))continue;
            ++attempted;
            if(sc_create(s))created++;
            else{s->retry=g_plat_frames+600;fprintf(stderr,"DVR_SCENERY_MISSING: %s %s\n",
                     field_areas[s->area].archive,sc_names[s->kind]);}
        }
    if(g_plat_frames%600==0){
        unsigned visible=0;
        for(unsigned i=0;i<g_sc_count;i++)if(g_sc_record[i].copy&&sc_candidate(g_sc_record[i].copy,v)>0)visible++;
        fprintf(stderr,"DVR_SCENERY: f=%ld scene=%d records=%u copies=%u visible_candidates=%u drawn=%u elements=%u\n",
            g_plat_frames,field_areas[g_sc_current].scene,g_sc_count,g_sc_copy_count,visible,g_sc_drawn,g_sc_elements);
        if(g_sc_tree_compat)
            fprintf(stderr,"DVR_SCENERY_TREE: f=%ld course=%d scene=%d area_offscreen_records=%u total_offscreen_records=%u boundary_reuses=%u\n",
                    g_plat_frames,g_full_course,field_areas[g_sc_current].scene,g_sc_tree_area_offscreen[g_sc_current],
                    g_sc_tree_offscreen_records,g_sc_tree_boundary_reuses);
    }
}
static void sc_clear(void){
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
        func_0010983C(heap_mgr(),prev);
        pmem_free(GPTR_TO(void,g_sc_block));
    }
    g_sc_count=g_sc_res_count=g_sc_copy_count=g_sc_epoch=0;
    g_sc_heap=g_sc_block=0;g_sc_current=-1;g_sc_enabled=0;
    g_sc_have_view=0;g_sc_registry_count=g_sc_registry_cap=0;
    g_sc_tree_compat=0;g_sc_tree_offscreen_records=g_sc_tree_boundary_reuses=0;
    memset(g_sc_tree_area_offscreen,0,sizeof g_sc_tree_area_offscreen);
}
