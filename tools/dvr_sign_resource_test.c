/* Actual source lookup and course teardown, with the native holder lookup
 * and destructor boundaries controlled by a game-shaped i386 fixture. */
#define main sign_registry_main
#include "dvr_sign_registry_test.c"
#undef main

static struct {
    _Alignas(4) char res[2][0xd4],holder[4][12],models[4][0x190];
    uint32_t resource_vt[4],model_vt[1];
} owned;
uint32_t data_006F5988[1],data_00715210[1];
static unsigned lookup_calls,destroyed_models,destroyed_resources,freed;
static unsigned seen_resources;
static int lookup_mode;
static void *current_heap;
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
static void lifetime(int upper_first){
    memset(&owned,0,sizeof owned);
    g_sc_count=0;g_sc_res_count=0;g_sc_copy_count=0;
    g_sc_heap=g_sc_block=GPTR_OF(&owned);current_heap=NULL;
    lookup_calls=destroyed_models=destroyed_resources=freed=seen_resources=0;
    lookup_mode=0;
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
    assert(argc==2);rom_path=argv[1];archive_phases();archive_parity();lifetime(0);lifetime(1);
    puts("PASS: original sign archive byte parity, independent profile/half holder, rejected aliases, model-before-resource teardown and course reset");return 0;
}
