/* Read-only material inventory and neighbour-terrain seam-risk audit.
 * Build with native/assets/{romfs,yaz0,sarc,bch,texture}.c and -lm.
 * Output TSV, no asset dumps or modified ROM bytes. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "romfs.h"
#include "yaz0.h"
#include "sarc.h"
#include "bch.h"
#include "field_areas.h"

typedef struct { float x,y,z; } V;
typedef struct { V lo,hi; unsigned used; } Box;
static unsigned files,models,materials,meshes,errors,terrain,risks;
static uint64_t triangles,small_cross,small_keep,large_clamp,collapsed;
static FILE *out;
static const char *nn(const char *s){return s?s:"";}
static unsigned root(unsigned *p,unsigned a){while(p[a]!=a)a=p[a]=p[p[a]];return a;}
static unsigned idx(const BchSubMesh *s,unsigned i){return s->index_16bit?(unsigned)(s->indices[2*i]|s->indices[2*i+1]<<8):s->indices[i];}
static float fclamp(float x,float h){return fmaxf(-h,fminf(h,x));}
static float area2(V a,V b,V c){
    float x=b.x-a.x,y=b.y-a.y,z=b.z-a.z,u=c.x-a.x,v=c.y-a.y,w=c.z-a.z;
    float p=y*w-z*v,q=z*u-x*w,r=x*v-y*u;
    return sqrtf(p*p+q*q+r*r);
}
static void extend(Box *b,V v){
    if(!b->used++){b->lo=b->hi=v;return;}
    b->lo.x=fminf(b->lo.x,v.x);b->lo.y=fminf(b->lo.y,v.y);b->lo.z=fminf(b->lo.z,v.z);
    b->hi.x=fmaxf(b->hi.x,v.x);b->hi.y=fmaxf(b->hi.y,v.y);b->hi.z=fmaxf(b->hi.z,v.z);
}
static int cross(Box b,float hx,float hz){
    return (b.lo.x< -hx&&b.hi.x>=-hx)||(b.hi.x>hx&&b.lo.x<=hx)||
           (b.lo.z< -hz&&b.hi.z>=-hz)||(b.hi.z>hz&&b.lo.z<=hz);
}
/* Same separating-axis overlap predicate as runtime/neighbour_terrain.c. */
static int overlaps(V v[3],float hx,float hz){
    float x[3]={v[0].x,v[1].x,v[2].x},z[3]={v[0].z,v[1].z,v[2].z};
    if(fmaxf(x[0],fmaxf(x[1],x[2]))< -hx||fminf(x[0],fminf(x[1],x[2]))>hx||
       fmaxf(z[0],fmaxf(z[1],z[2]))< -hz||fminf(z[0],fminf(z[1],z[2]))>hz)return 0;
    for(int i=0;i<3;i++){
        int j=(i+1)%3,k=(i+2)%3;
        float nx=z[j]-z[i],nz=x[i]-x[j],d=nx*x[i]+nz*z[i],dk=nx*x[k]+nz*z[k],r=fabsf(nx)*hx+fabsf(nz)*hz;
        if(dk>=d?r<d:-r>d)return 0;
    }
    return 1;
}
static const FieldArea *find_area(const char *path,const char *model){
    for(unsigned i=0;i<sizeof field_areas/sizeof field_areas[0];i++){
        char buf[128];snprintf(buf,sizeof buf,"Archive/%s.szs",field_areas[i].archive);
        if(!strcmp(path,buf)&&!strcmp(nn(model),field_areas[i].model))return &field_areas[i];
    }
    return NULL;
}
static void audit_mesh(const char *path,unsigned hash,const BchModel *md,const BchMesh *m,
                       int mi,const FieldArea *a,const float (*bone)[12]){
    const BchAttrib *pa=bch_mesh_attr(m,BCH_ATTR_POSITION);
    unsigned nv=m->vertex_count;
    if(!pa||!nv)return;
    V *v=calloc(nv,sizeof *v);unsigned *par=malloc(nv*sizeof *par);
    Box *boxes=calloc(nv,sizeof *boxes);unsigned char *used=calloc(nv,1);
    if(!v||!par||!boxes||!used){fprintf(stderr,"allocation failed\n");exit(2);}
    for(unsigned i=0;i<nv;i++){
        float p[4];bch_vertex_attr(m,pa,i,p);
        v[i]=(V){p[0]+m->position_offset[0],p[1]+m->position_offset[1],p[2]+m->position_offset[2]};par[i]=i;
    }
    int skinned=0;unsigned bad=0,other=0;
    for(int j=0;j<m->submesh_count;j++){
        const BchSubMesh *s=&m->submeshes[j];
        skinned|=s->skinning!=0;
        if(s->skinning==2&&s->bone_count&&s->bones[0]<md->bone_count){
            const float *w=bone[s->bones[0]];
            for(unsigned k=0;k<s->index_count;k++){
                unsigned i=idx(s,k);if(i>=nv)continue;
                float q[4];bch_vertex_attr(m,pa,i,q);for(int u=0;u<3;u++)q[u]+=m->position_offset[u];
                v[i]=(V){w[0]*q[0]+w[1]*q[1]+w[2]*q[2]+w[3],
                        w[4]*q[0]+w[5]*q[1]+w[6]*q[2]+w[7],
                        w[8]*q[0]+w[9]*q[1]+w[10]*q[2]+w[11]};
            }
        }
        if(s->primitive!=0){other++;continue;}
        for(unsigned k=0;k+2<s->index_count;k+=3){
            unsigned x=idx(s,k),y=idx(s,k+1),z=idx(s,k+2);
            if(x>=nv||y>=nv||z>=nv){bad++;continue;}
            par[root(par,y)]=root(par,x);par[root(par,z)]=root(par,x);
            used[x]=used[y]=used[z]=1;
        }
    }
    for(unsigned i=0;i<nv;i++)if(used[i])extend(&boxes[root(par,i)],v[i]);
    unsigned sc=0,sk=0,ld=0,co=0,tc=0,outside=0,small_drop=0,components=0;
    float worst=1.f;
    for(unsigned i=0;i<nv;i++)if(boxes[i].used){
        Box b=boxes[i];components++;
        if(b.hi.x-b.lo.x<=8&&b.hi.z-b.lo.z<=8&&cross(b,a->half_x,a->half_z)){
            sc++;float x=(b.hi.x+b.lo.x)/2,z=(b.hi.z+b.lo.z)/2;
            if(fabsf(x)<=a->half_x&&fabsf(z)<=a->half_z)sk++;else small_drop++;
        }
    }
    for(int j=0;j<m->submesh_count;j++){
        const BchSubMesh *s=&m->submeshes[j];if(s->primitive!=0)continue;
        for(unsigned k=0;k+2<s->index_count;k+=3){
            unsigned x=idx(s,k),y=idx(s,k+1),z=idx(s,k+2);
            if(x>=nv||y>=nv||z>=nv)continue;
            tc++;Box b=boxes[root(par,x)];
            V q[3]={v[x],v[y],v[z]};
            int ext=0;for(int t=0;t<3;t++)ext|=fabsf(q[t].x)>a->half_x+.0001f||fabsf(q[t].z)>a->half_z+.0001f;
            if(ext)outside++;
            if(b.hi.x-b.lo.x<=8&&b.hi.z-b.lo.z<=8)continue;
            if(skinned||!ext||!overlaps(q,a->half_x,a->half_z))continue;
            float before=area2(q[0],q[1],q[2]);if(before<1e-7f)continue;
            ld++;
            for(int t=0;t<3;t++){q[t].x=fclamp(q[t].x,a->half_x);q[t].z=fclamp(q[t].z,a->half_z);}
            float ratio=area2(q[0],q[1],q[2])/before;
            worst=fminf(worst,ratio);if(ratio<1e-5f)co++;
        }
    }
    triangles+=tc;small_cross+=sc;small_keep+=sk;large_clamp+=ld;collapsed+=co;
    if(sc||ld||bad||other)risks++;
    const BchMaterial *ma=m->material<md->material_count?&md->materials[m->material]:NULL;
    fprintf(out,"terrain\t%s\t%08x\t%s\t%d\t%s\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%.7g\t%d\n",
        path,hash,nn(md->name),mi,ma?nn(ma->name):"",tc,components,outside,sc,sk,small_drop,ld,co,bad+other,worst,skinned);
    free(v);free(par);free(boxes);free(used);
}
static void audit(const char *path,unsigned hash,const uint8_t *buf,size_t n){
    if(!bch_is(buf,n))return;
    BchFile bf={0};files++;
    if(bch_load(&bf,buf,n)){errors++;fprintf(out,"error\t%s\t%08x\t%s\n",path,hash,bf.error);bch_free(&bf);return;}
    for(int i=0;i<bf.model_count;i++){
        BchModel *m=&bf.models[i];models++;meshes+=m->mesh_count;materials+=m->material_count;
        for(int j=0;j<m->material_count;j++){
            BchMaterial *a=&m->materials[j];unsigned use=0;
            for(int k=0;k<m->mesh_count;k++)use+=m->meshes[k].material==j;
            fprintf(out,"material\t%s\t%08x\t%s\t%d\t%s\t%s\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\n",
                path,hash,nn(m->name),j,nn(a->name),nn(a->shader_ref),use,a->cull,a->alpha_test,a->alpha_func,a->alpha_ref,
                a->blend_enable,a->blend_src_rgb,a->blend_dst_rgb,a->depth_test,a->depth_func,a->depth_write,a->color_write_mask);
        }
        const FieldArea *a=find_area(path,m->name);
        if(a){
            terrain++;
            float (*bone)[12]=calloc((size_t)m->bone_count+1,sizeof *bone);if(!bone)exit(2);
            bch_bone_world(m,bone);
            for(int j=0;j<m->mesh_count;j++)audit_mesh(path,hash,m,&m->meshes[j],j,a,bone);
            free(bone);
        }
    }
    bch_free(&bf);
}
static int suffix(const char *s,const char *e){size_t n=strlen(s),m=strlen(e);return n>=m&&!strcmp(s+n-m,e);}
int main(int argc,char **argv){
    if(argc!=3){fprintf(stderr,"usage: %s ROM OUTPUT.tsv\n",argv[0]);return 2;}
    if(romfs_open(argv[1]))return 1;
    out=fopen(argv[2],"wb");if(!out)return 1;
    fputs("# material: archive hash model mat_index material shader mesh_uses cull alpha_test alpha_func alpha_ref blend src dst depth_test depth_func depth_write color_mask\n"
          "# terrain: archive hash model mesh material triangles components outside_triangles small_cross small_kept small_dropped large_clamped collapsed other_or_bad min_area_ratio skinned\n",out);
    for(size_t i=0;i<romfs_count();i++){
        const RomfsFile *f=romfs_file(i);
        if(!suffix(f->path,".bch")&&!(strstr(f->path,"Archive/")==f->path&&suffix(f->path,".szs")))continue;
        size_t n=0;uint8_t *b=romfs_read(f->path,&n);if(!b){errors++;continue;}
        if(suffix(f->path,".bch"))audit(f->path,0,b,n);
        else {
            size_t dn=0;uint8_t *d=yaz0_decompress_alloc(b,n,&dn);const uint8_t *p=d?d:b;size_t pn=d?dn:n;
            Sarc s={0};if(!sarc_open(&s,p,pn)){
                for(size_t j=0;j<s.count;j++)audit(f->path,s.files[j].hash,s.files[j].data,s.files[j].size);
                sarc_close(&s);
            }else errors++;
            free(d);
        }
        free(b);
    }
    fclose(out);romfs_close();
    printf("BCH=%u models=%u materials=%u meshes=%u parse_errors=%u terrain_models=%u expected_terrain=%zu risk_meshes=%u triangles=%llu small_cross=%llu small_kept=%llu large_clamp=%llu collapsed=%llu\n",
        files,models,materials,meshes,errors,terrain,sizeof field_areas/sizeof field_areas[0],risks,
        (unsigned long long)triangles,(unsigned long long)small_cross,(unsigned long long)small_keep,(unsigned long long)large_clamp,(unsigned long long)collapsed);
    return 0;
}
