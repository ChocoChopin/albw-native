/* Optional pure RT64 math memo within the existing sealed endpoint bracket.
 * No correspondence, geometry, producer or publication permission is
 * cached. All calls belong to the renderer owner, with unchanged FP mode.
 * Full matrix/angle bit equality follows a bounded hash-table lookup.
 */
#ifndef DVR_RIGID_MATH_MEMO_H
#define DVR_RIGID_MATH_MEMO_H
#include "dvr_rigid_rt64.h"

enum { DVR_RIGID_MEMO_CAP=256, DVR_RIGID_MEMO_PROBES=16 };
typedef struct {
    uint64_t previous_epoch,current_epoch;
    uint32_t cfg_gen,inval_gen;
} DvrRigidBracket;
typedef struct {
    DvrRt64RigidPair pair;
    float max_turn,alpha,matrix[12];
    int occupied,evaluated;
} DvrRigidMathSlot;
typedef struct {
    DvrRigidBracket bracket;
    uint64_t prepare_hits,prepare_misses,eval_hits,eval_misses,bypasses;
    unsigned used;
    DvrRigidMathSlot slot[DVR_RIGID_MEMO_CAP];
} DvrRigidMathMemo;

static inline int dvr_rigid_bracket_valid(DvrRigidBracket b) {
    return b.previous_epoch&&b.current_epoch>b.previous_epoch&&b.cfg_gen&&b.inval_gen;
}
static inline int dvr_rigid_bracket_equal(DvrRigidBracket a,DvrRigidBracket b) {
    return a.previous_epoch==b.previous_epoch&&a.current_epoch==b.current_epoch&&
        a.cfg_gen==b.cfg_gen&&a.inval_gen==b.inval_gen;
}
static inline void dvr_rigid_memo_reset(DvrRigidMathMemo *m) {
    memset(m,0,sizeof *m);
}
static inline int dvr_rigid_memo_begin(DvrRigidMathMemo *m,DvrRigidBracket b) {
    if(!m)return 0;
    if(!dvr_rigid_bracket_valid(b)){dvr_rigid_memo_reset(m);return 0;}
    if(!dvr_rigid_bracket_equal(m->bracket,b)){dvr_rigid_memo_reset(m);m->bracket=b;}
    return 1;
}
static inline uint32_t dvr_rigid_float_hash(uint32_t h,const float *f,unsigned n) {
    for(unsigned i=0;i<n;i++){uint32_t bits;memcpy(&bits,f+i,sizeof bits);h=(h^bits)*16777619u;}
    return h;
}
static inline unsigned dvr_rigid_memo_bucket(const float *p,const float *c,float turn) {
    uint32_t h=dvr_rigid_float_hash(2166136261u,p,12);
    h=dvr_rigid_float_hash(h,c,12);h=dvr_rigid_float_hash(h,&turn,1);
    h^=h>>16;h*=0x7feb352du;h^=h>>15;
    return h&(DVR_RIGID_MEMO_CAP-1u);
}

/* Synchronous fresh admission per draw; then reuse only exact numerical
 * inputs. The caller supplies actual frame capture_epoch values and live
 * cfg/inval generation samples. On full/probe-limited table run the same
 * math without memo. No pointers retained, no output written on rejected
 * input; final live-generation recheck and publication remain caller's.
 * Initialize memo to zero once; reset on owner/FP-mode change.
 */
static inline DvrRigidAdmission dvr_rigid_memo_eval(DvrRigidMathMemo *m,DvrRigidBracket b,
        const DvrRigidEndpoint *p,const DvrRigidEndpoint *c,
        uint32_t cfg_now,uint32_t inval_now,int geometry_equal,
        float max_turn,float alpha,float out[12]) {
    if(!m||!out||!dvr_rigid_bracket_valid(b)||b.cfg_gen!=cfg_now||b.inval_gen!=inval_now)
        return DVR_RIGID_FRAME;
    if(!isfinite(alpha)||alpha<0.f||alpha>1.f)return DVR_RIGID_MOTION;
    DvrRigidAdmission r=dvr_rigid_validate_rt64(p,c,cfg_now,inval_now,geometry_equal,max_turn);
    if(r!=DVR_RIGID_OK)return r;
    if(!dvr_rigid_memo_begin(m,b))return DVR_RIGID_FRAME;
    const float *pm=p->vsf+25*4,*cm=c->vsf+25*4;
    DvrRigidMathSlot *empty=NULL,*s=NULL;
    unsigned bucket=dvr_rigid_memo_bucket(pm,cm,max_turn);
    for(unsigned i=0;i<DVR_RIGID_MEMO_PROBES;i++) {
        DvrRigidMathSlot *e=&m->slot[(bucket+i)&(DVR_RIGID_MEMO_CAP-1u)];
        if(!e->occupied){empty=e;break;}
        if(!memcmp(e->pair.previous,pm,12*sizeof(float))&&
           !memcmp(e->pair.current,cm,12*sizeof(float))&&
           !memcmp(&e->max_turn,&max_turn,sizeof max_turn)){s=e;break;}
    }
    DvrRt64RigidPair local;
    const DvrRt64RigidPair *pair;
    if(s){m->prepare_hits++;pair=&s->pair;}
    else {
        m->prepare_misses++;
        r=dvr_rt64_prepare_matrix_pair(pm,cm,max_turn,&local);
        if(r!=DVR_RIGID_OK)return r;
        if(empty&&m->used<DVR_RIGID_MEMO_CAP/2){
            s=empty;*s=(DvrRigidMathSlot){.pair=local,.max_turn=max_turn,.occupied=1};
            m->used++;pair=&s->pair;
        }else {m->bypasses++;pair=&local;}
    }
    if(s&&s->evaluated&&!memcmp(&s->alpha,&alpha,sizeof alpha)){
        m->eval_hits++;memcpy(out,s->matrix,sizeof s->matrix);return DVR_RIGID_OK;
    }
    float matrix[12];m->eval_misses++;
    if(!dvr_rigid_eval_rt64(pair,alpha,matrix))return DVR_RIGID_TRANSFORM;
    if(s){s->alpha=alpha;memcpy(s->matrix,matrix,sizeof matrix);s->evaluated=1;}
    memcpy(out,matrix,sizeof matrix);return DVR_RIGID_OK;
}
#endif
