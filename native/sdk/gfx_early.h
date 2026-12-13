/* Render-then-present at 60 Hz (docs/specs/SPEC-frame-interpolation.md section 4): the host-side
 * helpers of the func_0032259C wrapper (sdk/render_early.c). Defined in sdk/gfx.c, which owns the
 * command-list state (G.bound) and whose statics are host-side (tools/gen_ssmap.py excludes
 * sdk/gfx.o from save states): render_early.c itself keeps no state, since it is saved. */
#ifndef ALBW_SDK_GFX_EARLY_H
#define ALBW_SDK_GFX_EARLY_H

#include <stdint.h>

/* ALBW_RENDER_EARLY: 1 (default) runs the frame's command list before the vblank wait; "0" keeps
 * the original order (run after the wait) for A/B comparison. Read once. */
int albw_gfx_render_early_enabled(void);

/* 1 when the bound command list still has requests that have not run (req_run < req_used) */
int albw_gfx_bound_has_pending(void);

/* Execute the bound frame list, optionally capturing its resolved render graph. */
void albw_gfx_run_early_submission(uint32_t top_dbuf_id, uint32_t right_dbuf_id, uint32_t bottom_dbuf_id);

/* transfer serial of display buffer `dbuf_id` (0 if unknown or never written) */
uint64_t albw_gfx_dbuf_serial(uint32_t dbuf_id);

/* the wrapper ran the bound list and swapped the display buffers top_dbuf_id / bot_dbuf_id
 * (0: the bottom screen was not swapped this tick, the 30 Hz gate). Bookkeeping only; with
 * ALBW_RENDER_EARLY_STATS=1 it reports the submission cadence on stderr. */
void albw_gfx_mark_early_submission(uint32_t top_dbuf_id, uint32_t bot_dbuf_id);

#endif
