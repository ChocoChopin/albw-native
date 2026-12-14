#define _GNU_SOURCE
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include "fraglight.h"
#include "interp.h"
#include "dvr_lut_row_memo.h"

typedef unsigned GLuint;
static unsigned invalidations,keyed_calls;
static RFragState frag;
void interp_notify_inval(void) { invalidations++; }
RFragState *render_frag_state(void) { return &frag; }
void render_frag_dirty(void) {}

/* Actual production fraglight registry, logical mutation, snapshot. */
#include "fl_exact.inc"
static size_t g_arena_max=64u<<20;
/* Actual production capture arena and keyed row storage, with the public
 * wrapper below counting calls rather than measuring elapsed time. */
#include "ip_exact.inc"
uint32_t interp_cap_keyed(uint64_t key,const void *p,size_t n) {
    keyed_calls++;return fixture_keyed(key,p,n);
}

static DvrLutRowMemo memo;
static uint64_t epoch;
static unsigned hits,misses;
static void frame_begin(void) {
    Frame *f=&g_fr[0];
    free(f->arena);free(f->kkey);free(f->koff);memset(f,0,sizeof *f);
    f->alen=8;f->state=FR_BUILDING;g_build=0;g_cap_on=1;epoch++;
    /* Intentionally retain memo: a new epoch must prevent old offsets
     * from matching even if the allocator reuses the arena address. */
}

static void set_bind(unsigned row,uint32_t handle) {
    FLLutBind b={.id=(uint8_t)row,.lut=handle};ROp op=fraglight_op(FL_LUT,&b,sizeof b);fraglight_exec(&op);
}
static void set_env(unsigned ambient) {
    FLEnv e={.enable=1,.nlights=1,.ambient={(uint8_t)ambient,3,4}};
    ROp op=fraglight_op(FL_ENV,&e,sizeof e);fraglight_exec(&op);
}

/* The new path preserves actual logical snapshot construction and row
 * locking; only memoizes the offset vector. The exact original loop body
 * remains the miss path (same g_mx, keys, version bounds and errors). */
static void snapshot_memo(FLSnap *s) {
    Frame *f=ip_building();assert(f);
    fl_snap_logical(s);
    pthread_mutex_lock(&g_mx);
    if(!f->failed && dvr_lut_row_memo_get(&memo,epoch,g_lut_ver_next,g_nlut,S.bound,f->alen,s->row_off)){
        hits++;
    }else{
        misses++;
        for(int i=0;i<24;i++){
            uint32_t h=S.bound[i];
            if(!h||h>g_nlut||h>g_capver)continue;
            s->row_off[i]=interp_cap_keyed(FL_ROW_KEY(g_lut_ver[h-1]),g_lut[h-1].e,sizeof g_lut[h-1].e);
            if(!s->row_off[i])interp_cap_fail(INTERP_FB_OVERFLOW);
        }
        if(!f->failed)assert(dvr_lut_row_memo_put(&memo,epoch,g_lut_ver_next,g_nlut,S.bound,s->row_off,f->alen));
    }
    pthread_mutex_unlock(&g_mx);
}

static FLSnap check(unsigned want_hit,unsigned *direct_calls,unsigned *memo_calls) {
    FLSnap a,b;
    unsigned before=keyed_calls,old_hits=hits;
    fraglight_snapshot(&a);*direct_calls+=keyed_calls-before;
    before=keyed_calls;snapshot_memo(&b);*memo_calls+=keyed_calls-before;
    assert(hits-old_hits==want_hit&&!ip_building()->failed);
    assert(!memcmp(&a,&b,sizeof a));
    for(unsigned i=0;i<24;i++)if(a.row_off[i]){
        const RecHdr *hdr=ip_rec_hdr(ip_building(),a.row_off[i]);
        assert(hdr->type==REC_KEYED&&hdr->len==DVR_LUT_ROW_BYTES);
        assert(!memcmp(ip_building()->arena+a.row_off[i],g_lut[S.bound[i]-1].e,DVR_LUT_ROW_BYTES));
    }
    return b;
}

int main(void) {
    float a[256][2],b[256][2];
    for(unsigned i=0;i<256;i++){a[i][0]=(float)i/256.f;a[i][1]=.125f;b[i][0]=1.f-a[i][0];b[i][1]=-.125f;}
    fraglight_reset();fraglight_lut_set(0x1000,a);fraglight_lut_set(0x2000,b);
    assert(g_nlut==2&&fraglight_lut_find(0x1000)==1);
    for(unsigned i=0;i<24;i++)set_bind(i,i%4==0?0:i%3==0?2:1);
    set_bind(23,3); /* handle currently invalid, becomes valid below */
    frame_begin();unsigned direct=0,optimized=0;
    FLSnap first=check(0,&direct,&optimized);assert(!first.row_off[23]);
    for(unsigned i=0;i<100;i++){
        set_env(i); /* logical state changes while row offsets stay exact */
        FLSnap s=check(1,&direct,&optimized);assert(s.env.ambient[0]==i);
    }
    uint64_t stamp=g_lut_ver_next;
    fraglight_lut_set(0x1000,a);assert(g_lut_ver_next==stamp);
    check(1,&direct,&optimized);
    uint32_t old=first.row_off[1];unsigned inval=invalidations;
    fraglight_lut_set(0x1000,b);assert(invalidations==inval+1);
    FLSnap changed=check(0,&direct,&optimized);
    assert(changed.row_off[1]!=old&&!memcmp(ip_building()->arena+old,a,sizeof a));
    /* New handle is not a retained-content invalidation, but the bound
     * previously invalid row now resolves. Memo must miss regardless. */
    inval=invalidations;fraglight_lut_set(0x3000,a);assert(invalidations==inval);
    FLSnap valid=check(0,&direct,&optimized);assert(valid.row_off[23]);
    set_bind(1,2);check(0,&direct,&optimized);
    void *saved=NULL;size_t n=fraglight_export(&saved);assert(saved&&n);
    inval=invalidations;assert(!fraglight_import(saved,n)&&invalidations==inval+1);free(saved);
    check(0,&direct,&optimized);check(1,&direct,&optimized);
    /* Import an empty registry: next-version may stay constant, but count
     * changes. Never replay stale nonzero offsets for invalid handles. */
    uint8_t empty[12]={0};memcpy(empty,"FLR2",4);stamp=g_lut_ver_next;
    assert(!fraglight_import(empty,sizeof empty)&&g_lut_ver_next==stamp&&g_nlut==0);
    FLSnap none=check(0,&direct,&optimized);
    for(unsigned i=0;i<24;i++)assert(!none.row_off[i]);
    check(1,&direct,&optimized);
    fraglight_lut_set(0x1000,a);check(0,&direct,&optimized);
    frame_begin();check(0,&direct,&optimized);check(1,&direct,&optimized);
    assert(hits&&misses&&direct>optimized);
    /* Failure: new frame cap cannot hold a row; do not memoize the failed
     * zero offset, and do not use any old memo on this epoch. */
    frame_begin();g_arena_max=32;FLSnap failure;
    snapshot_memo(&failure);assert(ip_building()->failed&&ip_building()->why==INTERP_FB_OVERFLOW);
    assert(memo.capture_epoch!=epoch);
    uint32_t offsets[24]={0};
    assert(!dvr_lut_row_memo_put(&memo,epoch,g_lut_ver_next,g_nlut,S.bound,offsets,32));
    assert(!dvr_lut_row_memo_get(&memo,epoch,g_lut_ver_next,g_nlut,S.bound,32,offsets));
    assert(!dvr_lut_row_stamp_valid(epoch,UINT64_C(1)<<56));
    printf("lut_row_memo PASS: exact FLSnap=%zu B, memo=%zu B, hits=%u misses=%u keyed calls direct=%u memo=%u; replacement/new handle/bind/import/empty import/frame reset/overflow pass\n",
           sizeof(FLSnap),sizeof memo,hits,misses,direct,optimized);
    frame_begin();free(g_lut);free(g_mat);free(g_lut_ver);return 0;
}
