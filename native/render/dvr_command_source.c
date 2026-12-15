#include "dvr_command_source.h"
#include <stdlib.h>

enum { SOURCE_DEPTH=9, TOKEN_SLOT_MASK=0xfffff, TOKEN_CACHE_SLOTS=16384 };
typedef struct { uint64_t revision, epoch; uint32_t token; DvrCmdRef ref; DvrCmdDrawIssued draw; } SeenToken;
typedef struct {
    DvrCmdLocation loc; const uint8_t *raw; const ROp *decoded;
    uint32_t extent; int at_valid,issued;
    DvrCmdDrawIssued draw;
    uint64_t instance_key,instance_generation;
    uint32_t instances;
} Invocation;
struct DvrCmdSource {
    DvrCmdJournal *journal;
    SeenToken *tokens;
    uint32_t token_slots, cache_slots;
    uint64_t epoch, occurrence, world, camera;
    uint32_t pass, depth;
    Invocation stack[SOURCE_DEPTH];
    int active, bad;
    DvrCmdTick current_tick,previous_tick;
    uint64_t previous_seal_ns,previous_mutation_epoch,current_mutation_epoch;
    int previous_valid,previous_candidate,previous_observed;
    int observed,observed_missing,continuity_recorded;
    uint64_t request,draws,issued,instance_selections,instance_issues;
    uint32_t request_kind;
    unsigned seed_registry,seed_range,request_seen,seed_surface_valid;
    DvrCmdSurfaceDesc seed_surface;
    DvrCmdSourceStats stats;
};
static int ready(const DvrCmdSource *s) { return s && s->active && !s->bad; }
static void epoch(DvrCmdSource *s) {
    if (++s->epoch==0) {
        for (uint32_t i=0;i<s->cache_slots;i++) s->tokens[i].epoch=0;
        s->epoch=1;
    }
}
void dvr_cmd_source_reject(DvrCmdSource *s) {
    if (s && s->active && !s->bad) { s->bad=1; s->previous_valid=0; ++s->stats.rejected; }
}
static int append(DvrCmdSource *s,DvrCmdLocation l,const void *bytes,uint32_t size,DvrCmdRef ref) {
    if (!ready(s)) return 0;
    if (dvr_cmd_append(s->journal,l,bytes,size,ref)) { s->seed_surface_valid=0;return 1; }
    dvr_cmd_source_reject(s); return 0;
}
DvrCmdSource *dvr_cmd_source_create(DvrCmdLimits limits,uint32_t token_slots) {
    if (!token_slots || token_slots>TOKEN_SLOT_MASK) return NULL;
    DvrCmdSource *s=calloc(1,sizeof *s);
    if (!s) return NULL;
    s->cache_slots=token_slots<TOKEN_CACHE_SLOTS?token_slots:TOKEN_CACHE_SLOTS;
    /* Leave at least half the version slots for frames and other sources.
     * Direct-map collisions merely force an exact redefinition. */
    if (s->cache_slots>limits.versions/2 && limits.versions>1) s->cache_slots=limits.versions/2;
    s->tokens=calloc(s->cache_slots,sizeof *s->tokens);
    s->journal=dvr_cmd_create(limits);
    if (!s->tokens || !s->journal) { free(s->tokens); dvr_cmd_destroy(s->journal); free(s); return NULL; }
    s->token_slots=token_slots; s->epoch=1; return s;
}
int dvr_cmd_source_destroy(DvrCmdSource *s) {
    if (!s) return 1;
    if (s->active || !dvr_cmd_destroy(s->journal)) return 0;
    free(s->tokens); free(s); return 1;
}
DvrCmdJournal *dvr_cmd_source_journal(DvrCmdSource *s) { return s?s->journal:NULL; }
DvrCmdSourceStats dvr_cmd_source_stats(const DvrCmdSource *s) { return s->stats; }
int dvr_cmd_source_begin(DvrCmdSource *s,DvrCmdTick tick) {
    if (!s) return 0;
    if (s->active) { dvr_cmd_source_reject(s); return 0; }
    if (!dvr_cmd_begin(s->journal,tick)) { s->previous_valid=0; epoch(s); ++s->stats.rejected; return 0; }
    if (!tick.base_tick) epoch(s);
    s->current_tick=tick; s->continuity_recorded=s->observed=s->observed_missing=0;
    s->current_mutation_epoch=0;
    s->active=1; s->bad=0; s->depth=0; s->occurrence=0;
    s->world=s->camera=0; s->pass=0;
    s->request=s->draws=s->issued=s->instance_selections=s->instance_issues=0;s->request_kind=0;
    s->seed_registry=s->seed_range=s->request_seen=s->seed_surface_valid=0;return 1;
}
void dvr_cmd_source_scope(DvrCmdSource *s,uint64_t world,uint64_t camera,uint32_t pass) {
    if (!ready(s)) return;
    if (s->depth) { dvr_cmd_source_reject(s); return; }
    s->world=world; s->camera=camera; s->pass=pass;
}
static DvrCmdLocation root(DvrCmdSource *s,uint32_t kind,uint64_t address) {
    return (DvrCmdLocation){.occurrence=++s->occurrence,.source=address,.kind=kind,
                            .world=s->world,.camera=s->camera,.pass=s->pass};
}
static Invocation *top(DvrCmdSource *s) { return s->depth?&s->stack[s->depth-1]:NULL; }
uint64_t dvr_cmd_source_invocation(const DvrCmdSource *s) {
    return s&&s->active&&!s->bad&&s->depth?s->stack[s->depth-1].loc.source:0;
}
int dvr_cmd_source_cursor(const DvrCmdSource *s,DvrCmdLocation *out) {
    if(!out||!s||!s->active||s->bad||!s->depth||!s->stack[s->depth-1].at_valid)return 0;
    *out=s->stack[s->depth-1].loc;return 1;
}
static Invocation *enter(DvrCmdSource *s,uint32_t kind,uint64_t address,uint32_t extent) {
    if (!ready(s)) return NULL;
    Invocation *p=top(s);
    if (s->depth==SOURCE_DEPTH || (p&&!p->at_valid) || (!p&&kind==DVR_CMD_BLOB)) {
        dvr_cmd_source_reject(s); return NULL;
    }
    DvrCmdLocation l=root(s,kind,address);
    if (p) { l.parent=p->loc.occurrence; l.caller=p->loc.at; }
    l.at.kind=kind==DVR_CMD_BLOB?DVR_CMD_CURSOR_DECODED:DVR_CMD_CURSOR_RAW;
    Invocation *i=&s->stack[s->depth++]; *i=(Invocation){.loc=l,.extent=extent}; return i;
}
uint64_t dvr_cmd_source_request(DvrCmdSource *s,const DvrCmdGraphicsRequest *r) {
    if (!ready(s)) return 0;
    if (s->depth || !r) { dvr_cmd_source_reject(s); return 0; }
    DvrCmdLocation l=root(s,DVR_CMD_REQUEST,0);
    if (!append(s,l,r,sizeof *r,DVR_CMD_NO_REF)) return 0;
    ++s->stats.requests;
    s->request=l.occurrence;s->request_kind=r->kind;s->request_seen=1;s->seed_surface_valid=0;
    return l.occurrence;
}
void dvr_cmd_source_raw(DvrCmdSource *s,uint64_t address,const void *bytes,uint32_t size) {
    Invocation *i=enter(s,DVR_CMD_RANGE,address,size);
    if (i&&append(s,i->loc,bytes,size,DVR_CMD_NO_REF)) {
        i->raw=dvr_cmd_build_last_bytes(s->journal,NULL); ++s->stats.ranges;
    }
}
void dvr_cmd_source_raw_word(DvrCmdSource *s,uint32_t offset,int marker,uint32_t token) {
    if (!ready(s)) return;
    Invocation *i=top(s); uint32_t words[2];
    if (!i || !i->raw || offset>i->extent || i->extent-offset<sizeof words) {
        dvr_cmd_source_reject(s); return;
    }
    memcpy(words,i->raw+offset,sizeof words);
    if ((words[1]==RENDER_MARK)!=!!marker || (marker&&words[0]!=token)) dvr_cmd_source_reject(s);
}
void dvr_cmd_source_blob(DvrCmdSource *s,uint64_t address,DvrCmdRef ref,uint32_t ops) {
    if (!ready(s)) return;
    const DvrCmdVersion *v=dvr_cmd_version_owned(s->journal,ref);
    if (!v || v->kind!=DVR_CMD_V_BLOB || v->key!=address || (uint64_t)ops*sizeof(ROp)!=v->size) {
        dvr_cmd_source_reject(s); return;
    }
    Invocation *i=enter(s,DVR_CMD_BLOB,address,ops);
    if (i&&append(s,i->loc,NULL,0,ref)) {++s->stats.blobs;i->decoded=v->data;}
}
static Invocation *at(DvrCmdSource *s,uint32_t kind,uint32_t offset) {
    if (!ready(s)) return NULL;
    Invocation *i=top(s);
    if (!i || i->loc.at.kind!=kind || offset>=i->extent ||
        (kind==DVR_CMD_CURSOR_RAW && (i->extent-offset<8 || ((i->loc.source+offset)&3)))) {
        dvr_cmd_source_reject(s); return NULL;
    }
    i->loc.at.offset=offset; i->at_valid=1;i->issued=0;i->draw=(DvrCmdDrawIssued){0};
    i->instance_key=i->instance_generation=0;i->instances=0;return i;
}
static void draw_at(DvrCmdSource *s,Invocation *i,const ROp *op) {
    if(!op)return;
    i->draw=dvr_cmd_draw_shape(op);
    if(i->draw.count)++s->draws;
}
void dvr_cmd_source_marker(DvrCmdSource *s,uint32_t offset,uint32_t token,uint64_t revision,const ROp *op) {
    Invocation *i=at(s,DVR_CMD_CURSOR_RAW,offset);
    if (!i) return;
    ++s->stats.markers;
    uint32_t slot=token&TOKEN_SLOT_MASK;
    SeenToken *t=slot&&slot<=s->token_slots?&s->tokens[(slot-1)%s->cache_slots]:NULL;
    DvrCmdLocation l=i->loc; l.kind=DVR_CMD_TOKEN; l.source=token;
    if (!op) {
        l.flags=DVR_CMD_TOKEN_STALE;
        if (t&&t->token==token) {
            if (t->ref.generation) dvr_cmd_version_release(s->journal,t->ref);
            *t=(SeenToken){0};
        }
        if (append(s,l,NULL,0,DVR_CMD_NO_REF)) ++s->stats.stale;
        return;
    }
    if (!t || !revision) { dvr_cmd_source_reject(s); return; }
    if (t->token!=token || t->revision!=revision || !t->ref.generation) {
        if (t->ref.generation) dvr_cmd_version_release(s->journal,t->ref);
        *t=(SeenToken){0};
        size_t n=dvr_cmd_token_size(op);
        DvrCmdRef r=n?dvr_cmd_version_copy(s->journal,DVR_CMD_V_TOKEN,token,op,n):DVR_CMD_NO_REF;
        if (!r.generation) { dvr_cmd_source_reject(s); return; }
        *t=(SeenToken){.revision=revision,.token=token,.ref=r,.draw=dvr_cmd_draw_shape(op)};
    }
    i->draw=t->draw;if(i->draw.count)++s->draws;
    if (t->epoch==s->epoch) return;
    /* A new independent frame still requires the definition event, but
     * unchanged native registrations reuse the identical immutable bytes. */
    if (append(s,l,NULL,0,t->ref)) { t->epoch=s->epoch; ++s->stats.definitions; }
}
void dvr_cmd_source_decoded(DvrCmdSource *s,uint32_t index) {
    Invocation *i=at(s,DVR_CMD_CURSOR_DECODED,index);
    if(i&&i->decoded)draw_at(s,i,i->decoded+index);
}
void dvr_cmd_source_return(DvrCmdSource *s,uint32_t offset,uint32_t units,const void *next) {
    Invocation *i=at(s,DVR_CMD_CURSOR_RAW,offset);
    if (!i) return;
    if (i->extent-offset>16 || i->loc.source>UINT64_MAX-offset-16) { dvr_cmd_source_reject(s); return; }
    DvrCmdLocation l=i->loc; l.kind=DVR_CMD_RETURN; l.source+=offset+8;
    if (!append(s,l,&units,sizeof units,DVR_CMD_NO_REF)) return;
    ++s->stats.returns;
    if (!units || units>DVR_CMD_RETURN_MAX_UNITS) return;
    l.kind=DVR_CMD_RANGE; l.source+=8; l.parent=l.occurrence; l.caller=l.at;
    l.at.segment++; l.at.offset=0;
    i->loc=l; i->extent=units*8; i->at_valid=0;
    if (append(s,l,next,i->extent,DVR_CMD_NO_REF)) {
        i->raw=dvr_cmd_build_last_bytes(s->journal,NULL); ++s->stats.ranges;
    }
}
void dvr_cmd_source_resource(DvrCmdSource *s,const DvrCmdResourceBinding *b,uint64_t key,DvrCmdRef ref) {
    if (!ready(s)) return;
    Invocation *i=top(s);
    const DvrCmdVersion *v=dvr_cmd_version_owned(s->journal,ref);
    if (!v || v->key!=key || !dvr_cmd_resource_size_valid(b,v) || (i&&!i->at_valid)) {
        dvr_cmd_source_reject(s); return;
    }
    DvrCmdLocation l=i?i->loc:root(s,DVR_CMD_RESOURCE,key);
    l.kind=DVR_CMD_RESOURCE; l.source=key;
    if (append(s,l,b,sizeof *b,ref)) {
        ++s->stats.resources;
        if(i&&b->kind==DVR_CMD_RES_INSTANCE){
            ++s->instance_selections;
            /* Candidate diagnostics may include inconsistent evidence, but
             * no such selection can certify an actual issued draw. */
            if(i->instance_generation||!b->source||b->flags||b->u.buffer.layout||b->u.buffer.buffer||
                b->u.buffer.index_u16||b->u.buffer.dst_offset||b->u.buffer.stride!=3*sizeof(float)||
                b->u.buffer.element_count<2||b->u.buffer.element_count>0x7fffffffu)i->instances=UINT32_MAX;
            else {i->instance_key=key;i->instance_generation=ref.generation;
                i->instances=b->u.buffer.element_count;}
        }
    }
}
void dvr_cmd_source_unbind(DvrCmdSource *s,const DvrCmdResourceBinding *b,uint64_t key) {
    if (!ready(s)) return;
    Invocation *i=top(s);
    if (!b || b->flags!=DVR_CMD_UNBIND_EXACT || !b->kind || (i&&!i->at_valid)) {
        dvr_cmd_source_reject(s); return;
    }
    DvrCmdLocation l=i?i->loc:root(s,DVR_CMD_UNBIND,key);
    l.kind=DVR_CMD_UNBIND; l.source=key;
    append(s,l,b,sizeof *b,DVR_CMD_NO_REF);
}
static int same_tick(DvrCmdTick a,DvrCmdTick b) {
    return a.tick==b.tick && a.scene==b.scene && a.cut==b.cut &&
        a.time_ns==b.time_ns && a.base_tick==b.base_tick;
}
static int valid_continuity(const DvrCmdSource *s,const DvrCmdObservation *o,uint64_t key) {
    DvrCmdTick p=o->u.continuity.previous,c=o->u.continuity.current;
    uint64_t mutation_epoch=o->u.continuity.mutation_epoch;
    /* Candidate diagnostics and strict observed normal deltas are separate
     * lineages. A legacy non-observed delta never supplies this receipt. */
    int mode=c.base_tick ? (!s->previous_candidate&&s->previous_observed&&c.base_tick==p.tick)
                         : (s->previous_candidate&&!p.base_tick);
    return !key && !o->request && o->flags==DVR_CMD_OBS_CONTINUITY_COVERED &&
        !s->depth && !s->occurrence && !s->continuity_recorded && s->previous_valid && mode &&
        same_tick(p,s->previous_tick) && same_tick(c,s->current_tick) &&
        c.tick>p.tick && c.tick-p.tick==1 && c.time_ns>p.time_ns &&
        p.scene==c.scene && p.cut==c.cut &&
        o->u.continuity.previous_seal_ns==s->previous_seal_ns &&
        p.time_ns<=s->previous_seal_ns && s->previous_seal_ns<=c.time_ns &&
        mutation_epoch!=0 && (!s->previous_mutation_epoch||s->previous_mutation_epoch==mutation_epoch);
}
static int valid_issue(const DvrCmdSource *s,const Invocation *i,const DvrCmdObservation *o,uint64_t key) {
    if(!i||!i->at_valid||i->issued||!key||key!=i->loc.source||
       o->flags!=DVR_CMD_OBS_EXECUTED||!o->request||o->request!=s->request||
       s->request_kind!=DVR_CMD_REQ_COMMAND||!dvr_cmd_draw_matches(i->draw,o->u.draw))return 0;
    return i->instance_key==o->u.draw.instance_key&&i->instance_generation==o->u.draw.instance_generation&&
        i->instances==o->u.draw.instances;
}
static int same_surface(const DvrCmdSurfaceDesc *a,const DvrCmdSurfaceDesc *b) {
    return a->key==b->key&&a->generation==b->generation&&a->bytes==b->bytes&&a->w==b->w&&a->h==b->h&&
        a->physical_h==b->physical_h&&a->fmt==b->fmt&&a->scale==b->scale&&a->kind==b->kind&&a->flags==b->flags;
}
static int valid_seed(const DvrCmdSource *s,const DvrCmdObservation *o,uint64_t key) {
    if(s->current_tick.base_tick||s->depth||s->request_seen||s->seed_registry!=1||o->request||
       o->flags!=DVR_CMD_OBS_EXECUTED)return 0;
    if(o->kind==DVR_CMD_OBS_RETAINED_RANGE)return !key&&!s->seed_range&&dvr_cmd_retained_range_valid(&o->u.range);
    const DvrCmdRetainedClear *r=&o->u.retained_clear;
    return s->seed_surface_valid&&key==r->surface.key&&r->epoch==s->current_tick.cut&&
        same_surface(&s->seed_surface,&r->surface)&&dvr_cmd_retained_clear_valid(r);
}
void dvr_cmd_source_observation(DvrCmdSource *s,const DvrCmdObservation *o,uint64_t key) {
    if (!ready(s)) return;
    Invocation *i=top(s);
    if (!o||o->kind<DVR_CMD_OBS_REGISTRY_BEGIN||o->kind>DVR_CMD_OBS_RETAINED_CLEAR||(i&&!i->at_valid) ||
        (o->kind==DVR_CMD_OBS_CONTINUITY&&!valid_continuity(s,o,key))||
        (o->kind==DVR_CMD_OBS_DRAW_ISSUED&&!valid_issue(s,i,o,key))||
        ((o->kind==DVR_CMD_OBS_RETAINED_RANGE||o->kind==DVR_CMD_OBS_RETAINED_CLEAR)&&!valid_seed(s,o,key))) {
        dvr_cmd_source_reject(s); return;
    }
    DvrCmdLocation l=i?i->loc:root(s,DVR_CMD_OBSERVATION,key);
    l.kind=DVR_CMD_OBSERVATION; l.source=key;
    if(append(s,l,o,sizeof *o,DVR_CMD_NO_REF)) {
        ++s->stats.observations;
        s->observed=1;
        s->seed_surface_valid=0;
        if(o->kind==DVR_CMD_OBS_REGISTRY_BEGIN)
            s->seed_registry=(!s->seed_registry&&!s->request_seen&&!i&&!o->request&&!key)?1:3;
        if(o->kind==DVR_CMD_OBS_REGISTRY_END)s->seed_registry=2;
        if(o->kind==DVR_CMD_OBS_RETAINED_RANGE)s->seed_range=1;
        if(o->kind==DVR_CMD_OBS_SURFACE&&s->seed_registry==1&&!i&&!o->request){
            s->seed_surface=o->u.surface.dst;s->seed_surface_valid=1;
        }
        if(o->kind==DVR_CMD_OBS_MISSING)s->observed_missing=1;
        if(o->kind==DVR_CMD_OBS_DRAW_ISSUED){i->issued=1;++s->issued;if(o->u.draw.instances)++s->instance_issues;}
        if(o->kind==DVR_CMD_OBS_REQUEST_END){s->request=0;s->request_kind=0;}
        if(o->kind==DVR_CMD_OBS_CONTINUITY) {
            s->continuity_recorded=1;s->current_mutation_epoch=o->u.continuity.mutation_epoch;
            /* The strict observed consumer resets the command dictionary
             * on every linked tick. Existing immutable token bytes may be
             * retained, but definitions must be emitted in this frame. */
            if(s->current_tick.base_tick)epoch(s);
        }
    }
}
void dvr_cmd_source_leave(DvrCmdSource *s) {
    if (!ready(s)) return;
    if (!s->depth) { dvr_cmd_source_reject(s); return; }
    --s->depth;
}
void dvr_cmd_source_cut(DvrCmdSource *s) {
    if (!s) return;
    s->previous_valid=0;
    dvr_cmd_cut(s->journal); epoch(s); s->active=s->bad=0; s->depth=0;
}
static int finish(DvrCmdSource *s,const DvrCmdPresent *present,uint64_t seal,int closure_proven,int candidate) {
    if (!s || !s->active) return 0;
    int delta=s->current_tick.base_tick!=0;
    int observed_delta=delta&&(s->observed||(s->previous_valid&&s->previous_observed));
    if (s->depth || !present || (candidate&&delta) ||
        (s->continuity_recorded&&!candidate&&!delta) ||
        (!candidate&&(s->observed_missing||(observed_delta&&!s->continuity_recorded)||
            (s->observed&&(s->draws!=s->issued||s->instance_selections!=s->instance_issues)))))
        dvr_cmd_source_reject(s);
    if (!s->bad) append(s,root(s,DVR_CMD_PRESENT,0),present,sizeof *present,DVR_CMD_NO_REF);
    int ok=0;
    if (!closure_proven) ++s->stats.incomplete;
    if (s->bad || (!closure_proven&&!candidate)) dvr_cmd_abort(s->journal);
    else ok=candidate?dvr_cmd_commit_candidate(s->journal,seal):dvr_cmd_commit(s->journal,seal);
    s->previous_valid=ok;
    if(ok) {
        s->previous_tick=s->current_tick;s->previous_seal_ns=seal;
        s->previous_candidate=candidate;s->previous_observed=s->observed;
        s->previous_mutation_epoch=s->current_mutation_epoch;
    }
    if (!ok || candidate) epoch(s);
    s->active=s->bad=0; s->depth=0; return ok;
}
int dvr_cmd_source_finish(DvrCmdSource *s,const DvrCmdPresent *p,uint64_t seal,int closure_proven) {
    return finish(s,p,seal,closure_proven,0);
}
int dvr_cmd_source_finish_candidate(DvrCmdSource *s,const DvrCmdPresent *p,uint64_t seal) {
    return finish(s,p,seal,0,1);
}
