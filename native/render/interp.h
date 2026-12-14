/* Frame interpolation, Phase 0 (docs/specs/SPEC-frame-interpolation.md §5, §8.2): resolved capture of a
 * canonical submission, a complete replay sandbox and lock-free invalidation.
 *
 * Capture. Between interp_submission_begin() and interp_submission_seal() (GL thread) the renderer
 * (render.c, render/h3d.c) reports what it executes:
 *   - every leaf ROp it runs (render_exec_op, including the decoded / live-translated ops ext_call()
 *     of render/h3d.c emits), packed by op_len() into a grow-only byte arena (provenance for Phase 1);
 *   - the logical entry state of the submission (targets, viewport / scissor, fragment state, texture
 *     units, combiner, program / variant, vertex-shader registers, fog, fragment lighting);
 *   - every draw as a NORMALIZED RESOLVED PACKET (InterpDraw): after the 0x80 index-address repair and
 *     the vmin / vmax scan, with the resolved attribute layout and constants, the effective index type /
 *     count / base vertex, the compiled Program, the resolved texture objects and sampler state, and
 *     byte offsets into vertex / index staging that is uploaded ONCE, at seal, into a frame-owned GL
 *     VBO / IBO (replay draws through a replay-owned VAO and never re-enters the stream uploads of draw_setup);
 *   - every render-target write (draws, fills, render_transfer, render_block_copy) as a node of a
 *     VERSIONED pass dependency graph: (surface, version) reads and writes with load / clear semantics.
 *
 * The capture never changes what the canonical frame renders: a seed snapshot taken in the middle of it puts the
 * physical GL state (every unit's bindings, framebuffers, VAO, program, masks, scissor, fixed-function state) and the
 * renderer's shadows back exactly. Canonical always operates on the same GL objects with and without a capture: a
 * texture is uploaded / replaced in its own object (never copied or replaced by a capture-side one). A GL error while
 * a capture window is open (render_cap_entry .. render_cap_end) fails it (INTERP_FB_GL_ERROR) whoever drains it:
 * every glGetError of the port goes through gl_err_take / gl_err_drain (platform/gl.h, grep-enforced by
 * tools/run_host_tests.sh), which record any error into a sticky per-window flag, and the seal drains what is still
 * pending. Errors pending at begin are not discarded (taken inside the window: the capture fails, conservatively);
 * a non-error failure signal (glUnmapBuffer GL_FALSE) is recorded the same way (gl_fault_note).
 *
 * Seal computes the exact dependency closure of the selected top-screen output (the last transfer or
 * copy into the top display buffer): nodes outside it (bottom-screen passes, unused captures) are
 * pruned; a needed attachment version from BEFORE the capture must have been seeded (a GPU snapshot
 * taken at its first touch) or the frame is ineligible and the caller shows the canonical frame.
 *
 * Replay (interp_replay_frame, GL thread). Runs the kept nodes into REPLAY TWINS of every attachment
 * (explicit and inherited R.cur_c / R.cur_d alike: live game colour / depth-stencil surfaces are never
 * bound writable), with dedicated fog / fragment-lighting LUT textures (R.replay_fog_tex,
 * S.replay_tex), into R.replay_disp[0] and a dedicated replay_screen[0] presentation target: the
 * canonical display images, screens and shared LUT textures stay untouched. Strictly no upload or
 * validation of canonical resources while R.replaying; a missing or invalidated resource aborts the
 * WHOLE frame (never a single dropped draw). Replay never writes state of an object canonical also uses: sampler state
 * goes into replay-owned sampler objects (glBindSampler on units 0-3, unbound again at the end), texture-only state
 * (BASE / MAX_LEVEL) is only read. render_replay_end() restores the exact logical state and the physical GL state
 * render_replay_begin() saved (what canonical commands inherit without re-applying it: a cube draw's 2D binding, an
 * enabled cube unit without a texture, sampler bindings, masks), and invalidates every GL shadow cache; R.vbo_off /
 * R.ibo_off, R.st, deferred fills and trace accumulators are never touched by replay.
 *
 * Invalidation is lock-free: loaders and background hooks only bump atomic generations
 * (interp_notify_inval / interp_notify_cfg_change). They never take the render lock, never enter replay
 * and never delete GL objects. A texture a retained (or building) frame samples that canonical re-uploads / replaces
 * (tex_upload / tp_drain, always in its own object) makes that frame ineligible first (interp_texture_mutated,
 * INTERP_FB_TEX_MUTATED). The retirement queue only ever holds replay-owned objects (twins, replay FBOs / buffers),
 * deleted on the GL thread when unreferenced and past the fence of the last replay that could have used them; canonical
 * deletions (display images) go through render.c's own queue at render_frame_end. Only mutations a retained frame
 * cannot be insulated from bump the invalidation generation: ordinary in-submission DMAs / texture
 * writes do not (texture writes mark the frames sampling them, vertex / index / LUT bytes are captured immutably), an H3D forget /
 * blob change only when it really overlapped / changed an entry, a fog key only when its bytes changed.
 * A producer bumps INSIDE its own mutex, before publishing the mutation (release before unlock), and
 * replay re-checks both generations after the scan-out: a reader can never observe new data under an
 * old generation and still publish.
 *
 * Phase 0 replays alpha == 1.0 only (exact identity, the sandbox-leak gate); Phase 1 adds the
 * submission-scoped interpolation, Phase 2 the display scheduling (gfx.c / plat_end_frame integration).
 * Host side: /native/render/ is outside save states (tools/gen_ssmap.py). */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "render.h"
#include "dvr_temporal.h"

/* ------------------------------------------------------------------ status */

typedef enum {
    INTERP_FB_NONE = 0,         /* replayed */
    INTERP_FB_DISABLED,         /* interpolation off (ALBW_INTERP=1 / interp_set_enabled) */
    INTERP_FB_NO_FRAME,         /* no sealed frame */
    INTERP_FB_ALPHA,            /* alpha other than 1.0 (Phase 0 replays the identity only) */
    INTERP_FB_CFG_GEN,          /* render configuration changed since the capture (scale, widescreen, display, state load) */
    INTERP_FB_INVAL_GEN,        /* loader / memory invalidation since the capture began */
    INTERP_FB_NO_OUTPUT,        /* no transfer / copy into the top display buffer */
    INTERP_FB_UNCAPTURED_DEP,   /* the top output needs an attachment version from before the capture (not seeded) */
    INTERP_FB_UNCAPTURED_DRAW,  /* a draw the capture could not resolve (debug probes, extension draw without layout) */
    INTERP_FB_OVERFLOW,         /* capture arena / staging limit */
    INTERP_FB_MISSING_RESOURCE, /* a retained program / texture / twin is gone, or replay tried to upload / validate */
    INTERP_FB_REENTRANT,        /* replay requested while capturing or replaying */
    INTERP_FB_NO_GL,            /* renderer not ready */
    INTERP_FB_GL_ERROR,         /* a GL error (or other GL failure signal) inside the captured submission */
    INTERP_FB_TEX_MUTATED,      /* the canonical renderer changed (in place) a texture object the frame samples */
    INTERP_FB_COUNT
} InterpFallback;

typedef enum { INTERP_CANONICAL = 0, INTERP_REPLAYED = 1 } InterpStatus;

const char *interp_fallback_name(InterpFallback why);

/* ------------------------------------------------------------------ lifecycle (GL thread) */

/* ALBW_INTERP=1 at first use; off by default (then every hook is one predictable branch) */
void interp_set_enabled(int on);
int interp_enabled(void);

/* open a canonical submission (a complete frame of the proven frame producer; keepalive presents and
 * utility kicks are not submissions). An unsealed previous one is aborted. */
void interp_submission_begin(uint32_t submission_id);
/* close it: `top_display` = the top screen's display buffer (nngx DisplaybufferStorage address) it was
 * transferred into. Computes the closure, uploads the staging (a failed upload makes the frame
 * ineligible: INTERP_FB_MISSING_RESOURCE), rotates prev / curr. Returns 1 if the sealed frame is
 * eligible for replay. */
int interp_submission_seal(uintptr_t top_display);
/* Native stereo: both distinct display buffers must be in the same closure. */
int interp_submission_seal_pair(uintptr_t left_display, uintptr_t right_display);
void interp_submission_abort(void);

/* Replay the current frame at `alpha` into the sandbox and scan its top screen out into
 * replay_screen[0] (out_w x out_h; 0: no scan-out). INTERP_CANONICAL: show the canonical frame
 * (`why`). Phase 0: alpha == 1.0f only. Both generations are checked again after the scan-out (a
 * bump while the replay ran discards its output); a fence after the replay's commands covers every
 * object it sampled (deferred retirement). */
InterpStatus interp_replay_frame(float alpha, int out_w, int out_h, InterpFallback *why);
/* replay_screen[0]'s texture after INTERP_REPLAYED (0 after a fallback) */
unsigned interp_replay_output_tex(void);
/* Identity-only stereo diagnostic. On failure both output names are zero. */
int interp_replay_native_pair(unsigned tex[2], InterpFallback *why);
/* Sparse translation-only two-endpoint proof, never presented live. */
typedef struct {
    uint32_t tagged, matched, moving, unmatched, rejected;
    uint32_t previous, current;
    float max_offset;
    uint64_t candidate_visits,compare_requested,compare_actual,match_ns,replay_ns;
    uint64_t index_proven,vertex_proven,index_compared,index_scanned;
    uint32_t moving_eye[2];
    uint32_t rigid_ok,rigid_moving,rigid_rejected,shared_moving,unproven_command;
    uint32_t explicit_matched,explicit_ambiguous,explicit_missing,explicit_invalid;
} InterpTemporalReport;
extern int interp_temporal_probe_frame;
void interp_temporal_set_probe(int pair);
void interp_temporal_record_begin(const DvrTemporalTag *tag);
void interp_temporal_record_end(void);
/* Native model registry ownership events, not visibility observations. */
void interp_model_register(uint32_t node,uint32_t owner);
void interp_model_retire(uint32_t node);
uint64_t interp_model_lifetime(uint32_t node,uint32_t owner);
void interp_model_reset(void);
/* Caller owns the renderer lock. A sidecar tags existing markers, with no
   command-buffer expansion or pose floats in the native op pool. */
void interp_temporal_record_marker(uintptr_t address,uint32_t token);
void interp_temporal_capture_begin(long platform_frame,int32_t area);
int interp_temporal_capturing(void);
DvrTemporalTag interp_temporal_marker_enter(uintptr_t address,uint32_t token);
void interp_temporal_marker_leave(DvrTemporalTag saved);
int interp_replay_temporal_pair(float alpha,unsigned tex[2],InterpTemporalReport *report,InterpFallback *why);
/* Diagnostic split: replays a proven terminal top-screen layout pass to
   a transparent premultiplied raw-orientation texture, and the remaining
   scene to the usual upright output. Both are valid only on success.
   Never changes canonical draw state or publishes a partial split. */
int interp_replay_dvr_hud(int out_w, int out_h, unsigned *hud, InterpFallback *why);
typedef struct {
    float view[12], projection[16]; /* native row-major shader matrices */
    int raw_w, raw_h;
    uint32_t draws;
} InterpDvrCamera;
typedef struct {
    unsigned world_tex, hud_tex;
    int world_w, world_h, hud_w, hud_h;
    uint32_t h3d_draws, hud_draws;
} InterpDvrOutput;
int interp_dvr_source_camera(InterpDvrCamera *);
int interp_replay_dvr_view(const float raw_world_to_gl_clip[16], int out_w, int out_h,
                          InterpDvrOutput *, InterpFallback *);
/* Sparse test-only pixel capture, never part of live presentation. */
int render_dvr_dump_rgba(unsigned tex, int w, int h, const char *path);

/* GL thread, once per host frame (render_frame_end): fence polling, deferred retirement,
 * ALBW_INTERP_PERF report */
void interp_frame_maintenance(void);
/* GL thread: drop every captured frame (their retained resources go to the retirement queue) */
void interp_reset(void);

/* Diagnostic classification of the actual top-output dependency closure.
 * Counts are for the pinned current frame, not for all commands in the game. */
typedef struct {
    uint32_t world, layout, other, direct_world, direct_layout, direct_other;
    uint32_t top_width, top_height;
} InterpDvrClasses;
int interp_dvr_classes(InterpDvrClasses *);
/* ------------------------------------------------------------------ invalidation (any thread, lock-free) */

/* loader / memory invalidation: h3d_forget_range, h3d_register_file_body (through h3d_forget_range and
 * h3d_blob_set), h3d_blob_set / _drop / _set_texaddr, render_mem_written, render_display_unregister,
 * fog / fragment-lighting LUT registration. One sequentially consistent atomic add, made inside the producer's own
 * critical section (before the mutation is released to readers); never locks, never touches GL. */
void interp_notify_inval(void);
/* render configuration: resize / scale / widescreen / zoom / state load / pause / display change */
void interp_notify_cfg_change(void);
uint32_t interp_inval_gen(void);   /* acquire loads */
uint32_t interp_cfg_gen(void);     /* "render_cfg_gen" of the spec */

/* ------------------------------------------------------------------ retained GL resources (GL thread) */

/* 1 when a building or retained frame references GL texture `tex` */
int interp_active_texture_referenced(unsigned tex);
/* the renderer is about to change canonical texture `tex`'s storage in place (tex_upload, tp_drain): every frame that
 * samples it becomes ineligible (INTERP_FB_TEX_MUTATED). Canonical texture objects are never replaced or retired on
 * behalf of a frame: the canonical renderer runs on exactly the same GL objects with and without capture. */
void interp_texture_mutated(unsigned tex);
/* Deferred deletion (any thread: a short mutex-protected append, no GL call, never blocks on the GPU).
 * Each entry waits for a point on a fence timeline: the first fence created after its retirement
 * (covering every command issued before it), raised to the fence after each replay while a retained
 * frame still names it (the last replay that could have sampled it). The GL thread deletes it once
 * it is unreferenced and that fence signalled. Without glFenceSync on a live context a fence point
 * completes after INTERP_NULL_FENCE_GRACE maintenance calls (never instantly); with no current GL
 * context (shutdown) at once. */
#define INTERP_NULL_FENCE_GRACE 3
void interp_retire_texture(unsigned tex);
void interp_retire_buffer(unsigned buf);
void interp_retire_vao(unsigned vao);
void interp_retire_fbo(unsigned fbo);
size_t interp_retire_pending(void);

/* ------------------------------------------------------------------ telemetry (ALBW_INTERP_PERF=1) */

/* percentile series (a bounded ring of the last INTERP_PERF_RING samples each) */
enum {
    INTERP_PCT_SUBMIT = 0,     /* CPU begin .. seal */
    INTERP_PCT_SEAL,           /* CPU closure + staging upload */
    INTERP_PCT_REPLAY,         /* CPU interp_replay_frame */
    INTERP_PCT_GPU,            /* GL_TIME_ELAPSED of a replay */
    INTERP_PCT_PRESENT,        /* Phase 2: presentation delta (interp_perf_note_present) */
    INTERP_PCT_GUEST_DELAY,    /* Phase 2: guest-tick delay of a presented frame */
    INTERP_PCT_COUNT
};
#define INTERP_PERF_RING 512

typedef struct {
    uint64_t submissions, sealed, eligible, aborted;
    uint64_t replays, replayed, fallbacks;
    uint64_t fallback[INTERP_FB_COUNT];   /* by reason (ineligible seals count under their reason too) */
    uint64_t submit_ns, submit_ns_max;    /* CPU: begin .. seal (canonical execution + capture) */
    uint64_t seal_ns, seal_ns_max;        /* CPU: closure + staging upload */
    uint64_t replay_ns, replay_ns_max;    /* CPU: interp_replay_frame */
    uint64_t gpu_ns, gpu_samples;         /* GL_TIME_ELAPSED of replays (where available) */
    uint64_t draws_captured, draws_replayed, nodes_kept, nodes_pruned;
    uint64_t arena_bytes_max, vtx_bytes_max, idx_bytes_max;
    uint64_t seeds_taken, tex_retired, tex_deleted, retire_deferred;
    uint64_t fences, null_fence_grace;    /* fence points made / completed by the no-sync grace counter */
    /* percentiles (ns) of the INTERP_PCT_* series, filled by interp_perf_get */
    uint64_t pct_samples[INTERP_PCT_COUNT];
    uint64_t p50[INTERP_PCT_COUNT], p95[INTERP_PCT_COUNT], p99[INTERP_PCT_COUNT];
    /* Phase 2 presentation slots (interp_perf_note_present; zero until Phase 2 reports) */
    uint64_t presents, missed_slots;
    uint64_t queue_depth, queue_depth_max;
} InterpPerf;
int interp_perf_enabled(void);
void interp_perf_get(InterpPerf *out);
void interp_perf_reset(void);
void interp_perf_report(FILE *f);
/* Phase 2 (display scheduling): one presented host frame - its delta to the previous presentation,
 * the queue depth after it, display slots it missed and the delay of its guest tick */
void interp_perf_note_present(uint64_t present_delta_ns, uint32_t queue_depth, uint32_t missed_slots,
                              uint64_t guest_tick_delay_ns);

/* ------------------------------------------------------------------ test hooks (interp_sandbox_test) */

typedef struct {
    int valid, sealed, eligible;
    InterpFallback why;
    uint32_t submission_id, cfg_gen, inval_gen;
    uint32_t nodes, kept, draws, kept_draws, surfaces, seeds_needed, texrefs, ops;
    uint32_t ext_draws, kept_ext_draws;   /* extension (render/h3d.c) draws captured / in the closure */
    uint32_t replayed_ext_draws;          /* extension draws the last replay of this frame drew (0 after a fallback) */
    size_t arena_bytes, vtx_bytes, idx_bytes;
    uint64_t range_requests,range_hits,range_reused,range_copied,raw_bytes_omitted;
    uint64_t capture_ns,closure_ns,upload_ns;
} InterpFrameInfo;
/* which: 0 current, 1 previous, 2 building */
int interp_debug_frame_info(int which, InterpFrameInfo *out);
/* seed version-0 attachments at their first touch (default on) */
void interp_debug_set_seeding(int on);
#ifdef ALBW_TEST_HOOKS   /* host tests only (native/render/test/build.sh, tools/run_host_tests.sh): never in the game */
/* called before each kept node during replay (index in capture order) */
void interp_debug_set_node_hook(void (*fn)(int node));
/* Retained draw counts by exact output dependency mask (left=1,right=2). */
int interp_debug_draw_eyes(uint32_t counts[4]);
/* called after the scan-out and the replay's fence, right before the final generation check */
void interp_debug_set_post_hook(void (*fn)(void));
/* called right after every interp_notify_cfg_change bump, on the bumping thread */
void interp_debug_set_cfg_hook(void (*fn)(void));
/* 0: behave as if glFenceSync were unavailable (the INTERP_NULL_FENCE_GRACE path) */
void interp_debug_set_fences(int on);
/* 1: the render lock was free (taken and released), 0: another thread holds it (render.c) */
int render_debug_trylock(void);
/* ALBW_RENDER_DUMP's frame range (-1: off), set after init (render.c) */
void render_debug_set_dump(long first, long last);
#endif

/* ================================================================== renderer <-> interp contract
 * Everything below runs on the GL thread under the render lock. */

/* identity of a canonical render target as the capture saw it */
typedef struct {
    uintptr_t key;           /* canonical Surface * (identity only, never dereferenced by interp.c) */
    uintptr_t addr;
    int32_t w, h, ph, fmt, scale;
    uint8_t depth, display;  /* display: a Display image (transfer / copy destination) */
    uint8_t pad[2];
} InterpSurfDesc;

enum { INTERP_TOUCH_READ = 1, INTERP_TOUCH_LOAD, INTERP_TOUCH_FULL };
/* dependency-graph node kinds (a transfer's post-transfer clear of its source is its own CLEAR node,
 * separate from the BLIT, so needing the cleared source never pulls in the blit and its target) */
enum { INTERP_NODE_DRAW = 1, INTERP_NODE_FILL, INTERP_NODE_BLIT, INTERP_NODE_CLEAR };
enum { INTERP_BLK_STATE = 0, INTERP_BLK_VSF, INTERP_BLK_FL, INTERP_BLK_COUNT };
enum { INTERP_UNIT_NONE = 0, INTERP_UNIT_TEX2D, INTERP_UNIT_CUBE, INTERP_UNIT_RTT };
enum { INTERP_DRAW_ARRAYS = 1, INTERP_DRAW_INDEXED, INTERP_DRAW_EXT };
enum { INTERP_BLIT_TRANSFER = 1, INTERP_BLIT_COPY };

/* CUBE: unit i's 2D binding, which bind_unit leaves as it was (the cube map goes to unit 3). KEEP (unknown) is
   never captured: a binding that cannot be identified makes the frame ineligible (render.c rcap_cube_pair) */
enum { INTERP_PAIR_KEEP = 0, INTERP_PAIR_ZERO, INTERP_PAIR_TEX, INTERP_PAIR_RTT };

typedef struct {
    uint8_t mode;            /* INTERP_UNIT_*; CUBE binds unit 3 and keeps unit i's 2D binding */
    uint8_t pair;            /* CUBE: INTERP_PAIR_* - unit i's 2D binding as the canonical draw had it (also one
                                inherited from before the submission, identified explicitly) */
    uint8_t pad[2];
    int32_t surf;            /* RTT: graph surface (exact-base bind_unit match) */
    uint32_t tex;            /* TEX2D / CUBE: the GL texture object (retained version) */
    int32_t eff, minl;       /* TEX2D / CUBE: levels sampled (MAX_LEVEL = eff - 1), MIN_LOD */
    uint32_t pair_tex;       /* CUBE, PAIR_TEX: unit i's 2D texture object (retained) */
    int32_t pair_surf;       /* CUBE, PAIR_RTT: graph surface bound on unit i (a node read: its twin at that version) */
    RTexUnit u;              /* the unit as the draw saw it (wrap / filter / border / LOD bias) */
} InterpUnit;

typedef struct {
    uint8_t enabled, count, type, buf;   /* buf: input only (render_cap_ext_draw: source buffer) */
    uint32_t stride;
    uint32_t offset;                     /* byte offset in the frame VBO (input: in its buffer) */
    float k[4];                          /* constant value when !enabled */
} InterpAttr;

/* the aspects a draw really writes / reads (colour mask, depth / stencil writes and tests as the GL state
 * applies them): an attachment it only tests against is a READ of its version, never a new one */
enum { INTERP_RW_C_WRITE = 1, INTERP_RW_D_WRITE = 2, INTERP_RW_D_READ = 4 };

typedef struct {
    uint32_t kind;                       /* INTERP_DRAW_* */
    int32_t surf_c, surf_d;              /* graph surfaces of the bound attachments (-1 none) */
    uint32_t blk[INTERP_BLK_COUNT];      /* arena offsets of the deduplicated state blocks (0 none) */
    uintptr_t prog;                      /* render.c Program * (resolved / specialised) */
    uint32_t prog_name;                  /* its GL program at capture (validated, never rebuilt) */
    uint8_t prim, index_type, behind, rw;    /* index_type 0 none, 1 u8, 2 u16; rw: INTERP_RW_* */
    float behind_units;                  /* render_draw_behind */
    uint32_t count;
    int32_t basevertex;
    uint32_t ioff;                       /* byte offset in the frame IBO */
    uint32_t instance_count, instance_offset; /* native DVR instancing, frame VBO */
    uint64_t vertex_generation,index_generation;
    uint32_t index_min,index_max;
    uint32_t attr_source[RENDER_MAX_ATTRIBS],attr_extent[RENDER_MAX_ATTRIBS];
    uint8_t shadow_receiver;             /* actual scoped native shadow correction */
    DvrTemporalTag temporal;             /* optional copied producer provenance */
    InterpAttr attr[RENDER_MAX_ATTRIBS];
    InterpUnit unit[3];
} InterpDraw;
int render_replay_program_id(const InterpDraw *, const uint8_t *arena);
/* Synchronous strict proof: copied register/state blocks only. */
int render_temporal_rigid_admit(const InterpDraw *,const uint8_t *,
                               const InterpDraw *,const uint8_t *,
                               uint64_t pass,unsigned eye,uint32_t prev,uint32_t curr,
                               int32_t area,uint32_t cfg,uint32_t inval,float alpha,float out[12],int *changed);

typedef struct {
    int32_t src, dst;
    uint8_t kind, linear, post_clear, full_dst;
    int32_t s[4], d[4];                  /* physical blit rectangles x0 y0 x1 y1 (as passed to GL) */
    int32_t pc[4];                       /* post-transfer scissor clear of the source: x y w h */
} InterpBlit;

typedef struct {
    int32_t surf;
    uint32_t value;
    int32_t bits;
} InterpFill;

/* render_transfer's post-transfer scissor clear of its source (colour 0, depth far, stencil 0) */
typedef struct {
    int32_t surf;
    int32_t r[4];                        /* x y w h (physical) */
} InterpClear;

typedef struct { const void *src; uint32_t bytes; } InterpVSrc;
/* Host-owned immutable upload snapshot; valid only synchronously under
 * the H3D upload mutex. The capture stores offsets, never these pointers. */
typedef struct {
    const void *vertices;
    size_t vertex_bytes,buffer_off[8];
    uint64_t vertex_generation,index_generation;
    uint32_t vertex_count,index_count,index_min,index_max;
} InterpGeometryUpload;

/* Inspect captured state, not current game registers. 0 non-layout,
   1 safe source-over layout, -1 layout with unsupported dependencies. */
int render_dvr_hud_class(const InterpDraw *, const uint8_t *arena);
uintptr_t render_dvr_hud_begin(const InterpSurfDesc *);
int render_dvr_hud_draw(const InterpDraw *, const uint8_t *, const uintptr_t *,
                        unsigned vbo, unsigned ibo, uintptr_t hud);
unsigned render_dvr_hud_tex(uintptr_t hud);
int render_dvr_camera_read(const InterpDraw *, const uint8_t *, float view[12], float projection[16]);
int render_dvr_world_draw(const InterpDraw *, const uint8_t *, const uintptr_t *,
                         unsigned vbo, unsigned ibo, const float target[16]);

/* -- capture hooks (interp.c; render.c / render/h3d.c call them) */
int interp_capturing(void);
int interp_cap_raw_enabled(void);
void interp_cap_fail(InterpFallback why);
void interp_cap_chunk(uintptr_t addr, uint32_t size);           /* render_exec_cmds range */
void interp_cap_op(const ROp *op, size_t len);                  /* leaf op, len = op_len(op) */
void interp_cap_entry(const void *state, size_t n, int32_t surf_c, int32_t surf_d);
uint32_t interp_cap_block(int kind, const void *p, size_t n);   /* deduplicated vs the previous block */
/* Same block bytes/offset/dedup as a contiguous prefix followed by a native
 * uint32_t. Prefix is borrowed only during the call, outside the frame arena. */
uint32_t interp_cap_block_tail32(int kind, const void *p, size_t n, uint32_t tail);
/* immutable bytes deduplicated per frame by a content key (key != 0: e.g. a LUT row version); returns
 * the arena offset (0: not capturing / overflow) */
uint32_t interp_cap_keyed(uint64_t key, const void *p, size_t n);
const uint8_t *interp_cap_arena(void);                          /* the building frame's arena (tests) */
uint64_t interp_cap_arena_stamp(size_t *bytes);
/* Observational receipts: never authorize suppressing a canonical observer. */
void interp_temporal_observer(unsigned kind,uintptr_t src,uintptr_t dst,size_t bytes);
int interp_cap_surface(const InterpSurfDesc *d);                /* graph surface index (-1: failed) */
int interp_cap_first_touch(int surf, int how);                  /* 1: take a seed snapshot now */
void interp_cap_seed(int surf, uintptr_t seed);
int64_t interp_cap_vtx(const void *src, size_t n);              /* staging offset (-1: overflow) */
int64_t interp_cap_idx(const void *src, size_t n);
int64_t interp_cap_owned_range(uint32_t kind,uint64_t generation,const void *source,
                              size_t source_size,size_t offset,size_t length);
void interp_cap_fill(const InterpFill *f);
void interp_cap_blit(const InterpBlit *b);   /* post_clear: a separate INTERP_NODE_CLEAR of the source */
void interp_cap_draw(const InterpDraw *d);   /* sampling a texture attached to the draw FBO: UNCAPTURED_DRAW */

/* -- renderer backend (render.c) */
void render_cap_entry(void);                                     /* interp_submission_begin */
/* interp_submission_seal, before the capture closes: a GL error still pending from the submission fails it */
void render_cap_end(void);
/* render/h3d.c, between render_draw_bind and its draw: the mesh layout (attr[].offset relative to
 * bufs[attr[].buf], disabled attributes carry their constant) and the index buffer */
void render_cap_ext_draw(int prim, uint32_t count, int u16, const void *indices,
                         const InterpVSrc *bufs, int nbufs, const InterpAttr attr[RENDER_MAX_ATTRIBS]);
void render_cap_ext_draw_dvr(int prim, uint32_t count, int u16, const void *indices,
                             const InterpVSrc *bufs, int nbufs, const InterpAttr attr[RENDER_MAX_ATTRIBS],
                             const float *instances, unsigned instance_count, int receiver);
void render_cap_ext_draw_owned(int prim,uint32_t count,int u16,const void *indices,
                              const InterpVSrc *bufs,int nbufs,const InterpAttr attr[RENDER_MAX_ATTRIBS],
                              const float *instances,unsigned instance_count,int receiver,
                              const InterpGeometryUpload *upload);
/* A second draw using the exact resolved material of the preceding extension draw. */
void render_cap_ext_append(int prim, uint32_t count, int u16, const void *indices,
                           const InterpVSrc *bufs, int nbufs, const InterpAttr attr[RENDER_MAX_ATTRIBS]);
int render_replay_begin(void);                                   /* 0: no GL */
int render_replay_end(void);                                     /* 0: a no-upload / no-validate violation */
uintptr_t render_replay_twin(const InterpSurfDesc *d, uintptr_t seed);
int render_replay_fill(uintptr_t twin, const InterpFill *f);
int render_replay_blit(const InterpBlit *b, const uintptr_t *twins);   /* the blit only */
int render_replay_clear(uintptr_t twin, const InterpClear *c);
int render_replay_draw(const InterpDraw *d, const uint8_t *arena, const uintptr_t *twins, unsigned vbo, unsigned ibo);
int render_replay_temporal_draw(const InterpDraw *,const uint8_t *,const uintptr_t *,unsigned,unsigned,const float offset[3]);
int render_replay_affine_draw(const InterpDraw *,const uint8_t *,const uintptr_t *,unsigned,unsigned,const float matrix[12]);
void render_replay_set_output(int screen, uintptr_t twin);       /* R.replay_disp[screen] */
int render_replay_scanout(int screen, int w, int h);            /* R.replay_disp[screen] -> replay_screen[screen] */
unsigned render_replay_screen_tex(int screen);
unsigned render_replay_disp_tex(int screen);
int render_replaying(void);
void render_replay_seed_free(uintptr_t seed);
/* frame-owned VBO / IBO: (re)specified once per seal through GL_COPY_WRITE_BUFFER (valid with VAO 0 on
 * desktop GL 3.3 core and GLES 3: never GL_ELEMENT_ARRAY_BUFFER without a VAO). 0: allocation / GL error */
int render_replay_upload(int index_buffer, const void *data, size_t n, unsigned *buf, size_t *cap);

/* render.c debug / test accessors (interp_sandbox_test): canonical state the replay must leave alone */
void render_debug_stream_offsets(size_t *vbo_off, size_t *ibo_off);
uint64_t render_debug_pending_fills_hash(void);
void render_debug_spec_gens(uint64_t *state_gen, uint64_t *cache_gen);
RStats render_debug_stats(void);
unsigned render_debug_surface_fbo(uintptr_t addr, int depth, unsigned *tex);
unsigned render_debug_display_tex(uintptr_t mem, unsigned *fbo);
unsigned render_debug_fog_tex(int replay);
unsigned render_debug_tex_gl(size_t i);
unsigned render_debug_twin_tex(uintptr_t addr, int depth);   /* the replay twin of a (non-display) surface */
unsigned render_debug_twin_display_tex(uintptr_t addr);      /* the replay twin of a display image */
