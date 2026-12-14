/* Actual native transfer/fill/lookup functions, GL event fixture only. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "interp.h"
#include "render.h"

typedef unsigned GLuint, GLenum;
enum { GL_SCISSOR_TEST=1, GL_COLOR=2, GL_DEPTH_STENCIL=3,
       GL_READ_FRAMEBUFFER=4, GL_DRAW_FRAMEBUFFER=5,
       GL_COLOR_BUFFER_BIT=6, GL_NEAREST=7, GL_LINEAR=8, GL_TRUE=1,
       GL_RGBA=9, GL_UNSIGNED_BYTE=10 };
static void *xrealloc(void *p,size_t n){p=realloc(p,n);assert(p);return p;}
#include "observer_types.inc"

static struct {
    Surface **surf; size_t nsurf,capsurf;
    Display *disp; size_t ndisp;
    PendingFill pend[16]; unsigned pend_next;
    int scale,frag_dirty;
    GLuint cur_fbo;
    struct {int fills,transfers;} st;
} R;
static struct {bool scissor_en,depth_write,stencil_params_valid;unsigned color_mask;} g_frag_gl;
static int g_trace,g_dvr_ui_active,g_dvr_ui_eye,g_dvr_ui_flip[2];
unsigned long g_render_draws;
static bool capturing=true,ready=true;
static GLuint next_name=1,read_fbo,draw_fbo;
static int g_ws_rows=400,scissor,rect[4];
static unsigned fills,blits,clears,depth_clears,readbacks,dirty_writes,freed;
static unsigned long event,dirty_event,blit_event,clear_event;
static GLuint last_read,last_draw,last_clear;
static int last_src[4],last_dst[4],last_pc[4],last_linear;
static uint32_t last_fill_value;
static InterpBlit last_blit;
static int last_src_touch,last_dst_touch;
static GLuint last_src_fbo,last_dst_fbo;
static bool next_alloc_fails;
static void lock(void){}
static void unlock(void){}
static bool rrp_guard(void){return false;}
static bool dumping(void){return false;}
static int dvr_visual_trace_frame(long f){(void)f;return 0;}
static void invalidate_fbo(void){}
static void invalidate_frag_gl(void){}
#define rlog(...) ((void)0)
int render_ready(void){return ready;}
int interp_capturing(void){return capturing;}
static int rcap_touch(Surface *s,int display,int how){
    (void)display;
    if(how==INTERP_TOUCH_READ){last_src_touch=how;last_src_fbo=s->fbo;}
    else {last_dst_touch=how;last_dst_fbo=s->fbo;}
    return (int)s->fbo;
}
void interp_cap_blit(const InterpBlit *b){last_blit=*b;}
void interp_cap_fill(const InterpFill *f){fills++;last_fill_value=f->value;}
static int surface_alloc(Surface *s){
    s->ph=surf_wide_shape(s)?g_ws_rows:s->h;
    if(next_alloc_fails){next_alloc_fails=false;return 0;}
    s->fbo=next_name++;s->tex=next_name++;return 1;
}
static void surface_free(Surface *s){freed++;s->fbo=s->tex=0;}
static void fbo_forget(Surface *s){(void)s;}
static void bind_fbo(GLuint f){read_fbo=draw_fbo=f;}
static void glBindFramebuffer(GLenum target,GLuint f){
    if(target==GL_READ_FRAMEBUFFER)read_fbo=f;
    else {assert(target==GL_DRAW_FRAMEBUFFER);draw_fbo=f;}
}
static void glDisable(GLenum cap){assert(cap==GL_SCISSOR_TEST);scissor=0;}
static void glEnable(GLenum cap){assert(cap==GL_SCISSOR_TEST);scissor=1;}
static void glScissor(int x,int y,int w,int h){rect[0]=x;rect[1]=y;rect[2]=w;rect[3]=h;}
static void glDepthMask(int v){assert(v==GL_TRUE);}
static void rglStencilMask(unsigned v){assert(v==255);}
static void rglColorMask(int r,int g,int b,int a){assert(r==1&&g==1&&b==1&&a==1);}
static void rglClearBufferfv(GLenum b,int n,const float *c){
    assert(b==GL_COLOR&&n==0&&draw_fbo&&c);
    clears++;last_clear=draw_fbo;clear_event=++event;
    if(scissor)memcpy(last_pc,rect,sizeof rect);
    else memset(last_pc,0,sizeof last_pc);
}
static void rglClearBufferfi(GLenum b,int n,float depth,int stencil){
    assert(b==GL_DEPTH_STENCIL&&n==0&&draw_fbo&&depth>=0&&depth<=1);
    (void)stencil;depth_clears++;++event;
}
static void rglBlitFramebuffer(int sx0,int sy0,int sx1,int sy1,int dx0,int dy0,int dx1,int dy1,GLenum mask,GLenum filter){
    assert(mask==GL_COLOR_BUFFER_BIT&&read_fbo&&draw_fbo&&read_fbo!=draw_fbo);
    int s[]={sx0,sy0,sx1,sy1},d[]={dx0,dy0,dx1,dy1};
    memcpy(last_src,s,sizeof s);memcpy(last_dst,d,sizeof d);
    last_read=read_fbo;last_draw=draw_fbo;last_linear=filter==GL_LINEAR;
    blits++;blit_event=++event;
}
static void rglReadPixels(int x,int y,int w,int h,GLenum format,GLenum type,void *rgba){
    assert(x==0&&y==0&&w>0&&h>0&&format==GL_RGBA&&type==GL_UNSIGNED_BYTE&&read_fbo&&rgba);
    readbacks++;++event;
}
void render_mem_written(const void *p,size_t n){assert(p&&n);dirty_writes++;dirty_event=++event;}

#include "observer_functions.inc"

static void assert_rect(const int *r,int a,int b,int c,int d){assert(r[0]==a&&r[1]==b&&r[2]==c&&r[3]==d);}
static void check_blit(Surface *src,Surface *dst){
    assert(last_src_fbo==src->fbo&&last_dst_fbo==dst->fbo);
    assert(last_read==src->fbo&&last_draw==dst->fbo);
    assert(last_blit.src==(int)src->fbo&&last_blit.dst==(int)dst->fbo);
    assert(!memcmp(last_blit.s,last_src,sizeof last_src)&&!memcmp(last_blit.d,last_dst,sizeof last_dst));
    assert(last_blit.linear==last_linear);
    if(last_blit.post_clear){assert(last_clear==src->fbo&&clear_event>blit_event);assert(!memcmp(last_blit.pc,last_pc,sizeof last_pc));}
}

int main(void){
    R.scale=1;g_ws_rows=480;
    const uintptr_t base=0x1f000080u, row=240u*4u, total=row*400u;
    Display displays[4]={{.mem=0x21000000,.bytes=total},{.mem=0x22000000,.bytes=total},
        {.mem=0x23000000,.bytes=row*320u},{.mem=0x24000000,.bytes=total}};
    R.disp=displays;R.ndisp=4;
    /* No graph node exists for a fill on not-yet-created storage. The
       pending ring is nevertheless observable by a later surface_get. */
    unsigned before=fills;
    assert(!render_fill((void*)base,total,0x12345678,32));
    assert(!render_fill((void*)base,total,0x87654321,32));
    assert(fills==before&&R.pend_next==2);
    Surface *shared=surface_get(base,240,400,RFMT_RGBA8,false);
    assert(shared&&fills==before+1&&last_fill_value==0x87654321);
    assert(surface_at(base+80*row,0)==shared&&sph(shared)==480);
    g_dvr_ui_active=1;
    unsigned c=clears,z=depth_clears;
    /* Left and right share one actual source but separate display versions.
       Clear and panel-eye bookkeeping are ordered after each copy. */
    assert(render_transfer((void*)base,240,400,RFMT_RGBA8,(void*)displays[0].mem,240,400,RFMT_RGBA8,0,0));
    check_blit(shared,displays[0].img);
    assert(last_blit.post_clear&&last_blit.full_dst&&last_src_touch==INTERP_TOUCH_READ&&last_dst_touch==INTERP_TOUCH_FULL);
    assert_rect(last_src,0,0,240,480);assert_rect(last_pc,0,0,240,480);
    assert(displays[0].valid&&g_dvr_ui_eye==1&&g_dvr_ui_flip[0]==0);
    assert(render_transfer((void*)base,240,400,RFMT_RGBA8,(void*)displays[1].mem,240,400,RFMT_RGBA8,1,0));
    check_blit(shared,displays[1].img);
    assert_rect(last_dst,0,480,240,0);
    assert(displays[1].valid&&g_dvr_ui_eye==2&&g_dvr_ui_flip[1]==1);
    assert(clears==c+2&&depth_clears==z+2);
    /* A bottom transfer remains 1:1 and cannot advance the eye counter. */
    g_dvr_ui_eye=1;
    assert(render_transfer((void*)(base+80*row),240,320,RFMT_RGBA8,(void*)displays[2].mem,240,320,RFMT_RGBA8,0,0));
    check_blit(shared,displays[2].img);
    assert_rect(last_src,0,0,240,320);assert_rect(last_pc,0,0,240,320);
    assert(g_dvr_ui_eye==1&&displays[2].valid&&last_blit.post_clear);
    /* An ordinary RTT copy has no source clear; partial destination needs
       old pixels. The destination is allocated before the transfer. */
    Surface *rtt=surface_get(0x25000000,240,400,RFMT_RGBA8,false);
    c=clears;z=depth_clears;
    assert(render_transfer((void*)base,120,200,RFMT_RGBA8,(void*)rtt->addr,240,400,RFMT_RGBA8,0,0));
    check_blit(shared,rtt);
    assert(!last_blit.post_clear&&!last_blit.full_dst&&last_dst_touch==INTERP_TOUCH_LOAD);
    assert(clears==c&&depth_clears==z);
    /* Native display handle lookup observes materialized validity, while
       dimension-only surface read performs no GL readback. */
    unsigned tex=0;int w=0,h=0;uint8_t pixel=0;
    assert(render_display_shown((void*)displays[0].mem));
    assert(render_dvr_display_image((void*)displays[0].mem,&tex,&w,&h));
    assert(tex==displays[0].img->tex&&w==240&&h==400);
    assert(!render_display_shown((void*)displays[3].mem));
    assert(!render_dvr_display_image((void*)displays[3].mem,&tex,&w,&h));
    assert(render_read_surface(base,NULL,&w,&h)&&w==240&&h==480&&!readbacks);
    assert(render_read_surface(base,&pixel,&w,&h)&&readbacks==1);
    /* Block copy's guest invalidation precedes raster; no post-clear. */
    unsigned n=blits;
    render_block_copy((void*)base,(void*)rtt->addr,total);
    check_blit(shared,rtt);
    assert(dirty_writes==1&&dirty_event<blit_event&&blits==n+1&&!last_blit.post_clear);
    ready=false;render_block_copy((void*)base,(void*)rtt->addr,total);ready=true;
    assert(dirty_writes==2&&blits==n+1);
    /* Aliasing source/dest must not blit; same pointer/address can acquire
       new storage on format/shape change. Identity requires a lifetime. */
    n=blits;assert(!render_transfer((void*)base,240,400,RFMT_RGBA8,(void*)base,240,400,RFMT_RGBA8,0,0));
    assert(blits==n);
    GLuint old=shared->fbo;
    assert(surface_get(base,240,400,RFMT_RGB8,false)==shared&&shared->fbo!=old&&freed==1);
    /* Failed destination allocation: no native validity, no eye advance or
       source clear. Capture's existing first-touch failure owns rejection. */
    g_dvr_ui_eye=0;c=clears;n=blits;next_alloc_fails=true;
    assert(!render_transfer((void*)base,240,400,RFMT_RGB8,(void*)displays[3].mem,240,400,RFMT_RGBA8,0,0));
    assert(!displays[3].valid&&g_dvr_ui_eye==0&&clears==c&&blits==n);
    printf("native observer PASS pending_fill=%u eyes=2 bottom_interior=1 rtt_partial=1 readback=%u dirty_writes=%u alias_recreate=%u failed_display=1\n",R.pend_next,readbacks,dirty_writes,freed);
    return 0;
}
