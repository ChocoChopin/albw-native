/* Reproduce the sealed p9 and seam native/retained queue distinction using
 * the original FL33/FL16/FL9 BCH mesh descriptors and paired constructor
 * layout (002C3B70). No game, GL context or owner data writes. */
#include "../native/runtime/neighbour_terrain.c"
#include <assert.h>

long g_plat_frames;
uint32_t DAT_00330f48=0x1000,DAT_002c3d74=0x2000;
static struct {
    uint8_t model[0x190],res[0xc],header[0x90];
    uint8_t meshes[34][0x38],mask[8192];
    uint32_t primary[34],secondary[34];
    uint8_t a[34][0xb8],b[34][0xb8];
    uint32_t queue[68];
    char name[16];
} arena;
static uint8_t sb[0x1880];
static uint8_t foreign[0xb8];
static int guest_visible;

int albw_mem_ss_region(int i,uint8_t **base,uint32_t *n){
    if(!guest_visible)return -1;
    if(i==0){*base=(uint8_t *)&arena;*n=sizeof arena;return 0;}
    if(i==1){*base=foreign;*n=sizeof foreign;return 0;}
    return -1;
}

static void build_fixture(const char *rom,const char *archive,const char *name,int count){
    memset(&arena,0,sizeof arena);
    memset(sb,0,sizeof sb);
    assert(!romfs_open(rom));
    char path[128];snprintf(path,sizeof path,"Archive/%s.szs",archive);
    size_t zn=0,n=0;uint8_t *z=romfs_read(path,&zn);
    assert(z);uint8_t *arc=yaz0_decompress_alloc(z,zn,&n);free(z);assert(arc);
    Sarc sarc;assert(!sarc_open(&sarc,arc,n));
    snprintf(path,sizeof path,"World/MapActor/%s.bch",name);
    const SarcFile *f=sarc_find(&sarc,path);assert(f);
    BchFile file;assert(!bch_load(&file,f->data,f->size));
    const BchModel *m=NULL;
    for(int i=0;i<file.model_count;i++)if(!strcmp(file.models[i].name,name))m=file.models+i;
    assert(m&&m->mesh_count==count&&count>2&&count<=34);
    strcpy(arena.name,m->name);
    unsigned nodes=0;
    for(int i=0;i<count;i++){
        const BchMesh *mesh=m->meshes+i;
        RF(arena.meshes[i],0,uint16_t)=mesh->material;
        RF(arena.meshes[i],4,uint16_t)=mesh->node;
        if(nodes<=mesh->node)nodes=mesh->node+1;
        uint8_t *a=arena.a[i],*b=arena.b[i];
        RF(a,0,uint32_t)=DAT_00330f48;RF(b,0,uint32_t)=DAT_002c3d74;
        RSETP(a,0x8c,arena.model);RSETP(b,0x8c,arena.model);
        RSETP(a,0x90,arena.meshes[i]);RSETP(b,0x90,arena.meshes[i]);
        RSETP(a,0xac,b);RSETP(b,0xac,a);
        a[0x9c]=b[0x9c]=1;
        arena.primary[i]=GPTR_OF(a);arena.secondary[i]=GPTR_OF(b);
        /* Actual f4199 retained FL33: primary0..24, secondary25..26.
         * For the seam controls use the same original ordering rule. */
        arena.queue[i]=i<count-2?arena.primary[i]:arena.secondary[i];
    }
    bch_free(&file);sarc_close(&sarc);free(arc);romfs_close();
    RF(arena.header,0x44,uint32_t)=count;RF(arena.header,0x88,uint32_t)=nodes;
    RSETP(arena.header,0x40,arena.meshes);RSETP(arena.header,0x84,arena.name);
    RSETP(arena.res,8,arena.header);RSETP(arena.model,0x50,arena.res);
    RSETP(arena.model,0x28,arena.mask);memset(arena.mask,255,sizeof arena.mask);
    RF(arena.model,0x5c,uint32_t)=RF(arena.model,0x68,uint32_t)=count;
    RSETP(arena.model,0x64,arena.primary);RSETP(arena.model,0x70,arena.secondary);
    RF(arena.model,M_FLAGS,uint32_t)=0x2209003e;
    RF(arena.model,0x30,uint8_t)=1;RF(arena.model,0x168,uint8_t)=0x41;
    int area=nt_area_lookup(0,name,strlen(name));assert(area>=0);
    RF(arena.model,0x154,float)=1.f;
    RF(arena.model,M_WORLD+0xc,float)=field_areas[area].x;
    RF(arena.model,M_WORLD+0x2c,float)=field_areas[area].z;
    RSETP(sb,0x1878,arena.queue);RF(sb,0x1874,int32_t)=2*count;RF(sb,0x1870,int32_t)=count;
}

static void bind_slot(int area,uint32_t model){
    for(int i=0;i<NT_SLOTS;i++){g_area_slot[i]=-1;g_slot[i]=(NtSlot){.area=-1};}
    g_area_slot[area]=0;
    g_slot[0]=(NtSlot){.area=area,.model=model,.block=GPTR_OF(&arena),.block_bytes=sizeof arena};
}

static void seam_fixture(const char *rom,const char *archive,const char *name,int count,int partial){
    build_fixture(rom,archive,name,count);
    int area=nt_area_lookup(0,name,strlen(name));assert(area>=0);
    uint32_t model=GPTR_OF(arena.model);
    bind_slot(area,model);guest_visible=0;
    const DvrTerrainSubmitDecision ok={.native_ok=1,.resident=1};
    int descriptor=-2;
    assert(!nt_trace_guest(model,0x16c));
    assert(nt_pair_failure(model,sb,0,1,&ok,&descriptor)==NULL&&descriptor==-1);
    if(partial){
        RF(sb,0x1870,int32_t)=partial;
        assert(!strcmp(nt_pair_failure(model,sb,0,1,&ok,&descriptor),"submit_count")&&descriptor==-1);
        RF(sb,0x1870,int32_t)=count;
    }
    unsigned i=(unsigned)count-1;
    RF(arena.b[i],0x90,uint32_t)=GPTR_OF(arena.meshes[i-1]);
    assert(!strcmp(nt_pair_failure(model,sb,0,1,&ok,&descriptor),"element_descriptor")&&descriptor==(int)i);
    RSETP(arena.b[i],0x90,arena.meshes[i]);
    RF(arena.b[i],0xac,uint32_t)=0;
    assert(!strcmp(nt_pair_failure(model,sb,0,1,&ok,&descriptor),"element_reciprocal")&&descriptor==(int)i);
    RSETP(arena.b[i],0xac,arena.a[i]);
    assert(nt_pair_complete(model,sb,0,1,&ok));
    g_area_slot[area]=-1;
    assert(!strcmp(nt_pair_failure(model,sb,0,1,&ok,&descriptor),"terrain_slot_owner"));
    g_area_slot[area]=0;g_slot[0].area=-1;
    assert(!nt_pair_read(&g_slot[0],model,0x16c));
    assert(!strcmp(nt_pair_failure(model,sb,0,1,&ok,&descriptor),"terrain_slot_owner"));
    bind_slot(area,model);
    assert(nt_pair_complete(model,sb,0,1,&ok));
    printf("terrain paired coverage: %s original %d descriptors, exact resident/partial/retired controls passed\n",archive,count);
}

int main(int argc,char **argv){
    assert(argc==2);build_fixture(argv[1],"FieldLight33","fld_o_33",27);
    uint32_t model=GPTR_OF(arena.model);
    const DvrTerrainSubmitDecision ok={.native_ok=1,.optical_passes=0x41,.resident=1};
    const DvrTerrainSubmitDecision native={.native_ok=1,.optical_passes=0x41,.resident=-1};
    g_full_course=0;int area=nt_area_lookup(0,"fld_o_33",8);assert(area>=0);
    bind_slot(area,model);
    /* The old sum gate rejects actual one-record-per-mesh coverage. */
    assert(!dvr_terrain_coverage_complete(27,27,27));
    /* Actual retained terrain is allocated in the independent PMEM_ARENA.
     * The ordinary reader cannot see it, even with a complete queue. */
    assert(!nt_trace_guest(model,0x16c));
    assert(nt_pair_complete(model,sb,0,1,&ok));
    int descriptor=99;
    assert(nt_pair_failure(model,sb,0,1,&ok,&descriptor)==NULL&&descriptor==-1);
    g_slot[0].block_bytes=0;
    assert(!strcmp(nt_pair_failure(model,sb,0,1,&ok,&descriptor),"model_read")&&descriptor==-1);
    g_slot[0].block_bytes=sizeof arena;
    assert(!nt_pair_read(&g_slot[0],g_slot[0].block-1,1));
    assert(!nt_pair_read(&g_slot[0],g_slot[0].block+sizeof arena-1,2));
    assert(nt_pair_read(&g_slot[0],g_slot[0].block+sizeof arena-1,1));
    RF(arena.header,0x84,uint32_t)=g_slot[0].block+sizeof arena-1;
    assert(!strcmp(nt_pair_failure(model,sb,0,1,&ok,&descriptor),"terrain_name")&&descriptor==-1);
    RSETP(arena.header,0x84,arena.name);
    RF(arena.res,8,uint32_t)=g_slot[0].block+sizeof arena-1;
    assert(!strcmp(nt_pair_failure(model,sb,0,1,&ok,&descriptor),"resource_header_read")&&descriptor==-1);
    RSETP(arena.res,8,arena.header);
    /* A structurally correct reciprocal from another allocation must not
     * qualify, even if ordinary guest memory happens to expose it. */
    guest_visible=1;
    memcpy(foreign,arena.b[11],sizeof foreign);
    arena.secondary[11]=GPTR_OF(foreign);RSETP(arena.a[11],0xac,foreign);
    assert(nt_trace_guest(GPTR_OF(foreign),0xb0));
    assert(!strcmp(nt_pair_failure(model,sb,0,1,&ok,&descriptor),"element_identity")&&descriptor==11);
    arena.secondary[11]=GPTR_OF(arena.b[11]);RSETP(arena.a[11],0xac,arena.b[11]);
    assert(nt_pair_complete(model,sb,0,1,&ok));
    guest_visible=0;
    assert(!nt_pair_complete(model,sb,0,0,&native)); /* resident not native */
    assert(!nt_pair_complete(model,sb,0,1,&native)); /* conflicting receipt */
    assert(!nt_pair_complete(model,sb,-1,1,&ok));
    RF(sb,0x1874,int32_t)=27;assert(!nt_pair_complete(model,sb,0,1,&ok));RF(sb,0x1874,int32_t)=54;
    /* Count-preserving duplicate/foreign/malformed/incorrect-list cases. */
    uint32_t saved=arena.queue[11];arena.queue[11]=arena.queue[10];assert(!nt_pair_complete(model,sb,0,1,&ok));
    arena.queue[11]=arena.secondary[11];assert(!nt_pair_complete(model,sb,0,1,&ok));arena.queue[11]=saved;
    RF(arena.a[11],0x8c,uint32_t)=1;assert(!nt_pair_complete(model,sb,0,1,&ok));RSETP(arena.a[11],0x8c,arena.model);
    RF(arena.b[11],0xac,uint32_t)=0;assert(!nt_pair_complete(model,sb,0,1,&ok));
    assert(!strcmp(nt_pair_failure(model,sb,0,1,&ok,&descriptor),"element_reciprocal")&&descriptor==11);
    RSETP(arena.b[11],0xac,arena.a[11]);
    RSETP(arena.b[11],0x90,arena.meshes[12]);assert(!nt_pair_complete(model,sb,0,1,&ok));RSETP(arena.b[11],0x90,arena.meshes[11]);
    RF(arena.b[11],0,uint32_t)=DAT_00330f48;assert(!nt_pair_complete(model,sb,0,1,&ok));RF(arena.b[11],0,uint32_t)=DAT_002c3d74;
    arena.a[11][0x9d]=1;assert(!nt_pair_complete(model,sb,0,1,&ok));
    assert(!strcmp(nt_pair_failure(model,sb,0,1,&ok,&descriptor),"selected_forced")&&descriptor==11);
    arena.a[11][0x9d]=0;
    arena.a[11][0x9c]=0;assert(!strcmp(nt_pair_failure(model,sb,0,1,&ok,&descriptor),"selected_ineligible")&&descriptor==11);
    arena.a[11][0x9c]=1;
    unsigned node=RF(arena.meshes[11],4,uint16_t);arena.mask[node/8]&=~(1u<<(node%8));
    assert(!nt_pair_complete(model,sb,0,1,&ok));
    assert(!strcmp(nt_pair_failure(model,sb,0,1,&ok,&descriptor),"node_masked")&&descriptor>=0&&descriptor<=11);
    arena.mask[node/8]|=1u<<(node%8);
    /* Actual native FL33 only submitted 25 of 27: missing11/24, both
     * secondary25/26 present. Neither count nor authored mask is a
     * reason to grant complete coverage for a partial native submission. */
    uint32_t full[27];memcpy(full,arena.queue,sizeof full);
    unsigned at=0;for(int i=0;i<27;i++)if(i!=11&&i!=24)arena.queue[at++]=full[i];
    RF(sb,0x1870,int32_t)=25;g_slot[0].model=0;
    guest_visible=1;
    assert(!nt_pair_complete(model,sb,0,0,&native));
    assert(!strcmp(nt_pair_failure(model,sb,0,0,&native,&descriptor),"submit_count")&&descriptor==-1);
    memcpy(arena.queue,full,sizeof full);RF(sb,0x1870,int32_t)=27;
    assert(nt_pair_complete(model,sb,0,0,&native));
    assert(!nt_pair_complete(model,sb,0,1,&ok));
    /* A complete geometrical submission is not opaque until fade ends. */
    assert(!dvr_terrain_pair_opaque(1,.5f));assert(!dvr_terrain_pair_opaque(1,NAN));
    assert(!dvr_terrain_pair_opaque(0,1.f));assert(dvr_terrain_pair_opaque(1,1.f));
    DvrTerrainSubmitDecision rejected=native;rejected.optical_rejected=1;
    assert(!nt_pair_complete(model,sb,0,0,&rejected));
    RF(arena.model,M_WORLD+0x2c,float)=97.f;assert(!nt_pair_complete(model,sb,0,0,&native));
    RF(arena.model,M_WORLD+0x2c,float)=96.f;assert(nt_pair_complete(model,sb,0,0,&native));
    /* One current receipt cannot authorize a later or different model. */
    g_plat_frames=10;g_nt_pair_receipt.model=model;g_nt_pair_receipt.frame=10;
    g_nt_pair_receipt.pass=0;g_nt_pair_receipt.added=27;
    assert(nt_consume_pair(model,0,27));assert(!nt_consume_pair(model,0,27));
    g_nt_pair_receipt.model=model;g_plat_frames=11;assert(!nt_consume_pair(model,0,27));
    g_nt_pair_receipt.model=model;g_nt_pair_receipt.frame=11;assert(!nt_consume_pair(model,1,27));
    g_nt_pair_receipt.model=model;assert(!nt_consume_pair(model+1,0,27));
    puts("terrain paired coverage: original FL33, exact queue, masked/partial/foreign/fade/lifetime controls passed");
    seam_fixture(argv[1],"FieldLight16","fld_o_18",34,25);
    seam_fixture(argv[1],"FieldLight9","fld_o_11",15,0);
    return 0;
}
