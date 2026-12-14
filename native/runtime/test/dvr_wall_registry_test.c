#include "../dvr_wall_registry.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc,char **argv){
    assert(argc==3);unsigned id=(unsigned)atoi(argv[1]);assert(id<2);
    const DvrWallAssetSpec *s=dvr_wall_assets+id;
    FILE *f=fopen(argv[2],"rb");assert(f);assert(!fseek(f,0,SEEK_END));
    long n=ftell(f);assert(n>0&&n<1024*1024);rewind(f);
    uint8_t *raw=malloc((size_t)n);assert(raw&&fread(raw,1,(size_t)n,f)==(size_t)n);fclose(f);
    uint32_t h[15];memcpy(h,raw,sizeof h);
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
    dvr_wall_registry_forget(sec[3]+1,1);assert(!dvr_wall_registry_current(same));assert(!dvr_wall_source_lookup(resfile,&src));
    t=dvr_wall_source_prepare_raw(owner,resfile,base,raw,(size_t)n,sec);assert(t);dvr_wall_registry_restore();assert(!dvr_wall_source_finish(t,1));
    t=dvr_wall_source_prepare_raw(owner,resfile,base,raw,(size_t)n,sec);assert(t&&dvr_wall_source_finish(t,1));assert(dvr_wall_source_lookup(resfile,&src));
    assert(dvr_wall_registry_attach(src,0x40000000,3,2,s->scene,s->member,s->placement,1,&same));
    free(raw);assert(dvr_wall_registry_copy(same,copy));
    dvr_wall_registry_restore();assert(!dvr_wall_registry_current(same));
    assert(copy->asset.valid&&copy->asset.triangles==(id?26:32));free(copy);
    printf("registry %s: exact SHA-256, mapping, source/placement separation, binocular snapshot, abort, retire, forget, restore PASS\n",s->scene);return 0;
}
