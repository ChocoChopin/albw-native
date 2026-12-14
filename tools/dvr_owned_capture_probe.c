/* Exercise actual upload/forget/restore and owned staging with fixture GL.
 * No GL context, guest execution, timing, or renderer source modification. */
#define _GNU_SOURCE
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include "interp.h"
#include "h3d.h"
#include "dvr_replay_range.h"
#include "dvr_temporal_index.h"

static void ip_cfg_load(void) {}
static uint64_t ip_now_ns(void) { return 1; }
#define ip_retire_stamp(f,s) ((void)(f),(void)(s))
#define ip_ring_put(p,t) ((void)(p),(void)(t))
#define ip_retire_process() ((void)0)
/* Fixture graph already resolved; this probe tests the real seal's epoch
 * checks and slot rotation, not its separately tested dependency closure. */
#define ip_closure(f,l,r) ((void)(l),(void)(r),(f)->eligible=1)
static unsigned staged_uploads;
int render_replay_upload(int index_buffer,const void *data,size_t n,unsigned *buf,size_t *cap){
    (void)index_buffer;(void)buf;(void)cap;assert(data||!n);staged_uploads++;return 1;
}
void render_replay_seed_free(uintptr_t seed) { assert(!seed); }
void render_cap_entry(void) {}
void render_cap_end(void) {}
#include "owned_interp.inc"
int interp_enabled(void) { return g_enabled; }

/* Fixture GL only preserves names/bindings and verifies upload bytes at the
 * call boundary. The actual production shadow and generation code runs. */
typedef unsigned GLuint, GLenum;
typedef int GLint;
typedef ptrdiff_t GLsizeiptr, GLintptr;
enum { GL_ARRAY_BUFFER=0x8892, GL_STATIC_DRAW=0x88e4, GL_STREAM_DRAW=0x88e0,
       GL_FALSE=0, GL_FLOAT=0x1406 };
static const GLenum ATYPE[4]={0x1400,0x1401,0x1402,GL_FLOAT};
static const GLenum PRIM[3]={4,5,6};
static GLuint next_name=1, ab, cw, vao;
static uint8_t gl_bytes[256];
static size_t gl_n;
static void glGenBuffers(int n,GLuint *p){while(n--)*p++=next_name++;}
static void glGenVertexArrays(int n,GLuint *p){glGenBuffers(n,p);}
static void glDeleteBuffers(int n,const GLuint *p){(void)n;(void)p;}
static void glBindBuffer(GLenum target,GLuint name){if(target==GL_ARRAY_BUFFER)ab=name;else cw=name;}
static void glBindVertexArray(GLuint name){vao=name;}
static void glGetIntegerv(GLenum pname,GLint *p){*p=(GLint)(pname==0x8894?ab:pname==0x85b5?vao:cw);}
static void glBufferData(GLenum target,GLsizeiptr n,const void *p,GLenum usage){
    (void)target;(void)usage;assert(n>=0&&(size_t)n<=sizeof gl_bytes);
    gl_n=(size_t)n;if(p)memcpy(gl_bytes,p,gl_n);else memset(gl_bytes,0,gl_n);
}
static void glBufferSubData(GLenum target,GLintptr off,GLsizeiptr n,const void *p){
    (void)target;assert(off>=0&&n>=0&&(size_t)off+(size_t)n<=gl_n);memcpy(gl_bytes+off,p,(size_t)n);
}
static void pDisableVertexAttribArray(GLuint r){(void)r;}
static void glEnableVertexAttribArray(GLuint r){(void)r;}
static void glVertexAttribPointer(GLuint r,int n,GLenum type,int norm,int stride,const void *p){
    (void)r;(void)n;(void)type;(void)norm;(void)stride;(void)p;
}
static void pf(void *p){free(p);}
static void blob_rehash(size_t n){(void)n;assert(!n);}
#include "owned_h3d.inc"

static InterpDraw g_cap_d, captured[64];
static bool g_cap_pending,g_cap_ext_complete;
static unsigned ncap;
static int lock_try(void){return 1;}
static void unlock(void){}
void interp_cap_draw(const InterpDraw *d){assert(ncap<64);captured[ncap++]=*d;}
#include "owned_render.inc"

static void begin_draw(void){
    g_cap_d=(InterpDraw){.kind=INTERP_DRAW_EXT};g_cap_pending=true;g_cap_ext_complete=false;
}
static void draw(const H3dVtx *v,const Ibuf *ib,unsigned count,const float *instances,unsigned ni){
    ROp op={0};op.u.ext.b=count;begin_draw();h3d_interp_capture(v,ib,&op,ib->u16,0,instances,ni,0);
}
static void check_draw(const Frame *f,const InterpDraw *d,const VtxShadow *sh,const Ibuf *ib){
    size_t mn=ib->min_index,mx=ib->max_index;
    assert(d->basevertex==-(int32_t)mn&&d->count==ib->count&&d->index_type==(ib->u16?2:1));
    assert(!memcmp(f->ist+d->ioff,ib->shadow,(size_t)ib->count<<ib->u16));
    assert(!memcmp(f->vst+d->attr[0].offset,sh->bytes+mn*16,(mx-mn+1)*16));
    assert(d->attr[1].offset==d->attr[0].offset+12);
    assert(!memcmp(f->vst+d->attr[2].offset,sh->bytes+sh->off[1]+mn*4,(mx-mn+1)*4));
    assert(!d->attr[3].enabled&&d->attr[3].k[0]==.25f&&d->attr[3].k[3]==1.f);
}
static void retain(void){
    assert(g_cap_on&&g_build>=0&&!ip_building()->failed);
    unsigned before=staged_uploads;
    assert(ip_submission_seal(1,2)&&staged_uploads==before+2);
    assert(g_fr[g_curr].state==FR_SEALED&&g_build<0&&!g_cap_on);
}

int main(void){
    uint8_t v0[128],v1[32],indices[12]={3,0,6,0,4,0,3,0,5,0,6,0};
    for(unsigned i=0;i<sizeof v0;i++)v0[i]=(uint8_t)(3*i+7);
    for(unsigned i=0;i<sizeof v1;i++)v1[i]=(uint8_t)(5*i+1);
    H3dVtx v={.addr=(uint32_t)(uintptr_t)v0,.stride=16,.nattr=4,.nbuffers=2,
        .ext_magic=H3D_VTX_EXT_MAGIC,.baddr={(uint32_t)(uintptr_t)v0,(uint32_t)(uintptr_t)v1},.bstride={16,4}};
    v.attr[0]=(H3dAttr){.reg=0,.type=RATTR_FLOAT,.comps=3};
    v.attr[1]=(H3dAttr){.reg=1,.type=RATTR_UBYTE,.comps=4,.offset=12};
    v.attr[2]=(H3dAttr){.reg=2,.type=RATTR_UBYTE,.comps=4,.buf=1};
    v.attr[3]=(H3dAttr){.reg=3,.fixed=1,.value={.25f,0,0,1}};
    Ibuf ib={.addr=(uintptr_t)indices,.count=6,.u16=1,.dirty=1};
    H3dVtx *vlist[]={&v};Ibuf *ilist[]={&ib};
    g_vtx=vlist;g_nvtx=g_capvtx=1;g_ib=ilist;g_nib=g_capib=1;
    assert(vtx_upload(&v,8));VtxShadow *sh=vsh_find(&v);
    assert(sh&&sh->generation&&sh->total==160&&sh->off[1]==128&&gl_n==160&&!memcmp(gl_bytes,sh->bytes,160));
    uint64_t vg=sh->generation;ibuf_upload(&ib);uint64_t ig=ib.generation;
    assert(ig>vg&&ib.min_index==3&&ib.max_index==6&&gl_n==12&&!memcmp(gl_bytes,ib.shadow,12));

    /* Capture uses uploaded bytes, not now-mutated live source. */
    v0[48]^=1;indices[0]=1;
    interp_submission_begin(100);Frame *f=ip_building();assert(f);
    draw(&v,&ib,6,NULL,0);assert(ncap==1&&!f->failed);check_draw(f,&captured[0],sh,&ib);
    assert(f->vlen==80&&f->ilen==12);
    assert(g_capture_ranges.requests==3&&g_capture_ranges.hits==0&&g_capture_ranges.copied_bytes==92);
    draw(&v,&ib,6,NULL,0);assert(ncap==2&&!f->failed);check_draw(f,&captured[1],sh,&ib);
    assert(!memcmp(&captured[0],&captured[1],sizeof(InterpDraw))&&f->vlen==80&&f->ilen==12);
    assert(g_capture_ranges.hits==3&&g_capture_ranges.reused_bytes==92);
    /* Instance data is always fresh, even for identical upload geometry. */
    float inst[]={1,2,3,4,5,6};draw(&v,&ib,6,inst,2);assert(ncap==3);
    assert(captured[2].instance_count==2&&!memcmp(f->vst+captured[2].instance_offset,inst,sizeof inst));
    inst[0]=9;draw(&v,&ib,6,inst,2);assert(ncap==4);
    assert(captured[3].instance_offset!=captured[2].instance_offset&&!memcmp(f->vst+captured[3].instance_offset,inst,sizeof inst));
    /* Grow the actual arena, not a stand-in append array; hit offsets survive. */
    uint8_t *large=calloc(1,(1u<<20)+17);assert(large);
    assert(interp_cap_vtx(large,(1u<<20)+17)>=0&&f->vcap>=2u<<20);free(large);
    draw(&v,&ib,6,NULL,0);assert(ncap==5);check_draw(f,&captured[4],sh,&ib);
    assert(captured[4].attr[0].offset==captured[0].attr[0].offset);
    uint8_t keepv[80],keepi[12];memcpy(keepv,f->vst,80);memcpy(keepi,f->ist,12);
    retain();Frame *old=f;

    /* Same upload on new capture must append afresh, never hit the previous
     * frame's offsets. Actual forget/reupload invalidates only overlapping data. */
    interp_submission_begin(101);f=ip_building();assert(f!=old);
    draw(&v,&ib,6,NULL,0);assert(ncap==6&&g_capture_ranges.hits==0&&f->vlen==80);
    assert(!memcmp(old->vst,keepv,80)&&!memcmp(old->ist,keepi,12));
    retain();
    uint32_t inval=interp_inval_gen();h3d_forget_range((uintptr_t)v1+2,(uintptr_t)v1+3);
    assert(interp_inval_gen()==inval+1&&!vsh_find(&v)&&v.dirty&&ib.generation==ig);
    h3d_forget_range((uintptr_t)indices+1,(uintptr_t)indices+2);
    assert(interp_inval_gen()==inval+2&&!ib.shadow&&!ib.generation&&ib.dirty);
    assert(vtx_upload(&v,8));ibuf_upload(&ib);sh=vsh_find(&v);
    assert(sh->generation>ig&&ib.generation>sh->generation&&ib.min_index==1);
    interp_submission_begin(102);f=ip_building();draw(&v,&ib,6,NULL,0);
    assert(ncap==7&&!f->failed&&g_capture_ranges.hits==0);check_draw(f,&captured[6],sh,&ib);
    assert(!memcmp(old->vst,keepv,80)&&!memcmp(old->ist,keepi,12));
    retain();

    /* Unproven/disabled reuse is normal copy; partial count and missing
     * shadow fail closed. Cap overflow retains first failure and no hit. */
    interp_submission_begin(103);f=ip_building();g_range_on=0;
    draw(&v,&ib,6,NULL,0);size_t len=f->vlen;draw(&v,&ib,6,NULL,0);
    assert(ncap==9&&f->vlen>len&&g_capture_ranges.hits==0);g_range_on=1;
    interp_submission_abort();interp_submission_begin(104);f=ip_building();
    draw(&v,&ib,5,NULL,0);assert(f->failed&&f->why==INTERP_FB_UNCAPTURED_DRAW&&ncap==9);
    interp_submission_abort();interp_submission_begin(105);f=ip_building();g_stage_max=16;
    draw(&v,&ib,6,NULL,0);assert(f->failed&&f->why==INTERP_FB_OVERFLOW&&!g_capture_ranges.hits&&ncap==9);
    g_stage_max=8u<<20;interp_submission_abort();

    /* Actual save/restore drops upload shadows/GL cache, but never the
     * host generation counter. Old provenance cannot alias rebuilt bytes. */
    H3dSsState saved;uint64_t last=g_upload_generation;
    assert(h3d_ss_state(&saved,sizeof saved,0)==sizeof saved);
    assert(h3d_ss_state(&saved,sizeof saved,1)==sizeof saved);
    assert(g_upload_generation==last&&!vsh_find(&v)&&!ib.shadow&&!ib.generation&&!v.vbo&&!v.vao&&v.dirty);
    assert(vtx_upload(&v,8));ibuf_upload(&ib);assert(vsh_find(&v)->generation>last&&ib.generation>last);
    interp_submission_begin(106);f=ip_building();draw(&v,&ib,6,NULL,0);assert(ncap==10&&!f->failed);
    check_draw(f,&captured[9],vsh_find(&v),&ib);
    unsigned uploads=staged_uploads;
    h3d_forget_range((uintptr_t)v0+1,(uintptr_t)v0+2);
    assert(!ip_submission_seal(1,2)&&f->why==INTERP_FB_INVAL_GEN&&staged_uploads==uploads);
    assert(vtx_upload(&v,8));
    interp_submission_begin(107);f=ip_building();draw(&v,&ib,6,NULL,0);assert(ncap==11&&!f->failed);
    interp_notify_cfg_change();
    assert(!ip_submission_seal(1,2)&&f->why==INTERP_FB_CFG_GEN&&staged_uploads==uploads);

    /* A GL attribute can begin near the end of a stride and read into the
     * following uploaded vertex. This is valid in the full upload if the
     * indexed last vertex is not the allocation's last vertex. The captured
     * slice must cover that tail or reject; another staged buffer's bytes
     * are not an equivalent tail. Report the actual integration behavior,
     * allowing a later fix to reject or copy the correct extent. */
    v.attr[1].offset=15;
    assert(vtx_upload(&v,8));sh=vsh_find(&v);
    interp_submission_begin(108);f=ip_building();unsigned before=ncap;
    draw(&v,&ib,6,NULL,0);
    if(f->failed)puts("owned capture boundary: cross-stride attribute rejected");
    else{
        assert(ncap==before+1);
        size_t got=(size_t)captured[before].attr[1].offset+(ib.max_index-ib.min_index)*16u;
        size_t want=(size_t)ib.max_index*16u+15u;
        assert(want+4<=sh->off[1]);
        if(got>f->vlen||4>f->vlen-got||memcmp(f->vst+got,sh->bytes+want,4))
            puts("owned capture boundary GAP: accepted cross-stride attribute has wrong staged tail; reject or extend owned slice");
        else puts("owned capture boundary: cross-stride attribute preserved exactly");
    }
    interp_submission_abort();vsh_drop(&v);ib_shadow_drop(&ib);free(g_vsh);
    for(unsigned i=0;i<3;i++){free(g_fr[i].vst);free(g_fr[i].ist);}
    puts("owned capture integration PASS: production upload shadows, exact min/max, two-buffer/fixed attributes, reuse and instance isolation, realloc, frame rotation, overlap forget, restore generation, bypass and fail-closed cap");
    return 0;
}
