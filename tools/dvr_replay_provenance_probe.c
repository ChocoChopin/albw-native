/* Exact production capture/closure functions are extracted by the runner.
 * Only GL seed freeing is stubbed; the modeled submission never owns GL.
 * Compare resolved packet bytes and graph lineage, not pixel rendering. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "interp.h"
#include "dvr_replay_range.h"
#include "dvr_temporal_index.h"

void render_replay_seed_free(uintptr_t seed) { assert(!seed); }
#include "dvr_capture_exact.inc"

typedef struct { uint32_t row; uint32_t value; } LightBlock;
static const uint8_t lut_row[8] = {1,2,3,4,5,6,7,8};

static void provenance(int full, uint32_t serial) {
    Frame *f = ip_building();
    if (f->failed) return;
    if (full || DVR_PROBE_RAW_SWITCH) interp_cap_chunk(0x1000u + serial*16, 16);
    const unsigned kinds[] = {ROP_VS_FLOAT, ROP_EXT, ROP_FL, ROP_DRAW};
    for (unsigned j=0;j<sizeof kinds/sizeof *kinds;j++) {
        ROp op = {0};
        op.type = kinds[j];
        op.unit = 16;
        if (full || DVR_PROBE_RAW_SWITCH) interp_cap_op(&op, op_len(&op));
        else if (!f->failed) f->ops++; /* retain lightweight count */
    }
}

static void fill(int surf, uint32_t value) {
    InterpFill f = {.surf=surf,.value=value,.bits=15};
    interp_cap_fill(&f);
}
static void blit(int src,int dst,int post_clear) {
    InterpBlit b = {.src=src,.dst=dst,.kind=INTERP_BLIT_TRANSFER,.full_dst=1,
                   .post_clear=post_clear,.s={0,0,240,400},.d={0,0,240,400},.pc={0,0,240,400}};
    interp_cap_blit(&b);
}
static void draw(int full,int surf,int eye,unsigned serial) {
    provenance(full,serial);
    /* Explicit copied producer provenance from Main's current capture path
     * remains part of each resolved packet when diagnostic raw ops are off. */
    g_temporal_exec=(DvrTemporalTag){.owner=1,.mesh=serial+1,.material=7,.kind=1,
                                    .frame=17,.xyz={(float)serial,0,0}};
    RRState s = {0};
    s.prog_id=3; s.prog_variant=7; s.vp[2]=240; s.vp[3]=400;
    RRVsf v = {0}; v.vsf[0]=(float)eye; v.vsf[1]=(float)(serial%3);
    LightBlock l = {interp_cap_keyed(11,lut_row,sizeof lut_row),42};
    InterpDraw d = {0};
    d.kind=INTERP_DRAW_EXT; d.surf_c=surf; d.surf_d=-1;
    d.rw=INTERP_RW_C_WRITE; d.count=6; d.index_type=2;
    d.blk[INTERP_BLK_STATE]=interp_cap_block(INTERP_BLK_STATE,&s,sizeof s);
    d.blk[INTERP_BLK_VSF]=interp_cap_block(INTERP_BLK_VSF,&v,sizeof v);
    d.blk[INTERP_BLK_FL]=interp_cap_block(INTERP_BLK_FL,&l,sizeof l);
    d.unit[0].mode=INTERP_UNIT_RTT; d.unit[0].surf=0;
    d.unit[1].mode=INTERP_UNIT_TEX2D; d.unit[1].tex=101;
    d.attr[0].enabled=1; d.attr[0].count=3; d.attr[0].stride=12;
    d.attr[0].offset=serial*16;
    interp_cap_draw(&d);
}

static Frame *build(int slot,int full,int seed_missing,size_t cap) {
    Frame *f=&g_fr[slot];
    memset(f,0,sizeof *f);
    f->alen=8; f->state=FR_BUILDING; g_build=slot; g_cap_on=1;
    f->temporal_frame=17; f->temporal_area=25;
    g_arena_max=g_stage_max=cap;
#if DVR_PROBE_RAW_SWITCH
    g_raw_on=full;
    dvr_replay_range_reset(&g_capture_ranges);
#endif
    /* Same registration and capture state whether the raw entry is retained
     * or omitted. Real renderer error/seed/foreign-sampler checks remain. */
    for (unsigned i=0;i<6;i++) {
        InterpSurfDesc d={.key=i+1,.addr=0x2000u+0x100u*i,.w=240,.h=400,.ph=400,
                          .display=i==3||i==4};
        assert(interp_cap_surface(&d)==(int)i);
    }
    RREntry e={0}; e.version=1;
    if (full || DVR_PROBE_RAW_SWITCH) interp_cap_entry(&e,sizeof e,1,-1);
    if (!seed_missing) fill(0,0x12345678);
    fill(1,0); fill(2,0); fill(5,0);
    for (unsigned i=0;i<16;i++) draw(full,1,0,i);
    blit(1,3,1); /* source clear after left transfer must not affect output */
    for (unsigned i=16;i<32;i++) draw(full,2,1,i);
    blit(2,4,0);
    draw(full,5,0,32); /* unrelated bottom output, after both final roots */
    g_cap_on=0;
    if (!f->failed) ip_closure(f,0x2300,0x2400);
    return f;
}

static void drop(Frame *f) {
    free(f->arena);free(f->vst);free(f->ist);free(f->node);free(f->surf);
    free(f->tref);free(f->kkey);free(f->koff);
    memset(f,0,sizeof *f);
}

static void compare_bytes(const Frame *a,uint32_t ao,const Frame *b,uint32_t bo) {
    assert(ao&&bo);
    const RecHdr *x=ip_rec_hdr(a,ao),*y=ip_rec_hdr(b,bo);
    assert(x->type==y->type&&x->kind==y->kind&&x->len==y->len);
    assert(!memcmp(a->arena+ao,b->arena+bo,x->len));
}

static void compare(const Frame *a,const Frame *b) {
    assert(a->eligible==b->eligible&&a->why==b->why&&a->failed==b->failed);
    assert(a->ops==b->ops&&a->nnode==b->nnode&&a->kept==b->kept&&
           a->draws==b->draws&&a->kept_draws==b->kept_draws&&
           a->kept_ext_draws==b->kept_ext_draws&&a->nsurf==b->nsurf&&
           a->seeds_needed==b->seeds_needed&&a->out_node==b->out_node&&
           a->right_out_node==b->right_out_node&&a->ntref==b->ntref);
    assert(ip_tref_has(a,101)&&ip_tref_has(b,101));
    for (unsigned i=0;i<a->nsurf;i++) {
        const Surf *x=&a->surf[i],*y=&b->surf[i];
        assert(x->d.addr==y->d.addr&&x->ver==y->ver&&x->used==y->used&&x->need0==y->need0);
    }
    for (unsigned i=0;i<a->nnode;i++) {
        const Node *x=&a->node[i],*y=&b->node[i];
        assert(x->type==y->type&&x->keep==y->keep&&x->nw==y->nw&&x->nr==y->nr);
#if DVR_PROBE_EYE_MASKS
        assert(x->eye_mask==y->eye_mask);
#endif
        for (unsigned j=0;j<x->nw;j++)
            assert(x->w[j].surf==y->w[j].surf&&x->w[j].ver==y->w[j].ver&&x->w[j].load==y->w[j].load);
        for (unsigned j=0;j<x->nr;j++)
            assert(x->r[j].surf==y->r[j].surf&&x->r[j].ver==y->r[j].ver);
        if (x->type!=REC_DRAW) {compare_bytes(a,x->rec,b,y->rec);continue;}
        InterpDraw d,e;
        memcpy(&d,a->arena+x->rec,sizeof d);memcpy(&e,b->arena+y->rec,sizeof e);
        assert(d.temporal.owner&&d.temporal.frame==17&&dvr_temporal_same(&d.temporal,&e.temporal));
        compare_bytes(a,d.blk[INTERP_BLK_STATE],b,e.blk[INTERP_BLK_STATE]);
        compare_bytes(a,d.blk[INTERP_BLK_VSF],b,e.blk[INTERP_BLK_VSF]);
        LightBlock l,r;
        memcpy(&l,a->arena+d.blk[INTERP_BLK_FL],sizeof l);
        memcpy(&r,b->arena+e.blk[INTERP_BLK_FL],sizeof r);
        assert(l.value==r.value);compare_bytes(a,l.row,b,r.row);
        memset(d.blk,0,sizeof d.blk);memset(e.blk,0,sizeof e.blk);
        assert(!memcmp(&d,&e,sizeof d));
    }
}

#if DVR_PROBE_EYE_MASKS
/* Independent graph traversal: for each output, recursively locate the
 * producer of every consumed version. No reverse bitmap or source order
 * assumption beyond the actual graph edges. Version zero is a seed. */
static void dfs_node(const Frame *f,unsigned node,unsigned char bit,unsigned char *mask);
static void dfs_version(const Frame *f,int32_t surf,uint32_t ver,unsigned char bit,unsigned char *mask){
    if(!ver)return;
    for(unsigned i=0;i<f->nnode;i++)for(unsigned k=0;k<f->node[i].nw;k++)
        if(f->node[i].w[k].surf==surf&&f->node[i].w[k].ver==ver){dfs_node(f,i,bit,mask);return;}
    assert(!"missing graph version");
}
static void dfs_node(const Frame *f,unsigned node,unsigned char bit,unsigned char *mask){
    assert(node<f->nnode);
    if(mask[node]&bit)return;
    mask[node]|=bit;const Node *n=&f->node[node];
    for(unsigned k=0;k<n->nr;k++)dfs_version(f,n->r[k].surf,n->r[k].ver,bit,mask);
    for(unsigned k=0;k<n->nw;k++)if(n->w[k].load)
        dfs_version(f,n->w[k].surf,n->w[k].ver-1,bit,mask);
}
static void compare_eye_masks(const Frame *a,const Frame *b){
    unsigned char *mask=calloc(a->nnode,1);assert(mask);
    dfs_node(a,(unsigned)a->out_node,1,mask);dfs_node(a,(unsigned)a->right_out_node,2,mask);
    unsigned left=0,right=0,shared=0,pruned=0;
    const Node *ln=NULL,*rn=NULL;InterpDraw lx={0},rx={0};
    for(unsigned i=0;i<a->nnode;i++){
        const Node *n=&a->node[i];assert(n->eye_mask==mask[i]&&n->keep==(mask[i]!=0));
        switch(mask[i]){case 1:left++;break;case 2:right++;break;case 3:shared++;break;default:pruned++;break;}
        if(n->type!=REC_DRAW||!n->keep)continue;
        InterpDraw d,e;memcpy(&d,a->arena+n->rec,sizeof d);memcpy(&e,b->arena+b->node[i].rec,sizeof e);
        assert(ip_temporal_eye(a,n,&d)==mask[i]);
        assert(ip_temporal_pass(a,n,&d,b,&b->node[i],&e));
        if(mask[i]==1&&!ln){ln=n;lx=d;}if(mask[i]==2&&!rn){rn=n;rx=d;}
    }
    assert(left&&right&&shared&&pruned&&ln&&rn);
    assert(!ip_temporal_pass(a,ln,&lx,a,rn,&rx));
    Node secondary=*ln;InterpDraw alt=lx;alt.surf_c=0;
    assert(!ip_temporal_eye(a,&secondary,&alt));
    secondary.eye_mask=3;assert(!ip_temporal_eye(a,&secondary,&lx));
    secondary=*ln;alt=lx;alt.rw^=INTERP_RW_C_WRITE;
    assert(!ip_temporal_pass(a,ln,&lx,a,&secondary,&alt));
    alt=lx;alt.surf_d=0;assert(!ip_temporal_pass(a,ln,&lx,a,&secondary,&alt));
    /* Compare semantic addresses, not frame-local surface ordinals. */
    Frame renumbered=*a;Surf *surfs=malloc(a->nsurf*sizeof *surfs);assert(surfs);
    memcpy(surfs,a->surf,a->nsurf*sizeof *surfs);renumbered.surf=surfs;
    uint8_t *arena=malloc(a->alen);assert(arena);memcpy(arena,a->arena,a->alen);renumbered.arena=arena;
    Surf swap=surfs[1];surfs[1]=surfs[2];surfs[2]=swap;
    InterpBlit bl;memcpy(&bl,arena+a->node[a->out_node].rec,sizeof bl);assert(bl.src==1);
    bl.src=2;memcpy(arena+a->node[a->out_node].rec,&bl,sizeof bl);
    alt=lx;alt.surf_c=2;assert(ip_temporal_pass(a,ln,&lx,&renumbered,ln,&alt));
    surfs[2].d.addr++;assert(!ip_temporal_pass(a,ln,&lx,&renumbered,ln,&alt));
    free(arena);free(surfs);free(mask);
    printf("eye-mask closure PASS: independent reachability left=%u right=%u shared=%u pruned=%u; semantic pass/address, wrong-eye, shared and secondary exclusions\n",left,right,shared,pruned);
}
#endif

int main(void) {
    size_t cap=64u<<20;
    Frame *full=build(0,1,0,cap),*lean=build(1,0,0,cap);
    assert(full->eligible&&lean->eligible&&full->kept_draws==32&&full->draws==33);
    compare(full,lean);
#if DVR_PROBE_EYE_MASKS
    compare_eye_masks(full,lean);
#endif
    size_t full_size=full->alen,lean_size=lean->alen;
    assert(full_size>lean_size);
#if DVR_PROBE_RAW_SWITCH
    assert(!full->raw_bytes_omitted&&lean->raw_bytes_omitted==full_size-lean_size);
#endif
    printf("abi32 ROp=%zu InterpDraw=%zu RRState=%zu RRVsf=%zu RREntry=%zu RecHdr=%zu Node=%zu\n",
           sizeof(ROp),sizeof(InterpDraw),sizeof(RRState),sizeof(RRVsf),sizeof(RREntry),sizeof(RecHdr),sizeof(Node));
    printf("provenance A/B PASS: kept=%u draws=%u raw_ops=%u full_arena=%zu lean_arena=%zu removed=%zu\n",
           full->kept,full->kept_draws,full->ops,full_size,lean_size,full_size-lean_size);
    drop(full);drop(lean);

    full=build(0,1,1,cap);lean=build(1,0,1,cap);
    assert(!full->eligible&&!lean->eligible&&full->why==INTERP_FB_UNCAPTURED_DEP);
    compare(full,lean);drop(full);drop(lean);
    /* Raw-only storage can exhaust a finite capture arena. The resolved
     * packet still fits at the exact measured lean size. */
    full=build(0,1,0,lean_size);lean=build(1,0,0,lean_size);
    assert(full->failed&&full->why==INTERP_FB_OVERFLOW&&lean->eligible);
    drop(full);drop(lean);
    puts("provenance negative tests PASS: missing seed remains rejected; raw-only overflow eliminated");
    return 0;
}
