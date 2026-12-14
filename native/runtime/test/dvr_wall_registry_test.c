#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "../dvr_wall_registry.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
/* Exercise the actual pre-relocation entry against the stock owner layout,
 * using a private low-address fixture allocation (never game memory). */
static void native_entry_probe(const uint8_t *raw,size_t size,const uint32_t h[15]){
    uint8_t *buf=VirtualAlloc((void *)(uintptr_t)0x10000000,size,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
    uint8_t *owner=VirtualAlloc((void *)(uintptr_t)0x20000000,0x2000,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
    assert(buf&&owner&&(uintptr_t)buf<=UINT32_MAX&&(uintptr_t)owner<=UINT32_MAX-0x2000);
    memcpy(buf,raw,size);
    uint32_t *r=(uint32_t *)owner,*sec=(uint32_t *)(owner+0xe4),*out=(uint32_t *)(owner+0x1000);
    r[0x14/4]=(uint32_t)(uintptr_t)buf;r[0x18/4]=(uint32_t)size;r[0x1c/4]=(uint32_t)size;
    r[0xc4/4]=(uint32_t)(uintptr_t)out;
    for(unsigned i=0;i<6;i++)sec[i]=(uint32_t)(uintptr_t)buf+h[2+i];
    assert(!_putenv_s("ALBW_DVR_WALL_SOURCE","0"));assert(!dvr_wall_source_prepare(out,(uint32_t *)buf,sec));
    assert(!_putenv_s("ALBW_DVR_WALL_SOURCE","1"));r[0x18/4]--;
    assert(!dvr_wall_source_prepare(out,(uint32_t *)buf,sec));r[0x18/4]++;
    void *t=dvr_wall_source_prepare(out,(uint32_t *)buf,sec);assert(t);
    /* Simulate native relocation altering original bytes only after prepare. */
    buf[0x40]|=2;assert(dvr_wall_source_finish(t,1));
    DvrWallSourceId src;assert(dvr_wall_source_lookup((uint32_t)(uintptr_t)out,&src));
    dvr_wall_registry_forget((uint32_t)(uintptr_t)buf,size);assert(!dvr_wall_source_lookup((uint32_t)(uintptr_t)out,&src));
    assert(VirtualFree(owner,0,MEM_RELEASE));assert(VirtualFree(buf,0,MEM_RELEASE));
    assert(!_putenv_s("ALBW_DVR_WALL_SOURCE",""));
}
#endif

int main(int argc,char **argv){
    assert(argc==3);unsigned id=(unsigned)atoi(argv[1]);assert(id<2);
    const DvrWallAssetSpec *s=dvr_wall_assets+id;
    FILE *f=fopen(argv[2],"rb");assert(f);assert(!fseek(f,0,SEEK_END));
    long n=ftell(f);assert(n>0&&n<1024*1024);rewind(f);
    uint8_t *raw=malloc((size_t)n);assert(raw&&fread(raw,1,(size_t)n,f)==(size_t)n);fclose(f);
    uint32_t h[15];memcpy(h,raw,sizeof h);
#ifdef _WIN32
    native_entry_probe(raw,(size_t)n,h);
#endif
    const uint32_t base=0x10000000,owner=0x20000000,resfile=0x20001000;
    uint32_t sec[6];for(unsigned i=0;i<6;i++)sec[i]=base+h[2+i];
    sec[3]=0x30000000;sec[4]=0x31000000;
    assert(!dvr_wall_source_prepare_raw(owner,resfile,base,raw,(size_t)n-1,sec));
    raw[n-1]^=1;assert(!dvr_wall_source_prepare_raw(owner,resfile,base,raw,(size_t)n,sec));raw[n-1]^=1;
    uint32_t saved=sec[3];sec[3]=sec[0];assert(!dvr_wall_source_prepare_raw(owner,resfile,base,raw,(size_t)n,sec));sec[3]=saved;
    void *t=dvr_wall_source_prepare_raw(owner,resfile,base,raw,(size_t)n,sec);assert(t);
    DvrWallSourceId src;assert(!dvr_wall_source_lookup(resfile,&src));assert(!dvr_wall_source_finish(t,0));
    t=dvr_wall_source_prepare_raw(owner,resfile,base,raw,(size_t)n,sec);assert(t&&dvr_wall_source_finish(t,1));
    assert(dvr_wall_source_lookup(resfile,&src)&&src.spec_id==id);
    DvrWallSourceId by_model;assert(dvr_wall_source_lookup_model(src.model_resource,&by_model)&&by_model.generation==src.generation);
    assert(dvr_wall_source_shell_draw(src,src.model_resource,src.mesh_resource,src.material_resource));
    assert(!dvr_wall_source_shell_draw(src,src.model_resource,src.mesh_resource+0x38,src.material_resource));
    assert(!dvr_wall_source_shell_draw(src,src.model_resource,src.mesh_resource,src.material_resource+0x2c));
    DvrWallBindingId bind;
    assert(!dvr_wall_registry_attach(src,0x40000000,1,1,s->scene,s->member,s->placement,1,&bind));
    dvr_wall_registry_enable_lifetime();
    assert(!dvr_wall_registry_attach(src,0x40000000,1,1,s->scene,s->member,s->placement,1,&bind));
    const uint32_t archive=0x41000000,other_archive=0x42000000;
    const char *archive_path=id?"Archive/IndoorLight1.szs":"Archive/IndoorDark1.szs";
    const char *member_path=id?"World/MapActor/idr_Link.bch":"World/MapActor/idr_MilkUra.bch";
    const char *other_path=id?"World/MapActor/idr_MilkUra.bch":"World/MapActor/idr_Link.bch";
    DvrWallArchiveId provenance,first_archive;
#ifdef _WIN32
    assert(!_putenv_s("ALBW_DVR_WALL_SOURCE","1"));
#else
    assert(!setenv("ALBW_DVR_WALL_SOURCE","1",1));
#endif
    dvr_wall_archive_mount(archive,archive_path);
    /* A mount observed after source preparation cannot attest this source. */
    assert(!dvr_wall_source_observe_member(owner,archive,member_path));
    assert(!dvr_wall_source_archive(src,&provenance));
    t=dvr_wall_source_prepare_raw(owner,resfile,base,raw,(size_t)n,sec);assert(t&&dvr_wall_source_finish(t,1));
    assert(dvr_wall_source_lookup(resfile,&src));
    assert(!dvr_wall_source_observe_member(owner,other_archive,member_path));
    assert(!dvr_wall_source_observe_member(owner,archive,member_path));
    assert(!dvr_wall_source_archive(src,&provenance));
    t=dvr_wall_source_prepare_raw(owner,resfile,base,raw,(size_t)n,sec);assert(t&&dvr_wall_source_finish(t,1));
    assert(dvr_wall_source_lookup(resfile,&src));
    assert(!dvr_wall_source_observe_member(owner,archive,other_path));
    assert(!dvr_wall_source_observe_member(owner,archive,member_path));
    t=dvr_wall_source_prepare_raw(owner,resfile,base,raw,(size_t)n,sec);assert(t&&dvr_wall_source_finish(t,1));
    assert(dvr_wall_source_lookup(resfile,&src));
    assert(dvr_wall_source_observe_member(owner,archive,member_path));
    assert(dvr_wall_source_archive(src,&first_archive)&&first_archive.archive==archive&&first_archive.member==s->member);
    assert(!dvr_wall_registry_attach(src,0x40000000,1,1,s->scene,s->member,s->placement,0,&bind));
    assert(!dvr_wall_registry_attach(src,0x40000000,1,1,s->scene,s->member,s->placement+1,1,&bind));
    assert(dvr_wall_registry_attach(src,0x40000000,1,1,s->scene,s->member,s->placement,1,&bind));
    DvrWallBinding *copy=malloc(sizeof *copy);assert(copy&&dvr_wall_registry_copy(bind,copy));
    assert(copy->asset.triangles==(id?26:32)&&copy->asset.plane_count==(id?4:5));
    uint64_t offset;assert(dvr_wall_asset_resolve(copy->relocations,copy->relocation_count,src.epoch,src.generation,sec[3]+10,5,&offset)&&offset==h[5]+10);
    assert(!dvr_wall_asset_resolve(copy->relocations,copy->relocation_count,src.epoch,src.generation+1,sec[3]+10,5,&offset));
    DvrWallFrame snap;float world[12]={1,0,0,0,0,1,0,0,0,0,1,0};
    float views[2][12]={{1,0,0,.1f,0,1,0,-2,0,0,1,-4},{1,0,0,-.1f,0,1,0,-2,0,0,1,-4}};
    DvrWallSample sample={{0,1,-4},1};
    assert(dvr_wall_registry_frame(bind,1,1,world,views,&sample,1,1.f/60,dvr_wall_default_tuning(),&snap));
    assert(snap.valid&&snap.count==copy->asset.plane_count+1);
    DvrWallBindingId same;assert(dvr_wall_registry_attach(src,0x40000000,1,1,s->scene,s->member,s->placement,1,&same)&&same.generation==bind.generation);
    dvr_wall_registry_retire(0x40000000,2);assert(dvr_wall_registry_current(bind));
    dvr_wall_registry_retire(0x40000000,1);assert(!dvr_wall_registry_current(bind));
    assert(dvr_wall_registry_attach(src,0x40000000,2,1,s->scene,s->member,s->placement,1,&same)&&same.generation>bind.generation);
    dvr_wall_archive_mount(archive,archive_path);
    assert(!dvr_wall_registry_current(same)&&!dvr_wall_source_archive(src,&provenance));
    assert(!dvr_wall_source_observe_member(owner,archive,member_path));
    t=dvr_wall_source_prepare_raw(owner,resfile,base,raw,(size_t)n,sec);assert(t&&dvr_wall_source_finish(t,1));
    assert(dvr_wall_source_lookup(resfile,&src)&&dvr_wall_source_observe_member(owner,archive,member_path));
    assert(dvr_wall_source_archive(src,&provenance)&&provenance.generation>first_archive.generation);
    assert(dvr_wall_registry_attach(src,0x40000000,2,1,s->scene,s->member,s->placement,1,&same));
    dvr_wall_registry_forget(archive+0x50,1);
    assert(!dvr_wall_registry_current(same)&&!dvr_wall_source_archive(src,&provenance));
    assert(!dvr_wall_source_observe_member(owner,archive,member_path));
    dvr_wall_registry_forget(sec[3]+1,1);assert(!dvr_wall_registry_current(same));assert(!dvr_wall_source_lookup(resfile,&src));
    t=dvr_wall_source_prepare_raw(owner,resfile,base,raw,(size_t)n,sec);assert(t);dvr_wall_registry_restore();assert(!dvr_wall_source_finish(t,1));
    dvr_wall_archive_mount(archive,archive_path);
    t=dvr_wall_source_prepare_raw(owner,resfile,base,raw,(size_t)n,sec);assert(t&&dvr_wall_source_finish(t,1));assert(dvr_wall_source_lookup(resfile,&src));
    assert(dvr_wall_source_observe_member(owner,archive,member_path));
    assert(dvr_wall_registry_attach(src,0x40000000,3,2,s->scene,s->member,s->placement,1,&same));
    free(raw);assert(dvr_wall_registry_copy(same,copy));
    dvr_wall_registry_restore();assert(!dvr_wall_registry_current(same));
    assert(copy->asset.valid&&copy->asset.triangles==(id?26:32));free(copy);
    printf("registry %s: exact SHA-256, mapping, archive/member lineage, stale remount, source/placement separation, binocular snapshot, abort, retire, forget, restore PASS\n",s->scene);return 0;
}
