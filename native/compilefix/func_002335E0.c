/* USA/EU 002335E0: allocate the same visibility slot in both buffers.
 * Retail independently searches each pool and overwrites the last live entry
 * on exhaustion. Full-course terrain makes that assumption unsafe: both
 * buffers must reserve one common index before the model receives it.
 * Keep the original descriptor allocator, heap selection and 0x70 layout. */
#include "roomvis_slot.h"
#include <stdio.h>

extern uint32_t data_00715210[];
void *func_0010983C(void *mgr, void *heap);
void *func_0010CEE0(uint32_t size, void *heap, int32_t align);
void func_00522FA4(int resource, uint32_t *boxes, uint32_t *ranges,
                  void *heap1, void *heap2);

uint32_t func_002335E0(int mgr_word, uint32_t model, void *heap0, void *heap1)
{
    char *mgr = GPTR_TO(char, mgr_word);
    char *buf[2] = {rv_buffer(mgr, 0), rv_buffer(mgr, 1)};
    void *heaps[2] = {heap0, heap1};
    void *cs = mgr + RV_MANAGER_CS;
    void *heap_mgr = GPTR_TO(void, data_00715210[0]);
    void *previous_heap = (void *)(uintptr_t)1;
    uint32_t result = UINT32_MAX;

    if (heap0) previous_heap = func_0010983C(heap_mgr, heap0);
    func_0010C0B8(cs);
    uint32_t cap[2] = {RF(buf[0], 0x84, uint32_t), RF(buf[1], 0x84, uint32_t)};
    uint32_t count[2] = {rv_count(buf[0]), rv_count(buf[1])};
    uint32_t limit = cap[0] < cap[1] ? cap[0] : cap[1];
    for (uint32_t i = 0; i < limit; ++i) {
        char *e[2] = {rv_slot(buf[0], i), rv_slot(buf[1], i)};
        /* The fixed arrays have all their per-entry locks constructed at
         * manager initialization, including entries beyond the high water. */
        func_0010C0B8(e[0] + RV_SLOT_CS);
        func_0010C0B8(e[1] + RV_SLOT_CS);
        if (RF(e[0], 0x6c, uint8_t) || RF(e[1], 0x6c, uint8_t)) {
            func_0010EEE0(e[1] + RV_SLOT_CS);
            func_0010EEE0(e[0] + RV_SLOT_CS);
            continue;
        }
        int ok = 1;
        for (unsigned b = 0; b < 2; ++b) {
            /* Retired data belongs to the former model's heap. Do not
             * inspect it or preserve an allocation pointer across reuse. */
            memset(e[b], 0, 0x1c);
            RF(e[b], 0x4c, uint32_t) = 0;
            RF(e[b], 0x6d, uint8_t) = 1;
            RvOwner owner = {model, RF(GPTR_TO(char, model), 0x50, uint32_t)};
            func_00522FA4((int)owner.resource,
                          (uint32_t *)(e[b] + 8), (uint32_t *)e[b], heaps[b], heaps[b]);
            uint32_t n = RF(e[b], 4, uint32_t);
            if (n >= RV_OWNER_CAP_TAG) { ok = 0; break; }
            char *visibility = func_0010CEE0(n + sizeof owner, heaps[b], 4);
            if (!visibility) { ok = 0; break; }
            RF(e[b], 0x10, uint32_t) = n;
            RF(e[b], 0x14, uint32_t) = n | RV_OWNER_CAP_TAG;
            RSETP(e[b], 0x18, visibility);
            if (n) memset(visibility, 0, n);
            memcpy(visibility + n, &owner, sizeof owner);
        }
        if (ok) {
            for (unsigned b = 0; b < 2; ++b) {
                if (i >= count[b]) RF(buf[b], 0x80, uint32_t) = i + 1;
                RF(e[b], 0x4c, uint32_t) = model;
                RF(e[b], 0x6d, uint8_t) = 0;
                RF(e[b], 0x6c, uint8_t) = 1;
            }
            result = i;
        } else {
            /* Descriptor allocations live in the caller's model heap. No
             * failed pair may become visible or leave dangling reservations. */
            for (unsigned b = 0; b < 2; ++b) {
                memset(e[b], 0, 0x1c);
                RF(e[b], 0x4c, uint32_t) = 0;
                RF(e[b], 0x6d, uint8_t) = 1;
            }
        }
        func_0010EEE0(e[1] + RV_SLOT_CS);
        func_0010EEE0(e[0] + RV_SLOT_CS);
        break;
    }
    func_0010EEE0(cs);
    if (previous_heap != (void *)(uintptr_t)1) func_0010983C(heap_mgr, previous_heap);
    /* 004CE0BC already handles -1 by leaving the native list-draw bit
     * clear, selecting its ordinary non-list path. Never alias live slots. */
    if (result == UINT32_MAX)
        fprintf(stderr, "DVR_ROOMVIS_ADMISSION: model=%08x count=%u/%u cap=%u/%u unavailable\n",
                model, count[0], count[1], cap[0], cap[1]);
    return result;
}
