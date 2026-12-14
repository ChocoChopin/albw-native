#include "../dvr_wall_asset.h"
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc,char **argv){
    if(argc!=3)return 2;
    unsigned id=(unsigned)atoi(argv[1]);
    assert(id<sizeof dvr_wall_assets/sizeof *dvr_wall_assets);
    const DvrWallAssetSpec *s=dvr_wall_assets+id;
    FILE *fp=fopen(argv[2],"rb");assert(fp);
    assert(!fseek(fp,0,SEEK_END));
    long len=ftell(fp);assert(len>0&&len<32*1024*1024);
    rewind(fp);uint8_t *raw=malloc((size_t)len);assert(raw);
    assert(fread(raw,1,(size_t)len,fp)==(size_t)len);fclose(fp);
    BchFile file;
    if(bch_load(&file,raw,(size_t)len)){
        fprintf(stderr,"BCH decode failed: %s\n",file.error);bch_free(&file);free(raw);return 3;
    }
    DvrWallOwnedAsset *a=calloc(1,sizeof *a),*copy=calloc(1,sizeof *copy);
    assert(a&&copy);
    /* Python driver verifies the raw digest before invoking this probe. */
    assert(!dvr_wall_asset_decode(a,&file,s->scene,s->member,s->placement+1,s->sha256));
    assert(!dvr_wall_asset_decode(a,&file,s->scene,s->member,s->placement,"bad digest"));
    assert(dvr_wall_asset_decode(a,&file,s->scene,s->member,s->placement,s->sha256));
    *copy=*a;free(a);bch_free(&file);free(raw);
    assert(dvr_wall_asset_vertex_match(copy,copy->vertex_offset,copy->source_vertices,copy->vertex_bytes,
        copy->stride,copy->position.type,copy->position.components,copy->position.offset,
        copy->position.scale,copy->position_offset));
    uint8_t *changed=malloc((size_t)copy->vertex_bytes);assert(changed);
    memcpy(changed,copy->source_vertices,(size_t)copy->vertex_bytes);changed[0]^=1;
    assert(!dvr_wall_asset_vertex_match(copy,copy->vertex_offset,changed,copy->vertex_bytes,
        copy->stride,copy->position.type,copy->position.components,copy->position.offset,
        copy->position.scale,copy->position_offset));
    assert(!dvr_wall_asset_vertex_match(copy,copy->vertex_offset,copy->source_vertices,copy->vertex_bytes,
        copy->stride+1,copy->position.type,copy->position.components,copy->position.offset,
        copy->position.scale,copy->position_offset));
    free(changed);
    DvrWallRelocation relocation[]={{1,7,copy->vertex_offset,0x40000000,copy->vertex_bytes},
        {1,7,copy->range[0].offset,0x50000000,copy->range[0].count*copy->range[0].width}};
    uint64_t offset;
    assert(dvr_wall_asset_resolve(relocation,2,1,7,0x40000000,copy->vertex_bytes,&offset)&&offset==copy->vertex_offset);
    assert(dvr_wall_asset_resolve(relocation,2,1,7,0x50000000,copy->range[0].count*copy->range[0].width,&offset)&&offset==copy->range[0].offset);
    assert(!dvr_wall_asset_resolve(relocation,2,1,8,0x40000000,copy->vertex_bytes,&offset));
    assert(!dvr_wall_asset_resolve(relocation,2,1,7,0x40000001,copy->vertex_bytes,&offset));
    relocation[1].live=relocation[0].live;
    assert(!dvr_wall_asset_resolve(relocation,2,1,7,0x40000000,1,&offset));
    DvrWallLocalPlane planes[DVR_WALL_MAX_PLANES];
    DvrWallSourceRange ranges[DVR_WALL_MAX_SOURCE_RANGES];
    assert(dvr_wall_asset_describe(copy,planes,ranges));
    /* End-to-end original shell: actual C decoder -> owned source ->
     * both optical affine views -> immutable fade -> exact index plan.
     * Controlled geometry probes, not runtime screenshots. */
    DvrWallKey key={7,s->member,s->placement,(uint16_t)s->mesh,(uint16_t)s->node,(uint16_t)s->material,0};
    const float world[12]={1,0,0,0,0,1,0,0,0,0,1,0};
    float view[2][12]={{1,0,0,-5.4f,0,1,0,-1,0,0,1,-4},
                      {1,0,0,-5.5f,0,1,0,-1,0,0,1,-4}};
    DvrWallSample sample={{5.5f,1,-6},1};
    DvrWallFrameState state={0};DvrWallFrame frame;
    DvrWallTuning tuning=dvr_wall_default_tuning();
    for(unsigned f=1;f<=12;f++)
        assert(dvr_wall_frame_prepare(&state,&frame,1,f,key,1,world,view,planes,copy->plane_count,
                                      &sample,1,1.f/60,tuning));
    unsigned front_plane=copy->plane_count-1;
    for(unsigned p=0;p<copy->plane_count;p++)
        assert(fabsf(frame.alpha[p]-(p==front_plane?tuning.shell_min:1.f))<.0001f);
    for(unsigned i=0;i<copy->range_count;i++){
        DvrWallSourceRange r=ranges[i];DvrWallIndexPlan plan;
        assert(dvr_wall_frame_draw(&plan,&frame,1,12,key,DVR_WALL_SHELL,1,ranges,
               copy->range_count,r.offset,r.bytes,r.byte_count,r.count,r.width,1,1,
               copy->triangles,copy->source_plane)==DVR_WALL_PLAN_SPLIT);
        unsigned seen[DVR_WALL_MAX_TRIANGLES]={0};
        for(unsigned j=0;j<plan.count;j++){
            DvrWallIndexSpan span=plan.spans[j];
            assert(span.first%3==0&&span.count%3==0&&span.first+span.count<=r.count);
            for(unsigned k=span.first/3;k<(span.first+span.count)/3;k++){
                unsigned source=r.first_triangle+k;seen[k]++;
                assert(span.plane==copy->source_plane[source]);
                assert(fabsf(span.opacity-frame.alpha[span.plane])<.0001f);
                assert((j<plan.opaque_count)==(span.plane!=front_plane));
            }
        }
        for(unsigned k=0;k<r.count/3;k++)assert(seen[k]==1);
    }
    /* The actual front doorway should leave the complete shell native. */
    dvr_wall_frame_reset(&state);view[0][3]=.1f;view[1][3]=-.1f;sample.point.x=0;
    assert(dvr_wall_frame_prepare(&state,&frame,2,1,key,1,world,view,planes,copy->plane_count,
                                  &sample,1,1.f/60,tuning));
    for(unsigned p=0;p<copy->plane_count;p++)assert(frame.alpha[p]==1.f);
    printf("asset %s %u %u %u %u %" PRIu64 " %" PRIu64 " %016" PRIx64 "\n",
           s->model,copy->triangles,copy->plane_count,copy->range_count,copy->stride,
           copy->vertex_offset,copy->vertex_bytes,copy->vertex_fingerprint);
    for(unsigned i=0;i<copy->range_count;i++){
        DvrWallSourceRange r=ranges[i];
        printf("range %" PRIu64 " %u %u %u %016" PRIx64 "\n",r.offset,r.count,r.width,
               r.first_triangle,dvr_wall_index_fingerprint(r.bytes,r.byte_count));
    }
    printf("map");
    for(unsigned i=0;i<copy->triangles;i++)printf(" %u",copy->source_plane[i]);
    puts("");
    for(unsigned i=0;i<copy->plane_count;i++)for(size_t j=0;j<planes[i].count;j++){
        printf("tri %u",i);
        for(unsigned k=0;k<3;k++){
            DvrWallVec v=planes[i].tri[j].v[k];printf(" %.9g %.9g %.9g",v.x,v.y,v.z);
        }
        puts("");
    }
    free(copy);return 0;
}
