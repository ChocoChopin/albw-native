#ifndef DVR_VISUAL_TRACE_H
#define DVR_VISUAL_TRACE_H

/* Explicit, bounded capture window, inclusive guest frames. Host-side
 * implementation caches parsed configuration outside saved guest state. */
int dvr_visual_trace_frame(long frame);
int albw_dvr_shadow_range_legacy(void);

#endif
