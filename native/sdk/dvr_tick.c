/* Actual native Calc+Draw entry, not a display publication counter.
 * Keep this wrapper stateless: its stack is part of the normal game path.
 * The clocks and counters reside in the host-only sdk/gfx.c object. */
#include <stdint.h>
extern void func_00322460__decomp(int *,uint32_t,uint32_t);
extern void albw_gfx_dvr_tick_begin(void);
extern void albw_gfx_dvr_tick_end(void);
void func_00322460(int *self,uint32_t arg,uint32_t flags){
    albw_gfx_dvr_tick_begin();
    func_00322460__decomp(self,arg,flags);
    albw_gfx_dvr_tick_end();
}
