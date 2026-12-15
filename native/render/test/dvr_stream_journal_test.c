/* Real producer journal -> production consumer walker, including disjoint
 * return spans and version changes at exact raw/decoded op occurrences. */
#include "../dvr_stream_journal.h"
#include "dvr_command_payloads.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct { unsigned n, begins, success, failures; unsigned log[32]; } Fixture;
static void log_value(Fixture *f,unsigned v) { assert(f->n<32); f->log[f->n++]=v; }
static int begin(void *ctx,const DvrCmdFrame *frame) {
    Fixture *f=ctx; ++f->begins; f->n=0; assert(frame->seal_ns>=frame->tick.time_ns); return 1;
}
static int event(void *ctx,const DvrCmdEvent *e,const void *b,const DvrCmdVersion *v) {
    Fixture *f=ctx;
    if (e->location.kind==DVR_CMD_RESOURCE) {
        assert(v&&v->size==sizeof(unsigned)); unsigned x; memcpy(&x,v->data,sizeof x); log_value(f,x);
    } else if(e->location.kind==DVR_CMD_PRESENT) { assert(!v&&!b); log_value(f,900); }
    else if(e->location.kind==DVR_CMD_REQUEST) log_value(f,800);
    else return 0;
    return 1;
}
static int operation(void *ctx,const DvrCmdLocation *loc,const ROp *op) {
    Fixture *f=ctx;
    assert(loc->at.kind==DVR_CMD_CURSOR_RAW||loc->at.kind==DVR_CMD_CURSOR_DECODED);
    log_value(f,op->type); return 1;
}
static int end(void *ctx,int success) { Fixture *f=ctx; if(success)++f->success; else ++f->failures; return 1; }
static const DvrStreamInterpreterOps ops={.begin=begin,.event=event,.op=operation,.end=end};

static DvrCmdLocation raw(uint64_t occ,uint64_t source,unsigned type,unsigned offset) {
    return (DvrCmdLocation){.occurrence=occ,.source=source,.kind=type,
        .at={DVR_CMD_CURSOR_RAW,0,offset}};
}
static void append(DvrCmdJournal *j,DvrCmdLocation loc,const void *bytes,unsigned size,DvrCmdRef ref) {
    assert(dvr_cmd_append(j,loc,bytes,size,ref));
}
static DvrCmdRef token(DvrCmdJournal *j,unsigned t,ROp op) {
    DvrCmdRef r=dvr_cmd_version_copy(j,DVR_CMD_V_TOKEN,t,&op,dvr_cmd_token_size(&op)); assert(r.generation); return r;
}
static DvrCmdRef resource(DvrCmdJournal *j,unsigned key,unsigned value) {
    DvrCmdRef r=dvr_cmd_version_copy(j,DVR_CMD_V_RESOURCE,key,&value,sizeof value); assert(r.generation); return r;
}
static DvrStreamFrameResult apply(DvrCmdJournal *j,DvrStreamInterpreter *i,Fixture *f,DvrStreamWalkStats *s) {
    DvrCmdLease l=DVR_CMD_LEASE_INIT; assert(dvr_cmd_acquire(j,&l));
    DvrStreamFrameResult r=dvr_stream_interpreter_apply(i,j,l.current,&ops,f,100,s);
    dvr_cmd_release(j,&l); return r;
}

int main(void) {
    DvrCmdJournal *j=dvr_cmd_create((DvrCmdLimits){128,4096,64,65536});
    DvrStreamInterpreter *i=dvr_stream_interpreter_create(32);
    assert(j&&i);
    DvrCmdRef a=token(j,1,(ROp){.type=ROP_VS_FLOAT});
    DvrCmdRef b=token(j,2,(ROp){.type=ROP_CALL,.u.call={.addr=0x2000,.size=64}});
    DvrCmdRef later=token(j,1,(ROp){.type=ROP_FOG});
    DvrCmdRef res1=resource(j,55,501),res2=resource(j,55,502);
    const ROp decoded[]={{.type=ROP_PROGRAM},{.type=ROP_DRAW}};
    DvrCmdRef blob=dvr_cmd_version_copy(j,DVR_CMD_V_BLOB,0x2000,decoded,sizeof decoded);
    assert(blob.generation);
    assert(dvr_cmd_begin(j,(DvrCmdTick){.tick=1,.scene=4,.cut=5,.time_ns=100}));
    const uint32_t initial[]={1,RENDER_MARK,2,RENDER_MARK};
    append(j,raw(10,0x1000,DVR_CMD_RANGE,0),initial,sizeof initial,DVR_CMD_NO_REF);
    append(j,raw(10,1,DVR_CMD_TOKEN,0),NULL,0,a);
    append(j,raw(10,55,DVR_CMD_RESOURCE,0),NULL,0,res1);
    append(j,raw(10,2,DVR_CMD_TOKEN,8),NULL,0,b);
    DvrCmdLocation child={.occurrence=11,.parent=10,.source=0x2000,.kind=DVR_CMD_BLOB,
        .at={DVR_CMD_CURSOR_DECODED,0,0},.caller={DVR_CMD_CURSOR_RAW,0,8}};
    append(j,child,NULL,0,blob);
    DvrCmdLocation binding=child; binding.kind=DVR_CMD_RESOURCE; binding.source=55; binding.at.offset=1;
    append(j,binding,NULL,0,res2);
    uint32_t units=2;
    append(j,raw(10,0x1010,DVR_CMD_RETURN,8),&units,sizeof units,DVR_CMD_NO_REF);
    const uint32_t tail[]={1,RENDER_MARK,99,RENDER_MARK};
    DvrCmdLocation cont=raw(10,0x1018,DVR_CMD_RANGE,0); cont.parent=10; cont.at.segment=1;
    cont.caller=(DvrCmdCursor){DVR_CMD_CURSOR_RAW,0,8};
    append(j,cont,tail,sizeof tail,DVR_CMD_NO_REF);
    DvrCmdLocation change=cont; change.kind=DVR_CMD_TOKEN; change.source=1;
    append(j,change,NULL,0,later);
    change.source=99; change.at.offset=8; change.flags=DVR_CMD_TOKEN_STALE;
    append(j,change,NULL,0,DVR_CMD_NO_REF);
    append(j,(DvrCmdLocation){.occurrence=90,.kind=DVR_CMD_PRESENT},NULL,0,DVR_CMD_NO_REF);
    assert(dvr_cmd_commit(j,110));
    Fixture f={0}; DvrStreamWalkStats s;
    assert(apply(j,i,&f,&s)==DVR_STREAM_FRAME_OK);
    const unsigned expected[]={501,ROP_VS_FLOAT,ROP_CALL,ROP_PROGRAM,502,ROP_DRAW,ROP_FOG,900};
    assert(f.n==sizeof expected/sizeof expected[0]&&!memcmp(f.log,expected,sizeof expected));
    assert(s.ops==5&&s.calls==1&&s.continuations==1&&s.stale_markers==1);
    assert(dvr_stream_interpreter_applied(i)->tick==1);
    assert(dvr_cmd_version_release(j,a)&&dvr_cmd_version_release(j,b)&&dvr_cmd_version_release(j,later)&&
        dvr_cmd_version_release(j,res1)&&dvr_cmd_version_release(j,res2)&&dvr_cmd_version_release(j,blob));
    /* A delta may omit a previously bound token, but only after that exact
     * base. Version pointers are not retained after the lease is released. */
    const uint32_t one[]={1,RENDER_MARK};
    assert(dvr_cmd_begin(j,(DvrCmdTick){.tick=2,.scene=4,.cut=5,.time_ns=200,.base_tick=1}));
    append(j,raw(12,0x3000,DVR_CMD_RANGE,0),one,sizeof one,DVR_CMD_NO_REF);
    assert(dvr_cmd_commit(j,210));
    DvrStreamInterpreter *late=dvr_stream_interpreter_create(8); assert(late);
    assert(apply(j,late,&f,&s)==DVR_STREAM_FRAME_BASE); dvr_stream_interpreter_destroy(late);
    assert(apply(j,i,&f,&s)==DVR_STREAM_FRAME_OK&&f.n==1&&f.log[0]==ROP_FOG);
    /* Missing token is not stale. Reject partial output and require rebase. */
    const uint32_t missing[]={42,RENDER_MARK};
    assert(dvr_cmd_begin(j,(DvrCmdTick){.tick=3,.scene=4,.cut=5,.time_ns=300,.base_tick=2}));
    append(j,raw(13,0x3000,DVR_CMD_RANGE,0),missing,sizeof missing,DVR_CMD_NO_REF);
    assert(dvr_cmd_commit(j,310));
    assert(apply(j,i,&f,&s)==DVR_STREAM_FRAME_WALK&&!dvr_stream_interpreter_applied(i)&&f.failures==1);
    /* Even a native CALL with zero return must carry exact RETURN receipt. */
    DvrCmdRef call=token(j,2,(ROp){.type=ROP_CALL,.u.call={.addr=0x2000,.size=64}});
    DvrCmdRef dec=dvr_cmd_version_copy(j,DVR_CMD_V_BLOB,0x2000,decoded,sizeof decoded);
    /* The native CALL changed its original size word before RETURN. */
    const uint32_t terminal[]={2,RENDER_MARK,99,0};
    assert(dvr_cmd_begin(j,(DvrCmdTick){.tick=4,.scene=4,.cut=5,.time_ns=400}));
    append(j,raw(10,0x1000,DVR_CMD_RANGE,0),terminal,sizeof terminal,DVR_CMD_NO_REF);
    append(j,raw(10,2,DVR_CMD_TOKEN,0),NULL,0,call);
    child.caller.offset=0; append(j,child,NULL,0,dec);
    assert(dvr_cmd_commit(j,410));
    assert(apply(j,i,&f,&s)==DVR_STREAM_FRAME_WALK&&!dvr_stream_interpreter_applied(i)&&f.failures==2);
    assert(dvr_cmd_begin(j,(DvrCmdTick){.tick=5,.scene=4,.cut=5,.time_ns=500}));
    append(j,raw(10,0x1000,DVR_CMD_RANGE,0),terminal,sizeof terminal,DVR_CMD_NO_REF);
    append(j,raw(10,2,DVR_CMD_TOKEN,0),NULL,0,call);
    append(j,child,NULL,0,dec);
    units=0; append(j,raw(10,0x1008,DVR_CMD_RETURN,0),&units,sizeof units,DVR_CMD_NO_REF);
    assert(dvr_cmd_commit(j,510));
    assert(apply(j,i,&f,&s)==DVR_STREAM_FRAME_OK&&s.ops==3&&s.continuations==0);
    /* An old live token must not survive strict checked delta reset,
     * even though the preceding legacy delta was allowed to reuse it. */
    const uint32_t old[]={2,RENDER_MARK};
    assert(dvr_cmd_begin(j,(DvrCmdTick){.tick=6,.scene=4,.cut=5,.time_ns=600,.base_tick=5}));
    append(j,raw(10,0x1000,DVR_CMD_RANGE,0),old,sizeof old,DVR_CMD_NO_REF);
    assert(dvr_cmd_commit(j,610));
    DvrCmdLease l=DVR_CMD_LEASE_INIT;DvrStreamReadCursor cursor={0};assert(dvr_cmd_acquire(j,&l));
    assert(dvr_stream_interpreter_apply_checked(i,j,l.current,&ops,&f,100,&s,&cursor)==DVR_STREAM_FRAME_WALK);
    assert(!dvr_stream_interpreter_applied(i));dvr_cmd_release(j,&l);
    assert(dvr_cmd_version_release(j,call)&&dvr_cmd_version_release(j,dec));
    dvr_stream_interpreter_destroy(i); assert(dvr_cmd_destroy(j));
    puts("actual journal -> consumer: cursor order, resource versions, disjoint return, stale, delta/rebase PASS");
    return 0;
}
