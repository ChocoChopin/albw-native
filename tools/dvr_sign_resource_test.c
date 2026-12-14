/* Actual source lookup and course teardown, with the native holder lookup
 * and destructor boundaries controlled by a game-shaped i386 fixture. */
#define main sign_registry_main
#include "dvr_sign_registry_test.c"
#undef main

static struct {
    _Alignas(4) char res[2][0xd4],holder[4][12],models[4][0x190];
    _Alignas(128) uint8_t payload[2][24960];
    _Alignas(4) uint8_t file[2][0x34],foreign_texture[0x20];
    uint32_t resource_vt[4],model_vt[1];
} owned;
uint32_t data_006F5988[1],data_00715210[1];
static unsigned lookup_calls,destroyed_models,destroyed_resources,freed;
static unsigned seen_resources;
static int lookup_mode;
static void *current_heap;
#ifdef DVR_CACHE_FAIL_TEST
static size_t fail_size;
static unsigned failed_allocations;
void *__real_malloc(size_t n);
void *__wrap_malloc(size_t n){
    if(fail_size&&n==fail_size){++failed_allocations;return NULL;}
    return __real_malloc(n);
}
#endif
void *func_0010983C(void *mgr,void *heap){(void)mgr;void *old=current_heap;current_heap=heap;return old;}
void pmem_free(void *ptr){assert(ptr==&owned&&destroyed_models==4&&destroyed_resources==2);++freed;}
uint32_t func_00533400(void *res,route_safestr *key){
    ++lookup_calls;
    unsigned p=res==owned.res[0]?0:1;
    assert(res==owned.res[p]);
    const char *name=GPTR_TO(const char,key->str);
    int upper=!strcmp(name,"Signboard_Upper");
    assert(upper||!strcmp(name,"Signboard_Lower"));
    if(lookup_mode==1)return 0;
    if(lookup_mode==2)return GPTR_OF(owned.holder[2*p+!upper]);
    if(lookup_mode==3)return 1;
    return GPTR_OF(owned.holder[2*p+upper]);
}
static void destroy_model(void *m){assert(!destroyed_resources);assert(m>= (void *)owned.models[0]&&m< (void *)(owned.models+4));++destroyed_models;}
static void destroy_resource(void *r){assert(destroyed_models==4);unsigned p=r==owned.res[0]?0:1;assert(r==owned.res[p]&&!(seen_resources&(1u<<p)));seen_resources|=1u<<p;++destroyed_resources;}
#ifdef DVR_TEST_NATIVE_BINDER
extern uint32_t func_003FC460(int,int,uint32_t,uint32_t);
uint32_t DAT_00564b60=0xffff;
int DAT_00564b64=0x2aaaaaab;
int func_00103CBC(char *s){return (int)strlen(s);}
int func_0010FBAC(uint32_t *a,uint32_t *b){return strcmp((char *)a,(char *)b);}
int func_003CD3DC(uint32_t *s){memset(s,0,0x84);return 0;}
static unsigned sampler_writes;
int func_003FC354(int model,uint32_t *cmd,uint32_t *state,uint32_t a3,uint32_t s0,uint32_t s1,uint32_t base,uint32_t built_for){
    (void)model;(void)cmd;(void)state;assert(s0==a3+0x10&&s1==a3+0x20&&!base&&!built_for);++sampler_writes;return 0;
}
int dvr_tree_texture_payload(uintptr_t a,uint32_t n,unsigned u,uint32_t out[3],int *kind){(void)a;(void)n;(void)u;(void)out;(void)kind;assert(0);return 0;}
#endif
/* Independently decode each actual original file, then rebase its content
 * relocations into the fixture's owned guest-address buffer. Only the
 * native loader's file/holder boundaries are simulated. */
static void sign_graph(unsigned p){
    int profile=p?DVR_SIGN_RENTAL:DVR_SIGN_NORMAL;
    size_t n=0;
    uint8_t *raw=sc_read_archive_kind(p?"FieldLight10":"FieldLight27","Signboard_Upper",profile,&n);
    assert(dvr_sign_asset_guard(profile,raw,n)&&n<=sizeof owned.payload[p]);
    BchFile b;assert(!bch_load(&b,raw,n)&&b.version==0x21);
    uint8_t *data=owned.payload[p],*file=owned.file[p];
    memcpy(data,b.data,n);
    uint32_t cont=RF(data,8,uint32_t),rel=RF(data,28,uint32_t),len=RF(data,52,uint32_t);
    assert(rel<=n&&len<=n-rel&&!(len&3));
    for(unsigned o=0;o<len;o+=4){
        uint32_t v=RF(raw,rel+o,uint32_t),src=v>>29,tgt=(v>>25)&15;
        if(src!=0||tgt>2)continue;
        uint32_t off=cont+((v&0x1ffffff)*(tgt==1?1:4));
        assert(off<=n-4);uint32_t q=RF(data,off,uint32_t);assert(q<n);
        RF(data,off,uint32_t)=GPTR_OF(data+q);
    }
    bch_free(&b);free(raw);
    RSETP(owned.res[p],R_DATA,data);RF(owned.res[p],R_SIZE,uint32_t)=n;
    RSETP(owned.res[p],0xc4,file);RSETP(file,0x2c,data);RSETP(file,0x30,data+cont);
    uint8_t *c=data+cont,*models=RP(c,0),*textures=RP(c,0x24);
    assert(RF(c,4,uint32_t)==2&&RF(c,0x28,uint32_t)==1);
    const char *want=p?"SignboardRental":"Signboard";
    int kinds[2][2]={{SC_SIGN_LOWER,SC_SIGN_UPPER},{SC_RENTAL_LOWER,SC_RENTAL_UPPER}};
    for(unsigned i=0;i<2;i++){
        uint8_t *m=RP(models,i*4),*mat=RP(m,0x34);
        const char *name=RP(m,0x84);
        unsigned upper=!strcmp(name,"Signboard_Upper");assert(upper||!strcmp(name,"Signboard_Lower"));
        uint8_t *holder=(uint8_t *)owned.holder[2*p+upper];
        RSETP(holder,8,m);
        uint32_t res=GPTR_OF(owned.res[p]),mr=GPTR_OF(holder),tex=RF(textures,0,uint32_t);
        assert(!sc_sign_bound_asset(kinds[p][upper],res,mr)); /* unbound */
#ifdef DVR_TEST_NATIVE_BINDER
        unsigned before=sampler_writes;uint32_t params=RF(mat,0,uint32_t);
        RF(mat,0,uint32_t)=0; /* isolate original texture dictionary branch */
        assert(!func_003FC460((int)GPTR_OF(m),(int)GPTR_OF(file),0,0));
        RF(mat,0,uint32_t)=params;assert(sampler_writes==before+1);
#else
        RF(mat,4,uint32_t)=tex;
#endif
        assert(RF(mat,4,uint32_t)==tex&&sc_sign_bound_asset(kinds[p][upper],res,mr));
        assert(!sc_sign_bound_asset(kinds[p][!upper],res,mr));
        assert(!sc_sign_bound_asset(kinds[!p][upper],res,mr));
        RSETP(owned.foreign_texture,0x1c,RP(mat,0x1c));
        assert(!strcmp(RP(owned.foreign_texture,0x1c),want));
        RSETP(mat,4,owned.foreign_texture);
        assert(!sc_sign_bound_asset(kinds[p][upper],res,mr)); /* same name, foreign texture */
        RF(mat,4,uint32_t)=tex;
        uint32_t nameptr=RF(mat,0x1c,uint32_t);
        RSETP(mat,0x1c,owned.foreign_texture);
        assert(!sc_sign_bound_asset(kinds[p][upper],res,mr));
        RF(mat,0x1c,uint32_t)=nameptr;RF(mat,8,uint32_t)=tex;
        assert(!sc_sign_bound_asset(kinds[p][upper],res,mr));
        RF(mat,8,uint32_t)=0;
        assert(sc_sign_bound_asset(kinds[p][upper],res,mr));
    }
}
static void archive_parity(void){
    const struct { const char *owner; int course,profile; } cases[]={
        {"FieldLight21",0,277},{"FieldLight10",0,277},{"FieldLight15",0,277},
        {"FieldLight10",0,278},{"FieldLight18",0,278},{"FieldLight19",0,278},
        {"FieldDark25",1,277}
    };
    for(unsigned i=0;i<sizeof cases/sizeof *cases;i++)for(int upper=0;upper<2;upper++){
        const char *name=upper?"Signboard_Upper":"Signboard_Lower";
        size_t a=0,b=0;
        uint8_t *old=sc_read_archive_kind(cases[i].owner,name,cases[i].profile,&a);
        ScArchiveProfile profile={0};
        uint8_t *now=sc_read_sign_resource(cases[i].owner,cases[i].course,name,cases[i].profile,&b,&profile);
        assert(old&&now&&a==b&&!memcmp(old,now,a));
        assert(profile.attempts==1&&profile.read_ms>=0.&&profile.decompress_ms>=0.&&profile.parse_ms>=0.);
        free(old);free(now);
    }
    romfs_close();
}
static void archive_phases(void){
    const struct {const char *archive,*model;int profile;} paths[]={
        {"FieldLight18","Scarecrow",0},{"ActorCommon","RockLLight",0},
        {"FieldLight21","Signboard_Lower",277},{"FieldLight15","Signboard_Lower",277}
    };
    for(unsigned i=0;i<sizeof paths/sizeof *paths;i++){
        size_t n=0;ScArchiveProfile p={0};
        uint8_t *raw=sc_read_archive_profiled(paths[i].archive,paths[i].model,paths[i].profile,0,&n,&p);
        assert(raw&&n&&p.attempts==1&&p.read_ms>=0&&p.decompress_ms>=0&&p.parse_ms>=0);
        printf("original host archive %s %s bytes=%zu read_ms=%.3f decompress_ms=%.3f parse_ms=%.3f\n",
            paths[i].archive,paths[i].model,n,p.read_ms,p.decompress_ms,p.parse_ms);
        free(raw);
    }
    romfs_close();
}
static void actorcommon_cache(void){
    const char *archive="ActorCommon",*names[]={"GrassLight","RockSLight","RockLLight"};
    uint8_t invalid[0x14]={0};size_t cached_n=99;
    romfs_close();assert(!romfs_actorcommon_cached(&cached_n)&&!cached_n);
    assert(!romfs_actorcommon_adopt_validated(invalid,sizeof invalid));
    assert(romfs_open(rom_path)==0);
    assert(!romfs_actorcommon_adopt_validated(invalid,sizeof invalid));
    assert(!romfs_actorcommon_adopt_validated(invalid,ROMFS_ACTORCOMMON_CACHE_MAX));
    setenv("ALBW_DVR_ACTORCOMMON_CACHE","0",1);
    uint8_t *reference[3];size_t sizes[3]={0};
    for(unsigned i=0;i<3;i++){
        ScArchiveProfile p={0};
        reference[i]=sc_read_archive_profiled(archive,names[i],0,0,&sizes[i],&p);
        assert(reference[i]&&p.attempts==1&&!p.cache_hits);
        assert(!romfs_actorcommon_cached(NULL));
        printf("original uncached %s read_ms=%.3f decompress_ms=%.3f parse_ms=%.3f\n",names[i],p.read_ms,p.decompress_ms,p.parse_ms);
    }
    unsetenv("ALBW_DVR_ACTORCOMMON_CACHE");
    size_t n=0;ScArchiveProfile miss={0};
    assert(!sc_read_archive_profiled(archive,"not an original model",0,0,&n,&miss));
    assert(miss.attempts==1&&!miss.cache_hits&&!romfs_actorcommon_cached(NULL));
#ifdef DVR_CACHE_FAIL_TEST
    fail_size=sizes[2];failed_allocations=0;
    assert(!sc_read_archive_profiled(archive,names[2],0,0,&n,NULL));
    assert(failed_allocations&&!romfs_actorcommon_cached(NULL));
    fail_size=0;
#endif
    const uint8_t *resident=NULL;
    for(unsigned i=0;i<3;i++){
        ScArchiveProfile p={0};
        uint8_t *raw=sc_read_archive_profiled(archive,names[i],0,0,&n,&p);
        assert(raw&&n==sizes[i]&&!memcmp(raw,reference[i],n));
        assert(p.attempts==1&&p.cache_hits==(i!=0));
        const uint8_t *view=romfs_actorcommon_cached(&cached_n);
        assert(view&&cached_n==3669364&&cached_n+1<=ROMFS_ACTORCOMMON_CACHE_MAX);
        if(i){assert(view==resident&&p.decompress_ms==0.);}
        resident=view;
        assert(!romfs_actorcommon_adopt_validated(invalid,sizeof invalid));
        /* Mutating a returned BCH must not alter the retained archive or
         * the independently allocated next result. */
        raw[0]^=0xff;free(raw);
        raw=sc_read_archive_profiled(archive,names[i],0,0,&n,NULL);
        assert(raw&&n==sizes[i]&&!memcmp(raw,reference[i],n));free(raw);
        printf("original demand cache %s hit=%u read_ms=%.3f decompress_ms=%.3f parse_ms=%.3f\n",names[i],p.cache_hits,p.read_ms,p.decompress_ms,p.parse_ms);
    }
    /* Exact course retirement; the host-only cache is not in the restored
     * native runtime state. Re-opening the same ROM must start cold. */
    g_sc_heap=g_sc_block=0;sc_clear();assert(!romfs_actorcommon_cached(NULL));
    uint8_t *raw=sc_read_archive_profiled(archive,names[2],0,0,&n,NULL);
    assert(raw&&!memcmp(raw,reference[2],n)&&romfs_actorcommon_cached(NULL));free(raw);
    romfs_close();assert(!romfs_actorcommon_cached(NULL));
    assert(romfs_open(rom_path)==0&&!romfs_actorcommon_cached(NULL));
    ScArchiveProfile again={0};raw=sc_read_archive_profiled(archive,names[2],0,0,&n,&again);
    assert(raw&&n==sizes[2]&&!memcmp(raw,reference[2],n)&&!again.cache_hits);free(raw);
    romfs_close();assert(romfs_open("missing-test-rom.3ds")!=0&&!romfs_actorcommon_cached(NULL));
    for(unsigned i=0;i<3;i++)free(reference[i]);
    puts("PASS: original ActorCommon demand-only byte parity, independent BCH copy, cache bound, miss, allocation failure, course clear and ROM reopen");
}
static void scarecrow_cache(void){
    const FieldArea *area=field_areas+find_area(0,17);
    assert(!strcmp(area->archive,"FieldLight18"));
    size_t n=0,terrain_n=0;
    romfs_close();assert(!romfs_scarecrow_copy(NULL));
    setenv("ALBW_DVR_SCARECROW_CACHE","0",1);
    ScArchiveProfile cold={0};
    uint8_t *reference=sc_read_archive_profiled(area->archive,"Scarecrow",0,0,&n,&cold);
    assert(reference&&n==ROMFS_SCARECROW_BYTES&&!cold.cache_hits&&!romfs_scarecrow_copy(NULL));
    double start=now_ms();uint8_t *terrain=read_terrain(area,&terrain_n);double baseline=now_ms()-start;
    assert(terrain&&terrain_n==1037288&&!romfs_scarecrow_copy(NULL));
    unsetenv("ALBW_DVR_SCARECROW_CACHE");
    reference[0]^=1;assert(!romfs_scarecrow_store(reference,n));reference[0]^=1;
    assert(!romfs_scarecrow_store(reference,n-1)&&!romfs_scarecrow_copy(NULL));
    /* A successful archive parse missing the selected member must not
     * create a cache, nor may another terrain area seed this one. */
    const FieldArea *other=field_areas+find_area(0,20);
    size_t ignored=0;uint8_t *different=read_terrain(other,&ignored);assert(different);free(different);
    assert(!romfs_scarecrow_copy(NULL));
    size_t zn=0,an=0;uint8_t *compressed=romfs_read("Archive/FieldLight21.szs",&zn);
    assert(compressed);uint8_t *arc=yaz0_decompress_alloc(compressed,zn,&an);free(compressed);
    Sarc s;assert(arc&&sarc_open(&s,arc,an)==0);
    sc_cache_terrain_scarecrow(area,&s);sarc_close(&s);free(arc);
    assert(!romfs_scarecrow_copy(NULL));
    size_t terrain_new_n=0;start=now_ms();uint8_t *terrain_new=read_terrain(area,&terrain_new_n);double with_cache=now_ms()-start;
    assert(terrain_new&&terrain_new_n==terrain_n&&!memcmp(terrain,terrain_new,terrain_n));
    free(terrain);free(terrain_new);
    /* The existing terrain asset survives scene retirement; raw source
     * bytes must remain available while the same ROM is still open. */
    sc_clear();
    ScArchiveProfile hit={0};uint8_t *raw=sc_read_archive_profiled(area->archive,"Scarecrow",0,0,&n,&hit);
    assert(raw&&n==ROMFS_SCARECROW_BYTES&&!memcmp(reference,raw,n)&&hit.cache_hits==1&&hit.decompress_ms==0.&&hit.parse_ms==0.);
    raw[0]^=1;free(raw);
    raw=romfs_scarecrow_copy(&n);assert(raw&&!memcmp(raw,reference,n));free(raw);
#ifdef DVR_CACHE_FAIL_TEST
    fail_size=ROMFS_SCARECROW_BYTES;failed_allocations=0;
    ScArchiveProfile fallback={0};
    assert(!sc_read_archive_profiled(area->archive,"Scarecrow",0,0,&n,&fallback));
    assert(failed_allocations>=2&&!fallback.cache_hits&&fallback.decompress_ms>=0.);
    fail_size=0;
#endif
    printf("original Scarecrow cold read/decode/parse %.3f/%.3f/%.3fms, raw hit %.3fms; terrain paired host total off %.3f on %.3fms\n",
        cold.read_ms,cold.decompress_ms,cold.parse_ms,hit.read_ms,baseline,with_cache);
    romfs_close();assert(!romfs_scarecrow_copy(NULL));
    assert(romfs_open(rom_path)==0&&!romfs_scarecrow_copy(NULL));
    ScArchiveProfile reopened={0};raw=sc_read_archive_profiled(area->archive,"Scarecrow",0,0,&n,&reopened);
    assert(raw&&n==ROMFS_SCARECROW_BYTES&&!memcmp(raw,reference,n)&&!reopened.cache_hits);
    assert(!romfs_scarecrow_copy(NULL));free(raw);
    /* Time exactly the new extraction on the already parsed original SARC,
     * excluding archive read/decompression and terrain allocation. */
    compressed=romfs_read("Archive/FieldLight18.szs",&zn);assert(compressed);
    arc=yaz0_decompress_alloc(compressed,zn,&an);free(compressed);
    assert(arc&&sarc_open(&s,arc,an)==0);
    start=now_ms();sc_cache_terrain_scarecrow(area,&s);double extract=now_ms()-start;
    raw=romfs_scarecrow_copy(&n);assert(raw&&n==ROMFS_SCARECROW_BYTES&&!memcmp(raw,reference,n));
    printf("original already-parsed terrain exact Scarecrow extraction %.3fms\n",extract);
    free(raw);free(reference);sarc_close(&s);free(arc);romfs_close();
    puts("PASS: original terrain source unchanged, exact raw Scarecrow copy, missing/member guard/allocation fallback, retirement/reopen lifetime");
}
static void lifetime(int upper_first){
    memset(&owned,0,sizeof owned);
    g_sc_count=0;g_sc_res_count=0;g_sc_copy_count=0;
    g_sc_heap=g_sc_block=GPTR_OF(&owned);current_heap=NULL;
    lookup_calls=destroyed_models=destroyed_resources=freed=seen_resources=0;
    lookup_mode=0;
    sign_graph(0);sign_graph(1);
    /* A same-heap model holder belonging to the other source file is not
     * valid merely because both files export the same model names. */
    assert(!sc_sign_bound_asset(SC_SIGN_UPPER,GPTR_OF(owned.res[0]),GPTR_OF(owned.holder[3])));
    int kinds[2][2]={{SC_SIGN_LOWER,SC_SIGN_UPPER},{SC_RENTAL_LOWER,SC_RENTAL_UPPER}};
    for(unsigned p=0;p<2;p++){
        unsigned first=(unsigned)upper_first^(p&1),other=!first;
        ScRecord s={.kind=kinds[p][other],.batch_ok=1};
        /* Neither a different profile nor a failed/alias-only row can own
         * this variant. */
        assert(!sc_sign_resource_alias(&s));
        g_sc_resource[g_sc_res_count++]=(ScResource){kinds[p][first],-2,GPTR_OF(owned.res[p]),GPTR_OF(owned.holder[2*p+first]),0};
        unsigned before=g_sc_res_count;
        for(lookup_mode=1;lookup_mode<=3;lookup_mode++){
            assert(!sc_sign_resource_alias(&s)&&g_sc_res_count==before&&s.batch_ok==1);
        }
        lookup_mode=0;
        uint32_t mr=sc_sign_resource_alias(&s);
        assert(mr==GPTR_OF(owned.holder[2*p+other])&&g_sc_res_count==before+1&&!s.batch_ok);
        ScResource *alias=g_sc_resource+before;
        assert(alias->kind==s.kind&&alias->area==-2&&!alias->res&&alias->mres==mr&&!alias->batch_ok);
        assert(g_sc_resource[before-1].res==GPTR_OF(owned.res[p]));
    }
    assert(lookup_calls==8&&g_sc_res_count==4);
    owned.resource_vt[3]=GPTR_OF(destroy_resource);owned.model_vt[0]=GPTR_OF(destroy_model);
    for(unsigned i=0;i<2;i++)RSETP(owned.res[i],0,owned.resource_vt);
    for(unsigned i=0;i<4;i++){
        RSETP(owned.models[i],0,owned.model_vt);
        g_sc_record[i]=(ScRecord){.copy=GPTR_OF(owned.models[i])};
        ++g_sc_count;++g_sc_copy_count;
    }
    sc_clear();
    assert(destroyed_models==4&&destroyed_resources==2&&seen_resources==3&&freed==1);
    assert(!g_sc_count&&!g_sc_res_count&&!g_sc_copy_count&&!g_sc_block&&!g_sc_heap);
    ScRecord after={.kind=SC_SIGN_UPPER};assert(!sc_sign_resource_alias(&after));
    sc_clear();assert(freed==1);
}
int main(int argc,char **argv){
    assert(argc==2);rom_path=argv[1];archive_phases();archive_parity();lifetime(0);lifetime(1);actorcommon_cache();scarecrow_cache();
    puts("PASS: original sign archive byte parity, independent profile/half holder, rejected aliases, model-before-resource teardown and course reset");return 0;
}
