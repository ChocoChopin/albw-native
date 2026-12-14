/* USA/EU 001B7E40: asynchronous update of the back buffer. Original ARM
 * checked +6c/+4c/+6d before acquiring manager and entry locks; retirement
 * and descriptor reuse could occur between check and traversal. */
#include "roomvis_slot.h"

void func_001B7E40(float *view, int manager_cs)
{
    char *buf = (char *)view;
    void *cs = GPTR_TO(void, manager_cs);
    for (uint32_t i = 0;; ++i) {
        if (cs) func_0010C0B8(cs);
        if (i >= rv_count(buf)) {
            if (cs) func_0010EEE0(cs);
            break;
        }
        char *e = rv_slot(buf, i);
        func_0010C0B8(e + RV_SLOT_CS);
        uint32_t model = RF(e, 0x4c, uint32_t);
        if (rv_owner_matches(e, model) && RF(GPTR_TO(char, model), 0x13c, uint32_t) == i)
            rv_update_locked(buf, e, model);
        /* Preserve the original manager->entry acquisition and manager
         * then entry release sequence. */
        if (cs) func_0010EEE0(cs);
        func_0010EEE0(e + RV_SLOT_CS);
    }
    RF(buf, 0x7d, uint8_t) = 0;
    RF(buf, 0x7c, uint8_t) = 1;
}
