/* USA/EU 001B7F54: initialize a registered model's native mesh ranges.
 * Original ARM constructs six 16-byte planes at sp+0x18 and clears the
 * two packet flags at sp+0x78/79. Preserve that packet and the original
 * range traversal, with the same slot ownership/lifetime as 001B7E40. */
#include "roomvis_slot.h"

extern unsigned char *DAT_001b8044;
void *func_00100118(void *arr, void *ctor, uint32_t size, uint32_t n);
void func_005688C0(int mesh, int *ranges, int *boxes, float *view);

void func_001B7F54(char *buf, uint32_t idx)
{
    if (idx >= rv_count(buf)) return;
    char *e = rv_slot(buf, idx);
    func_0010C0B8(e + RV_SLOT_CS);
    uint32_t model = RF(e, 0x4c, uint32_t);
    if (rv_owner_matches(e, model) && RF(GPTR_TO(char, model), 0x13c, uint32_t) == idx) {
        _Alignas(8) unsigned char packet[0x80] = {0};
        unsigned char *planes = func_00100118(packet + 0x18, DAT_001b8044, 0x10, 6);
        planes[0x60] = planes[0x61] = 0;
        char *res = RP(RP(GPTR_TO(char, model), 0x50), 8);
        for (uint32_t i = 0; i < RF(res, 0x44, uint32_t); ++i)
            func_005688C0((int)GPTR_OF(RP(res, 0x40) + i * 0x38),
                          (int *)(RP(e, 0) + i * 12), (int *)(RP(e, 8) + i * 8),
                          (float *)packet);
    }
    func_0010EEE0(e + RV_SLOT_CS);
}
