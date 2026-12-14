#include "dvr_desktop_endpoint.h"
#include <stdlib.h>

struct DvrDesktopEndpoint {
    DvrCmdJournal *journal;
    DvrStreamGl *gl;
    DvrDesktopComposite *compositor;
    DvrStreamGlOutput output;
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
static void desktop_endpoint_drop(DvrDesktopEndpoint *p) {
    if(p->output.fence||p->output.texture[0]||p->output.texture[1])
        dvr_stream_gl_output_release(p->gl,&p->output);
    p->prepared=(DvrDesktopEndpointTicket){0};
}
static void desktop_endpoint_need_root(DvrDesktopEndpoint *p) {
    desktop_endpoint_drop(p);
    dvr_stream_gl_endpoint_invalidate(p->gl);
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
void dvr_desktop_endpoint_destroy(DvrDesktopEndpoint *p) {
    if(!p)return;
    desktop_endpoint_drop(p);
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
DvrDesktopEndpointResult dvr_desktop_endpoint_prepare(DvrDesktopEndpoint *p,
        const DvrDesktopEndpointTicket *expected,size_t budget) {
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
    desktop_endpoint_drop(p);
    DvrStreamFrameResult executed=dvr_stream_gl_endpoint(p->gl,p->journal,l.current,&p->output,budget,NULL);
    dvr_cmd_release(p->journal,&l);
    if(executed!=DVR_STREAM_FRAME_OK||!p->output.fence||!p->output.texture[0]||!p->output.texture[1]||
       !p->output.width[0]||!p->output.width[1]||!p->output.height[0]||!p->output.height[1]||
       !p->output.generation||p->output.tick!=expected->tick.tick||p->output.scene!=expected->tick.scene||
       p->output.cut!=expected->tick.cut||p->output.previous_tick||p->output.alpha!=1.f) {
        desktop_endpoint_need_root(p);
        return desktop_endpoint_fail(p,DVR_DESKTOP_REJECTED,"complete endpoint execution failed");
    }
    p->applied=expected->tick;p->prepared=*expected;p->requires_root=0;
    return dvr_desktop_endpoint_current(p,expected);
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
const char *dvr_desktop_endpoint_error(const DvrDesktopEndpoint *p) {
    return p?p->error:"no endpoint bridge";
}
