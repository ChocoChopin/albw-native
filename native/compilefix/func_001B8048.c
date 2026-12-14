/* USA/EU 001B8048: bind the per-frame model/matrix only to an allocated
 * slot; original stores +4c/+6c unconditionally and aliases index zero
 * for out-of-range input. Matrix selection follows matched f_001B8048. */
#include "roomvis_slot.h"

void func_001B8048(char *buf, uint32_t model, uint32_t idx)
{
    if (idx >= rv_count(buf)) return;
    char *e = rv_slot(buf, idx);
    func_0010C0B8(e + RV_SLOT_CS);
    rv_bind_locked(e, model, idx);
    func_0010EEE0(e + RV_SLOT_CS);
}
