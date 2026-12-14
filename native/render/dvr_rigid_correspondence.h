/* Strict native explicit-ID correspondence. The linear sorted merge below
 * adapts RT64's GameFrame::match, rt64_game_frame.cpp lines 299-316,
 * d9817c68ffd7328cd0af383af124971489366e18, blob
 * 87392d0a3d8a376c8aa97a13ea7e01c998eab2bd. Copyright (c) 2024 RT64
 * Contributors, MIT; see third_party/rt64/LICENSE. Native differences:
 * composite authoritative IDs, skip absent IDs, reject entire duplicate
 * runs instead of pairing by submission order, no AUTO/heuristic match. */
#ifndef DVR_RIGID_CORRESPONDENCE_H
#define DVR_RIGID_CORRESPONDENCE_H
#include <stdlib.h>
#include "dvr_rigid_admission.h"

enum { DVR_RIGID_MATCH_MAX = 4096 };
#define DVR_RIGID_NO_MATCH UINT32_MAX

typedef struct {
    uint64_t lifetime,pass,submesh;
    uint32_t owner,mesh,material,kind,eye;
} DvrRigidId;
typedef struct { DvrRigidId id; uint32_t index; } DvrRigidIdEntry;
typedef struct {
    DvrRigidIdEntry previous[DVR_RIGID_MATCH_MAX];
    DvrRigidIdEntry current[DVR_RIGID_MATCH_MAX];
} DvrRigidMatchScratch;
typedef struct { unsigned matched,ambiguous,missing,invalid; } DvrRigidMatchReport;

static inline DvrRigidId dvr_rigid_id(const DvrRigidEndpoint *e) {
    return (DvrRigidId){e->lifetime,e->pass,e->submesh,e->tag.owner,
        e->tag.mesh,e->tag.material,e->tag.kind,e->eye};
}
static inline int dvr_rigid_id_valid(DvrRigidId k) {
    return k.lifetime&&k.pass&&k.submesh&&k.owner&&k.mesh&&k.kind&&k.eye<2;
}
static inline int dvr_rigid_id_compare(const DvrRigidId *a,const DvrRigidId *b) {
#define DVR_ID_CMP(field) do { if(a->field!=b->field)return a->field<b->field?-1:1; } while(0)
    DVR_ID_CMP(lifetime); DVR_ID_CMP(pass); DVR_ID_CMP(submesh);
    DVR_ID_CMP(owner); DVR_ID_CMP(mesh); DVR_ID_CMP(material);
    DVR_ID_CMP(kind); DVR_ID_CMP(eye);
#undef DVR_ID_CMP
    return 0;
}
static inline int dvr_rigid_entry_compare(const void *a,const void *b) {
    const DvrRigidIdEntry *x=a,*y=b;
    int cmp=dvr_rigid_id_compare(&x->id,&y->id);
    return cmp?cmp:(x->index>y->index)-(x->index<y->index);
}
static inline unsigned dvr_rigid_id_map(const DvrRigidEndpoint *e,unsigned n,
        DvrRigidIdEntry *out) {
    unsigned used=0;
    for(unsigned i=0;i<n;i++) {
        DvrRigidId id=dvr_rigid_id(e+i);
        if(dvr_rigid_id_valid(id))out[used++]=(DvrRigidIdEntry){id,i};
    }
    qsort(out,used,sizeof *out,dvr_rigid_entry_compare);
    return used;
}
static inline unsigned dvr_rigid_id_run(const DvrRigidIdEntry *a,unsigned n,unsigned i) {
    unsigned j=i+1;
    while(j<n&&!dvr_rigid_id_compare(&a[i].id,&a[j].id))j++;
    return j;
}

/* Map current endpoint indices to unique previous indices, or NO_MATCH.
 * Include ALL authoritative IDs in each endpoint array (even known
 * ineligible draws), so filtering cannot conceal a duplicate. Caller
 * owns non-overlapping arrays, scratch and map[nc]. No pointers retained.
 * A match is correspondence ONLY: exact geometry, shader, live epochs,
 * producer, motion and publication gates still apply to each selected
 * endpoint pair. Return 0 if bounded admission fails; ignore map entirely
 * on failure. Report counts current endpoints (not prior-only records).
 */
static inline int dvr_rigid_match_explicit(const DvrRigidEndpoint *p,unsigned np,
        const DvrRigidEndpoint *c,unsigned nc,DvrRigidMatchScratch *scratch,
        uint32_t *map,DvrRigidMatchReport *report) {
    DvrRigidMatchReport r={0};
    if(report)*report=r;
    if(np>DVR_RIGID_MATCH_MAX||nc>DVR_RIGID_MATCH_MAX||!scratch||
       (np&&!p)||(nc&&(!c||!map)))return 0;
    for(unsigned i=0;i<nc;i++)map[i]=DVR_RIGID_NO_MATCH;
    unsigned pn=dvr_rigid_id_map(p,np,scratch->previous);
    unsigned cn=dvr_rigid_id_map(c,nc,scratch->current);
    r.invalid=nc-cn;
    const DvrRigidIdEntry *prev=scratch->previous,*cur=scratch->current;
    /* RT64 advances the lesser sorted ID, pairs equal IDs and advances
     * both. Native code advances equal-ID runs: only singleton/singleton
     * pairs have proven one-to-one correspondence. No guessed order. */
    unsigned ci=0,pi=0;
    while(ci<cn&&pi<pn) {
        int order=dvr_rigid_id_compare(&cur[ci].id,&prev[pi].id);
        if(order<0) {
            unsigned end=dvr_rigid_id_run(cur,cn,ci);
            r.missing+=end-ci;ci=end;
        }else if(order>0) {
            pi=dvr_rigid_id_run(prev,pn,pi);
        }else {
            unsigned ce=dvr_rigid_id_run(cur,cn,ci),pe=dvr_rigid_id_run(prev,pn,pi);
            if(ce-ci==1&&pe-pi==1) {
                map[cur[ci].index]=prev[pi].index;r.matched++;
            }else r.ambiguous+=ce-ci;
            ci=ce;pi=pe;
        }
    }
    r.missing+=cn-ci;
    if(report)*report=r;
    return 1;
}
#endif
