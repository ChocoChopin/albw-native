#include "../dvr_command_journal.h"
#include "../render.h" /* actual ROp/marker representation */
#include <assert.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static DvrCmdTick tick(uint64_t t,uint64_t base) {
    return (DvrCmdTick){t,1,1,t*16666667u,base};
}
static DvrCmdLocation loc(uint32_t kind,uint64_t occ,uint64_t parent,
                          uint64_t source,uint32_t segment) {
    DvrCmdLocation l={.kind=kind,.occurrence=occ,.parent=parent,
        .source=source,.world=7,.camera=3,.pass=2};
    if (kind==DVR_CMD_RANGE || kind==DVR_CMD_TOKEN || kind==DVR_CMD_RETURN) l.at=(DvrCmdCursor){DVR_CMD_CURSOR_RAW,segment,0};
    if (kind==DVR_CMD_BLOB) l.at=(DvrCmdCursor){DVR_CMD_CURSOR_DECODED,0,0};
    if (parent) l.caller=(DvrCmdCursor){DVR_CMD_CURSOR_RAW,
        kind==DVR_CMD_RANGE && segment ? segment-1:0,0};
    return l;
}
static uint64_t seal(uint64_t t) { return tick(t,0).time_ns+500000u; }
static const DvrCmdVersion *ver(DvrCmdJournal *j,const DvrCmdFrame *f,unsigned i) {
    assert(i<f->event_count);
    const DvrCmdVersion *v=dvr_cmd_event_version(j,&f->events[i]);
    assert(v && v->generation==f->events[i].version.generation);
    return v;
}
static void check_range(const DvrCmdFrame *f,unsigned i,DvrCmdLocation where,
                        const void *bytes,unsigned size) {
    assert(i<f->event_count);
    const DvrCmdEvent *e=&f->events[i];
    assert(e->location.kind==where.kind && e->location.occurrence==where.occurrence &&
        e->location.parent==where.parent && e->location.source==where.source &&
        e->location.at.kind==where.at.kind && e->location.at.segment==where.at.segment &&
        e->location.at.offset==where.at.offset && e->location.caller.kind==where.caller.kind &&
        e->location.caller.segment==where.caller.segment && e->location.caller.offset==where.caller.offset &&
        e->location.world==where.world &&
        e->location.camera==where.camera && e->location.pass==where.pass);
    assert(e->size==size && e->offset<=f->byte_count && size<=f->byte_count-e->offset);
    assert(!memcmp(f->bytes+e->offset,bytes,size));
}
static unsigned disposed;
static void dispose(void *p,void *context) {
    assert(context==&disposed); ++disposed; free(p);
}
static void ownership(void) {
    DvrCmdJournal *j=dvr_cmd_create((DvrCmdLimits){32,2048,16,8192}); assert(j);
    const uint32_t tok=0x00a01234u, call=0x00a02345u, addr=0x20001000u, child=0x20002000u;
    /* Actual CALL marker followed by two return-slot words, then the
       continuation (one 8-byte unit). Both execution segments occupy the
       same native list buffer, which the next list reuses. */
    uint32_t root[6]={call,RENDER_MARK,1,0,tok,RENDER_MARK};
    uint32_t rawchild[2]={tok,RENDER_MARK};
    uint32_t orig_root[6],orig_child[2];
    memcpy(orig_root,root,sizeof root); memcpy(orig_child,rawchild,sizeof rawchild);
    ROp op={0}, call_op={0}; op.type=ROP_VS_FLOAT; op.unit=1; op.u.vsf.v[0]=12.f;
    call_op.type=ROP_CALL; call_op.u.call.addr=child; call_op.u.call.size=sizeof rawchild;
    DvrCmdRef a=dvr_cmd_version_copy(j,DVR_CMD_V_TOKEN,tok,&op,sizeof op);
    DvrCmdRef ca=dvr_cmd_version_copy(j,DVR_CMD_V_TOKEN,call,&call_op,sizeof call_op);
    ROp *blob=malloc(sizeof *blob); assert(blob); *blob=op;
    DvrCmdRef b=dvr_cmd_version_adopt(j,DVR_CMD_V_BLOB,child,blob,sizeof *blob,dispose,&disposed);
    uint8_t texture[32]; memset(texture,0x51,sizeof texture);
    DvrCmdRef r=dvr_cmd_version_copy(j,DVR_CMD_V_RESOURCE,0x20005000u,texture,sizeof texture);
    uint32_t *immutable=malloc(sizeof rawchild); assert(immutable); memcpy(immutable,rawchild,sizeof rawchild);
    DvrCmdRef ir=dvr_cmd_version_adopt(j,DVR_CMD_V_RANGE,child,immutable,sizeof rawchild,dispose,&disposed);
    assert(a.generation && ca.generation && b.generation && r.generation && ir.generation);
    assert(dvr_cmd_begin(j,tick(1,0)));
    uint32_t req[2]={addr,16};
    assert(dvr_cmd_append(j,loc(DVR_CMD_REQUEST,1,0,addr,0),req,sizeof req,DVR_CMD_NO_REF));
    assert(dvr_cmd_append(j,loc(DVR_CMD_RANGE,1,0,addr,0),root,16,DVR_CMD_NO_REF));
    assert(dvr_cmd_append(j,loc(DVR_CMD_TOKEN,1,0,call,0),NULL,0,ca));
    assert(dvr_cmd_append(j,loc(DVR_CMD_BLOB,2,1,child,0),NULL,0,b));
    DvrCmdLocation binding=loc(DVR_CMD_RESOURCE,2,1,0x20005000u,0);
    binding.at=(DvrCmdCursor){DVR_CMD_CURSOR_DECODED,0,0};
    assert(dvr_cmd_append(j,binding,NULL,0,r));
    assert(dvr_cmd_append(j,loc(DVR_CMD_RETURN,1,0,addr+8,0),root+2,4,DVR_CMD_NO_REF));
    assert(dvr_cmd_append(j,loc(DVR_CMD_RANGE,1,1,addr+16,1),root+4,8,DVR_CMD_NO_REF));
    assert(dvr_cmd_append(j,loc(DVR_CMD_TOKEN,1,0,tok,1),NULL,0,a));
    assert(dvr_cmd_append(j,loc(DVR_CMD_RANGE,3,0,child,0),NULL,0,ir));
    /* The same logical token/key can acquire a new generation. In-frame
       chronological bindings and exact retained handles disambiguate it. */
    op.u.vsf.v[0]=34.f;
    DvrCmdRef a2=dvr_cmd_version_copy(j,DVR_CMD_V_TOKEN,tok,&op,sizeof op);
    assert(a2.generation && a2.generation!=a.generation);
    assert(dvr_cmd_append(j,loc(DVR_CMD_TOKEN,3,0,tok,0),NULL,0,a2));
    assert(dvr_cmd_append(j,loc(DVR_CMD_PRESENT,5,0,addr,0),NULL,0,DVR_CMD_NO_REF));
    assert(dvr_cmd_version_release(j,a) && !dvr_cmd_version_release(j,a));
    assert(dvr_cmd_version_release(j,b));
    assert(dvr_cmd_version_release(j,r) && dvr_cmd_version_release(j,ir));
    assert(dvr_cmd_commit(j,seal(1)));
    memset(root,0x91,sizeof root); memset(rawchild,0x92,sizeof rawchild); memset(texture,0x93,sizeof texture);
    DvrCmdLease old=DVR_CMD_LEASE_INIT,pair=DVR_CMD_LEASE_INIT;
    assert(dvr_cmd_acquire(j,&old) && !old.previous);
    const DvrCmdFrame *f=old.current;
    check_range(f,0,loc(DVR_CMD_REQUEST,1,0,addr,0),req,sizeof req);
    assert(f->seal_ns==seal(1));
    check_range(f,1,loc(DVR_CMD_RANGE,1,0,addr,0),orig_root,16);
    check_range(f,5,loc(DVR_CMD_RETURN,1,0,addr+8,0),orig_root+2,4);
    check_range(f,6,loc(DVR_CMD_RANGE,1,1,addr+16,1),orig_root+4,8);
    assert(ver(j,f,2)->key==call && ((const ROp *)ver(j,f,2)->data)->u.call.addr==child);
    assert(ver(j,f,7)->key==tok && ((const ROp *)ver(j,f,7)->data)->u.vsf.v[0]==12.f);
    assert(f->events[7].location.at.segment==1 && f->events[7].location.at.offset==0);
    assert(ver(j,f,9)->key==tok && ((const ROp *)ver(j,f,9)->data)->u.vsf.v[0]==34.f);
    assert(ver(j,f,7)->generation!=ver(j,f,9)->generation);
    assert(ver(j,f,3)->data==blob && ((const ROp *)ver(j,f,3)->data)->u.vsf.v[0]==12.f);
    assert(ver(j,f,8)->data==immutable && !memcmp(immutable,orig_child,sizeof orig_child));
    assert(((const uint8_t *)ver(j,f,4)->data)[0]==0x51 && !disposed);
    assert(f->events[4].location.at.kind==DVR_CMD_CURSOR_DECODED);

    /* Root and continuation both reused, key reused, CALL selects raw
       marker storage now instead of the registered blob above. */
    root[0]=call; root[1]=RENDER_MARK; root[2]=1; root[3]=0x1234;
    root[4]=0x00a04567u; root[5]=RENDER_MARK; rawchild[0]=tok; rawchild[1]=RENDER_MARK;
    uint32_t new_root[6]; memcpy(new_root,root,sizeof root);
    DvrCmdRef r2=dvr_cmd_version_copy(j,DVR_CMD_V_RESOURCE,0x20005000u,texture,sizeof texture);
    assert(dvr_cmd_begin(j,tick(2,1)));
    /* Nominal range ends before the slot read. Never extend the root copy. */
    assert(dvr_cmd_append(j,loc(DVR_CMD_RANGE,1,0,addr,0),root,8,DVR_CMD_NO_REF));
    assert(dvr_cmd_append(j,loc(DVR_CMD_TOKEN,1,0,call,0),NULL,0,ca));
    assert(dvr_cmd_append(j,loc(DVR_CMD_RANGE,2,1,child,0),rawchild,8,DVR_CMD_NO_REF));
    assert(dvr_cmd_append(j,loc(DVR_CMD_TOKEN,2,1,tok,0),NULL,0,a2));
    binding.at=(DvrCmdCursor){DVR_CMD_CURSOR_RAW,0,0};
    assert(dvr_cmd_append(j,binding,NULL,0,r2));
    assert(dvr_cmd_append(j,loc(DVR_CMD_RETURN,1,0,addr+8,0),root+2,4,DVR_CMD_NO_REF));
    assert(dvr_cmd_append(j,loc(DVR_CMD_RANGE,1,1,addr+16,1),root+4,8,DVR_CMD_NO_REF));
    DvrCmdLocation stale=loc(DVR_CMD_TOKEN,1,0,root[4],1); stale.flags=DVR_CMD_TOKEN_STALE;
    assert(dvr_cmd_append(j,stale,NULL,0,DVR_CMD_NO_REF));
    assert(dvr_cmd_version_release(j,ca) && dvr_cmd_version_release(j,a2) && dvr_cmd_version_release(j,r2));
    assert(dvr_cmd_commit(j,seal(2)) && dvr_cmd_acquire(j,&pair));
    assert(pair.previous==old.current && dvr_cmd_can_apply(pair.current,&pair.previous->tick));
    assert(!dvr_cmd_can_apply(pair.current,NULL));
    memset(root,0,sizeof root);
    check_range(pair.current,0,loc(DVR_CMD_RANGE,1,0,addr,0),new_root,8);
    check_range(pair.current,5,loc(DVR_CMD_RETURN,1,0,addr+8,0),new_root+2,4);
    check_range(pair.current,6,loc(DVR_CMD_RANGE,1,1,addr+16,1),new_root+4,8);
    uint32_t observed_units=0;
    assert(dvr_cmd_return_value(j,pair.current,&pair.current->events[0],&pair.current->events[5],&observed_units) && observed_units==1);
    assert(dvr_cmd_return_value(j,pair.previous,&pair.previous->events[1],&pair.previous->events[5],&observed_units) && observed_units==1);
    DvrCmdEvent wrong_return=pair.current->events[5]; wrong_return.location.source+=4;
    assert(!dvr_cmd_return_value(j,pair.current,&pair.current->events[0],&wrong_return,&observed_units));
    wrong_return=pair.current->events[5]; wrong_return.location.at.offset=4;
    assert(!dvr_cmd_return_value(j,pair.current,&pair.current->events[0],&wrong_return,&observed_units));
    check_range(pair.previous,1,loc(DVR_CMD_RANGE,1,0,addr,0),orig_root,16);
    assert(ver(j,pair.current,3)->generation==ver(j,pair.previous,9)->generation);
    assert(ver(j,pair.current,4)->generation!=ver(j,pair.previous,4)->generation);
    assert(((const uint8_t *)ver(j,pair.current,4)->data)[0]==0x93);
    assert(pair.current->events[7].location.flags==DVR_CMD_TOKEN_STALE &&
           !dvr_cmd_event_version(j,&pair.current->events[7]));
    dvr_cmd_cut(j); dvr_cmd_collect(j);
    DvrCmdLease no=DVR_CMD_LEASE_INIT; assert(!dvr_cmd_acquire(j,&no) && !disposed);
    assert(!dvr_cmd_destroy(j));
    dvr_cmd_release(j,&pair); dvr_cmd_collect(j); assert(!disposed);
    assert(ver(j,old.current,3)->data==blob);
    dvr_cmd_release(j,&old); dvr_cmd_release(j,&old); dvr_cmd_collect(j);
    assert(disposed==2 && !dvr_cmd_stats(j).live_versions);
    assert(dvr_cmd_destroy(j));
    puts("ownership: exact root/CALL/continuation bytes, ordered token reuse, decoded/raw choice, adopted and copied resource generations PASS");
}

static int emit(DvrCmdJournal *j,DvrCmdTick t) {
    if (!dvr_cmd_begin(j,t)) return 0;
    uint64_t payload=t.tick*37u;
    DvrCmdRef r=dvr_cmd_version_copy(j,DVR_CMD_V_RESOURCE,0x55,&payload,sizeof payload);
    if (!r.generation) { dvr_cmd_abort(j); return 0; }
    int ok=dvr_cmd_append(j,loc(DVR_CMD_RESOURCE,1,0,0x55,0),&payload,sizeof payload,r);
    assert(dvr_cmd_version_release(j,r));
    int committed=dvr_cmd_commit(j,t.time_ns+500000u);
    assert(ok || !committed);
    return committed;
}
static void verify(DvrCmdJournal *j,const DvrCmdLease *l) {
    assert(l->current);
    const DvrCmdFrame *f[2]={l->previous,l->current};
    for (unsigned i=0;i<2;i++) if (f[i]) {
        uint64_t value=f[i]->tick.tick*37u;
        assert(f[i]->event_count==1 && f[i]->byte_count==sizeof value);
        assert(!memcmp(f[i]->bytes,&value,sizeof value));
        assert(ver(j,f[i],0)->size==sizeof value && !memcmp(ver(j,f[i],0)->data,&value,sizeof value));
    }
    if (l->previous) {
        assert(!l->held_after_loss && l->previous->tick.tick+1==l->current->tick.tick);
        assert(l->previous->tick.scene==l->current->tick.scene && l->previous->tick.cut==l->current->tick.cut);
    }
}
static void pressure(void) {
    DvrCmdJournal *j=dvr_cmd_create((DvrCmdLimits){8,128,16,1024}); assert(j);
    DvrCmdLease a=DVR_CMD_LEASE_INIT,b=DVR_CMD_LEASE_INIT,c=DVR_CMD_LEASE_INIT;
    assert(!dvr_cmd_acquire(j,&a));
    assert(emit(j,tick(1,0)) && emit(j,tick(2,1)) && dvr_cmd_acquire(j,&a));
    assert(emit(j,tick(3,2)) && emit(j,tick(4,3)) && dvr_cmd_acquire(j,&b));
    assert(!dvr_cmd_acquire(j,&c));
    assert(emit(j,tick(5,4)) && !emit(j,tick(6,5))); /* all 5 slots protected */
    verify(j,&a); verify(j,&b);
    dvr_cmd_release(j,&a);
    assert(dvr_cmd_acquire(j,&c) && c.held_after_loss && !c.previous && c.current->tick.tick==5);
    verify(j,&c); dvr_cmd_release(j,&c);
    assert(!emit(j,tick(7,5))); /* must not bridge a lost update */
    assert(emit(j,tick(8,0)) && dvr_cmd_acquire(j,&c) && !c.previous && !c.held_after_loss);
    assert(dvr_cmd_can_apply(c.current,NULL)); dvr_cmd_release(j,&c);
    assert(emit(j,tick(9,8)) && dvr_cmd_acquire(j,&c) && c.previous);
    assert(dvr_cmd_can_apply(c.current,&c.previous->tick));
    assert(!dvr_cmd_can_apply(c.current,&b.current->tick)); verify(j,&b);
    dvr_cmd_release(j,&b); dvr_cmd_release(j,&c);
    DvrCmdTick changed=tick(10,9); changed.scene=2;
    assert(!emit(j,changed) && !dvr_cmd_acquire(j,&a));
    changed.tick=11; changed.base_tick=0; assert(emit(j,changed) && dvr_cmd_acquire(j,&a));
    assert(!a.previous && a.current->tick.scene==2); dvr_cmd_release(j,&a);
    assert(dvr_cmd_stats(j).lost==3 && dvr_cmd_destroy(j));
    puts("pressure: two leases, all slots protected, held sample, rejected delta across gap, independent rebase, scene cut PASS");
}

static void bounds(void) {
    DvrCmdJournal *j=dvr_cmd_create((DvrCmdLimits){1,8,1,8}); assert(j);
    uint64_t v=3;
    DvrCmdRef r=dvr_cmd_version_copy(j,DVR_CMD_V_RESOURCE,1,&v,8); assert(r.generation);
    assert(dvr_cmd_begin(j,tick(1,0)));
    assert(dvr_cmd_append(j,loc(DVR_CMD_RESOURCE,1,0,1,0),&v,8,r));
    assert(dvr_cmd_version_release(j,r) && dvr_cmd_commit(j,seal(1)));
    DvrCmdLease l=DVR_CMD_LEASE_INIT; assert(dvr_cmd_acquire(j,&l));
    unsigned before=disposed; uint64_t *p=malloc(8); assert(p); *p=4;
    assert(!dvr_cmd_version_adopt(j,DVR_CMD_V_RESOURCE,1,p,8,dispose,&disposed).generation);
    assert(disposed==before && *p==4); /* failed adopt leaves ownership */
    dvr_cmd_cut(j); dvr_cmd_collect(j);
    assert(!dvr_cmd_version_copy(j,DVR_CMD_V_RESOURCE,1,&v,8).generation);
    assert(*(const uint64_t *)ver(j,l.current,0)->data==3); dvr_cmd_release(j,&l);
    dvr_cmd_collect(j);
    DvrCmdRef n=dvr_cmd_version_adopt(j,DVR_CMD_V_RESOURCE,1,p,8,dispose,&disposed);
    assert(n.slot==r.slot && n.generation!=r.generation);
    assert(!dvr_cmd_version_release(j,r));
    assert(dvr_cmd_begin(j,tick(2,0)));
    assert(!dvr_cmd_append(j,loc(DVR_CMD_RESOURCE,1,0,1,0),NULL,0,r));
    assert(!dvr_cmd_commit(j,seal(2)) && !dvr_cmd_acquire(j,&l));
    assert(dvr_cmd_begin(j,tick(3,0)));
    assert(!dvr_cmd_append(j,loc(DVR_CMD_RESOURCE,1,0,2,0),NULL,0,n)); /* wrong key */
    assert(!dvr_cmd_commit(j,seal(3)));
    assert(dvr_cmd_begin(j,tick(4,0)));
    assert(dvr_cmd_append(j,loc(DVR_CMD_RESOURCE,1,0,1,0),&v,8,n));
    assert(!dvr_cmd_append(j,loc(DVR_CMD_PRESENT,2,0,0,0),NULL,0,DVR_CMD_NO_REF));
    assert(!dvr_cmd_commit(j,seal(4))); /* event overflow must never publish partial sample */
    assert(dvr_cmd_begin(j,tick(5,0)));
    uint8_t oversized[9]={0};
    assert(!dvr_cmd_append(j,loc(DVR_CMD_RANGE,1,0,1,0),oversized,sizeof oversized,DVR_CMD_NO_REF));
    assert(!dvr_cmd_commit(j,seal(5)));
    assert(dvr_cmd_version_release(j,n) && disposed==before+1);
    assert(dvr_cmd_stats(j).peak_versions==1 && dvr_cmd_stats(j).peak_version_bytes==8);
    assert(dvr_cmd_destroy(j));
    puts("bounds: exact version count/byte cap, failed adopt, slot generation reuse, stale/key/overflow rejection PASS");
}

static void empty_blob(void) {
    DvrCmdJournal *j=dvr_cmd_create((DvrCmdLimits){4,32,1,8}); assert(j);
    DvrCmdRef r=dvr_cmd_version_copy(j,DVR_CMD_V_BLOB,0x1000,NULL,0); assert(r.generation);
    assert(dvr_cmd_begin(j,tick(1,0)));
    assert(dvr_cmd_append(j,loc(DVR_CMD_BLOB,2,1,0x1000,0),NULL,0,r));
    assert(dvr_cmd_version_release(j,r) && dvr_cmd_commit(j,seal(1)));
    DvrCmdLease l=DVR_CMD_LEASE_INIT; assert(dvr_cmd_acquire(j,&l));
    const DvrCmdVersion *v=ver(j,l.current,0);
    assert(v->kind==DVR_CMD_V_BLOB && !v->size && !v->data);
    dvr_cmd_release(j,&l); assert(dvr_cmd_destroy(j));
}

static void chains(void) {
    DvrCmdJournal *j=dvr_cmd_create((DvrCmdLimits){8,128,2,128}); assert(j);
    uint32_t root[2]={0x1234,RENDER_MARK}, tail[2]={0x5678,RENDER_MARK}, units=1;
    DvrCmdLocation first=loc(DVR_CMD_RANGE,1,0,0x1000,0),
        ret=loc(DVR_CMD_RETURN,1,0,0x1008,0), next=loc(DVR_CMD_RANGE,1,1,0x1010,1);
    assert(dvr_cmd_begin(j,tick(1,0)));
    assert(dvr_cmd_append(j,first,root,8,DVR_CMD_NO_REF));
    assert(!dvr_cmd_append(j,next,tail,8,DVR_CMD_NO_REF)); /* missing slot */
    assert(!dvr_cmd_commit(j,seal(1)));
    assert(dvr_cmd_begin(j,tick(2,0)));
    assert(dvr_cmd_append(j,first,root,8,DVR_CMD_NO_REF));
    assert(dvr_cmd_append(j,ret,&units,4,DVR_CMD_NO_REF));
    assert(!dvr_cmd_commit(j,seal(2))); /* missing continuation */
    for (uint64_t t=3;t<=5;t++) {
        DvrCmdLocation wrong=next; unsigned size=8;
        if (t==3) wrong.source+=4;
        if (t==4) wrong.caller.offset=4;
        if (t==5) size=4;
        assert(dvr_cmd_begin(j,tick(t,0)));
        assert(dvr_cmd_append(j,first,root,8,DVR_CMD_NO_REF));
        assert(dvr_cmd_append(j,ret,&units,4,DVR_CMD_NO_REF));
        assert(!dvr_cmd_append(j,wrong,tail,size,DVR_CMD_NO_REF));
        assert(!dvr_cmd_commit(j,seal(t)));
    }
    for (uint64_t t=6;t<=7;t++) {
        units=t==6?0:DVR_CMD_RETURN_MAX_UNITS+1;
        assert(dvr_cmd_begin(j,tick(t,0)));
        assert(dvr_cmd_append(j,first,root,8,DVR_CMD_NO_REF));
        assert(dvr_cmd_append(j,ret,&units,4,DVR_CMD_NO_REF));
        assert(dvr_cmd_commit(j,seal(t))); /* native stop, not missing storage */
        DvrCmdLease l=DVR_CMD_LEASE_INIT; assert(dvr_cmd_acquire(j,&l));
        check_range(l.current,1,ret,&units,4);
        uint32_t value=0; assert(dvr_cmd_return_value(j,l.current,&l.current->events[0],&l.current->events[1],&value) && value==units);
        dvr_cmd_release(j,&l);
    }
    assert(dvr_cmd_destroy(j));
    puts("chain metadata: outside nominal range, missing/wrong source/cursor/size rejection, zero/oversized native stop PASS");
}

enum { ROUNDS=1000 };
typedef struct { DvrCmdJournal *j; uint32_t round,ready,retire,retired; } Race;
static void *consume(void *ctx) {
    Race *r=ctx;
    for (unsigned n=1;n<=ROUNDS;n++) {
        while (__atomic_load_n(&r->round,__ATOMIC_ACQUIRE)<n) sched_yield();
        DvrCmdLease l=DVR_CMD_LEASE_INIT;
        while (!dvr_cmd_acquire(r->j,&l)) sched_yield();
        verify(r->j,&l);
        __atomic_add_fetch(&r->ready,1,__ATOMIC_RELEASE);
        while (__atomic_load_n(&r->retire,__ATOMIC_ACQUIRE)<n) { verify(r->j,&l); sched_yield(); }
        verify(r->j,&l); dvr_cmd_release(r->j,&l);
        __atomic_add_fetch(&r->retired,1,__ATOMIC_RELEASE);
    }
    return NULL;
}
static void concurrent(void) {
    Race r={.j=dvr_cmd_create((DvrCmdLimits){8,128,16,1024})}; assert(r.j);
    assert(emit(r.j,tick(1,0)) && emit(r.j,tick(2,1)));
    pthread_t t[2]; assert(!pthread_create(&t[0],NULL,consume,&r));
    assert(!pthread_create(&t[1],NULL,consume,&r));
    uint64_t last=2;
    for (unsigned n=1;n<=ROUNDS;n++) {
        __atomic_store_n(&r.round,n,__ATOMIC_RELEASE);
        while (__atomic_load_n(&r.ready,__ATOMIC_ACQUIRE)<2*n) sched_yield();
        for (unsigned k=0;k<8;k++) { ++last; assert(emit(r.j,tick(last,last-1))); }
        __atomic_store_n(&r.retire,n,__ATOMIC_RELEASE);
        while (__atomic_load_n(&r.retired,__ATOMIC_ACQUIRE)<2*n) sched_yield();
    }
    assert(!pthread_join(t[0],NULL) && !pthread_join(t[1],NULL));
    DvrCmdStats s=dvr_cmd_stats(r.j); assert(s.published==last && !s.lost && dvr_cmd_destroy(r.j));
    printf("concurrent: %llu publications, %u pair leases, peak %u versions/%zu bytes PASS\n",
        (unsigned long long)s.published, r.retired,s.peak_versions,s.peak_version_bytes);
}
enum { SUBMISSION_ROUNDS=120 };
typedef struct { DvrCmdJournal *j; unsigned phase,ack; } SubmissionRace;
static void await_phase(const unsigned *p,unsigned phase){
    while(__atomic_load_n(p,__ATOMIC_ACQUIRE)<phase)sched_yield();
}
static void *consume_submissions(void *context){
    SubmissionRace *r=context;
    for(unsigned n=0;n<SUBMISSION_ROUNDS;n++){
        unsigned phase=3*n+1;
        await_phase(&r->phase,phase);
        DvrCmdSubmissionLease l={0};
        while(!dvr_cmd_submission_acquire(r->j,&l))sched_yield();
        assert(dvr_cmd_submission_snapshot(r->j,&l)==DVR_CMD_SUBMISSION_OPEN);
        assert(l.view.event_count==2&&!l.view.seal_ns);
        DvrCmdFrame first=l.view;
        const DvrCmdVersion *v=ver(r->j,&first,0);
        assert(v->size==sizeof n&&!memcmp(v->data,&n,sizeof n));
        __atomic_store_n(&r->ack,phase,__ATOMIC_RELEASE);
        await_phase(&r->phase,phase+1);
        assert(dvr_cmd_submission_snapshot(r->j,&l)==DVR_CMD_SUBMISSION_OPEN);
        assert(l.view.event_count==3&&!l.view.seal_ns&&l.view.events==first.events&&l.view.bytes==first.bytes);
        assert(first.event_count==2&&!memcmp(v->data,&n,sizeof n));
        __atomic_store_n(&r->ack,phase+1,__ATOMIC_RELEASE);
        await_phase(&r->phase,phase+2);
        enum DvrCmdSubmissionState state=dvr_cmd_submission_snapshot(r->j,&l);
        if(n%3==0)assert(state==DVR_CMD_SUBMISSION_SEALED&&l.view.event_count==4&&l.view.seal_ns==seal(first.tick.tick));
        else assert(state==DVR_CMD_SUBMISSION_LOST);
        /* Abort, cut and slot pressure cannot reclaim this immutable prefix
         * or its version while the reader still owns the exact lease. */
        check_range(&first,1,loc(DVR_CMD_OBSERVATION,2,0,0,0),&n,sizeof n);
        assert(ver(r->j,&first,0)==v&&!memcmp(v->data,&n,sizeof n));
        dvr_cmd_submission_release(r->j,&l);
        __atomic_store_n(&r->ack,phase+2,__ATOMIC_RELEASE);
    }
    return NULL;
}
static void concurrent_submissions(void){
    SubmissionRace r={.j=dvr_cmd_create((DvrCmdLimits){8,128,16,1024})};assert(r.j);
    pthread_t thread;assert(!pthread_create(&thread,NULL,consume_submissions,&r));
    uint64_t t=0;
    for(unsigned n=0;n<SUBMISSION_ROUNDS;n++){
        assert(emit(r.j,tick(++t,0)));
        ++t;assert(dvr_cmd_begin(r.j,tick(t,t-1)));
        DvrCmdRef v=dvr_cmd_version_copy(r.j,DVR_CMD_V_RESOURCE,1,&n,sizeof n);assert(v.generation);
        assert(dvr_cmd_append(r.j,loc(DVR_CMD_RESOURCE,1,0,1,0),NULL,0,v));
        assert(dvr_cmd_version_release(r.j,v));
        assert(dvr_cmd_append(r.j,loc(DVR_CMD_OBSERVATION,2,0,0,0),&n,sizeof n,DVR_CMD_NO_REF));
        assert(dvr_cmd_submission_publish(r.j));
        unsigned phase=3*n+1;__atomic_store_n(&r.phase,phase,__ATOMIC_RELEASE);
        await_phase(&r.ack,phase);
        assert(dvr_cmd_append(r.j,loc(DVR_CMD_OBSERVATION,3,0,0,0),&n,sizeof n,DVR_CMD_NO_REF));
        assert(dvr_cmd_submission_publish(r.j));
        __atomic_store_n(&r.phase,phase+1,__ATOMIC_RELEASE);
        await_phase(&r.ack,phase+1);
        if(n%3==0){
            assert(dvr_cmd_append(r.j,loc(DVR_CMD_PRESENT,4,0,0,0),NULL,0,DVR_CMD_NO_REF));
            assert(dvr_cmd_commit(r.j,seal(t)));
        }else if(n%3==1)dvr_cmd_abort(r.j);else dvr_cmd_cut(r.j);
        DvrCmdSubmissionLease missing={0};assert(!dvr_cmd_submission_acquire(r.j,&missing));
        for(unsigned k=0;k<8;k++)assert(emit(r.j,tick(++t,0)));
        dvr_cmd_collect(r.j);
        __atomic_store_n(&r.phase,phase+2,__ATOMIC_RELEASE);
        await_phase(&r.ack,phase+2);
    }
    assert(!pthread_join(thread,NULL));assert(dvr_cmd_destroy(r.j));
    puts("original submissions: concurrent growing immutable prefixes, sealed/abort/cut state and retained version ownership under slot pressure PASS");
}

static void benchmark(void) {
    enum { TICKS=3000, RANGES=32, RANGE_BYTES=2048, BINDINGS=64 };
    DvrCmdJournal *j=dvr_cmd_create((DvrCmdLimits){RANGES+BINDINGS,RANGES*RANGE_BYTES,8,1024}); assert(j);
    uint8_t data[RANGE_BYTES]; memset(data,0xab,sizeof data);
    uint64_t immutable=17;
    DvrCmdRef v=dvr_cmd_version_copy(j,DVR_CMD_V_RESOURCE,1,&immutable,sizeof immutable); assert(v.generation);
    clock_t start=clock();
    for (uint64_t t=1;t<=TICKS;t++) {
        data[0]=(uint8_t)t;
        assert(dvr_cmd_begin(j,tick(t,0)));
        for (unsigned i=0;i<RANGES;i++)
            assert(dvr_cmd_append(j,loc(DVR_CMD_RANGE,i+1,0,0x20001000u+i*RANGE_BYTES,0),data,RANGE_BYTES,DVR_CMD_NO_REF));
        for (unsigned i=0;i<BINDINGS;i++)
            assert(dvr_cmd_append(j,loc(DVR_CMD_RESOURCE,RANGES+i+1,0,1,0),NULL,0,v));
        assert(dvr_cmd_commit(j,seal(t)));
    }
    double ms=1000.*(double)(clock()-start)/CLOCKS_PER_SEC;
    DvrCmdStats s=dvr_cmd_stats(j);
    assert(s.published==TICKS && s.range_bytes_copied==(uint64_t)TICKS*RANGES*RANGE_BYTES &&
           s.version_bytes_copied==sizeof immutable && s.live_versions==1);
    printf("synthetic cost: %u ticks, %u events/tick, %u range bytes/tick, %.6f ms/tick clock(), %llu bytes copied total, %llu version bytes, event sizeof=%zu\n",
        TICKS,RANGES+BINDINGS,RANGES*RANGE_BYTES,ms/TICKS,(unsigned long long)s.range_bytes_copied,
        (unsigned long long)s.version_bytes_copied,sizeof(DvrCmdEvent));
    assert(dvr_cmd_version_release(j,v) && dvr_cmd_destroy(j));
}
int main(void) {
    ownership(); pressure(); bounds(); empty_blob(); chains(); concurrent(); concurrent_submissions(); benchmark(); return 0;
}
