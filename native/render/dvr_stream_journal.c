#include "dvr_stream_journal.h"
#include "dvr_command_payloads.h"
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint32_t token;
    uint32_t epoch;
    uint32_t definition_event;
    uint8_t live;
    uint64_t generation;
    ROp op;
} Token;

struct DvrStreamInterpreter {
    Token *tokens;
    size_t capacity;
    uint32_t epoch;
    DvrCmdTick applied;
    DvrCmdTick submission;
    const DvrCmdJournal *submission_journal;
    const DvrCmdEvent *submission_events;
    const uint8_t *submission_bytes;
    uint32_t submission_next;
    size_t submission_budget;
};

DvrStreamInterpreter *dvr_stream_interpreter_create(size_t n) {
    if (!n || (n & (n-1)) || n > SIZE_MAX / sizeof(Token)) return NULL;
    DvrStreamInterpreter *i = calloc(1,sizeof *i);
    if (!i) return NULL;
    i->tokens = calloc(n,sizeof *i->tokens);
    if (!i->tokens) { free(i); return NULL; }
    i->capacity = n;
    i->epoch = 1;
    return i;
}

void dvr_stream_interpreter_destroy(DvrStreamInterpreter *i) {
    if (i) { free(i->tokens); free(i); }
}

void dvr_stream_interpreter_invalidate(DvrStreamInterpreter *i) {
    if (!i) return;
    /* Strict observed ticks withdraw all old token definitions. An epoch
     * changes their authority in O(1), without clearing the ROp storage.
     * Wrap is the only case that needs a physical clear. */
    if (!++i->epoch) {
        memset(i->tokens,0,i->capacity*sizeof *i->tokens);
        i->epoch=1;
    }
    i->applied = (DvrCmdTick){0};
    i->submission=(DvrCmdTick){0};
}

const DvrCmdTick *dvr_stream_interpreter_applied(const DvrStreamInterpreter *i) {
    return i && i->applied.tick ? &i->applied : NULL;
}
int dvr_stream_interpreter_clone_observed_base(DvrStreamInterpreter *i,const DvrStreamInterpreter *source){
    if(!i||i==source||i->applied.tick||!source||!source->applied.tick)return 0;
    dvr_stream_interpreter_invalidate(i);i->applied=source->applied;return 1;
}

static Token *find_token(DvrStreamInterpreter *i, uint32_t token, int create) {
    uint32_t h = token;
    h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15; h *= 0x846ca68bu; h ^= h >> 16;
    Token *vacant = NULL;
    for (size_t probe=0; probe<i->capacity; ++probe) {
        Token *t = &i->tokens[(h+probe)&(i->capacity-1)];
        if (t->epoch!=i->epoch) {if(!vacant)vacant=t;break;}
        if (t->token==token) return t;
        if (!t->live && !vacant) vacant=t;
    }
    if (!create || !vacant) return NULL;
    *vacant=(Token){.token=token,.epoch=i->epoch};
    return vacant;
}

typedef struct {
    DvrStreamInterpreter *i;
    const DvrCmdJournal *journal;
    const DvrCmdFrame *frame;
    const DvrStreamInterpreterOps *ops;
    void *context;
    uint32_t next;
    DvrStreamReadCursor *diagnostic;
} Apply;

static const DvrCmdEvent *peek(const Apply *a) {
    return a->next < a->frame->event_count ? &a->frame->events[a->next] : NULL;
}

static int equal_cursor(DvrCmdCursor a, DvrCmdCursor b) {
    return a.kind==b.kind && a.segment==b.segment && a.offset==b.offset;
}

static int location(const Apply *a,const DvrStreamCommandLocation *at,DvrCmdLocation *out) {
    if (at->depth > DVR_STREAM_CALL_DEPTH) return 0;
    const DvrStreamCommandSite *site=&at->path[at->depth];
    if (!site->version || site->version>a->frame->event_count || site->offset>UINT32_MAX) return 0;
    *out=a->frame->events[site->version-1].location;
    out->at.offset=(uint32_t)site->offset;
    if(a->diagnostic){a->diagnostic->location=*out;a->diagnostic->next_event=a->next;a->diagnostic->key=0;}
    return 1;
}

static int bytes(const Apply *a,const DvrCmdEvent *e,const void **out) {
    if (e->offset>a->frame->byte_count || e->size>a->frame->byte_count-e->offset ||
        (e->size&&!a->frame->bytes)) return 0;
    *out=e->size?a->frame->bytes+e->offset:NULL;
    return 1;
}

static const DvrCmdVersion *version(const Apply *a,const DvrCmdEvent *e,uint32_t kind) {
    const DvrCmdVersion *v=dvr_cmd_event_version(a->journal,e);
    return v&&v->generation==e->version.generation&&v->key==e->location.source&&
        v->kind==kind&&(!v->size||v->data)?v:NULL;
}

static int backend_event(Apply *a,const DvrCmdEvent *e) {
    if(a->diagnostic){a->diagnostic->location=e->location;a->diagnostic->next_event=a->next;a->diagnostic->key=e->location.source;}
    const void *b=NULL;
    if (!bytes(a,e,&b)) return 0;
    const DvrCmdVersion *v=NULL;
    if (e->location.kind==DVR_CMD_RESOURCE) {
        v=version(a,e,DVR_CMD_V_RESOURCE);
        if (!v) return 0;
    } else if (e->version.generation) return 0;
    return a->ops->event(a->context,e,b,v);
}

static int view(Apply *a,const DvrCmdEvent *e,DvrStreamCommandView *v) {
    const void *b=NULL;
    if (!e || !bytes(a,e,&b) || !e->location.occurrence || e->location.at.offset) return 0;
    uint64_t id=(uint64_t)(e-a->frame->events)+1;
    if (e->location.kind==DVR_CMD_RANGE) {
        if (e->location.at.kind!=DVR_CMD_CURSOR_RAW) return 0;
        size_t n=e->size;
        if (e->version.generation) {
            const DvrCmdVersion *r=version(a,e,DVR_CMD_V_RANGE);
            if (!r||n) return 0;
            b=r->data; n=r->size;
        }
        if (n>UINT32_MAX || (n&&!b)) return 0;
        *v=(DvrStreamCommandView){.version=id,.kind=DVR_STREAM_RAW_COMMANDS,
            .data.raw=b,.extent=n,.length=n,.alignment_skip=(unsigned)(0-e->location.source)&3u};
    } else if (e->location.kind==DVR_CMD_BLOB) {
        const DvrCmdVersion *r=version(a,e,DVR_CMD_V_BLOB);
        if (!r||e->location.at.kind!=DVR_CMD_CURSOR_DECODED||r->size%sizeof(ROp)||
            (uintptr_t)r->data%_Alignof(ROp)) return 0;
        size_t n=r->size/sizeof(ROp);
        *v=(DvrStreamCommandView){.version=id,.kind=DVR_STREAM_DECODED_COMMANDS,
            .data.decoded=r->data,.extent=n,.length=n};
    } else return 0;
    ++a->next;
    return 1;
}

/* Consume ordered bindings at the exact op occurrence. A repeated token
 * may resolve to a different immutable generation at a later occurrence;
 * the dictionary is copied consumer data, never a pointer into a lease. */
static int bindings(Apply *a,const DvrCmdLocation *loc,int raw,uint32_t token,int *stale) {
    const DvrCmdEvent *e;
    int token_seen=0;
    while ((e=peek(a))&&e->location.occurrence==loc->occurrence&&equal_cursor(e->location.at,loc->at)) {
        switch(e->location.kind) {
        case DVR_CMD_TOKEN: {
            if (!raw||token_seen++||e->location.source!=token) return 0;
            if (e->location.flags&DVR_CMD_TOKEN_STALE) {
                if (e->version.generation||e->size) return 0;
                Token *t=find_token(a->i,token,0);
                if (t) t->live=0;
                *stale=1;
            } else {
                const DvrCmdVersion *v=version(a,e,DVR_CMD_V_TOKEN);
                ROp decoded;
                if (!dvr_cmd_token_decode(v,&decoded)) return 0;
                Token *t=find_token(a->i,token,1);
                if (!t) return 0;
                t->op=decoded;
                t->generation=v->generation; t->live=1;t->definition_event=a->next+1;
            }
            break;
        }
        case DVR_CMD_RESOURCE: case DVR_CMD_UNBIND: case DVR_CMD_OBSERVATION:
            if(e->location.kind==DVR_CMD_OBSERVATION&&e->size==sizeof(DvrCmdObservation)){
                const void *b=NULL;DvrCmdObservation o;
                if(!bytes(a,e,&b))return 0;
                memcpy(&o,b,sizeof o);
                if(o.kind==DVR_CMD_OBS_TRANSFORM_WRITER||o.kind==DVR_CMD_OBS_CAMERA_WRITER||o.kind==DVR_CMD_OBS_BONE_OPERANDS){
                    Token *t=raw?find_token(a->i,token,0):NULL;
                    if(!t||!t->live||!o.writer_token_event||o.writer_reserved||
                       o.writer_token_event!=t->definition_event||o.writer_token_event>a->next)return 0;
                }else if(o.writer_token_event||o.writer_reserved)return 0;
            }
            if (!backend_event(a,e)) return 0;
            break;
        default: return 1;
        }
        ++a->next;
    }
    return 1;
}

static DvrStreamMarkerResult marker(void *ctx,const DvrStreamCommandLocation *at,uint32_t token,ROp *out) {
    Apply *a=ctx; DvrCmdLocation loc; int stale=0;
    if (!location(a,at,&loc)) return DVR_STREAM_MARKER_MISSING;
    if(a->diagnostic)a->diagnostic->key=token;
    if (!bindings(a,&loc,1,token,&stale)) return DVR_STREAM_MARKER_MISSING;
    if(a->diagnostic){a->diagnostic->location=loc;a->diagnostic->next_event=a->next;a->diagnostic->key=token;}
    if (stale) return DVR_STREAM_MARKER_STALE;
    Token *t=find_token(a->i,token,0);
    if (!t||!t->live) return DVR_STREAM_MARKER_MISSING;
    *out=t->op; return DVR_STREAM_MARKER_LIVE;
}

static int operation(void *ctx,const DvrStreamCommandLocation *at,const ROp *op) {
    Apply *a=ctx; DvrCmdLocation loc; int stale=0;
    if (!location(a,at,&loc)||!bindings(a,&loc,0,0,&stale)) return 0;
    if(a->diagnostic){
        a->diagnostic->location=loc;a->diagnostic->next_event=a->next;a->diagnostic->key=0;
        a->diagnostic->command.request=at->request;a->diagnostic->command.depth=at->depth;
        memcpy(a->diagnostic->command.path,at->path,(at->depth+1)*sizeof at->path[0]);
    }
    return a->ops->op(a->context,&loc,op);
}

static int child(void *ctx,const DvrStreamCommandLocation *at,const ROp *op,DvrStreamCommandView *v) {
    Apply *a=ctx; DvrCmdLocation loc;
    const DvrCmdEvent *e=peek(a);
    if (!location(a,at,&loc))return 0;
    if(a->diagnostic)a->diagnostic->key=op->u.call.addr;
    if (!e||e->location.parent!=loc.occurrence||
        e->location.occurrence==loc.occurrence||!equal_cursor(e->location.caller,loc.at)||
        e->location.source!=(uint64_t)op->u.call.addr||e->location.at.segment||
        (e->location.kind!=DVR_CMD_RANGE&&e->location.kind!=DVR_CMD_BLOB)) return 0;
    if (!view(a,e,v)) return 0;
    return v->kind!=DVR_STREAM_RAW_COMMANDS||v->length==op->u.call.size;
}

static int continuation(void *ctx,const DvrStreamCommandLocation *at,DvrStreamCommandView *v) {
    Apply *a=ctx; DvrCmdLocation loc;
    const DvrCmdEvent *e=peek(a);
    if (!location(a,at,&loc)) return -1;
    /* The native executor explicitly journals its terminal CALL size-slot
     * read, even when outside the nominal retained segment. No inference
     * from absence, no adjacent live-memory access. */
    const DvrCmdEvent *range=&a->frame->events[at->path[at->depth].version-1];
    uint32_t units;
    if (!e||!equal_cursor(e->location.at,loc.at)||
        !dvr_cmd_return_value(a->journal,a->frame,range,e,&units)) return -1;
    ++a->next;
    if (!units||units>DVR_CMD_RETURN_MAX_UNITS) return 0;
    e=peek(a);
    int next=e&&e->location.kind==DVR_CMD_RANGE&&e->location.occurrence==loc.occurrence&&
        e->location.parent==loc.occurrence&&equal_cursor(e->location.caller,loc.at)&&
        e->location.at.segment==loc.at.segment+1;
    if (!next||loc.source>UINT64_MAX-(uint64_t)loc.at.offset-16||
        e->location.source!=loc.source+loc.at.offset+16||!view(a,e,v)||v->length!=(size_t)units*8) return -1;
    return 1;
}

static DvrStreamFrameResult walk_events(Apply *ap,size_t *remaining,DvrStreamWalkStats *stats) {
    Apply a=*ap;
    const DvrCmdFrame *f=a.frame;
    const DvrStreamInterpreterOps *ops=a.ops;
    void *context=a.context;
    DvrStreamReadCursor *diag=a.diagnostic;
    DvrStreamWalkStats total={0};
    size_t budget=*remaining;
    DvrStreamFrameResult result=DVR_STREAM_FRAME_OK;
    const DvrStreamCommandCallbacks callbacks={.marker=marker,.child=child,.op=operation,.continuation=continuation};
    while (result==DVR_STREAM_FRAME_OK&&a.next<f->event_count) {
        const DvrCmdEvent *e=peek(&a);
        if(diag){diag->location=e->location;diag->next_event=a.next;diag->key=e->location.source;}
        if(e->location.kind==DVR_CMD_REQUEST&&ops->prepare_request){
            uint32_t stop=a.next+1;
            for(;stop<f->event_count;stop++){
                const DvrCmdEvent *x=f->events+stop;
                if(x->location.kind==DVR_CMD_REQUEST||x->location.kind==DVR_CMD_PRESENT)break;
                if(x->location.kind==DVR_CMD_OBSERVATION&&x->size==sizeof(DvrCmdObservation)){
                    const void *b=NULL;DvrCmdObservation o;
                    if(!bytes(&a,x,&b))break;
                    memcpy(&o,b,sizeof o);
                    if(o.kind==DVR_CMD_OBS_REQUEST_END){
                        if(o.request==e->location.occurrence&&!x->location.at.kind&&!x->location.parent)++stop;
                        else stop=f->event_count+1;
                        break;
                    }
                }
            }
            if(stop>f->event_count||stop<=a.next+1){
                result=DVR_STREAM_FRAME_EVENT;break;
            }
            const DvrCmdEvent *last=f->events+stop-1;
            const void *b=NULL;DvrCmdObservation o;
            if(last->location.kind!=DVR_CMD_OBSERVATION||last->size!=sizeof o||!bytes(&a,last,&b)){
                result=DVR_STREAM_FRAME_EVENT;break;
            }
            memcpy(&o,b,sizeof o);
            if(o.kind!=DVR_CMD_OBS_REQUEST_END||o.request!=e->location.occurrence||
               !ops->prepare_request(context,a.journal,f,a.next,stop)){
                result=DVR_STREAM_FRAME_BACKEND;break;
            }
        }
        if (e->location.kind==DVR_CMD_RANGE) {
            DvrStreamCommandView v;
            if (e->location.parent||e->location.at.segment||!view(&a,e,&v)) { result=DVR_STREAM_FRAME_EVENT; break; }
            DvrStreamWalkStats sub;
            DvrStreamWalkResult r=dvr_stream_walk_commands(&v,e->location.occurrence,&callbacks,&a,budget,&sub);
            if(diag)diag->walk=r;
            total.ops+=sub.ops; total.stale_markers+=sub.stale_markers; total.calls+=sub.calls; total.continuations+=sub.continuations;
            budget-=sub.ops;
            if (r!=DVR_STREAM_WALK_OK) result=DVR_STREAM_FRAME_WALK;
        } else if (e->location.at.kind==DVR_CMD_CURSOR_NONE&&!e->location.parent&&
            (e->location.kind==DVR_CMD_REQUEST||e->location.kind==DVR_CMD_PRESENT||
             e->location.kind==DVR_CMD_RESOURCE||e->location.kind==DVR_CMD_UNBIND||
             e->location.kind==DVR_CMD_OBSERVATION)) {
            if (!backend_event(&a,e)) result=DVR_STREAM_FRAME_BACKEND;
            ++a.next;
        } else result=DVR_STREAM_FRAME_EVENT;
    }
    *ap=a;*remaining=budget;
    if(stats)*stats=total;
    return result;
}
static DvrStreamFrameResult apply_frame(DvrStreamInterpreter *i,const DvrCmdJournal *j,
        const DvrCmdFrame *f,const DvrStreamInterpreterOps *ops,void *context,size_t budget,DvrStreamWalkStats *stats,
        DvrStreamReadCursor *diag,int candidate) {
    if(stats)*stats=(DvrStreamWalkStats){0};
    if(!i||i->submission.tick||!j||!f||!ops||!ops->begin||!ops->event||!ops->op||!ops->end||
       (f->event_count&&!f->events))return DVR_STREAM_FRAME_BASE;
    if(candidate){
        if(f->flags!=DVR_CMD_FRAME_CANDIDATE||f->tick.base_tick||dvr_stream_interpreter_applied(i))return DVR_STREAM_FRAME_BASE;
    }else if(!dvr_cmd_can_apply(f,dvr_stream_interpreter_applied(i)))return DVR_STREAM_FRAME_BASE;
    if(!f->tick.base_tick||(diag&&!candidate))dvr_stream_interpreter_invalidate(i);
    Apply a={.i=i,.journal=j,.frame=f,.ops=ops,.context=context,.diagnostic=diag};
    DvrStreamFrameResult result=ops->begin(context,f)?walk_events(&a,&budget,stats):DVR_STREAM_FRAME_BACKEND;
    int ok=ops->end(context,result==DVR_STREAM_FRAME_OK);
    if (!ok&&result==DVR_STREAM_FRAME_OK) result=DVR_STREAM_FRAME_BACKEND;
    if (result==DVR_STREAM_FRAME_OK&&!candidate) i->applied=f->tick;
    else dvr_stream_interpreter_invalidate(i);
    return result;
}
static int same_tick(DvrCmdTick a,DvrCmdTick b){
    return a.tick==b.tick&&a.scene==b.scene&&a.cut==b.cut&&a.time_ns==b.time_ns&&a.base_tick==b.base_tick;
}
void dvr_stream_interpreter_cancel_submission(DvrStreamInterpreter *i,const DvrStreamInterpreterOps *ops,void *context){
    if(i&&i->submission.tick){ops->end(context,0);dvr_stream_interpreter_invalidate(i);}
}
DvrStreamFrameResult dvr_stream_interpreter_submit_checked(DvrStreamInterpreter *i,const DvrCmdJournal *j,
        const DvrCmdFrame *f,int final,const DvrStreamInterpreterOps *ops,void *context,size_t budget,
        DvrStreamWalkStats *stats,DvrStreamReadCursor *diag){
    if(stats)*stats=(DvrStreamWalkStats){0};
    if(!i||!j||!f||!f->events||!f->event_count||!ops||!ops->begin||!ops->event||!ops->op||!ops->end||!diag||
       f->flags||!f->tick.tick||(final?f->seal_ns<f->tick.time_ns:f->seal_ns!=0)){
        if(i&&ops)dvr_stream_interpreter_cancel_submission(i,ops,context);
        return DVR_STREAM_FRAME_BASE;
    }
    if(!final){
        const DvrCmdEvent *e=f->events+f->event_count-1;
        DvrCmdObservation o;
        if(e->location.kind!=DVR_CMD_OBSERVATION||e->location.at.kind||e->location.parent||
           e->size!=sizeof o||!f->bytes||e->offset>f->byte_count||e->size>f->byte_count-e->offset){
            dvr_stream_interpreter_cancel_submission(i,ops,context);return DVR_STREAM_FRAME_EVENT;
        }
        memcpy(&o,f->bytes+e->offset,sizeof o);
        if(o.kind!=DVR_CMD_OBS_REQUEST_END){
            dvr_stream_interpreter_cancel_submission(i,ops,context);return DVR_STREAM_FRAME_EVENT;
        }
    }
    if(!i->submission.tick){
        if(!dvr_cmd_can_apply(f,dvr_stream_interpreter_applied(i)))return DVR_STREAM_FRAME_BASE;
        dvr_stream_interpreter_invalidate(i);
        memset(diag,0,sizeof *diag);
        i->submission=f->tick;i->submission_journal=j;i->submission_events=f->events;
        i->submission_bytes=f->bytes;i->submission_next=0;i->submission_budget=budget;
        if(!ops->begin(context,f)){
            dvr_stream_interpreter_cancel_submission(i,ops,context);return DVR_STREAM_FRAME_BACKEND;
        }
    }else if(!same_tick(i->submission,f->tick)||i->submission_journal!=j||
       i->submission_events!=f->events||i->submission_bytes!=f->bytes||i->submission_next>f->event_count){
        dvr_stream_interpreter_cancel_submission(i,ops,context);return DVR_STREAM_FRAME_BASE;
    }
    Apply a={.i=i,.journal=j,.frame=f,.ops=ops,.context=context,.diagnostic=diag,.next=i->submission_next};
    DvrStreamFrameResult r=walk_events(&a,&i->submission_budget,stats);
    i->submission_next=a.next;
    if(r!=DVR_STREAM_FRAME_OK){dvr_stream_interpreter_cancel_submission(i,ops,context);return r;}
    if(final){
        int ok=ops->end(context,1);i->submission=(DvrCmdTick){0};
        if(!ok){dvr_stream_interpreter_invalidate(i);return DVR_STREAM_FRAME_BACKEND;}
        i->applied=f->tick;
    }
    return DVR_STREAM_FRAME_OK;
}

DvrStreamFrameResult dvr_stream_interpreter_apply(DvrStreamInterpreter *i,const DvrCmdJournal *j,
        const DvrCmdFrame *f,const DvrStreamInterpreterOps *ops,void *context,size_t budget,DvrStreamWalkStats *stats){
    return apply_frame(i,j,f,ops,context,budget,stats,NULL,0);
}
DvrStreamFrameResult dvr_stream_interpreter_apply_checked(DvrStreamInterpreter *i,const DvrCmdJournal *j,
        const DvrCmdFrame *f,const DvrStreamInterpreterOps *ops,void *context,size_t budget,
        DvrStreamWalkStats *stats,DvrStreamReadCursor *diag){
    if(!diag)return DVR_STREAM_FRAME_BASE;
    memset(diag,0,sizeof *diag);
    return apply_frame(i,j,f,ops,context,budget,stats,diag,0);
}
DvrStreamFrameResult dvr_stream_interpreter_inspect_candidate(DvrStreamInterpreter *i,const DvrCmdJournal *j,
        const DvrCmdLease *lease,const DvrStreamInterpreterOps *ops,void *context,size_t budget,
        DvrStreamWalkStats *stats,DvrStreamReadCursor *diag){
    if(diag)memset(diag,0,sizeof *diag);
    if(!lease||!lease->current||!lease->current_slot||lease->previous||lease->held_after_loss||!diag)
        return DVR_STREAM_FRAME_BASE;
    return apply_frame(i,j,lease->current,ops,context,budget,stats,diag,1);
}
