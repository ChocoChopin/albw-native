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

static void draw_issue_test(void) {
    enum {ARRAYS,INDEXED,H3D_ORDINARY,H3D_BATCH,OMIT,DUPLICATE,BAD_COUNT,BAD_PRIM,
        BAD_INDEXED,BAD_INDEX_TYPE,BAD_EXT,BAD_KEY,BAD_REQUEST,BAD_GENERATION,BAD_INSTANCES,
        OMIT_INSTANCE,EXTRA_INSTANCE,BAD_FLAGS,CANDIDATE_OMIT,ZERO,MODES};
    for(unsigned mode=0;mode<MODES;mode++){
        DvrCmdSource *s=dvr_cmd_source_create((DvrCmdLimits){32,8192,64,32768},32);assert(s);
        DvrCmdJournal *j=dvr_cmd_source_journal(s);
        assert(dvr_cmd_source_begin(s,tick(1,0)));
        DvrCmdObservation registry={.kind=DVR_CMD_OBS_REGISTRY_BEGIN};dvr_cmd_source_observation(s,&registry,0);
        int ext=mode==H3D_ORDINARY||mode==H3D_BATCH||mode==BAD_GENERATION||mode==BAD_INSTANCES||mode==OMIT_INSTANCE||mode==EXTRA_INSTANCE;
        int batch=ext&&mode!=H3D_ORDINARY;
        ROp draw=ext?(ROp){.type=ROP_EXT,.flags=1,.unit=1,.u.ext={.kind=H3D_DRAW,.a=0x5000,.b=3,.c=RPRIM_TRIANGLES}}:
            (ROp){.type=ROP_DRAW,.u.draw={.count=mode==ZERO?0:3,.prim=RPRIM_TRIANGLES,.indexed=mode==INDEXED,.index_u16=mode==INDEXED}};
        ROp call={.type=ROP_CALL,.u.call={.addr=0x3000,.size=64}};
        DvrCmdGraphicsRequest q={.kind=DVR_CMD_REQ_COMMAND,.u.command={0x1000,8}};
        uint64_t req=dvr_cmd_source_request(s,&q);assert(req);
        uint32_t raw[]={1,RENDER_MARK};
        dvr_cmd_source_raw(s,0x1000,raw,sizeof raw);
        dvr_cmd_source_marker(s,0,1,1,ext?&call:&draw);
        DvrCmdRef blob=DVR_CMD_NO_REF,instance=DVR_CMD_NO_REF;
        if(ext){
            blob=dvr_cmd_version_copy(j,DVR_CMD_V_BLOB,0x3000,&draw,sizeof draw);assert(blob.generation);
            dvr_cmd_source_blob(s,0x3000,blob,1);dvr_cmd_source_decoded(s,0);
        }
        DvrCmdObservation o={.kind=DVR_CMD_OBS_DRAW_ISSUED,.flags=DVR_CMD_OBS_EXECUTED,.request=req,.u.draw=dvr_cmd_draw_shape(&draw)};
        uint64_t key=ext?0x3000:0x1000;
        if(batch){
            const float offsets[]={0,0,0,1,0,0};
            DvrCmdResourceBinding b={.kind=DVR_CMD_RES_INSTANCE,.source=0x6000,.bytes=sizeof offsets,.u.buffer={.element_count=2,.stride=12}};
            instance=dvr_cmd_version_copy(j,DVR_CMD_V_RESOURCE,b.source,offsets,sizeof offsets);assert(instance.generation);
            if(mode!=OMIT_INSTANCE)dvr_cmd_source_resource(s,&b,b.source,instance);
            if(mode==EXTRA_INSTANCE)dvr_cmd_source_resource(s,&b,b.source,instance);
            o.u.draw.instances=2;o.u.draw.instance_key=b.source;o.u.draw.instance_generation=instance.generation;
            assert(dvr_cmd_version_release(j,instance)); /* actual upload ownership ended; frame pin persists */
        }
        switch(mode){
        case BAD_COUNT:++o.u.draw.count;break;
        case BAD_PRIM:o.u.draw.primitive=(o.u.draw.primitive+1)%3;break;
        case BAD_INDEXED:o.u.draw.indexed=1;break;
        case BAD_INDEX_TYPE:o.u.draw.index_u16=1;break;
        case BAD_EXT:o.u.draw.ext=1;break;
        case BAD_KEY:++key;break;
        case BAD_REQUEST:++o.request;break;
        case BAD_GENERATION:++o.u.draw.instance_generation;break;
        case BAD_INSTANCES:++o.u.draw.instances;break;
        case BAD_FLAGS:o.flags|=DVR_CMD_OBS_SKIPPED;break;
        default:break;
        }
        if(mode!=OMIT&&mode!=CANDIDATE_OMIT&&mode!=ZERO)dvr_cmd_source_observation(s,&o,key);
        if(mode==DUPLICATE)dvr_cmd_source_observation(s,&o,key);
        if(ext){dvr_cmd_source_leave(s);assert(dvr_cmd_version_release(j,blob));}
        dvr_cmd_source_leave(s);
        DvrCmdObservation end={.kind=DVR_CMD_OBS_REQUEST_END,.request=req,.u.surface.value=q.kind};
        dvr_cmd_source_observation(s,&end,0);
        int candidate=mode==CANDIDATE_OMIT;
        int accepted=mode<=H3D_BATCH||mode==ZERO||candidate;
        int committed=candidate?dvr_cmd_source_finish_candidate(s,&present,1100):dvr_cmd_source_finish(s,&present,1100,1);
        assert((!!committed)==accepted);
        if(accepted){
            DvrCmdLease l=DVR_CMD_LEASE_INIT;assert(candidate?dvr_cmd_acquire_candidate(j,&l):dvr_cmd_acquire(j,&l));
            unsigned issued=0;
            for(unsigned i=0;i<l.current->event_count;i++){
                const DvrCmdEvent *e=l.current->events+i;if(e->location.kind!=DVR_CMD_OBSERVATION)continue;
                DvrCmdObservation got;memcpy(&got,l.current->bytes+e->offset,sizeof got);
                if(got.kind!=DVR_CMD_OBS_DRAW_ISSUED)continue;
                assert(got.request==req&&e->location.source==key&&e->location.at.offset==0);
                assert(e->location.at.kind==(ext?DVR_CMD_CURSOR_DECODED:DVR_CMD_CURSOR_RAW));
                assert(dvr_cmd_draw_matches(dvr_cmd_draw_shape(&draw),got.u.draw));
                if(batch)assert(got.u.draw.instance_generation==instance.generation);
                ++issued;
            }
            assert(issued==(mode<=H3D_BATCH));dvr_cmd_release(j,&l);
        }
        assert(dvr_cmd_source_destroy(s));
    }
    puts("source: actual draw receipt ABI, raw/decoded exact cursor, ordinary/instance, zero draw, candidate and 14 strict negatives PASS");
}

static void retained_writer_test(void) {
    enum {VALID,COMPOSED,RANGE_EARLY,RANGE_DUP,RANGE_KEY,RANGE_REQUEST,RANGE_FLAGS,RANGE_NONFINITE,RANGE_RESET_BAD,
        CLEAR_ORPHAN,CLEAR_DUP,CLEAR_EPOCH,CLEAR_GENERATION,CLEAR_SHAPE,CLEAR_WRITER,CLEAR_POST_DEPTH,
        CLEAR_BITS,CLEAR_LATE,CLEAR_INTERVENING,RANGE_DELTA,COMPOSED_DEPTH,COMPOSED_VALUE,COMPOSED_BITS,MODES};
    for(unsigned mode=0;mode<MODES;mode++){
        DvrCmdSource *s=dvr_cmd_source_create((DvrCmdLimits){32,8192,64,32768},32);assert(s);
        DvrCmdJournal *j=dvr_cmd_source_journal(s);
        unsigned n=1,base=0;
        if(mode==RANGE_DELTA){assert(dvr_cmd_source_begin(s,tick(1,0)));assert(dvr_cmd_source_finish(s,&present,1100,1));n=2;base=1;}
        assert(dvr_cmd_source_begin(s,tick(n,base)));
        DvrCmdObservation begin={.kind=DVR_CMD_OBS_REGISTRY_BEGIN},end={.kind=DVR_CMD_OBS_REGISTRY_END};
        DvrCmdObservation range={.kind=DVR_CMD_OBS_RETAINED_RANGE,.flags=DVR_CMD_OBS_EXECUTED,
            .u.range={.generation=1,.writer=DVR_CMD_RANGE_DEPTHMAP,.near_value=.2f,.far_value=.8f}};
        if(mode!=RANGE_EARLY)dvr_cmd_source_observation(s,&begin,0);
        if(mode==RANGE_REQUEST)range.request=1;
        if(mode==RANGE_FLAGS)range.flags=0;
        if(mode==RANGE_NONFINITE)range.u.range.near_value=NAN;
        if(mode==RANGE_RESET_BAD)range.u.range.writer=DVR_CMD_RANGE_RESET;
        dvr_cmd_source_observation(s,&range,mode==RANGE_KEY?1:0);
        if(mode==RANGE_DUP)dvr_cmd_source_observation(s,&range,0);
        DvrCmdSurfaceDesc sd={.key=0x4000,.generation=7,.bytes=256,.w=8,.h=8,.physical_h=8,.scale=1,
            .kind=(mode==CLEAR_POST_DEPTH||mode==COMPOSED_DEPTH)?DVR_CMD_SURF_DEPTH:DVR_CMD_SURF_COLOR,.flags=DVR_CMD_SURF_READY};
        if(sd.kind==DVR_CMD_SURF_DEPTH)sd.fmt=RDEPTH_D24S8;
        DvrCmdObservation surface={.kind=DVR_CMD_OBS_SURFACE,.u.surface.dst=sd};
        DvrCmdObservation clear={.kind=DVR_CMD_OBS_RETAINED_CLEAR,.flags=DVR_CMD_OBS_EXECUTED,
            .u.retained_clear={.surface=sd,.epoch=1,.writer_generation=9,.writer=DVR_CMD_CLEAR_FILL,.value=0x12345678,.bits=32}};
        if(mode!=CLEAR_ORPHAN)dvr_cmd_source_observation(s,&surface,sd.key);
        if(mode==CLEAR_EPOCH)++clear.u.retained_clear.epoch;
        if(mode==CLEAR_GENERATION)++clear.u.retained_clear.surface.generation;
        if(mode==CLEAR_SHAPE)++clear.u.retained_clear.surface.w;
        if(mode==CLEAR_WRITER)clear.u.retained_clear.writer=0;
        if(mode==CLEAR_POST_DEPTH){clear.u.retained_clear.writer=DVR_CMD_CLEAR_POST_TRANSFER;clear.u.retained_clear.value=0;}
        if(mode==COMPOSED||mode>=COMPOSED_DEPTH){
            clear.u.retained_clear.writer=DVR_CMD_CLEAR_POST_TRANSFER_COMPOSED;
            clear.u.retained_clear.value=mode==COMPOSED_VALUE?1:0;
            if(mode==COMPOSED_BITS)clear.u.retained_clear.bits=24;
        }
        if(mode==CLEAR_BITS)clear.u.retained_clear.bits=8;
        if(mode==CLEAR_LATE)dvr_cmd_source_observation(s,&end,0);
        if(mode==CLEAR_INTERVENING){DvrCmdObservation target={.kind=DVR_CMD_OBS_TARGET};dvr_cmd_source_observation(s,&target,0);}
        dvr_cmd_source_observation(s,&clear,sd.key);
        if(mode==CLEAR_DUP)dvr_cmd_source_observation(s,&clear,sd.key);
        if(mode!=CLEAR_LATE)dvr_cmd_source_observation(s,&end,0);
        int valid=mode==VALID||mode==COMPOSED;
        assert(!!dvr_cmd_source_stats(s).rejected==!valid);
        assert(!!dvr_cmd_source_finish(s,&present,n*1000+100,1)==valid);
        if(valid){
            DvrCmdLease l=DVR_CMD_LEASE_INIT;assert(dvr_cmd_acquire(j,&l));assert(l.current->event_count==6);
            DvrCmdObservation got;memcpy(&got,l.current->bytes+l.current->events[1].offset,sizeof got);
            assert(got.kind==DVR_CMD_OBS_RETAINED_RANGE&&got.u.range.near_value==.2f);
            memcpy(&got,l.current->bytes+l.current->events[3].offset,sizeof got);
            assert(got.kind==DVR_CMD_OBS_RETAINED_CLEAR&&got.u.retained_clear.writer_generation==9&&
                got.u.retained_clear.writer==(mode==COMPOSED?DVR_CMD_CLEAR_POST_TRANSFER_COMPOSED:DVR_CMD_CLEAR_FILL)&&
                got.u.retained_clear.value==(mode==COMPOSED?0u:0x12345678u));
            dvr_cmd_release(j,&l);
        }
        assert(dvr_cmd_source_destroy(s));
    }
    puts("source: retained root range/clear/composed writer receipts, exact registry ordering and 21 negative provenance cases PASS");
}

/* Exercise the exact current marker, paired writer and actual ancestor
 * contract. Missing semantic evidence does not turn an exact root into a
 * candidate; a fabricated receipt cannot enter the normal journal. */
static void authored_membership_test(void) {
    enum {GOOD,NO_PAIR,NO_VIEW,WRONG_OBJECT,WRONG_CURSOR,DUP_PROJ,BAD_PART,
        BAD_ADDRESS,WRONG_COUNT,OVERLAP,UNKNOWN_BRANCH,NO_AUTHOR,WRONG_CHILD,RAW_CHILD,NESTED_CHILD,
        FORGED_BRANCH,FORGED_ANCESTOR,FORGED_CAMERA,FORGED_AUTHOR_EVENT,FORGED_CAMERA_EVENT,BAD_END_COUNT,NO_END,
        STABLE_PAIR,PARTIAL_LIFETIME,CHANGED_LIFETIME,BAD_END_LIFETIME,MODES};
    for(unsigned mode=0;mode<MODES;mode++){
        DvrCmdSource *s=dvr_cmd_source_create((DvrCmdLimits){64,16384,64,32768},32);assert(s);
        DvrCmdJournal *j=dvr_cmd_source_journal(s);
        assert(dvr_cmd_source_begin(s,tick(1,0)));
        DvrCmdObservation registry={.kind=DVR_CMD_OBS_REGISTRY_BEGIN};dvr_cmd_source_observation(s,&registry,0);
        DvrCmdGraphicsRequest q={.kind=DVR_CMD_REQ_COMMAND,.u.command={0x1000,32}};
        uint64_t req=dvr_cmd_source_request(s,&q);assert(req);
        const uint32_t raw[]={1,RENDER_MARK,2,RENDER_MARK,3,RENDER_MARK,4,RENDER_MARK};
        ROp proj={.type=ROP_VS_FLOAT,.unit=4,.u.vsf.reg=86};
        ROp view={.type=ROP_VS_FLOAT,.unit=3,.u.vsf.reg=90};
        ROp other={.type=ROP_VS_BOOL};
        if(mode==OVERLAP)other=(ROp){.type=ROP_VS_FLOAT,.unit=1,.u.vsf.reg=88};
        ROp call={.type=ROP_CALL,.u.call={.addr=0x3000,.size=64}};
        ROp draw={.type=ROP_DRAW,.u.draw={.count=3,.prim=RPRIM_TRIANGLES}};
        DvrCmdCameraWriter w={.generation=11,.renderer=0x100,.camera=0x200,.view_object=0x300,
            .projection_object=0x400,.role=1,.eye=2,.part=DVR_CMD_CAMERA_PROJECTION,.reg=86,.count=4};
        if(mode>=STABLE_PAIR){
            w.renderer_lifetime=101;w.pass_lifetime=102;w.camera_lifetime=103;
            w.projection_lifetime=mode==PARTIAL_LIFETIME?0:104;
        }
        dvr_cmd_source_raw(s,0x1000,raw,sizeof raw);
        dvr_cmd_source_marker(s,0,1,1,&proj);
        DvrCmdObservation o={.kind=DVR_CMD_OBS_CAMERA_WRITER,.flags=DVR_CMD_OBS_EXECUTED,.request=req,.u.camera_writer=w};
        if(mode==PARTIAL_LIFETIME){assert(!dvr_cmd_source_camera_valid(s,&w,0x1000));dvr_cmd_source_observation(s,&o,0x1000);goto invalid;}
        assert(dvr_cmd_source_camera_valid(s,&w,0x1000));
        if(mode!=NO_PAIR){dvr_cmd_source_observation(s,&o,0x1000);}
        if(mode==DUP_PROJ){assert(!dvr_cmd_source_camera_valid(s,&w,0x1000));dvr_cmd_source_observation(s,&o,0x1000);goto invalid;}
        w.part=DVR_CMD_CAMERA_VIEW;w.reg=90;w.count=3;
        if(mode==WRONG_CURSOR){dvr_cmd_source_marker(s,8,2,1,&other);dvr_cmd_source_marker(s,16,3,1,&view);}
        else dvr_cmd_source_marker(s,8,2,1,&view);
        if(mode==WRONG_OBJECT)++w.camera;
        if(mode==CHANGED_LIFETIME)++w.camera_lifetime;
        if(mode==BAD_PART)w.part=3;
        if(mode==WRONG_COUNT)w.count=4;
        uint64_t key=mode==WRONG_CURSOR?0x1010:0x1008;
        if(mode==BAD_ADDRESS)++key;
        int malformed=mode==WRONG_OBJECT||mode==WRONG_CURSOR||mode==BAD_PART||mode==BAD_ADDRESS||mode==WRONG_COUNT||mode==CHANGED_LIFETIME;
        if(malformed){assert(!dvr_cmd_source_camera_valid(s,&w,key));o.u.camera_writer=w;dvr_cmd_source_observation(s,&o,key);goto invalid;}
        if(mode!=NO_PAIR&&mode!=NO_VIEW){assert(dvr_cmd_source_camera_valid(s,&w,key));o.u.camera_writer=w;dvr_cmd_source_observation(s,&o,key);}
        dvr_cmd_source_marker(s,16,3,1,&other);
        dvr_cmd_source_marker(s,24,4,1,&call);
        DvrCmdLocation parent;assert(dvr_cmd_source_cursor(s,&parent));
        if(mode!=NO_AUTHOR){
            o=(DvrCmdObservation){.kind=DVR_CMD_OBS_AUTHORED_CALL,.request=req,.u.authored={.lifetime=1,.owner=2,.node=3,
                .mesh=4,.submesh=1,.blob=0x3000,.bytes=64,.branch=mode==UNKNOWN_BRANCH?0:DVR_CMD_BRANCH_OPAQUE}};
            dvr_cmd_source_observation(s,&o,0x1018);
        }
        uint64_t child=mode==WRONG_CHILD?0x4000:0x3000;
        DvrCmdRef ref=DVR_CMD_NO_REF, nested=DVR_CMD_NO_REF;
        const uint32_t raw_child[]={5,RENDER_MARK};
        if(mode==RAW_CHILD){dvr_cmd_source_raw(s,child,raw_child,sizeof raw_child);dvr_cmd_source_marker(s,0,5,1,&draw);}
        else if(mode==NESTED_CHILD){
            ROp inner={.type=ROP_CALL,.u.call={.addr=0x4000,.size=64}};
            ref=dvr_cmd_version_copy(j,DVR_CMD_V_BLOB,child,&inner,sizeof inner);assert(ref.generation);
            dvr_cmd_source_blob(s,child,ref,1);dvr_cmd_source_decoded(s,0);
            child=0x4000;nested=dvr_cmd_version_copy(j,DVR_CMD_V_BLOB,child,&draw,sizeof draw);assert(nested.generation);
            dvr_cmd_source_blob(s,child,nested,1);dvr_cmd_source_decoded(s,0);
        }else{
            ref=dvr_cmd_version_copy(j,DVR_CMD_V_BLOB,child,&draw,sizeof draw);assert(ref.generation);
            dvr_cmd_source_blob(s,child,ref,1);dvr_cmd_source_decoded(s,0);
        }
        DvrCmdDrawIssued issued=dvr_cmd_draw_shape(&draw);
        dvr_cmd_source_draw_membership(s,11,&issued);
        int camera=mode!=NO_PAIR&&mode!=NO_VIEW&&mode!=OVERLAP;
        int author=mode!=UNKNOWN_BRANCH&&mode!=NO_AUTHOR&&mode!=WRONG_CHILD&&mode!=RAW_CHILD&&mode!=NESTED_CHILD;
        assert(issued.camera_writer==(camera?11u:0u));
        assert(issued.branch==(author?DVR_CMD_BRANCH_OPAQUE:0u));
        assert(issued.author_occurrence==(author?parent.occurrence:0u));
        assert(issued.author_at.offset==(author?24u:0u));
        assert(!!issued.author_event==author&&!!issued.camera_event==camera);
        if(mode==FORGED_BRANCH)issued.branch=DVR_CMD_BRANCH_TRANSLUCENT;
        if(mode==FORGED_ANCESTOR)++issued.author_occurrence;
        if(mode==FORGED_CAMERA)++issued.camera_writer;
        if(mode==FORGED_AUTHOR_EVENT)++issued.author_event;
        if(mode==FORGED_CAMERA_EVENT)++issued.camera_event;
        o=(DvrCmdObservation){.kind=DVR_CMD_OBS_DRAW_ISSUED,.flags=DVR_CMD_OBS_EXECUTED,.request=req,.u.draw=issued};
        dvr_cmd_source_observation(s,&o,child);
        dvr_cmd_source_leave(s);
        if(nested.generation){assert(dvr_cmd_version_release(j,nested));dvr_cmd_source_leave(s);}
        if(ref.generation)assert(dvr_cmd_version_release(j,ref));
        dvr_cmd_source_leave(s);
        o=(DvrCmdObservation){.kind=DVR_CMD_OBS_REQUEST_END,.request=req,.u.surface.value=q.kind};dvr_cmd_source_observation(s,&o,0);
        if(mode>=FORGED_BRANCH&&mode<=FORGED_CAMERA_EVENT)goto invalid;
        DvrCmdPassEnd end={.generation=11,.renderer=w.renderer,.role=w.role,.eye=w.eye,.draws=mode==BAD_END_COUNT?2:1};
        end.renderer_lifetime=w.renderer_lifetime;end.pass_lifetime=w.pass_lifetime;
        end.camera_lifetime=w.camera_lifetime;end.projection_lifetime=w.projection_lifetime;
        if(mode==BAD_END_LIFETIME)++end.projection_lifetime;
        assert(dvr_cmd_source_pass_valid(s,&end)==(camera&&mode!=BAD_END_COUNT&&mode!=BAD_END_LIFETIME));
        if(mode==BAD_END_COUNT||mode==BAD_END_LIFETIME|| (camera&&mode!=NO_END)){
            o=(DvrCmdObservation){.kind=DVR_CMD_OBS_PASS_END,.flags=DVR_CMD_OBS_EXECUTED,.u.pass_end=end};
            dvr_cmd_source_observation(s,&o,0);
        }
        if(mode==BAD_END_COUNT||mode==BAD_END_LIFETIME)goto invalid;
        assert(dvr_cmd_source_finish(s,&present,1100,1));
        {DvrCmdLease l=DVR_CMD_LEASE_INIT;assert(dvr_cmd_acquire(j,&l));
            if(author){DvrCmdObservation marker;const DvrCmdEvent *e=l.current->events+issued.author_event-1;
                memcpy(&marker,l.current->bytes+e->offset,sizeof marker);assert(marker.kind==DVR_CMD_OBS_AUTHORED_CALL&&e->location.occurrence==parent.occurrence);}
            if(camera){DvrCmdObservation marker;const DvrCmdEvent *e=l.current->events+issued.camera_event-1;
                memcpy(&marker,l.current->bytes+e->offset,sizeof marker);assert(marker.kind==DVR_CMD_OBS_CAMERA_WRITER&&marker.u.camera_writer.part==DVR_CMD_CAMERA_VIEW);}
            dvr_cmd_release(j,&l);}
        assert(dvr_cmd_source_destroy(s));continue;
invalid:
        assert(!dvr_cmd_source_finish(s,&present,1100,1));assert(dvr_cmd_source_destroy(s));
    }
    puts("source: exact camera pair, actual CALL ancestor, original pass closure, unknown-preserving root and malformed membership negatives PASS");
}

static void authored_range_test(void){
    enum {GOOD,UNKNOWN,WRONG_WORD,WRONG_COUNT,WRONG_SITE,DUPLICATE,FORGED_REF,MODES};
    for(unsigned mode=0;mode<MODES;mode++){
        DvrCmdSource *s=dvr_cmd_source_create((DvrCmdLimits){64,16384,64,32768},32);assert(s);
        DvrCmdJournal *j=dvr_cmd_source_journal(s);assert(dvr_cmd_source_begin(s,tick(1,0)));
        DvrCmdObservation o={.kind=DVR_CMD_OBS_REGISTRY_BEGIN};dvr_cmd_source_observation(s,&o,0);
        DvrCmdGraphicsRequest q={.kind=DVR_CMD_REQ_COMMAND,.u.command={0x1000,16}};
        uint64_t req=dvr_cmd_source_request(s,&q);assert(req);
        uint32_t raw[]={1,RENDER_MARK,1,RENDER_MARK};
        ROp draw={.type=ROP_EXT,.u.ext={.kind=H3D_DRAW,.a=0x80000200u,.b=6,.c=RPRIM_TRIANGLES}};
        dvr_cmd_source_raw(s,0x1000,raw,sizeof raw);dvr_cmd_source_marker(s,0,1,1,&draw);
        DvrCmdLocation site;assert(dvr_cmd_source_cursor(s,&site));
        DvrCmdAuthoredRange range={.lifetime=1,.owner=2,.node=3,.mesh=4,.resource=5,.material=6,
            .index_word=draw.u.ext.a,.index_count=6,.first_register=25,.branch=mode==UNKNOWN?0:DVR_CMD_BRANCH_OTHER_WORLD};
        if(mode==WRONG_WORD)range.index_word+=2;
        if(mode==WRONG_COUNT)++range.index_count;
        o=(DvrCmdObservation){.kind=DVR_CMD_OBS_AUTHORED_RANGE,.request=req,.u.range_author=range};
        dvr_cmd_source_observation(s,&o,mode==WRONG_SITE?0x1008:0x1000);
        if(mode==DUPLICATE)dvr_cmd_source_observation(s,&o,0x1000);
        if(mode>=WRONG_WORD&&mode<=DUPLICATE)goto bad;
        DvrCmdDrawIssued d=dvr_cmd_draw_shape(&draw);dvr_cmd_source_draw_membership(s,0,&d);
        assert(d.branch==range.branch&&!!d.author_event==(mode!=UNKNOWN));
        assert(d.author_occurrence==(mode==UNKNOWN?0:site.occurrence));
        unsigned ref=d.author_event;if(mode==FORGED_REF)++d.author_event;
        o=(DvrCmdObservation){.kind=DVR_CMD_OBS_DRAW_ISSUED,.flags=DVR_CMD_OBS_EXECUTED,.request=req,.u.draw=d};
        dvr_cmd_source_observation(s,&o,0x1000);if(mode==FORGED_REF)goto bad;
        /* Even an identical pooled op at the next raw site owns no tag. */
        dvr_cmd_source_marker(s,8,1,1,&draw);d=dvr_cmd_draw_shape(&draw);dvr_cmd_source_draw_membership(s,0,&d);
        assert(!d.branch&&!d.author_event&&!d.author_occurrence);
        o.u.draw=d;dvr_cmd_source_observation(s,&o,0x1000);dvr_cmd_source_leave(s);
        o=(DvrCmdObservation){.kind=DVR_CMD_OBS_REQUEST_END,.request=req,.u.surface.value=q.kind};dvr_cmd_source_observation(s,&o,0);
        assert(dvr_cmd_source_finish(s,&present,1100,1));
        {DvrCmdLease l=DVR_CMD_LEASE_INIT;assert(dvr_cmd_acquire(j,&l));
         if(ref){const DvrCmdEvent *e=l.current->events+ref-1;memcpy(&o,l.current->bytes+e->offset,sizeof o);
             assert(o.kind==DVR_CMD_OBS_AUTHORED_RANGE&&o.u.range_author.index_word==range.index_word);}
         dvr_cmd_release(j,&l);}
        assert(dvr_cmd_source_destroy(s));continue;
bad:    assert(!dvr_cmd_source_finish(s,&present,1100,1));assert(dvr_cmd_source_destroy(s));
    }
    puts("source: exact original direct raw range site, unknown and same-token isolation, malformed negatives PASS");
}

int main(void) {
    authored_range_test();
    authored_membership_test();
    retained_writer_test();
    draw_issue_test();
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
