/* Consume a model-owned visibility slot without borrowing its range storage.
 * The render producer owns the model and front-buffer selection; take only
 * the entry lock, in the same order as rv_cached_hidden. */
#ifndef DVR_ROOMVIS_SNAPSHOT_H
#define DVR_ROOMVIS_SNAPSHOT_H
#include "../compilefix/roomvis_slot.h"

typedef struct { uint32_t index, count; } DvrRoomvisRange;
typedef struct { unsigned count; DvrRoomvisRange ranges[UINT8_MAX]; } DvrRoomvisSnapshot;

static inline int dvr_roomvis_snapshot(uint32_t manager, uint32_t model,
                                      uint32_t mesh, uint32_t shape,
                                      DvrRoomvisSnapshot *out)
{
    out->count = 0;
    if (!manager || !model || !mesh) return 0;
    char *mgr = GPTR_TO(char, manager), *m = GPTR_TO(char, model);
    unsigned sel = RF(mgr, 0xb848, uint8_t);
    if (sel > 1) return 0;
    char *buf = rv_buffer(mgr, sel);
    if (!RF(buf, 0x7c, uint8_t)) buf = rv_buffer(mgr, 1 - sel);
    unsigned idx = RF(m, 0x13c, uint32_t);
    if (idx >= rv_count(buf) || idx >= RF(buf, 0x84, uint32_t) ||
        !RF(buf, 0x88, uint32_t)) return 0;
    char *e = rv_slot(buf, idx);
    func_0010C0B8(e + RV_SLOT_CS);
    int ok = 0;
    if (idx >= rv_count(buf) || !rv_owner_matches(e, model) ||
        RF(m, 0x13c, uint32_t) != idx) goto done;
    uint32_t handle = RF(m, 0x50, uint32_t);
    if (!handle) goto done;
    uint32_t res = RF(GPTR_TO(char, handle), 8, uint32_t);
    if (!res || RF(GPTR_TO(char, mesh), 0x2c, uint32_t) != res) goto done;
    char *r = GPTR_TO(char, res);
    uint32_t first = RF(r, 0x40, uint32_t), meshes = RF(r, 0x44, uint32_t);
    if (!first || shape >= meshes || mesh < first || (mesh-first)%0x38 ||
        (mesh-first)/0x38 != shape || shape >= RF(e, 4, uint32_t) ||
        shape >= RF(e, 0x10, uint32_t) || !RF(e, 0, uint32_t)) goto done;
    char *list = RP(e, 0) + 12 * shape;
    uint32_t base = RF(list, 0, uint32_t), cap = RF(list, 4, uint32_t);
    unsigned n = RF(list, 8, uint8_t);
    if (cap > UINT8_MAX || n > cap || (n && (!base || base > UINT32_MAX - 8u*n))) goto done;
    if (n) memcpy(out->ranges, GPTR_TO(void, base), n * sizeof out->ranges[0]);
    out->count = n;
    ok = 1; /* valid empty is distinct from rejected ownership/descriptor */
done:
    func_0010EEE0(e + RV_SLOT_CS);
    return ok;
}
#endif
