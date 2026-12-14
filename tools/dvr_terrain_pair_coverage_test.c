/* Reproduce the sealed p9 native/retained queue distinction using the
 * original FL33 BCH mesh descriptors and the original paired constructor
 * layout (002C3B70). No game, GL context or owner data writes. */
#include "../native/runtime/neighbour_terrain.c"
#include <assert.h>

long g_plat_frames;
uint32_t DAT_00330f48=0x1000,DAT_002c3d74=0x2000;
static struct {
    uint8_t model[0x190],res[0xc],header[0x90];
    uint8_t meshes[27][0x38],mask[8192];
    uint32_t primary[27],secondary[27];
    uint8_t a[27][0xb8],b[27][0xb8];
    uint32_t queue[54];
    char name[16];
} arena;
static uint8_t sb[0x1880];

int albw_mem_ss_region(int i,uint8_t **base,uint32_t *n){
    if(i)return -1;*base=(uint8_t *)&arena;*n=sizeof arena;return 0;
}

static void build_fixture(const char *rom){
    assert(!romfs_open(rom));
    size_t zn=0,n=0;uint8_t *z=romfs_read("Archive/FieldLight33.szs",&zn);
    assert(z);uint8_t *arc=yaz0_decompress_alloc(z,zn,&n);free(z);assert(arc);
    Sarc sarc;assert(!sarc_open(&sarc,arc,n));
    const SarcFile *f=sarc_find(&sarc,"World/MapActor/fld_o_33.bch");assert(f);
    BchFile file;assert(!bch_load(&file,f->data,f->size));
    const BchModel *m=NULL;
    for(int i=0;i<file.model_count;i++)if(!strcmp(file.models[i].name,"fld_o_33"))m=file.models+i;
    assert(m&&m->mesh_count==27);
    strcpy(arena.name,m->name);
    unsigned nodes=0;
    for(int i=0;i<27;i++){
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
        /* Actual f4199 retained FL33: primary0..24, secondary25..26. */
        arena.queue[i]=i<25?arena.primary[i]:arena.secondary[i];
    }
    bch_free(&file);sarc_close(&sarc);free(arc);
    RF(arena.header,0x44,uint32_t)=27;RF(arena.header,0x88,uint32_t)=nodes;
    RSETP(arena.header,0x40,arena.meshes);RSETP(arena.header,0x84,arena.name);
    RSETP(arena.res,8,arena.header);RSETP(arena.model,0x50,arena.res);
    RSETP(arena.model,0x28,arena.mask);memset(arena.mask,255,sizeof arena.mask);
    RF(arena.model,0x5c,uint32_t)=RF(arena.model,0x68,uint32_t)=27;
    RSETP(arena.model,0x64,arena.primary);RSETP(arena.model,0x70,arena.secondary);
    RF(arena.model,M_FLAGS,uint32_t)=0x2209003e;
    RF(arena.model,0x30,uint8_t)=1;RF(arena.model,0x168,uint8_t)=0x41;
    RF(arena.model,0x154,float)=1.f;RF(arena.model,M_WORLD+0x2c,float)=96.f;
    RSETP(sb,0x1878,arena.queue);RF(sb,0x1874,int32_t)=54;RF(sb,0x1870,int32_t)=27;
}

int main(int argc,char **argv){
    assert(argc==2);build_fixture(argv[1]);
    uint32_t model=GPTR_OF(arena.model);
    const DvrTerrainSubmitDecision ok={.native_ok=1,.optical_passes=0x41,.resident=1};
    const DvrTerrainSubmitDecision native={.native_ok=1,.optical_passes=0x41,.resident=-1};
    g_full_course=0;int area=nt_area_lookup(0,"fld_o_33",8);assert(area>=0);
    for(int i=0;i<NT_SLOTS;i++)g_area_slot[i]=-1;
    g_area_slot[area]=0;g_slot[0].area=area;g_slot[0].model=model;
    /* The old sum gate rejects actual one-record-per-mesh coverage. */
    assert(!dvr_terrain_coverage_complete(27,27,27));
    assert(nt_pair_complete(model,sb,0,1,&ok));
    assert(!nt_pair_complete(model,sb,0,0,&native)); /* resident not native */
    assert(!nt_pair_complete(model,sb,0,1,&native)); /* conflicting receipt */
    assert(!nt_pair_complete(model,sb,-1,1,&ok));
    RF(sb,0x1874,int32_t)=27;assert(!nt_pair_complete(model,sb,0,1,&ok));RF(sb,0x1874,int32_t)=54;
    /* Count-preserving duplicate/foreign/malformed/incorrect-list cases. */
    uint32_t saved=arena.queue[11];arena.queue[11]=arena.queue[10];assert(!nt_pair_complete(model,sb,0,1,&ok));
    arena.queue[11]=arena.secondary[11];assert(!nt_pair_complete(model,sb,0,1,&ok));arena.queue[11]=saved;
    RF(arena.a[11],0x8c,uint32_t)=1;assert(!nt_pair_complete(model,sb,0,1,&ok));RSETP(arena.a[11],0x8c,arena.model);
    RF(arena.b[11],0xac,uint32_t)=0;assert(!nt_pair_complete(model,sb,0,1,&ok));RSETP(arena.b[11],0xac,arena.a[11]);
    RSETP(arena.b[11],0x90,arena.meshes[12]);assert(!nt_pair_complete(model,sb,0,1,&ok));RSETP(arena.b[11],0x90,arena.meshes[11]);
    RF(arena.b[11],0,uint32_t)=DAT_00330f48;assert(!nt_pair_complete(model,sb,0,1,&ok));RF(arena.b[11],0,uint32_t)=DAT_002c3d74;
    arena.a[11][0x9d]=1;assert(!nt_pair_complete(model,sb,0,1,&ok));arena.a[11][0x9d]=0;
    unsigned node=RF(arena.meshes[11],4,uint16_t);arena.mask[node/8]&=~(1u<<(node%8));
    assert(!nt_pair_complete(model,sb,0,1,&ok));arena.mask[node/8]|=1u<<(node%8);
    /* Actual native FL33 only submitted 25 of 27: missing11/24, both
     * secondary25/26 present. Neither count nor authored mask is a
     * reason to grant complete coverage for a partial native submission. */
    uint32_t full[27];memcpy(full,arena.queue,sizeof full);
    unsigned at=0;for(int i=0;i<27;i++)if(i!=11&&i!=24)arena.queue[at++]=full[i];
    RF(sb,0x1870,int32_t)=25;g_slot[0].model=0;
    assert(!nt_pair_complete(model,sb,0,0,&native));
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
    return 0;
}
