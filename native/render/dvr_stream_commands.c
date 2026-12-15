#include "dvr_stream_commands.h"
#include <string.h>

enum { NEXT_OPERATION, CALL_CHILD, CALL_RETURN };

static uint32_t word(const DvrStreamCommandView *v,size_t at){
    uint32_t x;memcpy(&x,v->data.raw+at,sizeof x);return x;
}
static DvrStreamWalkResult enter(DvrStreamWalkState *w,const DvrStreamCommandView *v,unsigned depth){
    if(!v||!v->version||v->length>v->extent)return DVR_STREAM_WALK_BAD_VIEW;
    if(v->kind==DVR_STREAM_DECODED_COMMANDS){
        if(v->alignment_skip||(v->length&&!v->data.decoded)||v->extent>SIZE_MAX/sizeof(ROp))
            return DVR_STREAM_WALK_BAD_VIEW;
    }else if(v->kind!=DVR_STREAM_RAW_COMMANDS||v->alignment_skip>3||(v->extent&&!v->data.raw))
        return DVR_STREAM_WALK_BAD_VIEW;
    w->location.depth=depth;
    w->location.path[depth]=(DvrStreamCommandSite){v->version,0,v->kind};
    w->level[depth]=(DvrStreamWalkLevel){.view=*v,.at=v->alignment_skip,.call_slot=SIZE_MAX};
    return DVR_STREAM_WALK_OK;
}
static void leave(DvrStreamWalkState *w){
    if(w->location.depth)--w->location.depth;else w->active=0;
}
DvrStreamWalkResult dvr_stream_walk_begin(DvrStreamWalkState *w,const DvrStreamCommandView *v,uint64_t request){
    if(!w)return DVR_STREAM_WALK_BAD_VIEW;
    memset(w,0,sizeof *w);w->location.request=request;
    DvrStreamWalkResult r=enter(w,v,0);w->active=r==DVR_STREAM_WALK_OK;return r;
}
/* The only command walker: advance the existing original cursor exactly once.
 * An unavailable prefix is neither malformed input nor a completed range. */
DvrStreamWalkResult dvr_stream_walk_resume(DvrStreamWalkState *w,const DvrStreamCommandCallbacks *cb,
        void *context,size_t budget,DvrStreamWalkStats *stats){
    DvrStreamWalkStats total={0};DvrStreamWalkResult result=DVR_STREAM_WALK_OK;
    if(!w||!cb||!cb->marker||!cb->child||!cb->op)return DVR_STREAM_WALK_BAD_VIEW;
    while(w->active){
        unsigned depth=w->location.depth;
        DvrStreamWalkLevel *level=w->level+depth;
        DvrStreamCommandSite *site=w->location.path+depth;
        DvrStreamCommandView *v=&level->view;
        if(level->phase==CALL_CHILD){
            DvrStreamCommandView child={0};
            int r=cb->child(context,&w->location,&level->call,&child);
            if(r<0){result=DVR_STREAM_WALK_WAIT;break;}
            if(!r){result=DVR_STREAM_WALK_MISSING_CHILD;break;}
            level->phase=NEXT_OPERATION;
            result=enter(w,&child,depth+1);if(result!=DVR_STREAM_WALK_OK)break;
            continue;
        }
        if(level->phase==CALL_RETURN){
            size_t slot=level->call_slot;
            if(cb->continuation){
                site->offset=slot-8;
                DvrStreamCommandView following={0};
                int r=cb->continuation(context,&w->location,&following);
                if(r==-2){result=DVR_STREAM_WALK_WAIT;break;}
                if(r<0){result=DVR_STREAM_WALK_MISSING_CONTINUATION;break;}
                if(!r){leave(w);continue;}
                if(following.kind!=DVR_STREAM_RAW_COMMANDS||!following.version||!following.data.raw||
                   following.length>following.extent||following.alignment_skip>3||following.length<8){
                    result=DVR_STREAM_WALK_BAD_VIEW;break;
                }
                *v=following;*site=(DvrStreamCommandSite){v->version,0,v->kind};
                level->at=v->alignment_skip;
            }else{
                if(v->extent-slot<4){result=DVR_STREAM_WALK_MISSING_CONTINUATION;break;}
                uint32_t next=word(v,slot);
                if(!next||next>(1u<<21)){leave(w);continue;}
                if(v->extent-slot<8||(size_t)next>(v->extent-slot-8)/8){
                    result=DVR_STREAM_WALK_MISSING_CONTINUATION;break;
                }
                level->at=slot+8;v->length=level->at+(size_t)next*8;
            }
            level->call_slot=SIZE_MAX;level->phase=NEXT_OPERATION;++level->segment;
            ++total.continuations;continue;
        }
        ROp op={0};
        if(v->kind==DVR_STREAM_DECODED_COMMANDS){
            if(level->at==v->length){leave(w);continue;}
            site->offset=level->at;
            if(cb->ready&&!cb->ready(context,&w->location)){result=DVR_STREAM_WALK_WAIT;break;}
            op=v->data.decoded[level->at++];
        }else{
            size_t at=level->at,end=v->length;
            while(at<=end&&end-at>=8&&word(v,at+4)!=RENDER_MARK)at+=4;
            level->at=at;
            if(at>end||end-at<8){
                if(level->call_slot==SIZE_MAX||end-level->call_slot>8||level->segment>65536){leave(w);continue;}
                level->phase=CALL_RETURN;continue;
            }
            site->offset=at;
            if(cb->ready&&!cb->ready(context,&w->location)){result=DVR_STREAM_WALK_WAIT;break;}
            DvrStreamMarkerResult m=cb->marker(context,&w->location,word(v,at),&op);
            if(m==DVR_STREAM_MARKER_STALE){++total.stale_markers;level->at+=4;continue;}
            if(m!=DVR_STREAM_MARKER_LIVE){result=DVR_STREAM_WALK_MISSING_MARKER;break;}
            level->at+=8;
            level->call_slot=op.type==ROP_CALL?level->at:SIZE_MAX;
        }
        if(op.type>=ROP_COUNT){result=DVR_STREAM_WALK_BAD_OP;break;}
        if(!budget){result=DVR_STREAM_WALK_LIMIT;break;}
        --budget;++total.ops;
        if(!cb->op(context,&w->location,&op)){result=DVR_STREAM_WALK_EXECUTION;break;}
        if(op.type==ROP_CALL){
            ++total.calls;
            if(depth<DVR_STREAM_CALL_DEPTH){level->call=op;level->phase=CALL_CHILD;}
        }
    }
    if(stats)*stats=total;
    return result;
}
DvrStreamWalkResult dvr_stream_walk_commands(const DvrStreamCommandView *v,uint64_t request,
        const DvrStreamCommandCallbacks *cb,void *context,size_t budget,DvrStreamWalkStats *stats){
    if(stats)*stats=(DvrStreamWalkStats){0};
    DvrStreamWalkState state;
    DvrStreamWalkResult r=dvr_stream_walk_begin(&state,v,request);
    return r==DVR_STREAM_WALK_OK?dvr_stream_walk_resume(&state,cb,context,budget,stats):r;
}
