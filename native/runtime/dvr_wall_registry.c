#include "dvr_wall_registry.h"
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* SHA-256 of exact original bytes, not a hash of relocated pointers.
 * These two full header comparisons are only cheap candidate filters.
 */
static const uint32_t source_headers[2][15]={
    {0x00484342,0xa2e12121,0x44,0x3df4,0x4890,0x9300,0x13080,0x431c0,0x3db0,0xa9a,0x4a00,0x9dc3,0x3016d,0xbb0,0x16c},
    {0x00484342,0xa2e12121,0x44,0x3860,0x41d0,0x9380,0x12200,0x32b58,0x381c,0x963,0x51b0,0x8e47,0x20991,0xbf4,0x134}
};
static const size_t source_sizes[2]={277872,210764};
static uint32_t rr(uint32_t x,unsigned n){return (x>>n)|(x<<(32-n));}
static void sha_block(uint32_t h[8],const uint8_t b[64]){
    static const uint32_t k[64]={
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
    uint32_t w[64];
    for(unsigned i=0;i<16;i++)w[i]=(uint32_t)b[4*i]<<24|(uint32_t)b[4*i+1]<<16|(uint32_t)b[4*i+2]<<8|b[4*i+3];
    for(unsigned i=16;i<64;i++){
        uint32_t x=w[i-15],y=w[i-2];
        w[i]=w[i-16]+(rr(x,7)^rr(x,18)^(x>>3))+w[i-7]+(rr(y,17)^rr(y,19)^(y>>10));
    }
    uint32_t a=h[0],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],z=h[7],v=h[1];
    for(unsigned i=0;i<64;i++){
        uint32_t t=z+(rr(e,6)^rr(e,11)^rr(e,25))+((e&f)^(~e&g))+k[i]+w[i];
        uint32_t u=(rr(a,2)^rr(a,13)^rr(a,22))+((a&v)^(a&c)^(v&c));
        z=g;g=f;f=e;e=d+t;d=c;c=v;v=a;a=t+u;
    }
    h[0]+=a;h[1]+=v;h[2]+=c;h[3]+=d;h[4]+=e;h[5]+=f;h[6]+=g;h[7]+=z;
}
static void sha_hex(const uint8_t *p,size_t n,char out[65]){
    uint32_t h[8]={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    uint64_t bits=(uint64_t)n*8;
    while(n>=64){sha_block(h,p);p+=64;n-=64;}
    uint8_t b[64]={0};memcpy(b,p,n);b[n]=0x80;
    if(n>=56){sha_block(h,b);memset(b,0,sizeof b);}
    for(unsigned i=0;i<8;i++)b[63-i]=(uint8_t)(bits>>(8*i));
    sha_block(h,b);
    for(unsigned i=0;i<8;i++)snprintf(out+8*i,9,"%08" PRIx32,h[i]);
}
enum { SOURCE_CAP=8, SECTION_CAP=6 };
typedef struct {
    DvrWallSourceId id;
    DvrWallArchiveId archive;
    uint64_t begin_serial;
    int member_rejected;
    size_t size;
    unsigned nr;
    DvrWallRelocation rel[SECTION_CAP];
    DvrWallOwnedAsset asset;
    DvrWallBindingId binding;
    DvrWallFrameState frame;
} Entry;
/* This entire object is host-only, excluded from the game save map. */
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static Entry *entries[SOURCE_CAP];
typedef struct { uint32_t address; uint64_t generation; unsigned spec_id; } Archive;
static Archive archives[2];
static uint64_t epoch=1,serial;
static unsigned pending;
static int lifetime_ready;
static const char *archive_paths[2]={"Archive/IndoorDark1.szs","Archive/IndoorLight1.szs"};
static const char *member_paths[2]={"World/MapActor/idr_MilkUra.bch","World/MapActor/idr_Link.bch"};

static int overlap(uint64_t a,uint64_t n,uint64_t b,uint64_t m){
    return n&&m&&a<b+m&&b<a+n;
}
static int valid_range(uint64_t a,uint64_t n){return a&&a<UINT64_C(0x100000000)&&n&&n<=UINT64_C(0x100000000)-a;}
static int entry_overlap(const Entry *e,uint32_t address,size_t size){
    if(overlap(e->id.source,e->size,address,size)||overlap(e->id.resource,0x120,address,size)||
       overlap(e->id.resfile,0x34,address,size))return 1;
    for(unsigned i=0;i<e->nr;i++)if(overlap(e->rel[i].live,e->rel[i].size,address,size))return 1;
    return 0;
}
static void remove_entry(unsigned i){free(entries[i]);entries[i]=NULL;}
static void clear_binding(Entry *e){memset(&e->binding,0,sizeof e->binding);dvr_wall_frame_reset(&e->frame);}
static uint64_t next_serial(void){return serial==UINT64_MAX?0:++serial;}
static void clear_archive(unsigned i){
    Archive a=archives[i];
    if(!a.generation)return;
    for(unsigned j=0;j<SOURCE_CAP;j++)if(entries[j]&&
        entries[j]->archive.archive==a.address&&entries[j]->archive.generation==a.generation){
        memset(&entries[j]->archive,0,sizeof entries[j]->archive);
        clear_binding(entries[j]);
    }
    memset(&archives[i],0,sizeof archives[i]);
}
static int archive_current(const Entry *e){
    const Archive *a=archives+e->id.spec_id;
    return a->generation&&e->archive.generation==a->generation&&
        e->archive.archive==a->address&&e->archive.member==dvr_wall_assets[e->id.spec_id].member;
}
static uint32_t member_hash(const char *path){
    uint32_t h=0;
    for(;*path;path++)h=h*101u+(unsigned char)*path;
    return h;
}
static int same_source(DvrWallSourceId a,DvrWallSourceId b){
    return a.epoch==b.epoch&&a.generation==b.generation&&a.resource==b.resource&&
           a.resfile==b.resfile&&a.source==b.source&&a.spec_id==b.spec_id&&
           a.model_resource==b.model_resource&&a.mesh_resource==b.mesh_resource&&
           a.material_resource==b.material_resource;
}
static Entry *find_source(DvrWallSourceId id){
    for(unsigned i=0;i<SOURCE_CAP;i++)if(entries[i]&&same_source(entries[i]->id,id))return entries[i];
    return NULL;
}
static Entry *find_binding(DvrWallBindingId id){
    Entry *e=find_source(id.source);
    if(!lifetime_ready||!e||!archive_current(e)||!id.generation||e->binding.generation!=id.generation||
       e->binding.instance!=id.instance||e->binding.instance_generation!=id.instance_generation||
       e->binding.room_generation!=id.room_generation||!dvr_wall_same_key(e->binding.shell,id.shell))return NULL;
    return e;
}
static int candidate(const void *raw,size_t size){
    if(!raw||size<sizeof source_headers[0])return -1;
    for(unsigned i=0;i<2;i++)if(size==source_sizes[i]&&!memcmp(raw,source_headers[i],sizeof source_headers[i]))return (int)i;
    return -1;
}
static int read_word(const BchFile *f,uint64_t off,uint32_t *out){
    if(off>f->size||4>f->size-off)return 0;
    memcpy(out,f->data+off,4);return 1;
}
static int content_address(const uint32_t *h,uint32_t live,uint64_t off,size_t size,uint32_t *out){
    uint64_t end=(uint64_t)h[2]+h[8];
    if(off<h[2]||off>end||size>end-off)return 0;
    uint64_t address=(uint64_t)live+off-h[2];
    if(!valid_range(address,size))return 0;
    *out=(uint32_t)address;return 1;
}
static int canonical_addresses(Entry *e,const BchFile *f,const DvrWallAssetSpec *s,
        const uint32_t *h,uint32_t live){
    int model=-1;
    for(int i=0;i<f->model_count;i++)if(f->models[i].name&&!strcmp(f->models[i].name,s->model)){
        if(model>=0)return 0;
        model=i;
    }
    uint32_t tbl,mo,me,ma;
    if(model<0||!read_word(f,h[2],&tbl)||!read_word(f,(uint64_t)tbl+4*(unsigned)model,&mo)||
       !read_word(f,(uint64_t)mo+0x40,&me)||!read_word(f,(uint64_t)mo+0x34,&ma))return 0;
    return content_address(h,live,mo,0x98,&e->id.model_resource)&&
           content_address(h,live,(uint64_t)me+0x38*s->mesh,0x38,&e->id.mesh_resource)&&
           content_address(h,live,(uint64_t)ma+0x2c*s->material,0x2c,&e->id.material_resource);
}
/* The stock header may include aligned tail bytes overlapping the next
 * section when both are still in the original allocation. Coalesce only
 * identical affine source/live mappings, never competing address maps.
 * A draw still needs an exact immutable vertex/index payload comparison. */
static int add_relocation(Entry *e,DvrWallRelocation r){
    for(unsigned i=0;i<e->nr;){
        DvrWallRelocation a=e->rel[i];
        if(!overlap(a.live,a.size,r.live,r.size)){i++;continue;}
        if(a.live+r.source!=r.live+a.source)return 0;
        uint64_t end=a.live+a.size>r.live+r.size?a.live+a.size:r.live+r.size;
        if(a.live<r.live){r.live=a.live;r.source=a.source;}
        r.size=end-r.live;
        e->rel[i]=e->rel[--e->nr];i=0;
    }
    if(e->nr>=SECTION_CAP)return 0;
    e->rel[e->nr++]=r;return 1;
}
void *dvr_wall_source_prepare_raw(uint32_t resource,uint32_t resfile,uint32_t source,
    const void *raw,size_t size,const uint32_t sections[6]){
    int id=candidate(raw,size);
    if(id<0||!sections||!valid_range(source,size)||!valid_range(resource,0x120)||!valid_range(resfile,0x34))return NULL;
    const uint32_t *h=source_headers[id];
    /* The three non-GPU sections remain inside the verified source buffer. */
    if(sections[0]!=source+h[2]||sections[1]!=source+h[3]||sections[5]!=source+h[7])return NULL;
    for(unsigned i=0;i<6;i++){
        if(!valid_range(sections[i],h[8+i])||(uint64_t)h[2+i]+h[8+i]>size)return NULL;
        for(unsigned j=0;j<i;j++)if(overlap(sections[i],h[8+i],sections[j],h[8+j])&&
            (uint64_t)sections[i]+h[2+j]!=(uint64_t)sections[j]+h[2+i])return NULL;
    }
    pthread_mutex_lock(&lock);
    if(pending>=SOURCE_CAP||epoch==UINT64_MAX){pthread_mutex_unlock(&lock);return NULL;}
    pending++;uint64_t start_epoch=epoch,start_serial=serial;
    pthread_mutex_unlock(&lock);
    char hash[65];sha_hex(raw,size,hash);
    const DvrWallAssetSpec *spec=dvr_wall_assets+id;
    Entry *e=NULL;
    if(strcmp(hash,spec->sha256))goto fail;
    e=calloc(1,sizeof *e);if(!e)goto fail;
    BchFile file;
    if(bch_load(&file,raw,size)){bch_free(&file);goto fail;}
    e->id=(DvrWallSourceId){.epoch=start_epoch,.resource=resource,.resfile=resfile,.source=source,.spec_id=(unsigned)id};e->size=size;
    e->begin_serial=start_serial;
    int ok=dvr_wall_asset_decode(&e->asset,&file,spec->scene,spec->member,spec->placement,hash)&&
           canonical_addresses(e,&file,spec,h,sections[0]);
    bch_free(&file);if(!ok)goto fail;
    for(unsigned i=0;i<6;i++)if(!add_relocation(e,(DvrWallRelocation){start_epoch,0,h[2+i],sections[i],h[8+i]}))goto fail;
    return e;
fail:
    free(e);pthread_mutex_lock(&lock);pending--;pthread_mutex_unlock(&lock);return NULL;
}
void *dvr_wall_source_prepare(uint32_t *out,const uint32_t *hdr,const uint32_t *sec){
    const char *enabled=getenv("ALBW_DVR_WALL_SOURCE");
    if(!enabled||strcmp(enabled,"1")||!out||!hdr||!sec)return NULL;
    /* Both stock setup callers supply resource+0xe4 and resfile at +0xc4.
     * DirectResource data/size/bufsize are +0x14/+0x18/+0x1c. Check this
     * owner contract before reading any original body beyond the header.
     * This hook is invoked only after normal native header validation. */
    unsigned id=0;
    for(;id<2;id++)if(!memcmp(hdr,source_headers[id],sizeof source_headers[id]))break;
    if(id==2||(uintptr_t)sec<0xe4)return NULL;
    uintptr_t owner=(uintptr_t)sec-0xe4;
    if(owner>UINT32_MAX||(uintptr_t)hdr>UINT32_MAX||(uintptr_t)out>UINT32_MAX)return NULL;
    const uint32_t *r=(const uint32_t *)owner;
    if(r[0xc4/4]!=(uint32_t)(uintptr_t)out||r[0x14/4]!=(uint32_t)(uintptr_t)hdr||
       r[0x18/4]!=source_sizes[id]||r[0x1c/4]<r[0x18/4]){
        fprintf(stderr,"DVR_WALL_SOURCE candidate=%s reject=owner_extent\n",dvr_wall_assets[id].scene);return NULL;
    }
    void *ticket=dvr_wall_source_prepare_raw((uint32_t)owner,(uint32_t)(uintptr_t)out,
        (uint32_t)(uintptr_t)hdr,hdr,r[0x18/4],sec);
    if(!ticket)fprintf(stderr,"DVR_WALL_SOURCE candidate=%s reject=digest_decode_or_ranges\n",dvr_wall_assets[id].scene);
    return ticket;
}
int dvr_wall_source_finish(void *ticket,int success){
    Entry *e=ticket;if(!e)return 0;
    pthread_mutex_lock(&lock);pending--;
    if(!success||e->id.epoch!=epoch)goto reject;
    /* Native registration may have just invalidated a previous allocation.
     * Never keep two source entries for overlapping owned ranges. */
    for(unsigned i=0;i<SOURCE_CAP;i++)if(entries[i]){
        int hit=entry_overlap(entries[i],e->id.source,e->size)||entry_overlap(entries[i],e->id.resource,0x120)||entry_overlap(entries[i],e->id.resfile,0x34);
        for(unsigned j=0;j<e->nr&&!hit;j++)hit=entry_overlap(entries[i],(uint32_t)e->rel[j].live,(size_t)e->rel[j].size);
        if(hit)remove_entry(i);
    }
    unsigned i=0;while(i<SOURCE_CAP&&entries[i])i++;
    if(i==SOURCE_CAP||!(e->id.generation=next_serial()))goto reject;
    for(unsigned j=0;j<e->nr;j++)e->rel[j].generation=e->id.generation;
    entries[i]=e;
    const DvrWallAssetSpec *s=dvr_wall_assets+e->id.spec_id;
    fprintf(stderr,"DVR_WALL_SOURCE verified=1 attached=0 candidate=%s member=%08" PRIx32 " placement=%" PRIu32 " sha256=%s resource=%08" PRIx32 " resfile=%08" PRIx32 " model=%08" PRIx32 " mesh=%08" PRIx32 " material=%08" PRIx32 " bytes=%zu epoch=%" PRIu64 " generation=%" PRIu64 " planes=%u triangles=%u\n",
        s->scene,s->member,s->placement,s->sha256,e->id.resource,e->id.resfile,e->id.model_resource,e->id.mesh_resource,e->id.material_resource,e->size,epoch,e->id.generation,e->asset.plane_count,e->asset.triangles);
    pthread_mutex_unlock(&lock);return 1;
reject:
    pthread_mutex_unlock(&lock);free(e);return 0;
}
int dvr_wall_source_lookup(uint32_t resfile,DvrWallSourceId *out){
    if(!out)return 0;
    memset(out,0,sizeof *out);pthread_mutex_lock(&lock);
    for(unsigned i=0;i<SOURCE_CAP;i++)if(entries[i]&&entries[i]->id.resfile==resfile){*out=entries[i]->id;break;}
    pthread_mutex_unlock(&lock);return out->generation!=0;
}
int dvr_wall_source_lookup_model(uint32_t model,DvrWallSourceId *out){
    if(!out)return 0;
    memset(out,0,sizeof *out);pthread_mutex_lock(&lock);
    for(unsigned i=0;i<SOURCE_CAP;i++)if(entries[i]&&entries[i]->id.model_resource==model){*out=entries[i]->id;break;}
    pthread_mutex_unlock(&lock);return out->generation!=0;
}
int dvr_wall_source_shell_draw(DvrWallSourceId id,uint32_t model,uint32_t mesh,uint32_t material){
    pthread_mutex_lock(&lock);Entry *e=find_source(id);
    int ok=e&&model==e->id.model_resource&&mesh==e->id.mesh_resource&&material==e->id.material_resource;
    pthread_mutex_unlock(&lock);return ok;
}
void dvr_wall_archive_mount(uint32_t archive,const char *path){
    const char *enabled=getenv("ALBW_DVR_WALL_SOURCE");
    if(!enabled||strcmp(enabled,"1")||!archive||!path)return;
    pthread_mutex_lock(&lock);
    unsigned id=2;
    for(unsigned i=0;i<2;i++){
        if(!strcmp(path,archive_paths[i]))id=i;
        if(archives[i].address==archive)clear_archive(i);
    }
    if(id<2&&valid_range(archive,0x134)){
        clear_archive(id);
        uint64_t g=next_serial();
        if(g)archives[id]=(Archive){archive,g,id};
        fprintf(stderr,"DVR_WALL_ARCHIVE observed=%d path=%s archive=%08" PRIx32 " generation=%" PRIu64 "\n",
                g!=0,path,archive,g);
    }
    pthread_mutex_unlock(&lock);
}
int dvr_wall_source_observe_member(uint32_t resource,uint32_t archive,const char *path){
    if(!resource||!archive||!path)return 0;
    const char *enabled=getenv("ALBW_DVR_WALL_SOURCE");
    if(!enabled||strcmp(enabled,"1"))return 0;
    pthread_mutex_lock(&lock);int ok=0;
    for(unsigned i=0;i<SOURCE_CAP;i++){
        Entry *e=entries[i];if(!e||e->id.resource!=resource)continue;
        unsigned id=e->id.spec_id;Archive a=archives[id];
        /* A remount after prepare cannot attest an older source. Likewise
         * a conflicting successful load cannot be turned into a proof by
         * a later assertion about the same source generation. */
        if(e->member_rejected)break;
        if(!a.generation||a.generation>e->begin_serial||a.address!=archive||
           strcmp(path,member_paths[id])||member_hash(path)!=dvr_wall_assets[id].member){
            e->member_rejected=1;
            memset(&e->archive,0,sizeof e->archive);clear_binding(e);break;
        }
        e->archive=(DvrWallArchiveId){archive,member_hash(path),a.generation};
        fprintf(stderr,"DVR_WALL_MEMBER verified=1 resource=%08" PRIx32 " archive=%08" PRIx32 " archive_generation=%" PRIu64 " source_generation=%" PRIu64 " member=%08" PRIx32 " path=%s\n",
                resource,archive,a.generation,e->id.generation,e->archive.member,path);
        ok=1;break;
    }
    pthread_mutex_unlock(&lock);return ok;
}
int dvr_wall_source_archive(DvrWallSourceId source,DvrWallArchiveId *out){
    if(!out)return 0;
    memset(out,0,sizeof *out);pthread_mutex_lock(&lock);Entry *e=find_source(source);
    int ok=e&&archive_current(e);if(ok)*out=e->archive;
    pthread_mutex_unlock(&lock);return ok;
}
void dvr_wall_registry_forget(uint32_t address,size_t size){
    if(!valid_range(address,size))return;
    pthread_mutex_lock(&lock);
    for(unsigned i=0;i<2;i++)if(archives[i].generation&&overlap(archives[i].address,0x134,address,size))clear_archive(i);
    for(unsigned i=0;i<SOURCE_CAP;i++)if(entries[i]){
        Entry *e=entries[i];
        if(entry_overlap(e,address,size))remove_entry(i);
        else if(e->binding.instance&&overlap(e->binding.instance,1,address,size))clear_binding(e);
    }
    pthread_mutex_unlock(&lock);
}
void dvr_wall_registry_retire(uint32_t instance,uint64_t instance_generation){
    pthread_mutex_lock(&lock);
    for(unsigned i=0;i<SOURCE_CAP;i++)if(entries[i]&&entries[i]->binding.instance==instance&&entries[i]->binding.instance_generation==instance_generation)clear_binding(entries[i]);
    pthread_mutex_unlock(&lock);
}
void dvr_wall_registry_restore(void){
    pthread_mutex_lock(&lock);
    for(unsigned i=0;i<SOURCE_CAP;i++)remove_entry(i);
    memset(archives,0,sizeof archives);
    if(epoch<UINT64_MAX)epoch++;
    pthread_mutex_unlock(&lock);
}
void dvr_wall_registry_enable_lifetime(void){pthread_mutex_lock(&lock);lifetime_ready=1;pthread_mutex_unlock(&lock);}
int dvr_wall_registry_attach(DvrWallSourceId source,uint32_t instance,uint64_t ig,uint64_t rg,
    const char *scene,uint32_t member,uint32_t placement,int verified,DvrWallBindingId *out){
    if(!out)return 0;
    memset(out,0,sizeof *out);pthread_mutex_lock(&lock);
    Entry *e=find_source(source);
    if(!lifetime_ready||!e||!archive_current(e)||!instance||!ig||!rg||!scene||!verified)goto reject;
    const DvrWallAssetSpec *s=dvr_wall_assets+e->id.spec_id;
    if(strcmp(scene,s->scene)||member!=s->member||placement!=s->placement)goto reject;
    if(e->binding.generation&&e->binding.instance==instance&&e->binding.instance_generation==ig&&e->binding.room_generation==rg){*out=e->binding;goto done;}
    clear_binding(e);
    uint64_t generation=next_serial();if(!generation)goto reject;
    e->binding=(DvrWallBindingId){source,generation,ig,rg,instance,
        {generation,s->member,placement,(uint16_t)s->mesh,(uint16_t)s->node,(uint16_t)s->material,0}};
    *out=e->binding;
done:
    pthread_mutex_unlock(&lock);return 1;
reject:
    pthread_mutex_unlock(&lock);return 0;
}
int dvr_wall_registry_copy(DvrWallBindingId id,DvrWallBinding *out){
    if(!out)return 0;
    pthread_mutex_lock(&lock);Entry *e=find_binding(id);
    if(e){out->id=e->binding;out->asset=e->asset;out->relocation_count=e->nr;memcpy(out->relocations,e->rel,e->nr*sizeof *e->rel);}
    int ok=e!=NULL;pthread_mutex_unlock(&lock);return ok;
}
int dvr_wall_registry_current(DvrWallBindingId id){
    pthread_mutex_lock(&lock);int ok=find_binding(id)!=NULL;pthread_mutex_unlock(&lock);return ok;
}
int dvr_wall_registry_frame(DvrWallBindingId id,uint64_t frame,int verified,const float world[12],
    const float view[2][12],const DvrWallSample *samples,size_t count,float dt,DvrWallTuning tune,DvrWallFrame *out){
    if(!out)return 0;
    memset(out,0,sizeof *out);pthread_mutex_lock(&lock);Entry *e=find_binding(id);int ok=0;
    if(e){
        DvrWallLocalPlane planes[DVR_WALL_MAX_PLANES];DvrWallSourceRange ranges[DVR_WALL_MAX_SOURCE_RANGES];
        if(dvr_wall_asset_describe(&e->asset,planes,ranges))ok=dvr_wall_frame_prepare(&e->frame,out,epoch,frame,id.shell,verified,world,view,planes,e->asset.plane_count,samples,count,dt,tune);
    }
    pthread_mutex_unlock(&lock);return ok;
}
