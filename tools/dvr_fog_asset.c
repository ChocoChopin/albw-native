/* Inspect the actual two authored fog meshes, including UV and alpha. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "romfs.h"
#include "bch.h"
int main(int argc,char **argv){
 if(argc!=2||romfs_open(argv[1]))return 1;
 for(size_t i=0;i<romfs_count();i++){
  const RomfsFile *f=romfs_file(i);
  if(!strstr(f->path,"PEMorningFog.bch")&&!strstr(f->path,"PEForestFog.bch"))continue;
  size_t n=0;uint8_t *data=romfs_read(f->path,&n);BchFile b={0};
  if(!data||bch_load(&b,data,n)){fprintf(stderr,"cannot decode %s: %s\n",f->path,b.error);return 2;}
  printf("%s: %zu bytes models=%d textures=%d\n",f->path,n,b.model_count,b.texture_count);
  for(int k=0;k<b.model_count;k++){
   BchModel *m=b.models+k;
   for(int a=0;a<m->material_count;a++){
    BchMaterial *p=m->materials+a;
    printf("material %s shader=%s tex=%u blend=%u/%u colors:",p->name,p->shader_ref,p->texture_enable,p->blend_src_rgb,p->blend_dst_rgb);
    for(int q=0;q<12;q++)printf(" %08x",p->colors[q]);
    puts("");
    for(int q=0;q<3;q++){
     printf("tex%d name=%s mapping=%u scale=%g,%g offset=%g,%g sampler bytes",q,p->texture_names[q]?p->texture_names[q]:"-",p->texcoord[q].mapping,p->texcoord[q].scale[0],p->texcoord[q].scale[1],p->texcoord[q].translation[0],p->texcoord[q].translation[1]);
     for(size_t z=0;z<sizeof p->sampler[q];z++)printf(" %02x",((unsigned char*)&p->sampler[q])[z]);
     puts("");
    }
    for(int q=0;q<6;q++){BchCombiner *c=p->combiner+q;printf("tev%d rgb=%u/%u/%u func=%u alpha=%u/%u/%u func=%u const=%08x\n",q,c->src_rgb[0],c->src_rgb[1],c->src_rgb[2],c->func_rgb,c->src_a[0],c->src_a[1],c->src_a[2],c->func_a,c->constant);}
   }
   for(int q=0;q<m->mesh_count;q++){
    BchMesh *p=m->meshes+q;printf("mesh %d vertices=%u stride=%u submeshes=%d\n",q,p->vertex_count,p->stride,p->submesh_count);
    for(int a=0;a<p->attr_count;a++){
     const BchAttrib *at=p->attrs+a;printf("attr %s type=%u scale=%g fixed=%u\n",bch_attr_name(at->semantic),at->type,at->scale,at->fixed);
     for(unsigned v=0;v<p->vertex_count&&v<20;v++){float out[4];bch_vertex_attr(p,at,v,out);printf(" %u: %.5g %.5g %.5g %.5g\n",v,out[0],out[1],out[2],out[3]);}
    }
   }
  }
  for(int t=0;t<b.texture_count;t++){BchTexture *p=b.textures+t;printf("texture %s %dx%d format=%d bytes=%zu\n",p->name,p->width,p->height,p->format,p->size);}
  bch_free(&b);free(data);
 }
 romfs_close();return 0;
}
