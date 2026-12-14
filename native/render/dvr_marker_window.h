/* Bounded transport of explicit producer provenance for native marker
 * execution. Independent prototype for continuous temporal capture.
 * Existing renderer owner/lock must serialize writes, marker publication,
 * resolution and retirement. No TLS, guest pointers, new command words or
 * mutable guest layout. This does not establish actor/pass lifetime. */
#ifndef ALBW_DVR_MARKER_WINDOW_H
#define ALBW_DVR_MARKER_WINDOW_H

#include <stdint.h>
#include <string.h>
#include "dvr_temporal.h"
#include "h3d.h"

enum { DVR_MARKER_CAPACITY=32768, DVR_MARKER_PROBES=32 };
enum { DVR_MARKER_NONE, DVR_MARKER_CALL, DVR_MARKER_DRAW, DVR_MARKER_H3D_DRAW };
typedef struct {
    uint64_t epoch, command_generation;
    uintptr_t address; /* opaque command location, never dereferenced */
    uint32_t token, carrier;
    DvrTemporalTag tag;
} DvrMarkerSlot;
typedef struct {
    uint64_t epoch;
    unsigned used, failed;
    DvrMarkerSlot slot[DVR_MARKER_CAPACITY];
} DvrMarkerWindow;
typedef struct {
    uint64_t epoch, command_generation;
    uint32_t carrier;
    DvrTemporalTag tag;
} DvrMarkerProof;

/* Current production render_exec_op / H3D extension: only these carry
 * a draw directly or via a CALL. Generic draws are retained for diagnostic
 * accounting, although current rigid temporal admission rejects them.
 * Other operations must still invalidate a previously tagged address on
 * overwrite, but need no producer scope lookup. Reaudit if extensions change. */
static inline unsigned dvr_marker_carrier(const ROp *op) {
    if (op->type==ROP_CALL) return DVR_MARKER_CALL;
    if (op->type==ROP_DRAW) return DVR_MARKER_DRAW;
    if (op->type==ROP_EXT && op->u.ext.kind==H3D_DRAW) return DVR_MARKER_H3D_DRAW;
    return DVR_MARKER_NONE;
}

/* Zero-init once. Start before the earliest relevant recording and only
 * after the previous window's actual command consumers have drained.
 * Adjacent endpoint packets already own copied tags; no retained packet
 * depends on this table. Epoch stamps avoid clearing the whole table each
 * window; saturation permanently rejects rather than aliasing old entries. */
static inline int dvr_marker_window_begin(DvrMarkerWindow *w,int drained) {
    if (!drained) return 0;
    if (w->epoch==UINT64_MAX) { w->failed=1; return 0; }
    w->epoch++;w->used=0;w->failed=0;return 1;
}

/* If a marker copy/write/lifetime change cannot be attributed exactly,
 * reject this optional window. A raw copy may reproduce identical words
 * at the same address, so address+token alone is not a write receipt. */
static inline void dvr_marker_window_invalidate(DvrMarkerWindow *w) { w->failed=1; }

static inline unsigned dvr_marker_bucket(uintptr_t address) {
    uint64_t u=(uint64_t)address;
    uint32_t h=(uint32_t)(u>>2) ^ (uint32_t)(u>>32)*0x9e3779b9u;
    h^=h>>16;h*=0x7feb352du;h^=h>>15;h*=0x846ca68bu;h^=h>>16;
    return h&(DVR_MARKER_CAPACITY-1u);
}
static inline int dvr_marker_tag_valid(const DvrTemporalTag *t) {
    return t && t->owner && t->mesh && t->kind && t->frame>=0;
}

/* Record EVERY marker overwrite in the active window. The caller resolves
 * producer scope only for a carrier; a noncarrier or untagged write
 * clears an old tag without allocating a new table entry. command_generation
 * is an authoritative nonzero command-allocation/write lifetime, not the
 * token or platform frame. All writes/copies must be observed, or invalidate
 * the window. A tagged carrier with missing generation fails closed. */
static inline int dvr_marker_record(DvrMarkerWindow *w,uintptr_t address,uint32_t token,
        uint64_t command_generation,unsigned carrier,const DvrTemporalTag *scope) {
    if (!w->epoch || w->failed) return -1;
    if (!address || (address&3u) || carrier>DVR_MARKER_H3D_DRAW) {
        w->failed=1;return -1;
    }
    int tagged=carrier!=DVR_MARKER_NONE && token && dvr_marker_tag_valid(scope);
    if (tagged && !command_generation) { w->failed=1;return -1; }
    unsigned h=dvr_marker_bucket(address);
    for (unsigned i=0;i<DVR_MARKER_PROBES;i++) {
        DvrMarkerSlot *s=&w->slot[(h+i)&(DVR_MARKER_CAPACITY-1u)];
        if (s->epoch!=w->epoch) {
            if (!tagged) return 0; /* no old entry can follow an unused slot */
            if (w->used>=DVR_MARKER_CAPACITY/2) break;
            w->used++;
        } else if (s->address!=address) continue;
        if (tagged) {
            *s=(DvrMarkerSlot){w->epoch,command_generation,address,token,carrier,*scope};
            return 1;
        }
        /* Keep the occupied probe chain, but discard its old provenance. */
        *s=(DvrMarkerSlot){.epoch=w->epoch,.address=address};
        return 0;
    }
    if (!tagged) return 0; /* no entry could have been inserted beyond bound */
    w->failed=1;return -1;
}

/* Resolve actual marker words under the same owner. Never inherit on a
 * lookup miss, including raw recursive render_exec_cmds. A copied raw
 * marker requires its own proof at the new address/generation. */
static inline int dvr_marker_resolve(const DvrMarkerWindow *w,uintptr_t address,uint32_t token,
        uint64_t command_generation,unsigned carrier,long frame,DvrMarkerProof *out) {
    *out=(DvrMarkerProof){0};
    if (!w->epoch || w->failed) return -1;
    if (!address || !token || !command_generation || carrier==DVR_MARKER_NONE || frame<0) return 0;
    unsigned h=dvr_marker_bucket(address);
    for (unsigned i=0;i<DVR_MARKER_PROBES;i++) {
        const DvrMarkerSlot *s=&w->slot[(h+i)&(DVR_MARKER_CAPACITY-1u)];
        if (s->epoch!=w->epoch) return 0;
        if (s->address!=address) continue;
        if (s->token!=token || s->command_generation!=command_generation ||
            s->carrier!=carrier || !dvr_marker_tag_valid(&s->tag) || s->tag.frame!=frame) return 0;
        *out=(DvrMarkerProof){s->epoch,s->command_generation,s->carrier,s->tag};
        return 1;
    }
    return 0;
}

/* Only the registered, owned decoded-blob path may carry its proven CALL
 * scope into a leaf without a native marker. Raw recursive scans and
 * dynamic translation without explicit ownership must resolve separately.
 * The caller proves the exact decoded blob/version and live CALL scope. */
static inline int dvr_marker_decoded_child(const DvrMarkerWindow *w,
        const DvrMarkerProof *parent,long frame,int proven_decoded_blob,DvrMarkerProof *out) {
    DvrMarkerProof p=parent?*parent:(DvrMarkerProof){0};
    *out=(DvrMarkerProof){0};
    if (!w->epoch || w->failed) return -1;
    if (!proven_decoded_blob || p.epoch!=w->epoch || !p.command_generation ||
        p.carrier!=DVR_MARKER_CALL || !dvr_marker_tag_valid(&p.tag) || p.tag.frame!=frame) return 0;
    *out=p;return 1;
}
#endif
