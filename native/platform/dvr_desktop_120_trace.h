/* Private desktop120 diagnostic ledger. Included by the window owner after
 * dvr120_proc is declared. Each stream has exactly one writer; the owner may
 * format worker rows or write raster bytes only after a successful join.
 * No queue, publication, scheduling or raster admission authority here. */
#ifndef DVR_DESKTOP_120_TRACE_H
#define DVR_DESKTOP_120_TRACE_H

#define DVR120_TRACE_FIRST 3719L
#define DVR120_TRACE_LAST 4439L
#define DVR120_TRACE_CAP 4096u
#define DVR120_RASTER_FRAMES 16u
#define DVR120_RASTER_CAP (2u*DVR120_RASTER_FRAMES)
#define DVR120_RASTER_BYTES ((size_t)32u<<20)

enum { T120_RUN, T120_OFFER, T120_NORMAL, T120_SAMPLE, T120_SWAP, T120_ADVANCE, T120_SOURCE };
enum { T120_EXECUTED, T120_PENDING, T120_REJECTED, T120_NEEDS_ROOT,
       T120_DUPLICATE, T120_READY, T120_STALE, T120_UNAVAILABLE, T120_EXPIRED, T120_DROPPED };
enum { T120_REFERENCE, T120_INDEPENDENT, T120_MIDPOINT };
typedef struct {
    long frame;
    DvrDesktopEndpointTicket ticket;
    unsigned type;
    union {
        struct { unsigned enabled, refresh_millihz, joined, pace_locked; int interval; } run;
        struct { uint64_t offer_ns, deadline_ns; unsigned accepted; } offer;
        struct { uint64_t ready_ns; unsigned result; } normal;
        struct { uint64_t begin_ns,end_ns; unsigned result; } advance;
        DvrDesktopSubmissionTiming source;
        struct { uint64_t prev_tick, ready_ns, deadline_ns; unsigned result; } sample;
        struct { uint64_t seq, prev_tick, input_ns, submit_ns, return_ns, deadline_ns;
                 int interval; unsigned midpoint, ok; } swap;
    } u;
} Dvr120TraceRow;
typedef struct {
    long frame;
    DvrDesktopEndpointTicket ticket;
    uint64_t previous;
    unsigned kind, width[2], height[2];
    unsigned char *rgb[2];
} Dvr120RasterRow;
typedef struct {
    Dvr120TraceRow *rows;
    unsigned n, overflow, raster_n, raster_errors;
    size_t raster_bytes;
    Dvr120RasterRow raster[DVR120_RASTER_CAP];
} Dvr120TraceBuffer;

static Dvr120TraceBuffer dvr120_owner_trace, dvr120_worker_trace;
static int dvr120_trace_enabled;
static long dvr120_raster_frames[DVR120_RASTER_FRAMES];
static unsigned dvr120_raster_n;
static uint64_t dvr120_trace_swap_seq;
static DvrDesktopEndpointTicket dvr120_trace_native_ticket;

static int dvr120_trace_measured(long frame) {
    return dvr120_trace_enabled&&frame>=DVR120_TRACE_FIRST&&frame<=DVR120_TRACE_LAST;
}
static int dvr120_trace_ticket(long frame,const DvrDesktopEndpointTicket *t) {
    return dvr120_trace_enabled&&(dvr120_trace_measured(frame)||(t&&t->tick.tick));
}
static int dvr120_raster_at(long frame) {
    if(!dvr120_trace_enabled)return 0;
    for(unsigned i=0;i<dvr120_raster_n;i++)if(dvr120_raster_frames[i]==frame)return 1;
    return 0;
}
static void dvr120_trace_start(void) {
    if(dvr120_trace_enabled)return; /* never reset a possibly unjoined worker */
    const char *v=getenv("ALBW_DVR_DESKTOP120_TRACE");
    dvr120_trace_enabled=v&&!strcmp(v,"1");
    if(!dvr120_trace_enabled)return;
    dvr120_owner_trace=(Dvr120TraceBuffer){0};
    dvr120_worker_trace=(Dvr120TraceBuffer){0};
    dvr120_raster_n=0;dvr120_trace_swap_seq=0;
    dvr120_trace_native_ticket=(DvrDesktopEndpointTicket){0};
    dvr120_owner_trace.rows=calloc(DVR120_TRACE_CAP,sizeof(Dvr120TraceRow));
    dvr120_worker_trace.rows=calloc(DVR120_TRACE_CAP,sizeof(Dvr120TraceRow));
    if(!dvr120_owner_trace.rows)++dvr120_owner_trace.overflow;
    if(!dvr120_worker_trace.rows)++dvr120_worker_trace.overflow;
    v=getenv("ALBW_DVR_DESKTOP120_RASTER_AT");
    if(!v)return;
    while(*v) {
        char *end;
        long f=strtol(v,&end,10);
        if(end==v||f<DVR120_TRACE_FIRST||f>DVR120_TRACE_LAST||
           dvr120_raster_n>=DVR120_RASTER_FRAMES||(*end&&*end!=',')||dvr120_raster_at(f))goto bad;
        dvr120_raster_frames[dvr120_raster_n++]=f;
        if(!*end)return;
        v=end+1;
    }
bad:
    dvr120_raster_n=0;
    ++dvr120_owner_trace.raster_errors;
}
static Dvr120TraceRow *dvr120_trace_append(Dvr120TraceBuffer *b,unsigned type,long frame,
        const DvrDesktopEndpointTicket *ticket) {
    if(!dvr120_trace_enabled)return NULL;
    if(!b->rows||b->n>=DVR120_TRACE_CAP) {
        if(b->overflow!=UINT_MAX)++b->overflow;
        return NULL;
    }
    Dvr120TraceRow *r=&b->rows[b->n++];
    *r=(Dvr120TraceRow){.frame=frame,.type=type};
    if(ticket)r->ticket=*ticket;
    return r;
}
static void dvr120_trace_run(long frame,unsigned enabled,unsigned hz,int interval,unsigned joined,unsigned locked) {
    Dvr120TraceRow *r=dvr120_trace_append(&dvr120_owner_trace,T120_RUN,frame,NULL);
    if(r){r->u.run.enabled=enabled;r->u.run.refresh_millihz=hz;r->u.run.interval=interval;
        r->u.run.joined=joined;r->u.run.pace_locked=locked;}
}
static void dvr120_trace_offer_row(long frame,const DvrDesktopEndpointTicket *ticket,uint64_t offer_ns,
        uint64_t deadline,unsigned accepted) {
    if(!dvr120_trace_ticket(frame,ticket))return;
    Dvr120TraceRow *r=dvr120_trace_append(&dvr120_owner_trace,T120_OFFER,frame,ticket);
    if(r){r->u.offer.offer_ns=offer_ns;r->u.offer.deadline_ns=deadline;r->u.offer.accepted=accepted;}
}
static unsigned dvr120_trace_result(DvrDesktopEndpointResult result,int normal) {
    switch(result) {
    case DVR_DESKTOP_READY:return normal?T120_EXECUTED:T120_READY;
    case DVR_DESKTOP_PENDING:return T120_PENDING;
    case DVR_DESKTOP_UNAVAILABLE:return T120_UNAVAILABLE;
    case DVR_DESKTOP_STALE:return T120_STALE;
    case DVR_DESKTOP_NEEDS_ROOT:return normal?T120_NEEDS_ROOT:T120_REJECTED;
    case DVR_DESKTOP_EXPIRED:return normal?T120_REJECTED:T120_EXPIRED;
    default:return T120_REJECTED;
    }
}
static void dvr120_trace_normal(const Dvr120Offer *o,unsigned result,uint64_t ready_ns) {
    long frame=o->platform_frame+1;
    if(!dvr120_trace_ticket(frame,&o->ticket))return;
    Dvr120TraceRow *r=dvr120_trace_append(&dvr120_worker_trace,T120_NORMAL,frame,&o->ticket);
    if(r){r->u.normal.result=result;r->u.normal.ready_ns=ready_ns;}
}
static void dvr120_trace_advance(const Dvr120Offer *o,DvrDesktopEndpointResult result,uint64_t begin,uint64_t end){
    long frame=o->platform_frame+1;
    if(!dvr120_trace_ticket(frame,&o->ticket))return;
    Dvr120TraceRow *r=dvr120_trace_append(&dvr120_worker_trace,T120_ADVANCE,frame,&o->ticket);
    if(r){r->u.advance.result=result==DVR_DESKTOP_ADVANCED?T120_EXECUTED:dvr120_trace_result(result,1);
        r->u.advance.begin_ns=begin;r->u.advance.end_ns=end;}
}
static void dvr120_trace_source(const DvrDesktopSubmissionTiming *t){
    if(!t->completed.tick.tick)return;
    Dvr120TraceRow *r=dvr120_trace_append(&dvr120_worker_trace,T120_SOURCE,0,&t->completed);
    if(r)r->u.source=*t;
}
static void dvr120_trace_sample(const Dvr120Offer *o,unsigned result,uint64_t prev,uint64_t ready_ns) {
    long frame=o->platform_frame+1;
    if(!dvr120_trace_ticket(frame,&o->ticket))return;
    Dvr120TraceRow *r=dvr120_trace_append(&dvr120_worker_trace,T120_SAMPLE,frame,&o->ticket);
    if(r){r->u.sample.result=result;r->u.sample.prev_tick=prev;r->u.sample.ready_ns=ready_ns;
        r->u.sample.deadline_ns=o->deadline_ns;}
}
static void dvr120_trace_swap(long frame,const DvrDesktopEndpointTicket *ticket,unsigned midpoint,
        uint64_t previous,uint64_t input_ns,uint64_t submit_ns,uint64_t return_ns,
        uint64_t deadline_ns,int interval,unsigned ok) {
    if(!dvr120_trace_measured(frame))return;
    uint64_t seq=++dvr120_trace_swap_seq;
    Dvr120TraceRow *r=dvr120_trace_append(&dvr120_owner_trace,T120_SWAP,frame,ticket);
    if(r){r->u.swap.seq=seq;r->u.swap.prev_tick=previous;r->u.swap.input_ns=input_ns;
        r->u.swap.submit_ns=submit_ns;r->u.swap.return_ns=return_ns;r->u.swap.deadline_ns=deadline_ns;
        r->u.swap.interval=interval;r->u.swap.midpoint=midpoint;r->u.swap.ok=ok;}
}

/* Separate synchronous diagnostic only. Exact upright LCD texture bytes,
 * not composited/window pixels. No framebuffer mutation. Query and restore
 * the actual active unit's 2D binding, pixel-pack buffer and all relevant
 * packing state; do not alter active texture, shader, viewport or sampler.
 * An existing GL error is a failed capture, never accepted evidence. */
static int dvr120_read_rgb(GLuint tex,unsigned w,unsigned h,unsigned char *rgb) {
    void (GLPCS *get)(GLenum,GLint *)=(void (GLPCS *)(GLenum,GLint *))dvr120_proc("glGetIntegerv");
    GLenum (GLPCS *error)(void)=(GLenum (GLPCS *)(void))dvr120_proc("glGetError");
    GLboolean (GLPCS *is_texture)(GLuint)=(GLboolean (GLPCS *)(GLuint))dvr120_proc("glIsTexture");
    void (GLPCS *bind_tex)(GLenum,GLuint)=(void (GLPCS *)(GLenum,GLuint))dvr120_proc("glBindTexture");
    void (GLPCS *bind_buf)(GLenum,GLuint)=(void (GLPCS *)(GLenum,GLuint))dvr120_proc("glBindBuffer");
    void (GLPCS *store)(GLenum,GLint)=(void (GLPCS *)(GLenum,GLint))dvr120_proc("glPixelStorei");
    void (GLPCS *level)(GLenum,GLint,GLenum,GLint *)=
        (void (GLPCS *)(GLenum,GLint,GLenum,GLint *))dvr120_proc("glGetTexLevelParameteriv");
    void (GLPCS *read)(GLenum,GLint,GLenum,GLenum,void *)=
        (void (GLPCS *)(GLenum,GLint,GLenum,GLenum,void *))dvr120_proc("glGetTexImage");
    if(!get||!error||!is_texture||!bind_tex||!bind_buf||!store||!level||!read||
       !tex||!rgb||error()||!is_texture(tex))return 0;
    static const GLenum pack[]={0x0D05,0x0D02,0x0D03,0x0D04,0x0D00,0x0D01,0x806C,0x806B};
    GLint old[sizeof pack/sizeof *pack], binding=0, pbo=0, tw=0, th=0;
    get(0x8069,&binding); /* TEXTURE_BINDING_2D */
    get(0x88ED,&pbo); /* PIXEL_PACK_BUFFER_BINDING */
    for(unsigned i=0;i<sizeof pack/sizeof *pack;i++)get(pack[i],&old[i]);
    if(error())return 0;
    bind_tex(GL_TEXTURE_2D,tex);
    level(GL_TEXTURE_2D,0,0x1000,&tw);
    level(GL_TEXTURE_2D,0,0x1001,&th);
    int ok=!error()&&tw==(GLint)w&&th==(GLint)h;
    if(ok) {
        bind_buf(0x88EB,0); /* PIXEL_PACK_BUFFER */
        for(unsigned i=0;i<sizeof pack/sizeof *pack;i++)store(pack[i],i==0?1:0);
        ok=!error();
        if(ok){read(GL_TEXTURE_2D,0,0x1907,GL_UNSIGNED_BYTE,rgb);ok=!error();}
        for(unsigned i=0;i<sizeof pack/sizeof *pack;i++)store(pack[i],old[i]);
        bind_buf(0x88EB,(GLuint)pbo);
    }
    bind_tex(GL_TEXTURE_2D,(GLuint)binding);
    return !error()&&ok;
}
static void dvr120_capture_raster(Dvr120TraceBuffer *b,long frame,
        const DvrDesktopEndpointTicket *ticket,unsigned kind,uint64_t prev,
        const unsigned tex[2],const unsigned width[2],const unsigned height[2]) {
    if(!dvr120_raster_at(frame))return;
    if(!ticket||!ticket->tick.tick||!tex[0]||!tex[1])goto fail;
    if(b->raster_n>=DVR120_RASTER_CAP)goto fail;
    size_t size[2],total=0;
    for(unsigned i=0;i<2;i++) {
        if(!width[i]||!height[i]||width[i]>8192||height[i]>8192)goto fail;
        size[i]=(size_t)width[i]*height[i]*3;
        if(size[i]>DVR120_RASTER_BYTES-total)goto fail;
        total+=size[i];
    }
    if(total>DVR120_RASTER_BYTES-b->raster_bytes)goto fail;
    Dvr120RasterRow r={.frame=frame,.ticket=*ticket,.previous=prev,.kind=kind};
    for(unsigned i=0;i<2;i++){
        r.width[i]=width[i];r.height[i]=height[i];r.rgb[i]=malloc(size[i]);
        if(!r.rgb[i]||!dvr120_read_rgb(tex[i],width[i],height[i],r.rgb[i])){
            free(r.rgb[0]);free(r.rgb[1]);goto fail;
        }
    }
    b->raster[b->raster_n++]=r;b->raster_bytes+=total;return;
fail:
    ++b->raster_errors;
}
static const char *dvr120_status(unsigned r) {
    static const char *const names[]={"executed","pending","rejected","needs_root","duplicate",
        "ready","stale","unavailable","expired","dropped"};
    return r<sizeof names/sizeof *names?names[r]:"rejected";
}
static void dvr120_print_ticket(const DvrDesktopEndpointTicket *t) {
    fprintf(stderr," tick=%llu scene=%llu cut=%llu base_tick=%llu time_ns=%llu seal_ns=%llu",
        (unsigned long long)t->tick.tick,(unsigned long long)t->tick.scene,(unsigned long long)t->tick.cut,
        (unsigned long long)t->tick.base_tick,(unsigned long long)t->tick.time_ns,(unsigned long long)t->seal_ns);
}
static void dvr120_print_row(const Dvr120TraceRow *r) {
    const DvrDesktopEndpointTicket *t=&r->ticket;
    switch(r->type) {
    case T120_RUN:
        fprintf(stderr,"DVR120_RUN: v=1 enabled=%u refresh_millihz=%u interval=%d joined=%u pace_locked=%u frame=%ld\n",
            r->u.run.enabled,r->u.run.refresh_millihz,r->u.run.interval,r->u.run.joined,r->u.run.pace_locked,r->frame);break;
    case T120_OFFER:
        fprintf(stderr,"DVR120_OFFER: frame=%ld",r->frame);dvr120_print_ticket(t);
        fprintf(stderr," offer_ns=%llu deadline_ns=%llu accepted=%u\n",
            (unsigned long long)r->u.offer.offer_ns,(unsigned long long)r->u.offer.deadline_ns,r->u.offer.accepted);break;
    case T120_NORMAL:
        fprintf(stderr,"DVR120_NORMAL: frame=%ld",r->frame);dvr120_print_ticket(t);
        fprintf(stderr," kind=%s prev_tick=%llu result=%s ready_ns=%llu\n",
            t->tick.base_tick?"delta":"root",(unsigned long long)t->tick.base_tick,
            dvr120_status(r->u.normal.result),(unsigned long long)r->u.normal.ready_ns);break;
    case T120_ADVANCE:
        fprintf(stderr,"DVR120_ADVANCE: frame=%ld",r->frame);dvr120_print_ticket(t);
        fprintf(stderr," result=%s begin_ns=%llu end_ns=%llu\n",dvr120_status(r->u.advance.result),
            (unsigned long long)r->u.advance.begin_ns,(unsigned long long)r->u.advance.end_ns);break;
    case T120_SOURCE:
        fprintf(stderr,"DVR120_SOURCE:");dvr120_print_ticket(t);
        fprintf(stderr," first_ns=%llu complete_ns=%llu cpu_ns=%llu prefixes=%u open_events=%u total_events=%u\n",
            (unsigned long long)r->u.source.first_ns,(unsigned long long)r->u.source.complete_ns,
            (unsigned long long)r->u.source.cpu_ns,r->u.source.prefixes,r->u.source.events,r->u.source.total_events);break;
    case T120_SAMPLE:
        fprintf(stderr,"DVR120_SAMPLE: frame=%ld tick=%llu seal_ns=%llu prev_tick=%llu alpha_q16=32768 ready_ns=%llu deadline_ns=%llu result=%s\n",
            r->frame,(unsigned long long)t->tick.tick,(unsigned long long)t->seal_ns,
            (unsigned long long)r->u.sample.prev_tick,(unsigned long long)r->u.sample.ready_ns,
            (unsigned long long)r->u.sample.deadline_ns,dvr120_status(r->u.sample.result));break;
    case T120_SWAP:
        fprintf(stderr,"DVR120_SWAP: seq=%llu frame=%ld kind=%s tick=%llu seal_ns=%llu prev_tick=%llu alpha_q16=%u input_ns=%llu submit_ns=%llu return_ns=%llu deadline_ns=%llu interval=%d ok=%u\n",
            (unsigned long long)r->u.swap.seq,r->frame,r->u.swap.midpoint?"midpoint":"native",
            (unsigned long long)t->tick.tick,(unsigned long long)t->seal_ns,(unsigned long long)r->u.swap.prev_tick,
            r->u.swap.midpoint?32768u:0u,(unsigned long long)r->u.swap.input_ns,
            (unsigned long long)r->u.swap.submit_ns,(unsigned long long)r->u.swap.return_ns,
            (unsigned long long)r->u.swap.deadline_ns,r->u.swap.interval,r->u.swap.ok);break;
    }
}
static void dvr120_write_raster(Dvr120TraceBuffer *b,Dvr120RasterRow *r) {
    static const char *const kinds[]={"reference","normal","midpoint"};
    for(unsigned i=0;i<2;i++){
        char path[96];const char *lcd=i?"bottom":"top";
        snprintf(path,sizeof path,"dvr120-%ld-%s-%s.ppm",r->frame,kinds[r->kind],lcd);
        FILE *f=fopen(path,"wb");
        int ok=f&&fprintf(f,"P6\n%u %u\n255\n",r->width[i],r->height[i])>0;
        size_t stride=(size_t)r->width[i]*3;
        if(ok)for(unsigned y=r->height[i];y&&ok;--y)
            ok=fwrite(r->rgb[i]+(size_t)(y-1)*stride,1,stride,f)==stride;
        if(f&&fclose(f))ok=0;
        if(ok)fprintf(stderr,"DVR120_RASTER: frame=%ld tick=%llu seal_ns=%llu kind=%s prev_tick=%llu alpha_q16=%u lcd=%s width=%u height=%u file=%s\n",
            r->frame,(unsigned long long)r->ticket.tick.tick,(unsigned long long)r->ticket.seal_ns,
            kinds[r->kind],(unsigned long long)r->previous,r->kind==T120_MIDPOINT?32768u:65536u,
            lcd,r->width[i],r->height[i],path);
        else ++b->raster_errors;
        free(r->rgb[i]);r->rgb[i]=NULL;
    }
}
static void dvr120_trace_flush(Dvr120TraceBuffer *b) {
    for(unsigned i=0;i<b->n;i++)dvr120_print_row(&b->rows[i]);
    for(unsigned i=0;i<b->raster_n;i++)dvr120_write_raster(b,&b->raster[i]);
    free(b->rows);b->rows=NULL;
}
static void dvr120_trace_finish(int worker_joined) {
    if(!dvr120_trace_enabled)return;
    dvr120_trace_flush(&dvr120_owner_trace);
    if(worker_joined)dvr120_trace_flush(&dvr120_worker_trace);
    fprintf(stderr,"DVR120_RASTER_STATUS: requested=%u owner_pairs=%u worker_pairs=%u owner_errors=%u worker_errors=%u\n",
        dvr120_raster_n,dvr120_owner_trace.raster_n,worker_joined?dvr120_worker_trace.raster_n:0,
        dvr120_owner_trace.raster_errors,worker_joined?dvr120_worker_trace.raster_errors:1);
    fprintf(stderr,"DVR120_END: v=1 owner_overflow=%u worker_overflow=%u\n",
        dvr120_owner_trace.overflow,worker_joined?dvr120_worker_trace.overflow:1);
    /* On a join failure the worker may still use its immutable config and
     * private ledger. Do not touch that state or pretend the trace closed. */
    if(worker_joined)dvr120_trace_enabled=0;
}
#endif
