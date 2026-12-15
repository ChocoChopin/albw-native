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
    int requires_root;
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
        dvr_stream_gl_output_release(p->scratch,&p->sample);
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
    if(p->scratch)dvr_stream_gl_discard_linked_scratch(p->scratch);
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
void dvr_desktop_endpoint_destroy(DvrDesktopEndpoint *p) {
    if(!p)return;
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
    if(!p||!desktop_ticket_valid(expected)||!budget)
        return desktop_endpoint_fail(p,DVR_DESKTOP_REJECTED,"invalid endpoint offer");
    if(!p->requires_root&&p->output.fence&&desktop_ticket_equal(&p->prepared,expected))
        return dvr_desktop_endpoint_current(p,expected);
    DvrCmdLease l=DVR_CMD_LEASE_INIT;
    DvrDesktopEndpointResult r=desktop_endpoint_acquire(p,expected,&l);
    if(r!=DVR_DESKTOP_READY)return r;
    const DvrCmdTick *t=&l.current->tick;
    if(t->base_tick && (p->requires_root||p->applied.tick==UINT64_MAX||
        t->base_tick!=p->applied.tick||t->tick!=p->applied.tick+1||
        t->scene!=p->applied.scene||t->cut!=p->applied.cut||t->time_ns<=p->applied.time_ns)) {
        dvr_cmd_release(p->journal,&l);desktop_endpoint_need_root(p);
        return desktop_endpoint_fail(p,DVR_DESKTOP_NEEDS_ROOT,"missing exact applied predecessor");
    }
    unsigned prior=p->semantic_index,next=prior^1u;
    DvrDesktopInventory inventory={0};
    int has=p->scratch&&read&&read(read_context,p->journal,l.current,&inventory)&&
        inventory.draws&&inventory.draw_count&&(!inventory.pass_count||inventory.passes);
    /* Clone only BEFORE advancing the private normal executor. This work
     * belongs entirely to the consumer; no native producer or swap waits. */
    int cloned=has&&inventory.pass_count&&p->has_inventory&&l.previous&&
        dvr_stream_semantic_ready(p->semantic[prior],p->journal,&l.previous->tick,l.previous->seal_ns)&&sample_before_deadline(offer)&&
        dvr_stream_gl_prepare_linked_scratch(p->scratch,p->gl,p->journal,&l);
    desktop_endpoint_drop(p);
    DvrStreamFrameResult executed=has?dvr_stream_gl_endpoint_collect_observed(p->gl,p->journal,l.current,&p->output,budget,NULL,
        p->semantic[next],inventory.passes,inventory.pass_count,inventory.draws,inventory.draw_count):
        dvr_stream_gl_endpoint(p->gl,p->journal,l.current,&p->output,budget,NULL);
    if(executed!=DVR_STREAM_FRAME_OK||!complete_output(&p->output,&expected->tick)||p->output.previous_tick||p->output.alpha!=1.f) {
        const char *why=dvr_stream_gl_error(p->gl);
        dvr_cmd_release(p->journal,&l);
        desktop_endpoint_need_root(p);
        return desktop_endpoint_fail(p,DVR_DESKTOP_REJECTED,why&&*why?why:"complete endpoint execution failed");
    }
    p->applied=expected->tick;p->prepared=*expected;p->requires_root=0;
    p->semantic_index=next;p->has_inventory=has&&
        dvr_stream_semantic_ready(p->semantic[next],p->journal,&l.current->tick,l.current->seal_ns);
    if(cloned&&p->has_inventory&&sample_before_deadline(offer)) {
        DvrStreamFrameResult sampled=dvr_stream_gl_sample_observed(p->scratch,p->gl,p->journal,&l,
            p->semantic[prior],p->semantic[next],offer->max_turn_rad,offer->max_translation,offer->alpha,
            &p->sample,offer->op_budget,NULL);
        if(sampled==DVR_STREAM_FRAME_OK&&complete_output(&p->sample,&expected->tick)&&
           p->sample.previous_tick==l.previous->tick.tick&&p->sample.alpha==offer->alpha&&sample_before_deadline(offer))
            p->sample_deadline=offer->deadline_ns;
        else desktop_sample_drop(p);
    } else if(cloned)dvr_stream_gl_discard_linked_scratch(p->scratch);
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
