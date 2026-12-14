/* Original-ROM asset and production resident-story refresh, with the
 * relocated instance graph controlled by an i386 fixture. The native
 * 004CEA18 setter is linked, not mocked. No game, GPU or save is used. */
#include "../native/runtime/neighbour_terrain.c"
#include <assert.h>

char data_0070B728[4];
long g_plat_frames;
static uint8_t events[0x48+128];
static _Alignas(128) struct {
    uint8_t model[0x190],holder[4],mask[(DVR_HOUSE_NODES+7)/8+2];
    uint32_t list[DVR_HOUSE_SHAPES];
    uint8_t shapes[DVR_HOUSE_SHAPES][0x94],meshes[DVR_HOUSE_SHAPES][0x38];
    uint8_t materials[DVR_HOUSE_MATERIALS][0x154];
} owned;

int albw_mem_ss_region(int i,uint8_t **base,uint32_t *size){
    if(i)return -1;*base=events;*size=sizeof events;return 0;
}
int dvr_visual_trace_frame(long f){(void)f;return 0;}

static void assert_mask(const uint8_t *initial,int event){
    uint8_t expected[sizeof owned.mask];memcpy(expected,initial,sizeof expected);
    const unsigned nodes[]={26,27,33,35,37};
    for(unsigned i=0;i<5;i++){
        unsigned node=nodes[i],bit=1u<<(node%8);
        if(event>=0&&(i<2?event:!event))expected[node/8]|=bit;
        else expected[node/8]&=~bit;
    }
    assert(!memcmp(expected,owned.mask,sizeof expected));
}

int main(int argc,char **argv){
    assert(argc==2&&romfs_open(argv[1])==0);
    size_t zn=0,n=0;uint8_t *z=romfs_read("Archive/FieldLight27.szs",&zn);
    assert(z);uint8_t *arc=yaz0_decompress_alloc(z,zn,&n);free(z);assert(arc);
    Sarc sarc;assert(!sarc_open(&sarc,arc,n));
    const SarcFile *f=sarc_find(&sarc,"World/MapActor/fld_o_2C.bch");
    assert(f&&dvr_house_story_asset(f->data,f->size));
    uint8_t *bad=malloc(f->size);assert(bad);memcpy(bad,f->data,f->size);
    bad[f->size-1]^=1;assert(!dvr_house_story_asset(bad,f->size));free(bad);
    BchFile b;assert(!bch_load(&b,f->data,f->size));
    const BchModel *m=NULL;
    for(int i=0;i<b.model_count;i++)if(!strcmp(b.models[i].name,"fld_o_2C"))m=b.models+i;
    assert(m&&m->mesh_count==DVR_HOUSE_SHAPES&&m->material_count==DVR_HOUSE_MATERIALS);
    assert(!strcmp(m->materials[18].name,"m_sp_rental"));
    assert(!strcmp(m->materials[18].texture_names[0],"sp_rental"));
    /* Use reversed list order to test first native material selection for
     * the shared node; mesh/node/material pairs come from the actual BCH. */
    for(unsigned i=0;i<DVR_HOUSE_SHAPES;i++){
        unsigned j=DVR_HOUSE_SHAPES-1-i;
        RF(owned.meshes[j],0,uint16_t)=m->meshes[j].material;
        RF(owned.meshes[j],4,uint16_t)=m->meshes[j].node;
        RSETP(owned.shapes[j],0x90,owned.meshes[j]);
        owned.list[i]=GPTR_OF(owned.shapes[j]);
    }
    bch_free(&b);sarc_close(&sarc);free(arc);
    RF(owned.model,0x5c,uint32_t)=DVR_HOUSE_SHAPES;
    RSETP(owned.model,0x64,owned.list);RSETP(owned.model,0x28,owned.mask);
    RSETP(owned.model,0x20,owned.holder);RSETP(owned.holder,0,owned.materials);
    memset(owned.mask,255,sizeof owned.mask);
    uint8_t initial[sizeof owned.mask];memcpy(initial,owned.mask,sizeof initial);
    for(unsigned i=0;i<DVR_HOUSE_MATERIALS;i++)RF(owned.materials[i],0,uint16_t)=1;
    uint32_t block=GPTR_OF(&owned),model=GPTR_OF(owned.model);
    assert(dvr_house_story_apply(block,sizeof owned,model,0)==2);assert_mask(initial,0);
    assert(!dvr_house_story_apply(block,sizeof owned,model,0));
    assert(dvr_house_story_apply(block,sizeof owned,model,1)==5);assert_mask(initial,1);
    assert(RF(owned.materials[18],0,uint16_t)==0x101);
    assert(RF(owned.materials[17],0,uint16_t)==0x101);
    RF(owned.materials[17],0,uint16_t)=1;
    assert(dvr_house_story_apply(block,sizeof owned,model,0)==5);assert_mask(initial,0);
    assert(RF(owned.materials[5],0,uint16_t)==0x101);
    assert(RF(owned.materials[17],0,uint16_t)==1);
    assert(dvr_house_story_apply(block,sizeof owned,model,-1)==3);assert_mask(initial,-1);
    /* Invalid selected descriptor: fail atomically, never touch the mask. */
    uint8_t snapshot[sizeof owned.mask];memcpy(snapshot,owned.mask,sizeof snapshot);
    RF(owned.meshes[1],0,uint16_t)=0;
    assert(dvr_house_story_apply(block,sizeof owned,model,1)==-1);
    assert(!memcmp(snapshot,owned.mask,sizeof snapshot));
    RF(owned.meshes[1],0,uint16_t)=18;
    assert(dvr_house_story_apply(block,sizeof owned,0,1)==-1);
    assert(dvr_house_story_apply(block,sizeof owned,model,2)==-1);
    /* Actual production live-event read and course guard. The native
     * null event manager is false; a non-null unmapped bank is unknown. */
    NtSlot slot={.area=26,.block=block,.model=model,.house_story=1};
    g_full_course=0;RSETP(data_0070B728,0,events);
    nt_refresh_house_story(&slot);assert_mask(initial,0);
    events[0x48+DVR_HOUSE_EVENT_BIT/8]|=1u<<(DVR_HOUSE_EVENT_BIT%8);
    nt_refresh_house_story(&slot);assert_mask(initial,1);
    g_full_course=1;memset(events,0,sizeof events);nt_refresh_house_story(&slot);assert_mask(initial,1);
    g_full_course=0;slot.house_story=0;nt_refresh_house_story(&slot);assert_mask(initial,1);
    slot.house_story=1;nt_refresh_house_story(&slot);assert_mask(initial,0);
    RF(data_0070B728,0,uint32_t)=1;nt_refresh_house_story(&slot);assert_mask(initial,-1);
    RF(data_0070B728,0,uint32_t)=0;nt_refresh_house_story(&slot);assert_mask(initial,0);
    puts("house terrain story: original asset, live predicate, native setter and negative controls passed");
    return 0;
}
