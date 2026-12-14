/* USA/EU 00232C04: retire both descriptor allocations before the model's
 * heap can disappear. Same manager->slot ordering as 001B7E40. */
#include "roomvis_slot.h"

void func_00232C04(int mgr_word, uint32_t idx)
{
    char *mgr = GPTR_TO(char, mgr_word);
    void *cs = mgr + RV_MANAGER_CS;
    func_0010C0B8(cs);
    for (unsigned b = 0; b < 2; ++b) {
        char *buf = rv_buffer(mgr, b);
        if (idx >= rv_count(buf)) continue;
        char *e = rv_slot(buf, idx);
        func_0010C0B8(e + RV_SLOT_CS);
        if (RF(e, 0x6c, uint8_t)) {
            RF(e, 0x6d, uint8_t) = 1;
            RF(e, 0x6c, uint8_t) = 0;
            RF(e, 0x4c, uint32_t) = 0;
            RF(e, 0x14, uint32_t) &= ~RV_OWNER_CAP_TAG;
        }
        func_0010EEE0(e + RV_SLOT_CS);
    }
    func_0010EEE0(cs);
}
