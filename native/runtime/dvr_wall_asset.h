/* Convert the existing host BCH decoder's original, unrelocated asset into
 * bounded owned wall geometry and source index provenance. No GL state,
 * guest pointers or raw ROM geometry are persisted in source control.
 * Caller must establish the full source SHA-256 and authored room/placement
 * BEFORE selecting this exact fixture specification. A model name is not
 * an admission policy, and this does not admit a live instance.
 */
#ifndef DVR_WALL_ASSET_H
#define DVR_WALL_ASSET_H
#include "dvr_wall_frame.h"
#include "../assets/bch.h"

typedef struct {
    unsigned axis;
    float coordinate;
    int facing;
    unsigned triangles;
} DvrWallPlaneSpec;
typedef struct {
    const char *scene,*model,*material_name,*sha256;
    uint32_t member,placement;
    unsigned mesh,node,material,plane_count;
    DvrWallPlaneSpec planes[5];
} DvrWallAssetSpec;
static const DvrWallAssetSpec dvr_wall_assets[]={
    {"IndoorDark1","idr_MilkUra","m_wallUra",
     "c71fb914427486f4aa29907be56310be4625d28de8e3ef2063c165fea82acd48",
     0xfd1a6347,3,6,22,18,5,
     {{0,-6.75f,1,2},{0,-6.f,1,6},{0,6.f,-1,8},{2,-16.25f,1,8},{2,-2.f,-1,8}}},
    {"IndoorLight1","idr_Link","m_wall",
     "a13cde4fd38637de25b27c6725619aa4dc39fa973c7b27132da18ac49ecc2f66",
     0x3026b53c,1,5,18,18,4,
     {{0,-6.f,1,2},{0,6.f,-1,2},{2,-10.f,1,2},{2,-2.f,-1,20}}}
};
typedef struct {
    uint64_t offset;
    unsigned count,width,first_triangle,storage_offset;
} DvrWallOwnedRange;
typedef struct {
    unsigned first,count;
    DvrWallVec inward;
    float offset;
} DvrWallOwnedPlane;
enum { DVR_WALL_MAX_VERTEX_BYTES=65536 };
typedef struct {
    unsigned spec_id,range_count,plane_count,triangles,bytes;
    uint64_t vertex_offset,vertex_bytes;
    unsigned stride,vertex_count;
    uint64_t vertex_fingerprint;
    BchAttrib position;
    float position_offset[4];
    DvrWallOwnedRange range[DVR_WALL_MAX_SOURCE_RANGES];
    DvrWallOwnedPlane plane[DVR_WALL_MAX_PLANES];
    uint8_t source_plane[DVR_WALL_MAX_TRIANGLES];
    uint8_t source_indices[DVR_WALL_MAX_TRIANGLES*6];
    uint8_t source_vertices[DVR_WALL_MAX_VERTEX_BYTES];
    DvrWallTri geometry[DVR_WALL_MAX_TRIANGLES]; /* grouped by audited plane */
    int valid;
} DvrWallOwnedAsset;

static inline int dvr_wall_asset_bounds(const BchFile *file,const uint8_t *p,size_t n,uint64_t *offset){
    if(!file||!file->data||!p||!offset)return 0;
    uintptr_t base=(uintptr_t)file->data,at=(uintptr_t)p;
    if(at<base||at-base>file->size||n>file->size-(at-base))return 0;
    *offset=at-base;return 1;
}
static inline float dvr_wall_axis(DvrWallVec v,unsigned axis){return axis==0?v.x:axis==1?v.y:v.z;}
static inline DvrWallVec dvr_wall_spec_normal(DvrWallPlaneSpec p){
    return (DvrWallVec){p.axis==0?p.facing:0,0,p.axis==2?p.facing:0};
}
static inline int dvr_wall_spec_triangle(DvrWallPlaneSpec p,const DvrWallTri *t){
    if(p.axis!=0&&p.axis!=2)return 0;
    for(unsigned j=0;j<3;j++)
        if(!dvr_wall_vec_valid(t->v[j])||fabsf(dvr_wall_axis(t->v[j],p.axis)-p.coordinate)>.015f)return 0;
    DvrWallVec n=dvr_wall_cross(dvr_wall_sub(t->v[1],t->v[0]),dvr_wall_sub(t->v[2],t->v[0]));
    return dvr_wall_dot(n,dvr_wall_spec_normal(p))>1e-6;
}

/* Validate exactly two fixture shells, independently of their filenames.
 * Hash is an externally established digest of the actual original source,
 * not a caller's assertion that live relocated bytes look similar. */
static inline int dvr_wall_asset_decode(DvrWallOwnedAsset *out,const BchFile *f,
        const char *scene,uint32_t member,uint32_t placement,const char *sha256){
    if(!out)return 0;
    memset(out,0,sizeof(*out));
    if(!f||f->version!=0x21||!scene||!sha256)return 0;
    unsigned id=0;
    for(;id<sizeof dvr_wall_assets/sizeof(*dvr_wall_assets);id++){
        const DvrWallAssetSpec *s=dvr_wall_assets+id;
        if(member==s->member&&placement==s->placement&&!strcmp(scene,s->scene)&&!strcmp(sha256,s->sha256))break;
    }
    if(id==sizeof dvr_wall_assets/sizeof(*dvr_wall_assets))return 0;
    const DvrWallAssetSpec *s=dvr_wall_assets+id;
    const BchModel *model=NULL;
    for(int i=0;i<f->model_count;i++)if(f->models[i].name&&!strcmp(f->models[i].name,s->model)){
        if(model)return 0;
        model=f->models+i;
    }
    static const float identity[12]={1,0,0,0,0,1,0,0,0,0,1,0};
    if(!model||model->bone_count||memcmp(model->world,identity,sizeof identity)||
       s->mesh>=(unsigned)model->mesh_count||s->material>=(unsigned)model->material_count)return 0;
    const BchMesh *m=model->meshes+s->mesh;
    const BchMaterial *mat=model->materials+s->material;
    const BchAttrib *a=bch_mesh_attr(m,BCH_ATTR_POSITION);
    if(m->material!=s->material||m->node!=s->node||m->layer!=0||
       !mat->name||strcmp(mat->name,s->material_name)||
       m->buffer_count!=1||!m->vertices||!m->stride||!m->vertex_count||!a||a->fixed||
       a->components<3||a->components>4||a->type>BCH_TYPE_F32||
       !m->submeshes||m->submesh_count<=0||m->submesh_count>DVR_WALL_MAX_SOURCE_RANGES)return 0;
    unsigned size=a->type==BCH_TYPE_F32?4:a->type==BCH_TYPE_S16?2:1;
    if((unsigned)a->offset+size*a->components>m->stride||
       m->vertex_count>SIZE_MAX/m->stride)return 0;
    size_t vbytes=(size_t)m->vertex_count*m->stride;
    uint64_t voff;
    if(vbytes>DVR_WALL_MAX_VERTEX_BYTES||!dvr_wall_asset_bounds(f,m->vertices,vbytes,&voff))return 0;
    DvrWallTri temp[DVR_WALL_MAX_TRIANGLES];
    unsigned counts[DVR_WALL_MAX_PLANES]={0},nt=0,nb=0;
    for(int r=0;r<m->submesh_count;r++){
        const BchSubMesh *sub=m->submeshes+r;
        if(sub->skinning||sub->primitive||sub->index_16bit>1||
           !sub->index_count||sub->index_count%3||
           sub->index_count/3>DVR_WALL_MAX_TRIANGLES-nt)goto reject;
        unsigned width=1u<<sub->index_16bit,bytes=sub->index_count*width;
        uint64_t offset;
        if(bytes>sizeof out->source_indices-nb||!dvr_wall_asset_bounds(f,sub->indices,bytes,&offset))goto reject;
        for(int j=0;j<r;j++){
            DvrWallOwnedRange q=out->range[j];
            if(offset<q.offset+(uint64_t)q.count*q.width&&q.offset<offset+bytes)goto reject;
        }
        out->range[r]=(DvrWallOwnedRange){offset,sub->index_count,width,nt,nb};
        memcpy(out->source_indices+nb,sub->indices,bytes);nb+=bytes;
        for(unsigned k=0;k<sub->index_count;k+=3){
            DvrWallTri *tri=temp+nt;
            for(unsigned j=0;j<3;j++){
                const uint8_t *p=sub->indices+(size_t)(k+j)*width;
                unsigned index=p[0]|(width==2?(unsigned)p[1]<<8:0);
                if(index>=m->vertex_count)goto reject;
                float v[4];bch_vertex_attr(m,a,index,v);
                tri->v[j]=(DvrWallVec){v[0]+m->position_offset[0],v[1]+m->position_offset[1],
                                      v[2]+m->position_offset[2]};
            }
            int plane=-1;
            for(unsigned j=0;j<s->plane_count;j++)if(dvr_wall_spec_triangle(s->planes[j],tri)){
                if(plane>=0)goto reject;
                plane=(int)j;
            }
            if(plane<0)goto reject;
            out->source_plane[nt++]=(uint8_t)plane;counts[plane]++;
        }
    }
    unsigned first=0;
    for(unsigned p=0;p<s->plane_count;p++){
        DvrWallPlaneSpec sp=s->planes[p];
        if(counts[p]!=sp.triangles)goto reject;
        out->plane[p]=(DvrWallOwnedPlane){first,counts[p],dvr_wall_spec_normal(sp),sp.coordinate*sp.facing};
        for(unsigned i=0;i<nt;i++)if(out->source_plane[i]==p)out->geometry[first++]=temp[i];
    }
    if(first!=nt)goto reject;
    out->spec_id=id;out->range_count=(unsigned)m->submesh_count;out->plane_count=s->plane_count;
    out->triangles=nt;out->bytes=nb;out->vertex_offset=voff;out->vertex_bytes=vbytes;
    out->vertex_count=m->vertex_count;out->stride=m->stride;
    out->vertex_fingerprint=dvr_wall_index_fingerprint(m->vertices,vbytes);
    out->position=*a;memcpy(out->position_offset,m->position_offset,sizeof out->position_offset);
    memcpy(out->source_vertices,m->vertices,vbytes);
    out->valid=1;return 1;
reject:
    memset(out,0,sizeof(*out));return 0;
}

/* Live draw adapter may use the immutable geometry only when the original
 * resource's actual resolved vertex bytes and position decode agree. A
 * fingerprint is a fast rejection, NOT the final identity check. */
static inline int dvr_wall_asset_vertex_match(const DvrWallOwnedAsset *a,
        uint64_t offset,const uint8_t *bytes,size_t n,unsigned stride,
        unsigned type,unsigned components,unsigned attribute_offset,float scale,
        const float position_offset[4]){
    if(!a||!a->valid||!bytes||!position_offset||offset!=a->vertex_offset||
       n!=a->vertex_bytes||n>DVR_WALL_MAX_VERTEX_BYTES||stride!=a->stride||
       type!=a->position.type||components!=a->position.components||
       attribute_offset!=a->position.offset||scale!=a->position.scale||
       memcmp(position_offset,a->position_offset,sizeof a->position_offset))return 0;
    return dvr_wall_index_fingerprint(bytes,n)==a->vertex_fingerprint&&
           memcmp(bytes,a->source_vertices,n)==0;
}

/* A verified registration supplies the actual mapping of original BCH
 * section offsets to live memory/VRAM addresses. The live draw address
 * must resolve inside exactly one current-generation registered segment.
 * Never derive this relation from a raw command word or coincident bytes. */
typedef struct {
    uint64_t epoch,generation,source,live,size;
} DvrWallRelocation;
static inline int dvr_wall_asset_resolve(const DvrWallRelocation *segments,unsigned count,
        uint64_t epoch,uint64_t generation,uint64_t live,size_t bytes,uint64_t *offset){
    if(!segments||!count||count>DVR_WALL_MAX_SOURCE_RANGES||!epoch||!generation||
       !bytes||live>UINT64_MAX-bytes||!offset)return 0;
    const DvrWallRelocation *match=NULL;
    for(unsigned i=0;i<count;i++){
        const DvrWallRelocation *r=segments+i;
        if(r->epoch!=epoch||r->generation!=generation||!r->size||
           r->live>UINT64_MAX-r->size||r->source>UINT64_MAX-r->size)return 0;
        if(live<r->live+r->size&&r->live<live+bytes){
            if(match||live<r->live||bytes>r->size-(live-r->live))return 0;
            match=r;
        }
    }
    if(!match)return 0;
    *offset=match->source+(live-match->live);return 1;
}

/* Rebind borrowed descriptors from the owning value. Safe after the parsed
 * BchFile is released or DvrWallOwnedAsset is copied. */
static inline int dvr_wall_asset_describe(const DvrWallOwnedAsset *a,
        DvrWallLocalPlane *planes,DvrWallSourceRange *ranges){
    if(!a||!a->valid||!planes||!ranges||!a->plane_count||a->plane_count>DVR_WALL_MAX_PLANES||
       !a->range_count||a->range_count>DVR_WALL_MAX_SOURCE_RANGES||
       !a->triangles||a->triangles>DVR_WALL_MAX_TRIANGLES||!a->bytes||a->bytes>sizeof a->source_indices)return 0;
    for(unsigned i=0;i<a->plane_count;i++){
        DvrWallOwnedPlane p=a->plane[i];
        if(p.first>a->triangles||p.count>a->triangles-p.first)return 0;
        planes[i]=(DvrWallLocalPlane){i,p.inward,p.offset,a->geometry+p.first,p.count};
    }
    for(unsigned i=0;i<a->range_count;i++){
        DvrWallOwnedRange r=a->range[i];
        if((r.width!=1&&r.width!=2)||!r.count||r.count%3||r.count/3>a->triangles||
           r.first_triangle>a->triangles-r.count/3)return 0;
        size_t bytes=(size_t)r.count*r.width;
        if(r.storage_offset>a->bytes||bytes>a->bytes-r.storage_offset)return 0;
        ranges[i]=(DvrWallSourceRange){r.offset,r.count,r.width,r.first_triangle,
                                    a->source_indices+r.storage_offset,bytes};
    }
    return 1;
}
#endif
