#include "dvr_command_journal.h"
#include <stdlib.h>
#include <string.h>

/* Pair + all reader pins share ONE lock-free word. The producer never
 * spins. Consumers cannot pin a stale index after its removal: a successful
 * acquire CAS selects the pair at that instant, and reads no payload until
 * after it succeeds. Index ABA is harmless for precisely that reason. */
_Static_assert(__atomic_always_lock_free(sizeof(uint32_t), 0), "32-bit atomic required");
enum { P_MASK=7, P_SHIFT=3, R_SHIFT=6, R_MASK=3, L_SHIFT=16,
       L_MASK=3, GAP=1u<<18, CUT=1u<<19, CANDIDATE=1u<<20,
       OPEN_SHIFT=21, OPEN_MASK=P_MASK<<OPEN_SHIFT, MAX_PUBLISH_TRIES=3 };
enum { SUB_COUNT=(1u<<30)-1, SUB_SEALED=1u<<30, SUB_LOST=1u<<31 };
_Static_assert(R_SHIFT + 2*DVR_CMD_FRAME_SLOTS == L_SHIFT, "slot encoding");
_Static_assert((unsigned)DVR_CMD_MAX_LEASES <= R_MASK && (unsigned)DVR_CMD_MAX_LEASES <= L_MASK,
               "reader encoding");

typedef struct {
    DvrCmdVersion view; /* immutable while owned or pinned */
    size_t pins;      /* producer only, one per referring event */
    uint32_t next;
    int owned;
    DvrCmdDispose dispose;
    void *context;
} VersionSlot;

typedef struct {
    DvrCmdFrame frame;
    DvrCmdEvent *events;
    uint8_t *bytes;
    uint32_t submission; /* atomic published prefix count and terminal state */
} FrameSlot;

struct DvrCmdJournal {
    uint32_t state; /* all cross-thread accesses atomic */
    DvrCmdLimits limits;
    FrameSlot frames[DVR_CMD_FRAME_SLOTS];
    VersionSlot *versions;
    uint32_t free_version; /* 1-based, 0 empty */
    uint64_t generation, last_attempt;
    unsigned building; /* producer only; 1-based, 0 absent */
    int poisoned;
    DvrCmdStats stats;
};

static uint32_t load_state(const DvrCmdJournal *j) {
    return __atomic_load_n(&j->state, __ATOMIC_ACQUIRE);
}
static unsigned current(uint32_t s) { return s & P_MASK; }
static unsigned previous(uint32_t s) { return (s >> P_SHIFT) & P_MASK; }
static unsigned readers(uint32_t s, unsigned i) {
    return (s >> (R_SHIFT + 2*(i-1))) & R_MASK;
}
static uint32_t reader_unit(unsigned i) {
    return 1u << (R_SHIFT + 2*(i-1));
}
static unsigned leases(uint32_t s) { return (s >> L_SHIFT) & L_MASK; }
static int protected_slot(uint32_t s, unsigned i) {
    return readers(s,i) || ((s&OPEN_MASK)>>OPEN_SHIFT)==i || (!(s&CUT) &&
           (current(s)==i || (!(s&GAP) && previous(s)==i)));
}
static FrameSlot *slot(DvrCmdJournal *j,unsigned i) { return &j->frames[i-1]; }
static void mark_loss(DvrCmdJournal *j) {
    __atomic_fetch_or(&j->state,GAP,__ATOMIC_ACQ_REL);
    ++j->stats.lost;
}

static VersionSlot *find_version(DvrCmdJournal *j,DvrCmdRef r) {
    if (!r.generation || !r.slot || r.slot>j->limits.versions) return NULL;
    VersionSlot *v=&j->versions[r.slot-1];
    return v->view.generation==r.generation?v:NULL;
}
static void retire_version(DvrCmdJournal *j,VersionSlot *v) {
    if (v->owned || v->pins) return;
    uint32_t i=(uint32_t)(v-j->versions)+1;
    j->stats.live_version_bytes-=v->view.size;
    --j->stats.live_versions;
    if (v->dispose) v->dispose((void *)v->view.data,v->context);
    *v=(VersionSlot){0};
    v->next=j->free_version;
    j->free_version=i;
}
static void reclaim(DvrCmdJournal *j,unsigned i) {
    FrameSlot *f=slot(j,i);
    if (!f->frame.tick.tick) return;
    for (uint32_t k=0;k<f->frame.event_count;k++) {
        DvrCmdRef r=f->events[k].version;
        if (!r.generation) continue;
        VersionSlot *v=find_version(j,r);
        /* Each successful append pinned this exact generation. */
        if (!v || !v->pins) abort();
        --v->pins;
        retire_version(j,v);
    }
    f->frame.tick=(DvrCmdTick){0};
    f->frame.seal_ns=0;
    f->frame.flags=0;
    f->frame.event_count=f->frame.byte_count=0;
    __atomic_store_n(&f->submission,0,__ATOMIC_RELAXED);
    ++j->stats.reclaimed_frames;
}
void dvr_cmd_collect(DvrCmdJournal *j) {
    uint32_t s=load_state(j);
    /* Unpublished/unleased slots cannot gain new readers while this sole
     * producer reclaims them. A release can only make more slots eligible. */
    for (unsigned i=1;i<=DVR_CMD_FRAME_SLOTS;i++)
        if (i!=j->building && !protected_slot(s,i)) reclaim(j,i);
}

static int fits_array(size_t count,size_t size) { return count<=SIZE_MAX/size; }
DvrCmdJournal *dvr_cmd_create(DvrCmdLimits limits) {
    if (!limits.events_per_frame || !limits.bytes_per_frame || !limits.versions ||
        limits.versions==UINT32_MAX || !limits.version_bytes ||
        !fits_array(limits.events_per_frame,DVR_CMD_FRAME_SLOTS) ||
        !fits_array(limits.events_per_frame,sizeof(DvrCmdEvent)) ||
        !fits_array(limits.versions,sizeof(VersionSlot))) return NULL;
    DvrCmdJournal *j=calloc(1,sizeof *j);
    if (!j) return NULL;
    j->limits=limits;
    j->versions=calloc(limits.versions,sizeof *j->versions);
    if (!j->versions) goto fail;
    j->free_version=1;
    for (uint32_t i=0;i<limits.versions;i++)
        j->versions[i].next=i+1<limits.versions?i+2:0;
    for (unsigned i=1;i<=DVR_CMD_FRAME_SLOTS;i++) {
        FrameSlot *f=slot(j,i);
        f->events=malloc((size_t)limits.events_per_frame*sizeof *f->events);
        f->bytes=malloc(limits.bytes_per_frame);
        if (!f->events || !f->bytes) goto fail;
        f->frame.events=f->events;
        f->frame.bytes=f->bytes;
    }
    return j;
fail:
    for (unsigned i=0;i<DVR_CMD_FRAME_SLOTS;i++) {
        free(j->frames[i].events); free(j->frames[i].bytes);
    }
    free(j->versions); free(j); return NULL;
}

int dvr_cmd_destroy(DvrCmdJournal *j) {
    if (!j) return 1;
    if (j->building || leases(load_state(j))) return 0;
    /* Consumer threads must already have stopped, even if no lease held. */
    for (unsigned i=1;i<=DVR_CMD_FRAME_SLOTS;i++) {
        reclaim(j,i); free(slot(j,i)->events); free(slot(j,i)->bytes);
    }
    for (uint32_t i=0;i<j->limits.versions;i++) {
        VersionSlot *v=&j->versions[i];
        if (v->view.generation) { v->owned=0; retire_version(j,v); }
    }
    free(j->versions); free(j); return 1;
}

static int version_room(DvrCmdJournal *j,size_t size) {
    if (size>j->limits.version_bytes || j->generation==UINT64_MAX) return 0;
    if (!j->free_version || size>j->limits.version_bytes-j->stats.live_version_bytes)
        dvr_cmd_collect(j);
    return j->free_version && size<=j->limits.version_bytes-j->stats.live_version_bytes;
}
static int valid_version_kind(uint32_t kind) {
    return kind>=DVR_CMD_V_TOKEN && kind<=DVR_CMD_V_RANGE;
}
static DvrCmdRef store_version(DvrCmdJournal *j,uint32_t kind,uint64_t key,
                              void *data,size_t size,DvrCmdDispose dispose,void *context) {
    uint32_t i=j->free_version;
    VersionSlot *v=&j->versions[i-1];
    j->free_version=v->next;
    *v=(VersionSlot){.view={.key=key,.generation=++j->generation,.kind=kind,
                            .size=size,.data=data},.owned=1,.dispose=dispose,.context=context};
    j->stats.live_version_bytes+=size;
    ++j->stats.live_versions;
    if (j->stats.live_version_bytes>j->stats.peak_version_bytes)
        j->stats.peak_version_bytes=j->stats.live_version_bytes;
    if (j->stats.live_versions>j->stats.peak_versions)
        j->stats.peak_versions=j->stats.live_versions;
    return (DvrCmdRef){v->view.generation,i};
}
DvrCmdRef dvr_cmd_version_adopt(DvrCmdJournal *j,uint32_t kind,uint64_t key,
                               void *data,size_t size,DvrCmdDispose dispose,void *context) {
    if (!valid_version_kind(kind) || !data || !size || !dispose || !version_room(j,size))
        return DVR_CMD_NO_REF;
    DvrCmdRef r=store_version(j,kind,key,data,size,dispose,context);
    j->stats.version_bytes_adopted+=size;
    return r;
}
static void dispose_copy(void *p,void *context) { (void)context; free(p); }
DvrCmdRef dvr_cmd_version_copy(DvrCmdJournal *j,uint32_t kind,uint64_t key,
                              const void *data,size_t size) {
    if (!valid_version_kind(kind) || (size && !data) || (!size && kind!=DVR_CMD_V_BLOB) ||
        !version_room(j,size)) return DVR_CMD_NO_REF;
    /* A registered empty decode still wins over a raw CALL. Preserve the
     * existence of that version, without inventing command bytes. */
    if (!size) return store_version(j,kind,key,NULL,0,NULL,NULL);
    void *p=malloc(size);
    if (!p) return DVR_CMD_NO_REF;
    memcpy(p,data,size);
    DvrCmdRef r=store_version(j,kind,key,p,size,dispose_copy,NULL);
    j->stats.version_bytes_copied+=size;
    return r;
}
int dvr_cmd_version_release(DvrCmdJournal *j,DvrCmdRef ref) {
    VersionSlot *v=find_version(j,ref);
    if (!v || !v->owned) return 0;
    v->owned=0; retire_version(j,v); return 1;
}
const DvrCmdVersion *dvr_cmd_version_owned(DvrCmdJournal *j,DvrCmdRef ref) {
    VersionSlot *v=find_version(j,ref);
    return v&&v->owned?&v->view:NULL;
}

static int same_epoch(DvrCmdTick a,DvrCmdTick b) { return a.scene==b.scene && a.cut==b.cut; }
static int adjacent(DvrCmdTick a,DvrCmdTick b) {
    return same_epoch(a,b) && b.tick>a.tick && b.tick-a.tick==1;
}
int dvr_cmd_begin(DvrCmdJournal *j,DvrCmdTick tick) {
    if (j->building || !tick.tick || tick.tick<=j->last_attempt || tick.base_tick>=tick.tick)
        return 0;
    j->last_attempt=tick.tick;
    uint32_t s=load_state(j);
    if (current(s) && !(s&CUT)) {
        DvrCmdTick prior=slot(j,current(s))->frame.tick;
        if (!same_epoch(prior,tick)) {
            __atomic_fetch_or(&j->state,CUT|GAP,__ATOMIC_ACQ_REL);
        } else if (!adjacent(prior,tick)) {
            __atomic_fetch_or(&j->state,GAP,__ATOMIC_ACQ_REL);
        }
    }
    s=load_state(j);
    if (tick.base_tick && ((s&(CUT|GAP|CANDIDATE)) || !current(s) ||
        slot(j,current(s))->frame.tick.tick!=tick.base_tick)) {
        mark_loss(j); return 0;
    }
    unsigned best=0;
    for (unsigned i=1;i<=DVR_CMD_FRAME_SLOTS;i++) {
        if (!protected_slot(s,i) && (!best ||
            slot(j,i)->frame.event_count<slot(j,best)->frame.event_count)) best=i;
    }
    if (!best) { mark_loss(j); return 0; }
    reclaim(j,best);
    j->building=best; j->poisoned=0;
    slot(j,best)->frame.tick=tick;
    return 1;
}

static int valid_cursor(DvrCmdCursor c) {
    if (c.kind==DVR_CMD_CURSOR_NONE) return !c.segment && !c.offset;
    if (c.kind==DVR_CMD_CURSOR_RAW) return 1;
    return c.kind==DVR_CMD_CURSOR_DECODED && !c.segment;
}
static int valid_location(DvrCmdLocation l) {
    if (!l.occurrence || !valid_cursor(l.at) || !valid_cursor(l.caller) ||
        (!!l.parent != (l.caller.kind!=DVR_CMD_CURSOR_NONE))) return 0;
    if (l.kind==DVR_CMD_RANGE) {
        if (l.at.kind!=DVR_CMD_CURSOR_RAW || l.at.offset) return 0;
        if (l.at.segment) return l.parent==l.occurrence &&
            l.caller.kind==DVR_CMD_CURSOR_RAW && l.caller.segment==l.at.segment-1;
        return l.parent!=l.occurrence;
    }
    if (l.kind==DVR_CMD_BLOB) return l.at.kind==DVR_CMD_CURSOR_DECODED &&
        !l.at.offset && l.parent && l.parent!=l.occurrence;
    if (l.kind==DVR_CMD_REQUEST || l.kind==DVR_CMD_PRESENT)
        return l.at.kind==DVR_CMD_CURSOR_NONE && !l.parent;
    if (l.kind==DVR_CMD_TOKEN || l.kind==DVR_CMD_RETURN) return l.at.kind==DVR_CMD_CURSOR_RAW;
    /* Resource/unbind may be ordered at a request boundary, or at an op. */
    return l.kind==DVR_CMD_RESOURCE || l.kind==DVR_CMD_UNBIND || l.kind==DVR_CMD_OBSERVATION;
}
static const DvrCmdEvent *last_event(const FrameSlot *f) {
    return f->frame.event_count?&f->events[f->frame.event_count-1]:NULL;
}
static uint32_t return_units(const FrameSlot *f,const DvrCmdEvent *e) {
    uint32_t units=0;
    if (e && e->location.kind==DVR_CMD_RETURN) memcpy(&units,f->bytes+e->offset,sizeof units);
    return units<=DVR_CMD_RETURN_MAX_UNITS?units:0;
}
static int valid_continuation(const FrameSlot *f,DvrCmdLocation l,size_t bytes) {
    const DvrCmdEvent *last=last_event(f);
    uint32_t units=return_units(f,last);
    int continuation=l.kind==DVR_CMD_RANGE && l.at.segment!=0;
    if (!units) return !continuation;
    return continuation && l.occurrence==last->location.occurrence &&
        l.caller.kind==last->location.at.kind && l.caller.segment==last->location.at.segment &&
        l.caller.offset==last->location.at.offset && last->location.source<=UINT64_MAX-8 &&
        l.source==last->location.source+8 && bytes==(size_t)units*8;
}

int dvr_cmd_append(DvrCmdJournal *j,DvrCmdLocation location,const void *bytes,
                   uint32_t size,DvrCmdRef version) {
    if (!j->building || j->poisoned) return 0;
    FrameSlot *f=slot(j,j->building);
    DvrCmdFrame *frame=&f->frame;
    VersionSlot *v=version.generation?find_version(j,version):NULL;
    int stale=location.kind==DVR_CMD_TOKEN && (location.flags&DVR_CMD_TOKEN_STALE);
    uint32_t expected=location.kind==DVR_CMD_TOKEN && !stale?DVR_CMD_V_TOKEN:
        location.kind==DVR_CMD_BLOB?DVR_CMD_V_BLOB:
        location.kind==DVR_CMD_RESOURCE?DVR_CMD_V_RESOURCE:
        location.kind==DVR_CMD_RANGE && !size?DVR_CMD_V_RANGE:0;
    if (location.kind<DVR_CMD_RANGE || location.kind>DVR_CMD_OBSERVATION ||
        !valid_location(location) || (size && !bytes) ||
        (stale && (size || version.generation)) ||
        (location.kind==DVR_CMD_RETURN && (size!=sizeof(uint32_t) || version.generation)) ||
        (location.kind==DVR_CMD_RANGE && size && version.generation) ||
        (location.kind==DVR_CMD_OBSERVATION && (!size || version.generation)) ||
        (version.generation && (!v || !v->owned)) ||
        (expected && (!v || v->view.kind!=expected || v->view.key!=location.source)) ||
        !valid_continuation(f,location,size?size:v?v->view.size:0) ||
        frame->event_count>=j->limits.events_per_frame ||
        size>j->limits.bytes_per_frame-frame->byte_count) {
        j->poisoned=1; return 0;
    }
    if (v) ++v->pins;
    DvrCmdEvent *e=&f->events[frame->event_count++];
    *e=(DvrCmdEvent){.location=location,.version=version,.offset=frame->byte_count,.size=size};
    if (size) memcpy(f->bytes+frame->byte_count,bytes,size);
    frame->byte_count+=size; j->stats.range_bytes_copied+=size;
    return 1;
}
const void *dvr_cmd_build_last_bytes(DvrCmdJournal *j,uint32_t *size) {
    if (!j->building || j->poisoned) return NULL;
    FrameSlot *f=slot(j,j->building);
    const DvrCmdEvent *e=last_event(f);
    if (!e) return NULL;
    if (size) *size=e->size;
    return f->bytes+e->offset;
}

int dvr_cmd_submission_publish(DvrCmdJournal *j) {
    if(!j||!j->building||j->poisoned)return 0;
    FrameSlot *f=slot(j,j->building);
    const DvrCmdEvent *e=last_event(f);
    if(!e||((e->location.at.kind!=DVR_CMD_CURSOR_NONE||e->location.parent)&&
       e->location.kind!=DVR_CMD_OBSERVATION)||f->frame.event_count>SUB_COUNT)return 0;
    /* The source supplies an original submission boundary. All event and
     * version storage below the released count is immutable. */
    uint32_t prior=__atomic_load_n(&f->submission,__ATOMIC_RELAXED);
    __atomic_store_n(&f->submission,f->frame.event_count,__ATOMIC_RELEASE);
    if(!prior)__atomic_fetch_or(&j->state,j->building<<OPEN_SHIFT,__ATOMIC_RELEASE);
    return 1;
}

void dvr_cmd_abort(DvrCmdJournal *j) {
    if (!j->building) return;
    unsigned i=j->building; j->building=0; j->poisoned=0;
    __atomic_store_n(&slot(j,i)->submission,SUB_LOST,__ATOMIC_RELEASE);
    __atomic_fetch_and(&j->state,~(uint32_t)OPEN_MASK,__ATOMIC_ACQ_REL);
    if(!protected_slot(load_state(j),i))reclaim(j,i);
    mark_loss(j);
}
void dvr_cmd_cut(DvrCmdJournal *j) {
    /* Withdraw the old open slot before allowing a new independent root
     * to be acquired in a cut state. Existing leases keep their pins. */
    __atomic_fetch_and(&j->state,~(uint32_t)OPEN_MASK,__ATOMIC_ACQ_REL);
    __atomic_fetch_or(&j->state,CUT|GAP,__ATOMIC_ACQ_REL);
    if (j->building) dvr_cmd_abort(j);
}
static int commit(DvrCmdJournal *j,uint64_t seal_ns,int candidate) {
    if (!j->building) return 0;
    FrameSlot *f=slot(j,j->building);
    if (j->poisoned || seal_ns<f->frame.tick.time_ns || return_units(f,last_event(f)) ||
        (candidate&&f->frame.tick.base_tick)) {
        dvr_cmd_abort(j); return 0;
    }
    unsigned i=j->building;
    slot(j,i)->frame.seal_ns=seal_ns;
    f->frame.flags=candidate?DVR_CMD_FRAME_CANDIDATE:0;
    uint32_t s=load_state(j);
    for (unsigned n=0;n<MAX_PUBLISH_TRIES;n++) {
        unsigned prev=0;
        if (!candidate && !(s&(CUT|GAP|CANDIDATE)) && current(s) &&
            adjacent(slot(j,current(s))->frame.tick,slot(j,i)->frame.tick)) prev=current(s);
        uint32_t next=(s&~(P_MASK|(P_MASK<<P_SHIFT)|CUT|GAP|CANDIDATE|OPEN_MASK))|i|(prev<<P_SHIFT)|
            (candidate?CANDIDATE:0);
        if (__atomic_compare_exchange_n(&j->state,&s,next,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {
            __atomic_store_n(&f->submission,candidate?SUB_LOST:SUB_SEALED,__ATOMIC_RELEASE);
            j->building=0; if(candidate)++j->stats.candidates;else ++j->stats.published; return 1;
        }
    }
    dvr_cmd_abort(j); return 0;
}
int dvr_cmd_commit(DvrCmdJournal *j,uint64_t seal_ns) { return commit(j,seal_ns,0); }
int dvr_cmd_commit_candidate(DvrCmdJournal *j,uint64_t seal_ns) { return commit(j,seal_ns,1); }
DvrCmdStats dvr_cmd_stats(const DvrCmdJournal *j) { return j->stats; }

static int acquire(DvrCmdJournal *j,DvrCmdLease *l,int candidate) {
    if (!l || l->current) return 0;
    uint32_t s=load_state(j);
    unsigned c=current(s),p=(s&(GAP|CANDIDATE))?0:previous(s);
    if ((s&CUT) || !!(s&CANDIDATE)!=candidate || !c || leases(s)>=DVR_CMD_MAX_LEASES) return 0;
    uint32_t next=s+reader_unit(c)+(p?reader_unit(p):0)+(1u<<L_SHIFT);
    if (!__atomic_compare_exchange_n(&j->state,&s,next,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) return 0;
    *l=(DvrCmdLease){.current=&slot(j,c)->frame,.previous=p?&slot(j,p)->frame:NULL,
                     .held_after_loss=(s&GAP)!=0,.current_slot=(uint8_t)c,.previous_slot=(uint8_t)p};
    return 1;
}
int dvr_cmd_acquire(DvrCmdJournal *j,DvrCmdLease *l) { return acquire(j,l,0); }
int dvr_cmd_acquire_candidate(DvrCmdJournal *j,DvrCmdLease *l) { return acquire(j,l,1); }
void dvr_cmd_release(DvrCmdJournal *j,DvrCmdLease *l) {
    if (!l || !l->current) return;
    unsigned c=l->current_slot,p=l->previous_slot;
    *l=(DvrCmdLease)DVR_CMD_LEASE_INIT;
    /* Independent subfields; each has at least this lease's contribution.
     * One atomic subtract releases the entire pair, no spin even here. */
    __atomic_fetch_sub(&j->state,reader_unit(c)+(p?reader_unit(p):0)+(1u<<L_SHIFT),__ATOMIC_ACQ_REL);
}
int dvr_cmd_submission_acquire(DvrCmdJournal *j,DvrCmdSubmissionLease *l) {
    if(!j||!l||l->slot)return 0;
    uint32_t s=load_state(j);
    unsigned c=(s&OPEN_MASK)>>OPEN_SHIFT;
    if(!c||leases(s)>=DVR_CMD_MAX_LEASES)return 0;
    uint32_t next=s+reader_unit(c)+(1u<<L_SHIFT);
    if(!__atomic_compare_exchange_n(&j->state,&s,next,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))return 0;
    *l=(DvrCmdSubmissionLease){.slot=(uint8_t)c};
    /* A newly building independent root can replace an older cut, gap or
     * candidate. No old delta is valid across that boundary. Inspect only
     * after acquiring its storage pin. */
    if((s&(CUT|GAP|CANDIDATE))&&slot(j,c)->frame.tick.base_tick){
        dvr_cmd_submission_release(j,l);return 0;
    }
    return 1;
}
enum DvrCmdSubmissionState dvr_cmd_submission_snapshot(const DvrCmdJournal *j,DvrCmdSubmissionLease *l) {
    if(!j||!l||!l->slot||l->slot>DVR_CMD_FRAME_SLOTS)return DVR_CMD_SUBMISSION_LOST;
    const FrameSlot *f=&j->frames[l->slot-1];
    uint32_t p=__atomic_load_n(&f->submission,__ATOMIC_ACQUIRE);
    if(!p||(p&SUB_LOST))return DVR_CMD_SUBMISSION_LOST;
    if(p&SUB_SEALED){l->view=f->frame;return DVR_CMD_SUBMISSION_SEALED;}
    uint32_t n=p&SUB_COUNT;
    const DvrCmdEvent *e=&f->events[n-1];
    l->view=(DvrCmdFrame){.tick=f->frame.tick,.event_count=n,.byte_count=e->offset+e->size,
        .events=f->events,.bytes=f->bytes};
    return DVR_CMD_SUBMISSION_OPEN;
}
void dvr_cmd_submission_release(DvrCmdJournal *j,DvrCmdSubmissionLease *l) {
    if(!j||!l||!l->slot)return;
    unsigned c=l->slot;*l=(DvrCmdSubmissionLease){0};
    __atomic_fetch_sub(&j->state,reader_unit(c)+(1u<<L_SHIFT),__ATOMIC_ACQ_REL);
}
const DvrCmdVersion *dvr_cmd_event_version(const DvrCmdJournal *j,const DvrCmdEvent *e) {
    DvrCmdRef r=e->version;
    if (!r.generation || !r.slot || r.slot>j->limits.versions) return NULL;
    const DvrCmdVersion *v=&j->versions[r.slot-1].view;
    /* Only valid for events in a live lease. That frame's pin prevents
     * modification/free of view or payload throughout this read. */
    return v->generation==r.generation?v:NULL;
}
int dvr_cmd_return_value(const DvrCmdJournal *j,const DvrCmdFrame *f,
                         const DvrCmdEvent *range,const DvrCmdEvent *observed,uint32_t *units) {
    if (!f || !range || !observed || !units || range->location.kind!=DVR_CMD_RANGE ||
        observed->location.kind!=DVR_CMD_RETURN ||
        range->location.occurrence!=observed->location.occurrence ||
        range->location.at.segment!=observed->location.at.segment ||
        observed->location.at.kind!=DVR_CMD_CURSOR_RAW ||
        observed->size!=sizeof *units || observed->offset>f->byte_count ||
        sizeof *units>f->byte_count-observed->offset) return 0;
    size_t length=range->size;
    if (!length) {
        const DvrCmdVersion *v=dvr_cmd_event_version(j,range);
        if (!v || v->kind!=DVR_CMD_V_RANGE) return 0;
        length=v->size;
    }
    uint64_t offset=observed->location.at.offset, source=range->location.source;
    /* Native checks call_slot+8 < end before reading the size word. */
    if (offset>length || length-offset<8 || length-offset>16 ||
        source>UINT64_MAX-offset-8 || ((source+offset)&3u) ||
        observed->location.source!=source+offset+8) return 0;
    memcpy(units,f->bytes+observed->offset,sizeof *units);
    return 1;
}
int dvr_cmd_can_apply(const DvrCmdFrame *frame,const DvrCmdTick *applied) {
    return frame && !frame->flags && (!frame->tick.base_tick || (applied &&
        same_epoch(frame->tick,*applied) && frame->tick.base_tick==applied->tick));
}
