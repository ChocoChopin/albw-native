#include "../dvr_command_source.h"
#include <assert.h>
#include <stdio.h>

static DvrCmdTick tick(unsigned n,unsigned base) { return (DvrCmdTick){n,1,1,n*1000u,base}; }
static const DvrCmdPresent present={.display={0x100,0x200},.valid_mask=3};

static void continuity_test(void) {
    for(unsigned scenario=0;scenario<20;scenario++) {
        DvrCmdSource *s=dvr_cmd_source_create((DvrCmdLimits){32,2048,32,16384},32);
        assert(s);
        DvrCmdJournal *j=dvr_cmd_source_journal(s);
        DvrCmdTick p=tick(1,0),c=tick(2,0);
        assert(dvr_cmd_source_begin(s,p));
        if(scenario==15) assert(dvr_cmd_source_finish(s,&present,1100,1));
        else if(scenario==16) assert(!dvr_cmd_source_finish(s,&present,1100,0));
        else assert(dvr_cmd_source_finish_candidate(s,&present,1100));
        DvrCmdLease prior=DVR_CMD_LEASE_INIT;
        if(scenario!=15&&scenario!=16) assert(dvr_cmd_acquire_candidate(j,&prior));
        if(scenario==10) c.tick=3;
        if(scenario==11) c.scene=2;
        if(scenario==12) c.cut=2;
        if(scenario==13) c.time_ns=1099;
        if(scenario==14) dvr_cmd_source_cut(s);
        if(scenario==17) assert(!dvr_cmd_source_begin(s,p));
        assert(dvr_cmd_source_begin(s,c));
        DvrCmdObservation o={.kind=DVR_CMD_OBS_CONTINUITY,.flags=DVR_CMD_OBS_CONTINUITY_COVERED,
            .u.continuity={p,c,1100,1}};
        uint64_t key=0;
        switch(scenario) {
        case 1: o.u.continuity.previous.time_ns--; break;
        case 2: o.u.continuity.current.time_ns++; break;
        case 3: o.u.continuity.previous_seal_ns++; break;
        case 4: o.u.continuity.mutation_epoch=0; break;
        case 5: o.flags|=DVR_CMD_OBS_EXECUTED; break;
        case 6: o.request=1; break;
        case 7: key=0x1000; break;
        case 8: {
            DvrCmdGraphicsRequest req={.kind=DVR_CMD_REQ_COMMAND,.u.command={0x1000,8}};
            assert(dvr_cmd_source_request(s,&req)); break;
        }
        case 9: {
            uint32_t raw[2]={1,RENDER_MARK}; ROp op={.type=ROP_DRAW};
            dvr_cmd_source_raw(s,0x1000,raw,sizeof raw);
            dvr_cmd_source_marker(s,0,1,1,&op); break;
        }
        case 18: dvr_cmd_source_observation(s,&o,0); break;
        default: break;
        }
        dvr_cmd_source_observation(s,&o,key);
        if(scenario==19) {
            /* A coverage receipt is diagnostic, never display admission. */
            assert(!dvr_cmd_source_finish(s,&present,2100,1));
        } else if(scenario==0) {
            assert(dvr_cmd_source_finish_candidate(s,&present,2100));
            memset(&o,0,sizeof o);
            DvrCmdLease l=DVR_CMD_LEASE_INIT;
            assert(!dvr_cmd_acquire(j,&l)&&dvr_cmd_acquire_candidate(j,&l));
            assert(!l.previous&&!dvr_cmd_can_apply(l.current,NULL));
            assert(l.current->event_count==2);
            const DvrCmdEvent *e=&l.current->events[0];
            assert(e->location.kind==DVR_CMD_OBSERVATION&&e->location.occurrence==1&&
                !e->location.parent&&!e->location.source&&!e->location.at.kind&&
                !e->location.caller.kind&&e->size==sizeof o);
            memcpy(&o,l.current->bytes+e->offset,sizeof o);
            assert(o.kind==DVR_CMD_OBS_CONTINUITY&&o.flags==DVR_CMD_OBS_CONTINUITY_COVERED&&
                o.u.continuity.previous.tick==1&&o.u.continuity.current.tick==2&&
                o.u.continuity.previous_seal_ns==1100&&o.u.continuity.mutation_epoch==1);
            assert(prior.current->tick.tick==1&&prior.current->seal_ns==1100);
            dvr_cmd_release(j,&l);
        } else assert(!dvr_cmd_source_finish_candidate(s,&present,3100));
        dvr_cmd_release(j,&prior);
        assert(dvr_cmd_source_destroy(s));
    }
    puts("source: exact candidate continuity, immutable prior lease, 19 rejected admission/lineage/placement cases PASS");
}

static void normal_fixture_ops(DvrCmdSource *s) {
    const uint32_t raw[]={1,RENDER_MARK};
    const ROp op={.type=ROP_VS_BOOL,.u.vsb.mask=5};
    DvrCmdObservation o={.kind=DVR_CMD_OBS_REGISTRY_BEGIN};
    dvr_cmd_source_observation(s,&o,0);
    o.kind=DVR_CMD_OBS_TARGET;dvr_cmd_source_observation(s,&o,0);
    o.kind=DVR_CMD_OBS_REGISTRY_END;dvr_cmd_source_observation(s,&o,0);
    dvr_cmd_source_raw(s,0x1000,raw,sizeof raw);
    dvr_cmd_source_marker(s,0,1,1,&op);dvr_cmd_source_leave(s);
    for(unsigned i=0;i<2;i++) {
        o=(DvrCmdObservation){.kind=DVR_CMD_OBS_SCANOUT,.flags=DVR_CMD_OBS_EXECUTED,
            .u.surface={.start=present.display[i],.slot=i,.count=2}};
        dvr_cmd_source_observation(s,&o,present.display[i]);
    }
}
static void normal_continuity_test(void) {
    /* The fixtures assert the caller's independent closure, not a native
     * frame. Consumer proof is exercised separately by the strict OBS GL
     * gate; this source gate checks lineage and current token ownership. */
    for(unsigned scenario=0;scenario<17;scenario++) {
        DvrCmdSource *s=dvr_cmd_source_create((DvrCmdLimits){32,8192,64,32768},32);assert(s);
        DvrCmdJournal *j=dvr_cmd_source_journal(s);
        DvrCmdTick p=tick(1,0),c=tick(2,1),n=tick(3,2);
        assert(dvr_cmd_source_begin(s,p));
        if(scenario!=1)normal_fixture_ops(s);
        if(scenario==2)assert(dvr_cmd_source_finish_candidate(s,&present,1100));
        else assert(dvr_cmd_source_finish(s,&present,1100,1));
        if(scenario==3)dvr_cmd_source_cut(s);
        if(scenario==2||scenario==3) {
            assert(!dvr_cmd_source_begin(s,c));assert(dvr_cmd_source_destroy(s));continue;
        }
        assert(dvr_cmd_source_begin(s,c));
        DvrCmdObservation o={.kind=DVR_CMD_OBS_CONTINUITY,.flags=DVR_CMD_OBS_CONTINUITY_COVERED,
            .u.continuity={p,c,1100,9}};
        uint64_t key=0;
        switch(scenario) {
        case 4:o.u.continuity.previous.base_tick=1;break;
        case 5:o.u.continuity.current.base_tick=0;break;
        case 6:o.u.continuity.previous_seal_ns=1099;break;
        case 7:o.u.continuity.mutation_epoch=0;break;
        case 8:o.request=1;break;
        case 9:key=0x1000;break;
        case 10:normal_fixture_ops(s);break; /* late receipt */
        case 11:dvr_cmd_source_observation(s,&o,0);break; /* duplicate */
        default:break;
        }
        if(scenario!=12)dvr_cmd_source_observation(s,&o,key);
        if(scenario!=10)normal_fixture_ops(s);
        if(scenario==13) {
            DvrCmdObservation missing={.kind=DVR_CMD_OBS_MISSING,.u.missing.reason=DVR_CMD_MISSING_OTHER};
            dvr_cmd_source_observation(s,&missing,0);
        }
        if(scenario==14)assert(!dvr_cmd_source_finish_candidate(s,&present,2100));
        else if(scenario==15)assert(!dvr_cmd_source_finish(s,&present,2100,0));
        else if(scenario!=0&&scenario!=16)assert(!dvr_cmd_source_finish(s,&present,2100,1));
        else {
            assert(dvr_cmd_source_finish(s,&present,2100,1));
            DvrCmdLease l=DVR_CMD_LEASE_INIT;assert(dvr_cmd_acquire(j,&l));
            assert(l.previous&&l.previous->tick.tick==1&&l.current->tick.base_tick==1&&!l.current->flags);
            assert(l.current->events[0].location.kind==DVR_CMD_OBSERVATION&&l.current->events[0].location.occurrence==1);
            assert(dvr_cmd_source_stats(s).definitions==2); /* current token redefined */
            dvr_cmd_release(j,&l);
            assert(dvr_cmd_source_begin(s,n));
            o.u.continuity.previous=c;o.u.continuity.current=n;o.u.continuity.previous_seal_ns=2100;
            if(scenario==16)o.u.continuity.mutation_epoch=10;
            dvr_cmd_source_observation(s,&o,0);normal_fixture_ops(s);
            if(scenario==16)assert(!dvr_cmd_source_finish(s,&present,3100,1));
            else {
                assert(dvr_cmd_source_finish(s,&present,3100,1));
                assert(dvr_cmd_acquire(j,&l)&&l.previous&&l.previous->tick.base_tick==1&&l.current->tick.base_tick==2);
                assert(dvr_cmd_source_stats(s).definitions==3);dvr_cmd_release(j,&l);
            }
            assert(dvr_cmd_source_destroy(s));continue;
        }
        /* A failed observed delta cannot authorize another base. */
        assert(!dvr_cmd_source_begin(s,n));assert(dvr_cmd_source_destroy(s));
    }
    puts("source: strict observed normal root/delta/delta, current token definitions and 16 negative lineage/admission cases PASS");
}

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
    continuity_test();
    normal_continuity_test();
    return 0;
}
