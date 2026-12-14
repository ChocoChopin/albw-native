/* Performance metrics hooks (docs/specs/SPEC-perf-metrics.md 4.3): the main/GL thread's timed scopes and
 * counters. Strong bodies in native/platform/perf.c (#included by platform.c); weak no-op defaults in
 * native/render/render.c, so builds without the platform layer (the Qt frontend, render_shadow_test) link.
 * Off-thread producers (texpack.c, fs.c, os.c) call none of these: they export their own counters. */
#ifndef ALBW_PERF_H
#define ALBW_PERF_H

/* scopes: each nanosecond is charged to the innermost open scope (exclusive self time) */
enum {
    PS_EXEC,           /* render components (gfx.c exec_request, the present_now scan-out loop,      */
    PS_SCANOUT,        /* plat_composite, render_frame_end): inclusive wall time too                  */
    PS_COMPOSITE,
    PS_FRAME_END,
    PS_SHADER,         /* render causes: shader compile / link / binary load (platform.c gl_* helpers) */
    PS_TEX_DECODE,     /* tex_upload's texdecode                                                       */
    PS_TEX_UPLOAD,     /* tex_upload, tex_put_replacement                                              */
    PS_TEXPACK_SYNC,   /* synchronous texpack_load                                                     */
    PS_TEXPACK_DRAIN,  /* tp_drain (self time: its uploads are tex_upload)                             */
    PS_GFX_WAIT,       /* blocked: gfx.c vblank-wait loops                                             */
    PS_SWAP0,          /* blocked: the first window's swap in separate-window mode                     */
    PS_N
};

void albw_perf_scope_begin(int id);
void albw_perf_scope_end(int id);
void albw_perf_shader_note(int binary);   /* a shader program finished: compiled (0) or binary-loaded (1) */
void albw_perf_discontinuity(void);       /* pace_restart: the frame in progress is excluded */
void albw_perf_ss_saved(void);            /* albw_ss_committed: the frame in progress saved a state */
/* Complete native stereo export lineage; no-op outside a traced platform session. */
void albw_perf_dvr_pair(unsigned epoch, unsigned serial, unsigned time_lo, unsigned time_hi,
                        unsigned long long scene, unsigned flags, unsigned cameras, int finish_ok);
void albw_perf_dvr_simulation(unsigned tick,int area,unsigned long long input_qpc,
                             unsigned long long complete_qpc,unsigned long long qpc_hz);
void albw_perf_dvr_sample(unsigned epoch,unsigned serial,unsigned prev_tick,unsigned curr_tick,
                         unsigned alpha_q16,char mode,int area,unsigned pose_time_lo,unsigned pose_time_hi);
/* Snapshot of the actual shown buffers, consumed only after the primary swap.
 * mode: 0 unknown, 1 authored, 2 tracked, 3 independent anchor, 4 unavailable. */
void albw_perf_dvr_desktop(unsigned long long top_serial,unsigned long long bottom_serial,
                           unsigned mode,unsigned pose_epoch,unsigned pose_serial,
                           unsigned long long scene_sequence);

#endif
