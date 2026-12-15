/* Exercise the actual native override branches of original 00330B40 and
 * 003308E0. The SDK draw-entry mock verifies the new author-origin argument
 * and preserves the preexisting draw/context/material/state arguments. */
#include "../dvr_h3d_draw_origin.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t model[0x170/4],elem[0xb4/4],mesh[0x38/4],scene[0x2c00/4];
static uint32_t zs[0x70/4],material[0x154/4],zs_element,material_ptr,scene_ptr,zs_ctx[5];
static uint32_t plain_vtable[5];
static int ctx[5],visible;
uint32_t DAT_00330d58,DAT_00330b00,DAT_00330b04,DAT_00330b08,DAT_00330b0c;
static unsigned guards,materials,draws,normals,depths,alphas,blends;
static uint32_t draw_x,draw_y;
static enum DvrH3dDrawOrigin received;
static uint32_t addr(const void *p){return (uint32_t)(uintptr_t)p;}
static void alpha(float a){memcpy(&model[0x154/4],&a,4);}
static void flags(unsigned translucent,unsigned depth){((uint8_t*)elem)[0xb0]=translucent;((uint8_t*)elem)[0xb1]=depth;}

uint32_t func_00330B40(int,uint32_t,int*,uint32_t);
uint32_t func_003308E0(int,uint32_t,int*,uint32_t);
uint32_t func_00170328(uint32_t,uint32_t,uint32_t*);
static uint32_t plain_visible(uint32_t e,uint32_t mask){assert(e==addr(elem)&&mask==7);++guards;return visible;}
int func_005234B8(int e,uint32_t mask){assert((uint32_t)e==addr(elem)&&mask==7);++guards;return visible;}
int func_00100174(int *p){(void)p;assert(0);return 0;} /* prev == 0 */
int func_001708A0(int e,int *c,int x){assert(c==ctx);assert(x?((uint32_t)e==addr(elem)):((uint32_t)e==zs_element));++materials;return 0;}
int func_00170378(int e,int *c,int *p,uint32_t *z){assert((uint32_t)e==addr(elem)&&c==ctx&&addr(p)==addr(scene)+0x14&&z==zs_ctx);++normals;return 0;}
uint32_t gr_rec_depth(uint32_t c,int t,int w,int f,int m){assert(t==1&&((w==1&&f==4&&m==0)||(w==0&&f==2&&m==15)));++depths;return c+8;}
uint32_t gr_rec_alphatest(uint32_t c,int e,int f,int r){assert(!e&&!f&&!r);++alphas;return c+8;}
uint32_t gr_rec_blend_fade(uint32_t c,uint32_t a){assert(a==127||a==255||a==0);++blends;return c+8;}
void dvr_h3d_draw_item(uint32_t e,uint32_t *c,uint32_t x,uint32_t y,enum DvrH3dDrawOrigin o){
    assert(e==addr(elem)&&c==(uint32_t*)ctx);++draws;received=o;draw_x=x;draw_y=y;c[0]+=8;
}

static void reset(float a,unsigned trans,unsigned depth,int hidden,int block){
    alpha(a);flags(trans,depth);visible=!hidden;scene[0x1c/4]=0;
    scene[0x2bf0/4]=scene[0x2be8/4]=block?1:0;material[0]=0x101;
    ctx[0]=0x1000;received=DVR_H3D_DRAW_UNKNOWN;draw_x=draw_y=0;
    guards=materials=draws=normals=depths=alphas=blends=0;
}
static void issue(int second,uint32_t mask,uint32_t ret,unsigned draw,enum DvrH3dDrawOrigin origin,
                  unsigned mat,unsigned normal,unsigned dep,unsigned at,unsigned blend,uint32_t x,uint32_t y){
    uint32_t r=second?func_003308E0((int)addr(elem),mask,ctx,0xabcdefu):func_00330B40((int)addr(elem),mask,ctx,0xabcdefu);
    assert(r==ret&&draws==draw&&guards==(mask!=0)&&materials==mat&&normals==normal&&depths==dep&&alphas==at&&blends==blend);
    assert(ctx[0]==0x1000+(int)(8*(draw+dep+at+blend))&&material[0]==0x101);
    if(draw)assert(received==origin&&draw_x==x&&draw_y==y);
}
int main(void){
    assert(sizeof(void*)==4);elem[0x8c/4]=addr(model);elem[0x90/4]=addr(mesh);material_ptr=addr(material);
    model[0x20/4]=addr(&material_ptr);scene_ptr=addr(scene);DAT_00330d58=DAT_00330b00=addr(&scene_ptr);
    scene[0x20/4]=addr(zs_ctx);scene[0x2be4/4]=addr(zs);zs[0x5c/4]=1;zs[100/4]=addr(&zs_element);zs_element=addr(elem);
    reset(1,0,0,0,1);issue(0,7,1,1,DVR_H3D_DRAW_OPAQUE,1,0,0,0,0,1,0xabcdefu);
    reset(.5f,0,0,0,1);issue(0,7,0,1,DVR_H3D_DRAW_ZSURFACE,1,1,0,0,0,0,addr(zs_ctx));assert(scene[0x1c/4]==zs_element);
    reset(.5f,0,1,0,1);issue(0,7,1,1,DVR_H3D_DRAW_DEPTH_ONLY,1,0,1,0,0,1,0xabcdefu);
    reset(.5f,0,1,0,0);issue(0,7,1,1,DVR_H3D_DRAW_DEPTH_ONLY,1,0,0,0,0,1,0xabcdefu);
    reset(.5f,0,0,0,1);issue(1,7,1,1,DVR_H3D_DRAW_FADE_COLOR,1,0,1,0,1,1,0xabcdefu);
    reset(.5f,0,1,0,1);issue(1,7,1,1,DVR_H3D_DRAW_FADE_COLOR,1,0,1,1,1,0x30104,0xabcdefu);
    reset(.5f,0,1,0,0);issue(1,7,1,1,DVR_H3D_DRAW_FADE_COLOR,1,0,0,1,0,0x30104,0xabcdefu);
    reset(1,1,0,0,1);issue(1,7,1,1,DVR_H3D_DRAW_TRANSLUCENT,1,0,0,0,0,1,0xabcdefu);
    reset(1,0,0,1,1);issue(0,7,0,0,DVR_H3D_DRAW_UNKNOWN,0,0,0,0,0,0,0);
    reset(1,1,0,0,1);issue(0,7,0,0,DVR_H3D_DRAW_UNKNOWN,0,0,0,0,0,0,0);
    reset(0,0,0,0,1);issue(0,7,0,0,DVR_H3D_DRAW_UNKNOWN,0,0,0,0,0,0,0);
    reset(.5f,1,0,1,1);issue(1,7,0,0,DVR_H3D_DRAW_UNKNOWN,0,0,0,0,0,0,0);
    reset(0,1,0,0,1);issue(1,7,0,0,DVR_H3D_DRAW_UNKNOWN,0,0,0,0,0,0,0);
    reset(1,0,0,0,1);issue(1,7,0,0,DVR_H3D_DRAW_UNKNOWN,0,0,0,0,0,0,0);
    /* Sorted layer 0 bypasses visibility, but a consistent actual material
     * and alpha branch still authors its role without re-running the guard. */
    reset(1,0,0,0,1);issue(0,0,1,1,DVR_H3D_DRAW_OPAQUE,1,0,0,0,0,1,0xabcdefu);
    reset(.5f,0,0,0,1);issue(0,0,0,1,DVR_H3D_DRAW_ZSURFACE,1,1,0,0,0,0,addr(zs_ctx));
    reset(.5f,0,1,0,1);issue(0,0,1,1,DVR_H3D_DRAW_DEPTH_ONLY,1,0,1,0,0,1,0xabcdefu);
    reset(.5f,0,1,0,1);issue(1,0,1,1,DVR_H3D_DRAW_FADE_COLOR,1,0,1,1,1,0x30104,0xabcdefu);
    reset(1,1,0,0,1);issue(1,0,1,1,DVR_H3D_DRAW_TRANSLUCENT,1,0,0,0,0,1,0xabcdefu);
    /* Inconsistent material or alpha must remain unknown. */
    reset(1,1,0,1,1);issue(0,0,1,1,DVR_H3D_DRAW_UNKNOWN,1,0,0,0,0,1,0xabcdefu);
    reset(.5f,1,0,1,1);issue(0,0,0,1,DVR_H3D_DRAW_UNKNOWN,1,1,0,0,0,0,addr(zs_ctx));
    reset(.5f,1,1,1,1);issue(0,0,1,1,DVR_H3D_DRAW_UNKNOWN,1,0,1,0,0,1,0xabcdefu);
    reset(1,0,1,1,1);issue(1,0,1,1,DVR_H3D_DRAW_UNKNOWN,1,0,1,1,1,0x30104,0xabcdefu);
    reset(0,1,0,1,1);issue(1,0,1,1,DVR_H3D_DRAW_UNKNOWN,1,0,0,0,0,1,0xabcdefu);
    /* The distinct original plain-material path never claims opaque. It
     * respects the actual virtual predicate, including layer-zero bypass. */
    elem[0]=addr(plain_vtable);plain_vtable[4]=addr(plain_visible);
    reset(1,0,0,0,1);
    assert(func_00170328(addr(elem),7,(uint32_t*)ctx)==1&&guards==1&&materials==1&&draws==1);
    assert(received==DVR_H3D_DRAW_OTHER_WORLD&&draw_x==0&&draw_y==0&&ctx[0]==0x1008);
    reset(1,0,0,1,1);
    assert(!func_00170328(addr(elem),7,(uint32_t*)ctx)&&guards==1&&!materials&&!draws&&ctx[0]==0x1000);
    reset(1,1,0,1,1);
    assert(func_00170328(addr(elem),0,(uint32_t*)ctx)==1&&!guards&&materials==1&&draws==1);
    assert(received==DVR_H3D_DRAW_OTHER_WORLD&&ctx[0]==0x1008);
    puts("original draw-item branch origin: opaque/ZS/depth/fade/translucent, sorted layer 0 and inconsistent branch negatives PASS");
    return 0;
}
