/* USA/EU 001B7D64: synchronous per-slot update. Original ARM binds the
 * model before acquiring the slot lock. Keep binding and traversal under
 * that lock, so a retired descriptor cannot be revived by a submission. */
#include "roomvis_slot.h"

void func_001B7D64(char *buf, int model, uint32_t idx)
{
    if (idx >= rv_count(buf)) return;
    char *e = rv_slot(buf, idx);
    func_0010C0B8(e + RV_SLOT_CS);
    if (rv_bind_locked(e, (uint32_t)model, idx))
        rv_update_locked(buf, e, (uint32_t)model);
    func_0010EEE0(e + RV_SLOT_CS);
}
