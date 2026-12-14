#include "../dvr_command_source.h"
#include <assert.h>
#include <stdio.h>

static DvrCmdTick tick(unsigned n,unsigned base) { return (DvrCmdTick){n,1,1,n*1000u,base}; }
static const DvrCmdPresent present={.display={0x100,0x200},.valid_mask=3};

int main(void) {
    DvrCmdSource *s=dvr_cmd_source_create((DvrCmdLimits){32,2048,32,16384},32);
    assert(s);
    DvrCmdJournal *j=dvr_cmd_source_journal(s);
    uint32_t root[]={1,RENDER_MARK,2,RENDER_MARK,2,0,1,RENDER_MARK,3,RENDER_MARK};
    ROp a={.type=ROP_VS_FLOAT,.unit=1}, call={.type=ROP_CALL,.u.call={.addr=0x3000,.size=8}};
    ROp decoded={.type=ROP_DRAW};
    DvrCmdRef b=dvr_cmd_version_copy(j,DVR_CMD_V_BLOB,0x3000,&decoded,sizeof decoded);
    unsigned index=0xdeadbeef;
    DvrCmdRef r=dvr_cmd_version_copy(j,DVR_CMD_V_RESOURCE,0x4000,&index,sizeof index);
    DvrCmdResourceBinding binding={.kind=DVR_CMD_RES_INDEX,.source=0x4000,.bytes=4,
        .u.buffer={.element_count=2,.stride=2,.index_u16=1}};
    assert(b.generation&&r.generation);
    assert(dvr_cmd_source_begin(s,tick(1,0)));
    dvr_cmd_source_scope(s,7,8,9);
    DvrCmdGraphicsRequest req={.kind=DVR_CMD_REQ_COMMAND,.u.command={0x1000,16}};
    dvr_cmd_source_request(s,&req);
    dvr_cmd_source_raw(s,0x1000,root,16);
    dvr_cmd_source_marker(s,0,1,10,&a);
    dvr_cmd_source_marker(s,8,2,11,&call);
    dvr_cmd_source_blob(s,0x3000,b,1);
    dvr_cmd_source_decoded(s,0);
    dvr_cmd_source_resource(s,&binding,0x4000,r);
    dvr_cmd_source_leave(s);
    dvr_cmd_source_return(s,8,2,root+6);
    dvr_cmd_source_marker(s,0,1,10,&a); /* exact revision: no second definition */
    dvr_cmd_source_marker(s,8,3,0,NULL); /* actual stale marker */
    dvr_cmd_source_leave(s);
    assert(dvr_cmd_source_finish(s,&present,1100,1));
    assert(dvr_cmd_version_release(j,b)&&dvr_cmd_version_release(j,r));
    memset(root,0,sizeof root); index=0;
    DvrCmdLease l=DVR_CMD_LEASE_INIT; assert(dvr_cmd_acquire(j,&l));
    const DvrCmdFrame *f=l.current;
    assert(f->event_count==10);
    assert(f->events[1].location.kind==DVR_CMD_RANGE&&f->events[1].location.world==7);
    assert(f->events[4].location.kind==DVR_CMD_BLOB&&f->events[4].location.caller.offset==8);
    const DvrCmdVersion *v=dvr_cmd_event_version(j,&f->events[5]);
    assert(v&&v->size==4&&*(const unsigned *)v->data==0xdeadbeef);
    assert(f->events[6].location.kind==DVR_CMD_RETURN&&f->events[6].location.source==0x1010);
    assert(f->events[7].location.source==0x1018&&f->events[7].location.at.segment==1);
    assert(f->events[8].location.flags==DVR_CMD_TOKEN_STALE);
    assert(dvr_cmd_source_stats(s).definitions==2);
    dvr_cmd_release(j,&l);
    const uint32_t next[]={1,RENDER_MARK};
    assert(dvr_cmd_source_begin(s,tick(2,1)));
    dvr_cmd_source_raw(s,0x1000,next,sizeof next);
    dvr_cmd_source_marker(s,0,1,10,&a);
    dvr_cmd_source_leave(s);
    assert(dvr_cmd_source_finish(s,&present,2100,1));
    assert(dvr_cmd_acquire(j,&l)&&l.previous&&l.current->event_count==2);
    dvr_cmd_release(j,&l);
    /* Full 32-bit token reused after native pool generation wrap. New
       registration identity forces definition despite identical marker. */
    assert(dvr_cmd_source_begin(s,tick(3,2)));
    dvr_cmd_source_raw(s,0x1000,next,sizeof next);
    a.u.vsf.v[0]=9;
    dvr_cmd_source_marker(s,0,1,1000,&a);
    dvr_cmd_source_leave(s);
    assert(dvr_cmd_source_finish(s,&present,3100,1));
    assert(dvr_cmd_source_stats(s).definitions==3);
    assert(dvr_cmd_source_begin(s,tick(4,3)));
    dvr_cmd_source_raw(s,0x1000,next,sizeof next);
    dvr_cmd_source_marker(s,0,1,1000,&a);
    dvr_cmd_source_leave(s);
    assert(!dvr_cmd_source_finish(s,&present,4100,0)); /* unproven closure */
    assert(dvr_cmd_acquire(j,&l)&&l.held_after_loss&&!l.previous&&l.current->tick.tick==3);
    dvr_cmd_release(j,&l);
    assert(!dvr_cmd_source_begin(s,tick(5,3)));
    assert(dvr_cmd_source_begin(s,tick(6,0)));
    dvr_cmd_source_raw(s,0x1000,next,sizeof next);
    dvr_cmd_source_marker(s,0,1,1000,&a);
    dvr_cmd_source_leave(s);
    assert(dvr_cmd_source_finish(s,&present,6100,1));
    assert(dvr_cmd_source_stats(s).definitions==4);
    assert(dvr_cmd_source_destroy(s));
    puts("source: exact nested cursor/return range, immutable selected resource, token revision reuse, delta and fail-closed rebase PASS");
    return 0;
}
