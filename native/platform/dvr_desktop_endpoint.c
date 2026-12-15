#include "dvr_desktop_endpoint.h"
#include <math.h>
#include <stdlib.h>

struct DvrDesktopEndpoint {
    DvrCmdJournal *journal;
    DvrStreamGl *gl;
    DvrDesktopComposite *compositor;
    DvrStreamGlOutput output;
    DvrStreamGl *scratch;
    DvrStreamSemanticSet *semantic[2];
    DvrStreamGlOutput sample;
    uint64_t sample_deadline;
    unsigned semantic_index,has_inventory;
    DvrDesktopEndpointTicket prepared;
    DvrCmdTick applied;
    DvrCmdSubmissionLease submission;
    unsigned submitted_events;
    float submission_alpha;
    DvrDesktopSubmissionTiming submission_timing;
    uint64_t resident_last_started;
    uint64_t recovered_predecessors;
    DvrStreamWriterAudit writer_audit;
    int requires_root,resident,root_requested;
    const char *error;
};

static int desktop_tick_equal(const DvrCmdTick *a,const DvrCmdTick *b) {
    return a->tick==b->tick && a->scene==b->scene && a->cut==b->cut &&
        a->time_ns==b->time_ns && a->base_tick==b->base_tick;
}
static int desktop_ticket_valid(const DvrDesktopEndpointTicket *t) {
    return t && t->tick.tick && t->seal_ns>=t->tick.time_ns;
}
static int desktop_ticket_equal(const DvrDesktopEndpointTicket *a,
                                const DvrDesktopEndpointTicket *b) {
    return desktop_tick_equal(&a->tick,&b->tick) && a->seal_ns==b->seal_ns;
}
static void desktop_sample_drop(DvrDesktopEndpoint *p) {
    if(p->sample.fence||p->sample.texture[0]||p->sample.texture[1])
        dvr_stream_gl_output_release(p->resident?p->gl:p->scratch,&p->sample);
    p->sample_deadline=0;
}
static void desktop_endpoint_drop(DvrDesktopEndpoint *p) {
    desktop_sample_drop(p);
    if(p->output.fence||p->output.texture[0]||p->output.texture[1])
        dvr_stream_gl_output_release(p->gl,&p->output);
    p->prepared=(DvrDesktopEndpointTicket){0};
}
static void desktop_endpoint_need_root(DvrDesktopEndpoint *p) {
    desktop_endpoint_drop(p);
    dvr_stream_gl_endpoint_invalidate(p->gl);
    dvr_cmd_submission_release(p->journal,&p->submission);
    p->submitted_events=0;
    if(p->scratch)dvr_stream_gl_endpoint_invalidate(p->scratch);
    p->has_inventory=0;
    p->applied=(DvrCmdTick){0};
    p->requires_root=1;
}
static DvrDesktopEndpointResult desktop_endpoint_fail(DvrDesktopEndpoint *p,
        DvrDesktopEndpointResult r,const char *why) {
    if(p)p->error=why;
    return r;
}

DvrDesktopEndpoint *dvr_desktop_endpoint_create(DvrCmdJournal *j,
    void *(*get_proc)(const char *),const DvrStreamGlOptions *options) {
    if(!j||!get_proc||!options)return NULL;
    DvrDesktopEndpoint *p=calloc(1,sizeof *p);
    if(!p)return NULL;
    p->journal=j;p->requires_root=1;
    DvrStreamGlOptions strict=*options;
    strict.require_observed=1;
    p->gl=dvr_stream_gl_create(get_proc,&strict);
    if(p->gl)p->compositor=dvr_desktop_composite_create(get_proc);
    if(!p->gl||!p->compositor){dvr_desktop_endpoint_destroy(p);return NULL;}
    return p;
}
DvrDesktopEndpoint *dvr_desktop_endpoint_create_observed(DvrCmdJournal *j,
        void *(*get_proc)(const char *),const DvrStreamGlOptions *options,unsigned capacity) {
    DvrDesktopEndpoint *p=dvr_desktop_endpoint_create(j,get_proc,options);
    if(!p)return NULL;
    DvrStreamGlOptions strict=*options;strict.require_observed=1;
    p->scratch=dvr_stream_gl_create(get_proc,&strict);
    p->semantic[0]=dvr_stream_semantic_create_observed(capacity);
    p->semantic[1]=dvr_stream_semantic_create_observed(capacity);
    if(!p->scratch||!p->semantic[0]||!p->semantic[1]){dvr_desktop_endpoint_destroy(p);return NULL;}
    return p;
}
DvrDesktopEndpoint *dvr_desktop_endpoint_create_resident(DvrCmdJournal *j,
        void *(*get_proc)(const char *),const DvrStreamGlOptions *options){
    if(!j||!get_proc||!options)return NULL;
    DvrDesktopEndpoint *p=calloc(1,sizeof *p);if(!p)return NULL;
    DvrStreamGlOptions strict=*options;strict.require_observed=1;
    p->journal=j;p->requires_root=1;p->resident=1;p->gl=dvr_stream_gl_create(get_proc,&strict);
    if(!p->gl){dvr_desktop_endpoint_destroy(p);return NULL;}
    return p;
}
void dvr_desktop_endpoint_destroy(DvrDesktopEndpoint *p) {
    if(!p)return;
    if(p->submission.slot){
        dvr_stream_gl_resident_cancel(p->gl);
        dvr_cmd_submission_release(p->journal,&p->submission);
    }
    desktop_endpoint_drop(p);
    dvr_stream_semantic_destroy(p->semantic[0]);
    dvr_stream_semantic_destroy(p->semantic[1]);
    dvr_stream_gl_destroy(p->scratch);
    dvr_desktop_composite_destroy(p->compositor);
    if(p->gl)dvr_stream_gl_destroy(p->gl);
    free(p);
}
static DvrDesktopEndpointResult desktop_endpoint_acquire(DvrDesktopEndpoint *p,
        const DvrDesktopEndpointTicket *expected,DvrCmdLease *l) {
    /* Never acquire a candidate or wait for a newer publication. */
    if(!dvr_cmd_acquire(p->journal,l))
        return desktop_endpoint_fail(p,DVR_DESKTOP_UNAVAILABLE,"no complete current publication");
    if(l->held_after_loss||l->current->flags){
        dvr_cmd_release(p->journal,l);desktop_endpoint_need_root(p);
        return desktop_endpoint_fail(p,DVR_DESKTOP_NEEDS_ROOT,"lost source lineage");
    }
    if(!desktop_tick_equal(&l->current->tick,&expected->tick)||l->current->seal_ns!=expected->seal_ns){
        dvr_cmd_release(p->journal,l);
        return desktop_endpoint_fail(p,DVR_DESKTOP_STALE,"native ticket is not newest publication");
    }
    return DVR_DESKTOP_READY;
}
DvrDesktopEndpointResult dvr_desktop_endpoint_current(DvrDesktopEndpoint *p,
        const DvrDesktopEndpointTicket *expected) {
    if(!p||!desktop_ticket_valid(expected))
        return desktop_endpoint_fail(p,DVR_DESKTOP_REJECTED,"invalid native ticket");
    if(p->requires_root||!desktop_ticket_equal(&p->prepared,expected)||!p->output.fence)
        return desktop_endpoint_fail(p,DVR_DESKTOP_STALE,"no exact prepared endpoint");
    DvrCmdLease l=DVR_CMD_LEASE_INIT;
    DvrDesktopEndpointResult r=desktop_endpoint_acquire(p,expected,&l);
    if(r!=DVR_DESKTOP_READY)return r;
    dvr_cmd_release(p->journal,&l);
    int ready=dvr_stream_gl_output_ready(p->gl,&p->output);
    if(ready<0){desktop_endpoint_need_root(p);
        return desktop_endpoint_fail(p,DVR_DESKTOP_REJECTED,"endpoint fence failed");}
    if(!ready)return desktop_endpoint_fail(p,DVR_DESKTOP_PENDING,"endpoint fence not ready");
    p->error=NULL;return DVR_DESKTOP_READY;
}
static int sample_before_deadline(const DvrDesktopSampleOffer *o) {
    return o&&o->clock&&o->deadline_ns&&o->op_budget&&isfinite(o->alpha)&&o->alpha>0.f&&o->alpha<1.f&&
        isfinite(o->max_turn_rad)&&o->max_turn_rad>=0.f&&isfinite(o->max_translation)&&o->max_translation>=0.f&&
        o->clock(o->clock_context)<o->deadline_ns;
}
static int complete_output(const DvrStreamGlOutput *o,const DvrCmdTick *t) {
    return o->fence&&o->texture[0]&&o->texture[1]&&o->width[0]&&o->width[1]&&o->height[0]&&o->height[1]&&
        o->generation&&o->tick==t->tick&&o->scene==t->scene&&o->cut==t->cut;
}
static int desktop_adjacent(const DvrCmdTick *a,const DvrCmdTick *b) {
    return a->tick&&a->tick!=UINT64_MAX&&b->base_tick==a->tick&&b->tick==a->tick+1&&
        a->scene==b->scene&&a->cut==b->cut&&a->time_ns<b->time_ns;
}
static int desktop_can_apply(const DvrDesktopEndpoint *p,const DvrCmdFrame *f) {
    return f&&!f->flags&&f->tick.tick&&f->seal_ns>=f->tick.time_ns&&
        (!f->tick.base_tick||(!p->requires_root&&desktop_adjacent(&p->applied,&f->tick)));
}
static int desktop_inventory(DvrDesktopEndpoint *p,const DvrCmdFrame *f,
        DvrDesktopInventoryRead read,void *context,DvrDesktopInventory *inv) {
    *inv=(DvrDesktopInventory){0};
    return p->scratch&&read&&read(context,p->journal,f,inv)&&inv->draws&&inv->draw_count&&
        (!inv->pass_count||inv->passes);
}
/* Apply an exact leased frame privately, irrespective of presentation
 * readiness. The strict interpreter verifies its full continuity receipt,
 * including previous seal and mutation epoch. No stale raster is offered. */
static int desktop_apply(DvrDesktopEndpoint *p,const DvrCmdFrame *f,size_t budget,
        const DvrDesktopInventory *inv,int has,DvrStreamWalkStats *spent) {
    unsigned next=p->semantic_index^1u;
    desktop_endpoint_drop(p);
    DvrStreamFrameResult r=has?dvr_stream_gl_endpoint_collect_observed(p->gl,p->journal,f,&p->output,budget,spent,
        p->semantic[next],inv->passes,inv->pass_count,inv->draws,inv->draw_count):
        dvr_stream_gl_endpoint(p->gl,p->journal,f,&p->output,budget,spent);
    if(r!=DVR_STREAM_FRAME_OK||!complete_output(&p->output,&f->tick)||p->output.previous_tick||p->output.alpha!=1.f)
        return 0;
    p->applied=f->tick;p->prepared=(DvrDesktopEndpointTicket){f->tick,f->seal_ns};p->requires_root=0;
    p->semantic_index=next;p->has_inventory=has&&
        dvr_stream_semantic_ready(p->semantic[next],p->journal,&f->tick,f->seal_ns);
    if(has)dvr_stream_semantic_writer_audit(p->semantic[next],&p->writer_audit);
    return 1;
}
uint64_t dvr_desktop_endpoint_recovered(const DvrDesktopEndpoint *p) {
    return p?p->recovered_predecessors:0;
}
void dvr_desktop_endpoint_writer_audit(const DvrDesktopEndpoint *p,DvrStreamWriterAudit *a){
    if(!p||!a)return;
#define ADD(field) a->field+=p->writer_audit.field
    ADD(frames);ADD(markers);ADD(values);ADD(used);ADD(grouped);ADD(blocked);ADD(conflicts);
    ADD(proved_draws);ADD(unknown_draws);ADD(sealed);ADD(invalid);
    ADD(clone_attempts);ADD(cloned);ADD(sample_attempts);ADD(sample_rasters);ADD(sample_timely);
#undef ADD
    dvr_stream_gl_writer_plan_audit(p->resident?p->gl:p->scratch,&a->plan);
}
void dvr_desktop_endpoint_resident_audit(const DvrDesktopEndpoint *p,DvrStreamResidentAudit *a){
    if(p&&p->resident)dvr_stream_gl_resident_audit(p->gl,a);
}
DvrDesktopEndpointResult dvr_desktop_endpoint_prepared_output(const DvrDesktopEndpoint *p,
        const DvrDesktopEndpointTicket *expected,const DvrStreamGlOutput **borrowed) {
    if(borrowed)*borrowed=NULL;
    if(!p||!borrowed||!desktop_ticket_valid(expected))return DVR_DESKTOP_REJECTED;
    if(p->requires_root||!desktop_ticket_equal(&p->prepared,expected)||
       !desktop_tick_equal(&p->applied,&expected->tick)||
       !complete_output(&p->output,&expected->tick)||p->output.previous_tick||p->output.alpha!=1.f)
        return DVR_DESKTOP_STALE;
    int ready=dvr_stream_gl_output_ready(p->gl,&p->output);
    if(ready<0)return DVR_DESKTOP_REJECTED;
    if(!ready)return DVR_DESKTOP_PENDING;
    *borrowed=&p->output;return DVR_DESKTOP_READY;
}
static DvrDesktopEndpointResult desktop_prepare(DvrDesktopEndpoint *p,
        const DvrDesktopEndpointTicket *expected,size_t budget,DvrDesktopInventoryRead read,void *read_context,
        const DvrDesktopSampleOffer *offer) {
    if(!p||p->resident||!desktop_ticket_valid(expected)||!budget)
        return desktop_endpoint_fail(p,DVR_DESKTOP_REJECTED,"invalid endpoint offer");
    if(!p->requires_root&&p->output.fence&&desktop_ticket_equal(&p->prepared,expected))
        return dvr_desktop_endpoint_current(p,expected);
    DvrCmdLease l=DVR_CMD_LEASE_INIT;
    DvrDesktopEndpointResult r=desktop_endpoint_acquire(p,expected,&l);
    if(r!=DVR_DESKTOP_READY)return r;
    if(!desktop_can_apply(p,l.current)) {
        /* At most ONE skipped publication, already pinned by the exact
         * newest lease. Never acquire an obsolete offer or add a queue.
         * The predecessor may itself be a complete root after a cut. */
        if(!l.previous||!l.previous_slot||!desktop_can_apply(p,l.previous)||
           !desktop_adjacent(&l.previous->tick,&l.current->tick)||l.previous->seal_ns>l.current->tick.time_ns) {
            dvr_cmd_release(p->journal,&l);desktop_endpoint_need_root(p);
            return desktop_endpoint_fail(p,DVR_DESKTOP_NEEDS_ROOT,"missing exact applied predecessor");
        }
        DvrDesktopInventory skipped;
        int known=desktop_inventory(p,l.previous,read,read_context,&skipped);
        DvrStreamWalkStats spent={0};
        if(!desktop_apply(p,l.previous,budget,&skipped,known,&spent)) {
            const char *why=dvr_stream_gl_error(p->gl);
            dvr_cmd_release(p->journal,&l);desktop_endpoint_need_root(p);
            return desktop_endpoint_fail(p,DVR_DESKTOP_REJECTED,why&&*why?why:"leased predecessor execution failed");
        }
        ++p->recovered_predecessors;
        /* Preserve exact private progress even when this offer has consumed
         * its budget. No claim of a current endpoint or sample is made. */
        if(spent.ops>=budget){
            dvr_cmd_release(p->journal,&l);
            return desktop_endpoint_fail(p,DVR_DESKTOP_STALE,"predecessor recovered; current budget exhausted");
        }
        budget-=spent.ops;
    }
    unsigned prior=p->semantic_index,next=prior^1u;
    DvrDesktopInventory inventory;
    int has=desktop_inventory(p,l.current,read,read_context,&inventory);
    /* The production writer route uses the already sealed native current
     * publication and independently checked previous raster. Commit only
     * after real scratch execution validates the entire current stream.
     * Normal always follows unchanged to establish the next base. */
    int early=offer&&offer->publish;
    if(early&&has&&inventory.transform_writers&&p->has_inventory&&l.previous&&
       dvr_stream_semantic_has_writer(p->semantic[prior])&&sample_before_deadline(offer)){
        DvrStreamGlOutput out={0};
        DvrStreamFrameResult sampled=dvr_stream_gl_sample_before_normal(p->scratch,p->gl,p->journal,&l,
            p->semantic[prior],p->semantic[next],inventory.passes,inventory.pass_count,inventory.draws,inventory.draw_count,
            offer->max_turn_rad,offer->max_translation,offer->alpha,&out,offer->op_budget,&p->writer_audit);
        if(sampled==DVR_STREAM_FRAME_OK&&complete_output(&out,&expected->tick)&&
           out.previous_tick==l.previous->tick.tick&&out.alpha==offer->alpha&&sample_before_deadline(offer)&&
           offer->publish(offer->publish_context,&out))++p->writer_audit.sample_timely;
        if(out.fence||out.texture[0]||out.texture[1])dvr_stream_gl_output_release(p->scratch,&out);
    }
    /* Clone only BEFORE advancing the private normal executor. This work
     * belongs entirely to the consumer; no native producer or swap waits. */
    int clone_eligible=!early&&has&&(inventory.pass_count||inventory.transform_writers)&&p->has_inventory&&l.previous&&
        dvr_stream_semantic_ready(p->semantic[prior],p->journal,&l.previous->tick,l.previous->seal_ns)&&sample_before_deadline(offer);
    if(clone_eligible)++p->writer_audit.clone_attempts;
    int cloned=clone_eligible&&dvr_stream_gl_prepare_linked_scratch(p->scratch,p->gl,p->journal,&l);
    if(cloned)++p->writer_audit.cloned;
    if(!desktop_apply(p,l.current,budget,&inventory,has,NULL)) {
        const char *why=dvr_stream_gl_error(p->gl);
        dvr_cmd_release(p->journal,&l);
        desktop_endpoint_need_root(p);
        return desktop_endpoint_fail(p,DVR_DESKTOP_REJECTED,why&&*why?why:"complete endpoint execution failed");
    }
    if(cloned&&p->has_inventory&&sample_before_deadline(offer)) {
        ++p->writer_audit.sample_attempts;
        DvrStreamFrameResult sampled=dvr_stream_gl_sample_observed(p->scratch,p->gl,p->journal,&l,
            p->semantic[prior],p->semantic[next],offer->max_turn_rad,offer->max_translation,offer->alpha,
            &p->sample,offer->op_budget,NULL);
        int raster=sampled==DVR_STREAM_FRAME_OK&&complete_output(&p->sample,&expected->tick)&&
           p->sample.previous_tick==l.previous->tick.tick&&p->sample.alpha==offer->alpha;
        if(raster)++p->writer_audit.sample_rasters;
        if(raster&&sample_before_deadline(offer)){
            ++p->writer_audit.sample_timely;p->sample_deadline=offer->deadline_ns;
        }
        else desktop_sample_drop(p);
    } else if(cloned){
        /* Bounded audit, not a late render. Distinguish semantic rejection
         * from the measured deadline without adding native work. */
        if(p->has_inventory&&p->writer_audit.cloned%32==1)
            dvr_stream_gl_audit_writer_pair(p->scratch,p->journal,&l,p->semantic[prior],p->semantic[next],
                offer->max_turn_rad,offer->max_translation,offer->alpha);
        dvr_stream_gl_discard_linked_scratch(p->scratch);
    }
    /* Sparse retrospective diagnostic, never an output or extra replay. */
    if(early&&p->has_inventory&&l.previous&&p->writer_audit.frames%32==1)
        dvr_stream_gl_audit_writer_pair(p->scratch,p->journal,&l,p->semantic[prior],p->semantic[next],
            offer->max_turn_rad,offer->max_translation,offer->alpha);
    dvr_cmd_release(p->journal,&l);
    return dvr_desktop_endpoint_current(p,expected);
}
DvrDesktopEndpointResult dvr_desktop_endpoint_prepare(DvrDesktopEndpoint *p,
        const DvrDesktopEndpointTicket *expected,size_t budget) {
    return desktop_prepare(p,expected,budget,NULL,NULL,NULL);
}
DvrDesktopEndpointResult dvr_desktop_endpoint_prepare_observed(DvrDesktopEndpoint *p,
        const DvrDesktopEndpointTicket *expected,size_t budget,DvrDesktopInventoryRead read,void *context,
        const DvrDesktopSampleOffer *offer) {
    return desktop_prepare(p,expected,budget,read,context,offer);
}
static void resident_finish(DvrDesktopEndpoint *p,const DvrCmdFrame *f,DvrStreamGlOutput *out){
    desktop_sample_drop(p);
    p->applied=f->tick;p->prepared=(DvrDesktopEndpointTicket){f->tick,f->seal_ns};p->requires_root=p->root_requested=0;
    p->submission_timing.completed=p->prepared;p->submission_timing.total_events=f->event_count;
    if(out->fence){
        ++p->writer_audit.sample_rasters;
        p->sample=*out;*out=(DvrStreamGlOutput){0};
    }
}
static void resident_publish(DvrDesktopEndpoint *p,const DvrDesktopEndpointTicket *expected,const DvrDesktopSampleOffer *offer){
    if(!desktop_ticket_equal(&p->prepared,expected))return;
    DvrStreamGlOutput *out=&p->sample;
    if(out->fence&&offer&&offer->publish&&complete_output(out,&expected->tick)&&
       out->previous_tick==expected->tick.base_tick&&out->alpha==offer->alpha&&
       sample_before_deadline(offer)&&offer->publish(offer->publish_context,out))++p->writer_audit.sample_timely;
    desktop_sample_drop(p);
}
static int resident_can_start(const DvrDesktopEndpoint *p,const DvrCmdFrame *f){
    return f&&f->tick.tick>p->resident_last_started&&!f->flags&&
        (!f->tick.base_tick||(!p->requires_root&&desktop_adjacent(&p->applied,&f->tick)));
}
static float resident_alpha(const DvrDesktopEndpoint *p,const DvrCmdFrame *f,
        const DvrDesktopEndpointTicket *previous,float alpha){
    return f->tick.base_tick&&desktop_ticket_valid(previous)&&desktop_ticket_equal(&p->prepared,previous)?alpha:0.f;
}
static DvrDesktopEndpointResult resident_poll_sealed(DvrDesktopEndpoint *p,
        const DvrDesktopEndpointTicket *previous,size_t budget,float alpha,DvrDesktopClock clock,void *context){
    /* Recovery is a read of the original source, even without any native
     * presentation offer. Never use an old or fabricated predecessor. */
    DvrCmdLease l=DVR_CMD_LEASE_INIT;
    if(!dvr_cmd_acquire(p->journal,&l))return DVR_DESKTOP_UNAVAILABLE;
    const DvrCmdFrame *f=NULL;
    if(!l.held_after_loss){
        if(resident_can_start(p,l.current))f=l.current;
        else if(resident_can_start(p,l.previous)&&desktop_adjacent(&l.previous->tick,&l.current->tick))f=l.previous;
    }
    if(!f){
        int gap=l.held_after_loss||l.current->tick.tick>p->applied.tick;
        dvr_cmd_release(p->journal,&l);
        if(!gap||p->root_requested)return DVR_DESKTOP_UNAVAILABLE;
        desktop_endpoint_need_root(p);p->root_requested=1;
        return desktop_endpoint_fail(p,DVR_DESKTOP_NEEDS_ROOT,"original source predecessor unavailable");
    }
    int recovered=f==l.previous;
    DvrStreamGlOutput out={0};
    uint64_t start=clock?clock(context):0;
    p->submission_timing=(DvrDesktopSubmissionTiming){.tick=f->tick.tick,.first_ns=start};
    p->resident_last_started=f->tick.tick;
    DvrStreamFrameResult r=dvr_stream_gl_resident(p->gl,p->journal,f,
        resident_alpha(p,f,previous,alpha),&out,budget);
    uint64_t end=clock?clock(context):0;
    if(r!=DVR_STREAM_FRAME_OK){
        const char *why=dvr_stream_gl_error(p->gl);
        dvr_cmd_release(p->journal,&l);desktop_endpoint_need_root(p);p->root_requested=1;
        return desktop_endpoint_fail(p,DVR_DESKTOP_REJECTED,why&&*why?why:"original source recovery failed");
    }
    resident_finish(p,f,&out);p->submission_timing.complete_ns=end;
    if(end>=start)p->submission_timing.cpu_ns=end-start;
    if(recovered)++p->recovered_predecessors;
    dvr_cmd_release(p->journal,&l);p->error=NULL;
    return DVR_DESKTOP_ADVANCED;
}
DvrDesktopEndpointResult dvr_desktop_endpoint_poll_submission(DvrDesktopEndpoint *p,
        const DvrDesktopEndpointTicket *previous,size_t budget,float alpha,DvrDesktopClock clock,void *clock_context){
    if(!p||!p->resident||!budget)return DVR_DESKTOP_REJECTED;
    int starting=!p->submission.slot;
    if(starting){
        if(!dvr_cmd_submission_acquire(p->journal,&p->submission))
            return resident_poll_sealed(p,previous,budget,alpha,clock,clock_context);
        p->submitted_events=0;p->submission_alpha=alpha;
    }
    enum DvrCmdSubmissionState state=dvr_cmd_submission_snapshot(p->journal,&p->submission);
    DvrCmdFrame *f=&p->submission.view;
    if(state==DVR_CMD_SUBMISSION_LOST){
        if(starting){dvr_cmd_submission_release(p->journal,&p->submission);return DVR_DESKTOP_UNAVAILABLE;}
        desktop_endpoint_need_root(p);p->root_requested=1;
        return desktop_endpoint_fail(p,DVR_DESKTOP_NEEDS_ROOT,"submitted source lost");
    }
    if(starting){
        if(!resident_can_start(p,f)){
            dvr_cmd_submission_release(p->journal,&p->submission);
            return resident_poll_sealed(p,previous,budget,alpha,clock,clock_context);
        }
        p->submission_alpha=resident_alpha(p,f,previous,alpha);
        /* The preceding sealed sample is obsolete once a new original
         * request starts. No output queue and no duplicate endpoint raster. */
        desktop_sample_drop(p);
        p->submission_timing=(DvrDesktopSubmissionTiming){.tick=f->tick.tick};
        p->resident_last_started=f->tick.tick;
    }
    if(state==DVR_CMD_SUBMISSION_OPEN&&p->submitted_events==f->event_count)return DVR_DESKTOP_PENDING;
    DvrStreamGlOutput out={0};
    uint64_t start=clock?clock(clock_context):0;
    DvrStreamFrameResult r=dvr_stream_gl_resident_submit(p->gl,p->journal,f,state==DVR_CMD_SUBMISSION_SEALED,
        p->submission_alpha,&out,budget);
    uint64_t end=clock?clock(clock_context):0;
    if(r!=DVR_STREAM_FRAME_OK){
        const char *why=dvr_stream_gl_error(p->gl);
        desktop_endpoint_need_root(p);p->root_requested=1;
        return desktop_endpoint_fail(p,DVR_DESKTOP_REJECTED,why&&*why?why:"submitted command execution failed");
    }
    DvrDesktopSubmissionTiming *t=&p->submission_timing;
    if(!t->first_ns)t->first_ns=start;
    if(end>=start)t->cpu_ns+=end-start;
    if(state==DVR_CMD_SUBMISSION_OPEN){
        if(!t->prefixes)t->first_ns=start;
        ++t->prefixes;t->events+=f->event_count-p->submitted_events;t->last_ns=end;
    }
    p->submitted_events=f->event_count;
    if(state==DVR_CMD_SUBMISSION_OPEN)return DVR_DESKTOP_PENDING;
    resident_finish(p,f,&out);t->complete_ns=end;
    dvr_cmd_submission_release(p->journal,&p->submission);p->submitted_events=0;p->error=NULL;
    return DVR_DESKTOP_ADVANCED;
}
DvrDesktopSubmissionTiming dvr_desktop_endpoint_submission_timing(const DvrDesktopEndpoint *p){
    return p?p->submission_timing:(DvrDesktopSubmissionTiming){0};
}
void dvr_desktop_endpoint_cancel_submission(DvrDesktopEndpoint *p){
    if(p&&p->submission.slot)desktop_endpoint_need_root(p);
}
DvrDesktopEndpointResult dvr_desktop_endpoint_prepare_resident(DvrDesktopEndpoint *p,
        const DvrDesktopEndpointTicket *expected,size_t budget,const DvrDesktopSampleOffer *offer){
    if(!p||!p->resident||!desktop_ticket_valid(expected)||!budget)
        return desktop_endpoint_fail(p,DVR_DESKTOP_REJECTED,"invalid resident offer");
    if(!p->requires_root&&desktop_ticket_equal(&p->prepared,expected)){
        DvrCmdLease check=DVR_CMD_LEASE_INIT;
        DvrDesktopEndpointResult r=desktop_endpoint_acquire(p,expected,&check);
        if(r!=DVR_DESKTOP_READY)return r;
        dvr_cmd_release(p->journal,&check);
        resident_publish(p,expected,offer);return DVR_DESKTOP_ADVANCED;
    }
    /* The offer never executes, replays, or reconstructs source commands. */
    return p->applied.tick>expected->tick.tick?DVR_DESKTOP_STALE:DVR_DESKTOP_PENDING;
}
DvrDesktopEndpointResult dvr_desktop_endpoint_compose(DvrDesktopEndpoint *p,
        const DvrDesktopEndpointTicket *expected,unsigned private_fbo,
        const Layout *layout,const LayoutConfig *config) {
    if(!private_fbo||!layout||!config)
        return desktop_endpoint_fail(p,DVR_DESKTOP_REJECTED,"private composition target required");
    DvrDesktopEndpointResult r=dvr_desktop_endpoint_current(p,expected);
    if(r!=DVR_DESKTOP_READY)return r;
    if(!dvr_desktop_composite_draw(p->compositor,private_fbo,layout,config,p->output.texture))
        return desktop_endpoint_fail(p,DVR_DESKTOP_REJECTED,"private composition failed");
    return dvr_desktop_endpoint_current(p,expected);
}
DvrDesktopEndpointResult dvr_desktop_sample_current(DvrDesktopEndpoint *p,
        const DvrDesktopEndpointTicket *expected,DvrDesktopClock clock,void *context) {
    if(!p||!clock||!desktop_ticket_valid(expected))
        return desktop_endpoint_fail(p,DVR_DESKTOP_REJECTED,"invalid sample offer");
    if(!p->sample_deadline||!p->sample.fence||!desktop_ticket_equal(&p->prepared,expected))
        return desktop_endpoint_fail(p,DVR_DESKTOP_UNAVAILABLE,"no exact fractional raster");
    if(clock(context)>=p->sample_deadline){desktop_sample_drop(p);return desktop_endpoint_fail(p,DVR_DESKTOP_EXPIRED,"sample deadline missed");}
    DvrDesktopEndpointResult r=dvr_desktop_endpoint_current(p,expected);
    if(r!=DVR_DESKTOP_READY)return r;
    int ready=dvr_stream_gl_output_ready(p->scratch,&p->sample);
    if(ready<0){desktop_sample_drop(p);return desktop_endpoint_fail(p,DVR_DESKTOP_REJECTED,"sample fence failed");}
    if(!ready)return desktop_endpoint_fail(p,DVR_DESKTOP_PENDING,"sample fence not ready");
    if(clock(context)>=p->sample_deadline){desktop_sample_drop(p);return desktop_endpoint_fail(p,DVR_DESKTOP_EXPIRED,"sample deadline missed");}
    return DVR_DESKTOP_READY;
}
DvrDesktopEndpointResult dvr_desktop_sample_compose(DvrDesktopEndpoint *p,
        const DvrDesktopEndpointTicket *expected,DvrDesktopClock clock,void *context,unsigned private_fbo,
        const Layout *layout,const LayoutConfig *config) {
    if(!private_fbo||!layout||!config)
        return desktop_endpoint_fail(p,DVR_DESKTOP_REJECTED,"private composition target required");
    DvrDesktopEndpointResult r=dvr_desktop_sample_current(p,expected,clock,context);
    if(r!=DVR_DESKTOP_READY)return r;
    if(!dvr_desktop_composite_draw(p->compositor,private_fbo,layout,config,p->sample.texture))
        return desktop_endpoint_fail(p,DVR_DESKTOP_REJECTED,"private sample composition failed");
    return dvr_desktop_sample_current(p,expected,clock,context);
}
DvrDesktopEndpointResult dvr_desktop_sample_take(DvrDesktopEndpoint *p,
        const DvrDesktopEndpointTicket *expected,DvrDesktopClock clock,void *context,
        DvrStreamGlOutput *out) {
    if(!out||out->fence||out->texture[0]||out->texture[1])
        return desktop_endpoint_fail(p,DVR_DESKTOP_REJECTED,"empty sample destination required");
    DvrDesktopEndpointResult r=dvr_desktop_sample_current(p,expected,clock,context);
    if(r!=DVR_DESKTOP_READY)return r;
    *out=p->sample;
    p->sample=(DvrStreamGlOutput){0};
    p->sample_deadline=0;
    return DVR_DESKTOP_READY;
}
const char *dvr_desktop_endpoint_error(const DvrDesktopEndpoint *p) {
    return p?p->error:"no endpoint bridge";
}
