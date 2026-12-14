/* Native 0x70-byte room visibility list entries. The original array is embedded in
 * each 0x5c1c-byte manager buffer; consumers use its +0x88 array pointer.
 * +0x6c reserves the descriptor; +0x4c is a per-submission model pointer,
 * cleared by 00232D34. Never treat the latter as the allocation owner. */
#ifndef ALBW_ROOMVIS_SLOT_H
#define ALBW_ROOMVIS_SLOT_H
#include "../route/route.h"

enum { RV_STRIDE = 0x5c1c, RV_SLOT_SIZE = 0x70, RV_SLOT_CS = 0x50,
       RV_MANAGER_CS = 0xb8cc };

/* Original +0x14 is an allocation capacity, copied from the descriptor
 * count (00566E28: unsigned byte size / 12). Its high bit cannot be set
 * by a valid legacy allocation; only 002335E0 uses this capacity. Mark
 * the new trailer layout there, not in uninitialized native padding. */
#define RV_OWNER_CAP_TAG UINT32_C(0x80000000)

/* The owner is stored in the same model-owned heap allocation as the visibility bytes, after
 * the original byte count. Keep the actual allocation pointer at +0x18,
 * so heap teardown and save-state serialization retain their native form. */
typedef struct { uint32_t model, resource; } RvOwner;

void func_0010C0B8(void *obj);
int func_0010EEE0(void *obj);
void func_004CFA28(int model, int *ranges, int *boxes, float *matrix, float *view);

static inline char *rv_buffer(char *mgr, unsigned eye)
{ return mgr + 0x10 + eye * RV_STRIDE; }

static inline char *rv_slot(char *buf, unsigned i)
{ return RP(buf, 0x88) + i * RV_SLOT_SIZE; }

static inline uint32_t rv_count(char *buf)
{ return RF(buf, 0x80, uint32_t); }

/* The mesh admission and index consumer must select the same buffer. */
static inline char *rv_read_buffer(char *mgr)
{
    if (!mgr) return NULL;
    unsigned sel = RF(mgr, 0xb848, uint8_t);
    if (sel > 1) return NULL;
    char *buf = rv_buffer(mgr, sel);
    return RF(buf, 0x7c, uint8_t) ? buf : rv_buffer(mgr, 1 - sel);
}

static inline int rv_live(char *e)
{ return RF(e, 0x6c, uint8_t) && !RF(e, 0x6d, uint8_t); }

static inline int rv_owner_matches(char *e, uint32_t model)
{
    if (!rv_live(e) || !model || !RF(e, 0x18, uint32_t)) return 0;
    uint32_t cap = RF(e, 0x14, uint32_t);
    if (!(cap & RV_OWNER_CAP_TAG)) return 0;
    uint32_t n = cap & ~RV_OWNER_CAP_TAG;
    if (n != RF(e, 0x10, uint32_t)) return 0;
    RvOwner owner;
    memcpy(&owner, RP(e, 0x18) + n, sizeof owner);
    /* Never dereference an unrecognized incoming model pointer. */
    return owner.model == model &&
           owner.resource == RF(GPTR_TO(char, model), 0x50, uint32_t);
}

/* Render producer already owns model lifetime and front-buffer selection.
 * Read just the cache byte under the entry lock; never return a borrowed
 * pointer, alias entry zero, or acquire the manager lock while rendering. */
static inline int rv_cached_hidden(char *buf, uint32_t model, uint32_t idx, uint32_t shape)
{
    if (!buf || idx >= rv_count(buf) || idx >= RF(buf,0x84,uint32_t) || !RF(buf,0x88,uint32_t)) return 0;
    char *e = rv_slot(buf, idx);
    func_0010C0B8(e + RV_SLOT_CS);
    int hidden = rv_owner_matches(e, model) && shape < RF(e, 0x10, uint32_t) &&
                 RF(RP(e, 0x18), shape, uint8_t) != 0;
    func_0010EEE0(e + RV_SLOT_CS);
    return hidden;
}

/* Requires the entry lock. Only an existing allocation can receive a
 * submission. A retired slot is never revived by the render producer. */
static inline int rv_bind_locked(char *e, uint32_t model, unsigned idx)
{
    if (!rv_owner_matches(e, model)) return 0;
    char *m = GPTR_TO(char, model);
    if (RF(m, 0x13c, uint32_t) != idx) return 0;
    uint32_t previous = RF(e, 0x4c, uint32_t);
    if (previous && previous != model) return 0;
    const char *matrix = RF(m, 0x16b, uint8_t) ? RP(RP(m, 0x24), 0x14) : m + 0x104;
    memcpy(e + 0x1c, matrix, 0x30);
    RF(e, 0x4c, uint32_t) = model;
    return 1;
}

/* Call with the slot lock held, and with the worker's manager lock where
 * applicable. No pre-lock model/descriptor snapshots survive retirement. */
static inline void rv_update_view_locked(char *e,uint32_t model,float *matrix,float *view)
{
    func_004CFA28((int)model, (int *)(e + 8), (int *)e,
                  matrix, view);
    for (int32_t i = 0; i < RF(e, 0x10, int32_t); ++i)
        RF(RP(e, 0x18), i, uint8_t) = RF(RP(e, 0), 12 * i + 8, uint8_t) == 0;
}
static inline void rv_update_locked(char *buf, char *e, uint32_t model)
{
    rv_update_view_locked(e,model,(float *)(e + 0x1c),(float *)buf);
}
#endif
