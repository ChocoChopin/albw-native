/* Performance metrics, Phase 1a (docs/specs/SPEC-perf-metrics.md): the rolling "perf:" summary line, the
 * ALBW_FRAME_MS slow-frame breakdown and the "perf: total" line at shutdown. #included by platform.c (after
 * qol_plat.c): a module save states never capture, so none of this state is saved and no timestamp lives in a
 * plat_end_frame local. The arithmetic, attribution, state machine and strings are perfstats.h (host-tested);
 * this file is the glue: the clock (plat_ticks_ns), the hooks, the counters' snapshots and stderr.
 *
 *   ALBW_PERF=0|1|2        summary off / on (default; printed per the D3 policy) / every window
 *   ALBW_PERF_INTERVAL=<s> summary window, whole seconds 1..3600 (default 10)
 *   ALBW_FRAME_MS=<ms>     a "frame-ms:" breakdown for every frame longer than that (at most 1000 lines)
 * With either on, a "perf: area A->B f=N" marker at every area change.
 *
 * Hooks run on the main/GL thread only (the one that ran plat_init; any other caller is ignored). With
 * ALBW_PERF=0 and no ALBW_FRAME_MS every hook returns on one static flag. */
#include <pthread.h>
#include "perfstats.h"

/* the off-thread producers' counters (sdk/os.c, sdk/fs.c, render/texpack.c); zeros without them */
__attribute__((weak)) void albw_os_main_waits(uint64_t out[3]) { out[0] = out[1] = out[2] = 0; }
__attribute__((weak)) void albw_fs_romfs_stats(uint32_t out[4]) { out[0] = out[1] = out[2] = out[3] = 0; }
__attribute__((weak)) uint32_t albw_texpack_worker_us(void) { return 0; }
extern int albw_mem_ss_region(int i, uint8_t **base, uint32_t *committed) __attribute__((weak));

#define PERF_FRAME_MS_LINES 1000

static struct {
    int on;                 /* any hook does anything (summary or ALBW_FRAME_MS) */
    int summary, every;     /* ALBW_PERF != 0, == 2 */
    long frame_ms_lim;      /* ALBW_FRAME_MS, -1 = off */
    uint64_t interval_ns;
    uint64_t t_init;
    pthread_t tid;          /* the main/GL thread */
    int gpu_sw;             /* llvmpipe / softpipe */
    int done;               /* the total line was printed */
    long fm_lines;
    /* counter snapshots: at the last present (any thread) and at the frame start (main thread); c_snap and
     * area_snap are this present's, taken before the core is released for the swap (perf_present_snap) */
    PsCounters c_pres, c_start, c_snap;
    int32_t area_snap;
    uint64_t t_pres;        /* the primary present's stamp (taken just before the swap) */
    uint64_t pace_t0;
    uint64_t core_t0;       /* perf_core_wait_begin's stamp (0: none since the last frame start) */
} g_perf;
static PsFrameState g_pf;
static PsWindow g_pwin;
static PsPolicy g_ppol;
static PsSession g_psess;
static PsSelf g_pself;      /* perf.c's own cost: the "self=" of the total line */

#define PERF_MAIN() (g_perf.on && pthread_self() == g_perf.tid)

void albw_perf_scope_begin(int id) {
    if (PERF_MAIN()) { ps_self_event(&g_pself); ps_scope_push(&g_pf.sc, id, plat_ticks_ns()); }
}
void albw_perf_scope_end(int id) {
    if (PERF_MAIN()) { ps_self_event(&g_pself); ps_scope_pop(&g_pf.sc, id, plat_ticks_ns()); }
}
void albw_perf_shader_note(int binary) {
    if (PERF_MAIN()) { ps_self_event(&g_pself); ps_frame_shader(&g_pf, binary); }
}
/* pace_restart (Esc menu, name entry, prewarm, plat_init, state load, background pause): every pause path */
void albw_perf_discontinuity(void) {
    if (g_perf.on) ps_frame_discontinuity(&g_pf);
}
/* albw_ss_committed (do_save, synchronously on the main thread): the frame in progress saved a state */
void albw_perf_ss_saved(void) {
    if (g_perf.on) ps_frame_saved(&g_pf);
}

/* the pacer's mode, in the "pace:" names (pace_trace) */
static const char *perf_mode(void) {
    int speed = g_dbg_speed;
    int locked = speed == 100 && g_vsync_lock && g_pace.locked;
    return g_pcfg.legacy ? (locked ? "legacy-vsync-lock" : "legacy")
         : speed <= 0 ? "unlimited" : speed != 100 ? "speed" : locked ? "vsync-lock" : g_vsync_k ? "soft+vsync" : "soft";
}
/* the pacer's period P (pace_frame_after), 0 when unlimited */
static uint64_t perf_period_ns(void) {
    int speed = g_dbg_speed;
    if (speed <= 0) return 0;
    int locked = speed == 100 && g_vsync_lock && g_pace.locked;
    return locked ? pace_lock_period(g_vsync_k, g_vsync_hz) : pace_grid_ns(1, speed);
}

/* the scene manager's {course, scene} (data_00709DF8: a guest pointer; +0x18 s8, +0x1C s32), validated as
 * runtime/debug_spawn.c dbg_guest_ptr does; -1 when there is none */
static int32_t perf_area(void) {
    extern char data_00709DF8[];
    uint32_t mgr = 0;
    memcpy(&mgr, data_00709DF8, 4);
    if (!mgr) return -1;
    const uint8_t *mp = NULL;
    if (albw_mem_ss_region) {
        for (int r = 0; r < 2 && !mp; r++) {
            uint8_t *base = NULL;
            uint32_t committed = 0;
            if (albw_mem_ss_region(r, &base, &committed) != 0 || !base || committed < 0x20u) continue;
            uint64_t rva = (uint64_t)(uintptr_t)base;
            if ((uint64_t)mgr >= rva && (uint64_t)mgr - rva <= (uint64_t)committed - 0x20u) mp = base + ((uint64_t)mgr - rva);
        }
        if (!mp) return -1;
    } else mp = (const uint8_t *)(uintptr_t)mgr;
    int32_t scene = 0;
    memcpy(&scene, mp + 0x1C, 4);
    return PS_AREA((int8_t)mp[0x18], scene);
}
int32_t albw_perf_area_key(void) {return perf_area();}

/* the price of one scope / note hook call for self= (4.9): the same thread check, clock read and push / pop,
 * timed once at init (timing every call would double its cost) */
static double perf_hook_ns(void) {
    enum { K = 256 };
    PsScopes sc;
    ps_scope_reset(&sc);
    uint64_t a = plat_ticks_ns();
    for (int i = 0; i < K; i++) {
        if (pthread_self() == g_perf.tid) ps_scope_push(&sc, PS_EXEC, plat_ticks_ns());
        if (pthread_self() == g_perf.tid) ps_scope_pop(&sc, PS_EXEC, plat_ticks_ns());
    }
    return (double)(plat_ticks_ns() - a) / (2.0 * K);
}
/* the producers' counters (4.3) */
static void perf_counters(PsCounters *c) {
    albw_os_main_waits(c->mw);
    albw_fs_romfs_stats(c->rfs);
    c->tpw = albw_texpack_worker_us();
    c->tex = render_stats().tex_uploads;
}

/* one output line, newline added, in a single fwrite: on Windows stderr is unbuffered (loader.c) and redirected to
 * albw.log, and msvcrt's fprintf then writes a byte at a time (about 0.7 ms for a frame-ms line on the main
 * thread, against 6 us for one fwrite: review round 5). b (cap bytes) holds a line formatted into at most
 * cap - 1 bytes (PERF_FMT), so the newline replaces its NUL and no byte of the line is lost */
#define PERF_FMT(b) (b), (sizeof(b) - 1)
static void perf_emit(char *b, size_t cap) {
    if (cap < 2) return;
    size_t n = strnlen(b, cap - 2);
    b[n] = '\n';
    fwrite(b, 1, n + 1, stderr);
}

/* a start-up notice, through perf_emit like every other perf.c line */
static void perf_note(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void perf_note(const char *fmt, ...) {
    char b[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(PERF_FMT(b), fmt, ap);
    va_end(ap);
    perf_emit(b, sizeof b);
}
static void perf_env_notice(const char *name, const char *v, const char *want) {
    perf_note("platform: perf: ignoring %s=%.16s (%s)", name, v, want);
}

/* Every present, including discontinuities, with independently completed GPU
 * timestamps and exact export lineage.  No synchronous GPU reads, unbuffered
 * per-frame stderr writes or unlimited disk growth. The canonical launcher
 * archives these two rotating files before starting a new session. */
#define DVR_TRACE_PATH "dvr-guest-frames.tsv"
#define DVR_TRACE_LIMIT (32u * 1024u * 1024u)
#define DVR_GPU_SLOTS 16
static FILE *dvr_trace;
static size_t dvr_trace_bytes;
static char dvr_trace_buf[64 * 1024];
/* Desktop latency observation is explicitly opt-in. This is pad-read and
 * swap lineage, not a claim that the sampled input changed these pixels or
 * that SwapWindow's return is physical scanout. */
static struct {
    int enabled;
    uint64_t seq, sample_ns, snap_seq, snap_ns;
    long sample_frame, snap_frame;
} g_pad_timing;
extern void albw_input_set_pad_observer(void (*)(uint32_t, int, int)) __attribute__((weak));
static struct {
    GLuint q[2];
    long frame;
    int pending;
} dvr_gpu[DVR_GPU_SLOTS];
static int dvr_gpu_active = -1;
static void (GLPCS *dvr_query_counter)(GLuint, GLenum);
static void (GLPCS *dvr_query_ready)(GLuint, GLenum, GLuint *);
static void (GLPCS *dvr_query_result)(GLuint, GLenum, uint64_t *);

static void dvr_trace_close(void) {
    if (dvr_trace) { fclose(dvr_trace); dvr_trace = NULL; }
}
static void dvr_trace_open(void) {
    static const char header[] =
        "# DVR guest frame trace v1; time=ns; durations=ms; F flags=perfstats.h; area=packed course/scene\n"
        "# F frame time area previous_area flags period frame busy wait render blocked exec scanout composite frame_end "
        "shader tex_decode tex_upload texpack_sync texpack_drain game gfx_wait wait_sync sleep sched swap0 romfs_main "
        "swap pace core_wait wait_other tex_n shader_c shader_b romfs_n romfs_kb romfs_ms texpack_worker_ms\n"
        "# P prior_present_frame publish_time epoch serial predicted_display_time scene flags cameras finish_ok\n"
        "# S tick area tick_input_qpc tick_complete_qpc qpc_hz\n"
        "# T epoch serial prev_tick curr_tick alpha_q16 mode area pose_epoch pose_serial pose_time_ns\n"
        "# G frame gpu_timestamp_span_ns (includes idle gaps, not GPU busy time)\n"
        "# M frame missing_gpu_reason (1=pool_busy, 2=unavailable/no_start)\n";
    static const char pad_header[] =
        "# I observed_pad_seq prior_present_frame sample_ns held stick_x stick_y\n"
        "# V frame observed_pad_seq prior_present_frame sample_ns swap_submit_ns swap_return_ns\n";
    dvr_trace = fopen(DVR_TRACE_PATH, "wb");
    if (!dvr_trace) { perf_note("DVR_TRACE: cannot open guest trace"); return; }
    setvbuf(dvr_trace, dvr_trace_buf, _IOFBF, sizeof dvr_trace_buf);
    dvr_trace_bytes = fwrite(header, 1, sizeof header - 1, dvr_trace);
    if (dvr_trace_bytes != sizeof header - 1 ||
        fwrite(pad_header, 1, sizeof pad_header - 1, dvr_trace) != sizeof pad_header - 1) {
        dvr_trace_close();
    } else dvr_trace_bytes += sizeof pad_header - 1;
}
static void dvr_trace_write(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void dvr_trace_write(const char *fmt, ...) {
    if (!dvr_trace) return;
    char b[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n <= 0 || (size_t)n >= sizeof b) return;
    if (dvr_trace_bytes + (size_t)n > DVR_TRACE_LIMIT) {
        dvr_trace_close();
        if (rename(DVR_TRACE_PATH, DVR_TRACE_PATH ".1") != 0) {
            perf_note("DVR_TRACE: guest rotation failed; retaining current file"); return;
        }
        dvr_trace_open();
    }
    if (dvr_trace) {
        if (fwrite(b, 1, (size_t)n, dvr_trace) != (size_t)n) {
            perf_note("DVR_TRACE: guest write failed"); dvr_trace_close();
        } else dvr_trace_bytes += (size_t)n;
    }
}
static void dvr_pad_observe(uint32_t held, int x, int y) {
    if (!PERF_MAIN() || !dvr_trace || g_pad_timing.seq == UINT64_MAX) return;
    uint64_t t = plat_ticks_ns();
    ++g_pad_timing.seq;
    g_pad_timing.sample_ns = t;
    g_pad_timing.sample_frame = g_plat_frames;
    dvr_trace_write("I\t%llu\t%ld\t%llu\t%u\t%d\t%d\n",
        (unsigned long long)g_pad_timing.seq, g_pad_timing.sample_frame,
        (unsigned long long)t, held, x, y);
    ps_self_add(&g_pself, plat_ticks_ns() - t);
}
static void dvr_trace_init(void) {
    const char *e = getenv("ALBW_DVR_FRAME_TRACE");
    if (!e || strcmp(e, "1")) return;
    dvr_trace_open();
    if (!dvr_trace) return;
    g_perf.on = 1;
    if (g_gl_es) { perf_note("DVR_TRACE: GL timestamp queries unavailable on GLES"); return; }
    void (GLPCS *gen)(GLsizei, GLuint *) = (void *)SDL_GL_GetProcAddress("glGenQueries");
    void (GLPCS *query_info)(GLenum, GLenum, GLint *) = (void *)SDL_GL_GetProcAddress("glGetQueryiv");
    dvr_query_counter = (void *)SDL_GL_GetProcAddress("glQueryCounter");
    dvr_query_ready = (void *)SDL_GL_GetProcAddress("glGetQueryObjectuiv");
    dvr_query_result = (void *)SDL_GL_GetProcAddress("glGetQueryObjectui64v");
    if (!gen || !query_info || !dvr_query_counter || !dvr_query_ready || !dvr_query_result) {
        dvr_query_counter = NULL;
        perf_note("DVR_TRACE: GL timestamp queries unavailable"); return;
    }
    GLint bits=0;
    query_info(0x8e28 /* GL_TIMESTAMP */, 0x8864 /* GL_QUERY_COUNTER_BITS */, &bits);
    if (bits < 32) { dvr_query_counter=NULL; perf_note("DVR_TRACE: GL timestamp counter unavailable"); return; }
    for (int i = 0; i < DVR_GPU_SLOTS; ++i) {
        gen(2, dvr_gpu[i].q);
        if (!dvr_gpu[i].q[0] || !dvr_gpu[i].q[1]) { dvr_query_counter=NULL; return; }
    }
    perf_note("DVR_TRACE: buffered guest frames and asynchronous GPU timestamps enabled");
}
static void dvr_gpu_collect(void) {
    if (!dvr_trace || !dvr_query_counter) return;
    for (int i = 0; i < DVR_GPU_SLOTS; ++i) if (dvr_gpu[i].pending) {
        GLuint ready = 0;
        dvr_query_ready(dvr_gpu[i].q[1], 0x8867 /* GL_QUERY_RESULT_AVAILABLE */, &ready);
        if (!ready) continue;
        uint64_t a = 0, b = 0;
        dvr_query_result(dvr_gpu[i].q[0], 0x8866 /* GL_QUERY_RESULT */, &a);
        dvr_query_result(dvr_gpu[i].q[1], 0x8866, &b);
        if(b >= a) dvr_trace_write("G\t%ld\t%llu\n", dvr_gpu[i].frame, (unsigned long long)(b-a));
        else dvr_trace_write("M\t%ld\t3\n", dvr_gpu[i].frame); /* wrap/invalid timestamp */
        dvr_gpu[i].pending = 0;
    }
}
static void dvr_gpu_begin(void) {
    if (!dvr_trace || !dvr_query_counter || dvr_gpu_active >= 0) return;
    for (int i = 0; i < DVR_GPU_SLOTS; ++i) if (!dvr_gpu[i].pending) {
        dvr_gpu_active = i;
        dvr_query_counter(dvr_gpu[i].q[0], 0x8e28 /* GL_TIMESTAMP */);
        return;
    }
}
static void dvr_gpu_end(void) {
    if (!dvr_trace) return;
    if (dvr_gpu_active < 0) {
        dvr_trace_write("M\t%ld\t%d\n", g_plat_frames, dvr_query_counter ? 1 : 2);
        return;
    }
    int i = dvr_gpu_active;
    dvr_query_counter(dvr_gpu[i].q[1], 0x8e28);
    dvr_gpu[i].frame = g_plat_frames;
    dvr_gpu[i].pending = 1;
    dvr_gpu_active = -1;
}
void albw_perf_dvr_pair(unsigned epoch, unsigned serial, unsigned lo, unsigned hi,
                        unsigned long long scene, unsigned flags, unsigned cameras, int ok) {
    if (!dvr_trace || !PERF_MAIN()) return;
    dvr_trace_write("P\t%ld\t%llu\t%u\t%u\t%llu\t%llu\t%u\t%u\t%d\n",
        g_plat_frames, (unsigned long long)plat_ticks_ns(), epoch, serial,
        ((unsigned long long)hi << 32) | lo, scene, flags, cameras, ok);
}
void albw_perf_dvr_simulation(unsigned tick,int area,unsigned long long input_qpc,
                             unsigned long long complete_qpc,unsigned long long qpc_hz){
    if(!dvr_trace||!PERF_MAIN())return;
    dvr_trace_write("S\t%u\t%d\t%llu\t%llu\t%llu\n",tick,area,input_qpc,complete_qpc,qpc_hz);
}
void albw_perf_dvr_sample(unsigned epoch,unsigned serial,unsigned prev_tick,unsigned curr_tick,
                         unsigned alpha_q16,char mode,int area,unsigned lo,unsigned hi){
    if(!dvr_trace||!PERF_MAIN())return;
    dvr_trace_write("T\t%u\t%u\t%u\t%u\t%u\t%c\t%d\t%u\t%u\t%llu\n",
        epoch,serial,prev_tick,curr_tick,alpha_q16,mode,area,epoch,serial,((unsigned long long)hi<<32)|lo);
}
static void dvr_trace_frame(const PsFrame *f) {
    if (!dvr_trace) return;
    const double *c = f->cause_ms;
    dvr_trace_write("F\t%ld\t%llu\t%d\t%d\t%u\t%llu\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f"
        "\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f"
        "\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f"
        "\t%u\t%u\t%u\t%u\t%u\t%.3f\t%.3f\n",
        f->frame, (unsigned long long)f->t_pres, f->area, f->area_prev, f->flags,
        (unsigned long long)f->period_ns, f->frame_ms, f->busy_ms, f->wait_ms, f->render_ms, f->blocked_ms,
        c[PC_EXEC], c[PC_SCANOUT], c[PC_COMPOSITE], c[PC_FRAME_END], c[PC_SHADER], c[PC_TEX_DECODE],
        c[PC_TEX_UPLOAD], c[PC_TEXPACK_SYNC], c[PC_TEXPACK_DRAIN], c[PC_GAME], c[PC_GFX_WAIT], c[PC_WAIT_SYNC],
        c[PC_SLEEP], c[PC_SCHED], c[PC_SWAP0], c[PC_ROMFS_MAIN], c[PC_SWAP], c[PC_PACE], c[PC_CORE_WAIT], c[PC_WAIT_OTHER],
        f->tex_n, f->shader_c, f->shader_b, f->romfs_n, f->romfs_kb, f->romfs_ms, f->texpack_worker_ms);
    dvr_gpu_collect();
    if (dvr_trace && f->frame % 60 == 0 && fflush(dvr_trace) != 0) dvr_trace_close();
}

/* plat_init, the GL context current: settings (read once), the main thread, the clock origin */
static void perf_init(void) {
    int bad = 0;
    const char *e = getenv("ALBW_PERF");
    long mode = ps_env_long(e, 0, 2, 1, &bad);
    if (bad) perf_env_notice("ALBW_PERF", e, "0, 1 or 2");
    bad = 0;
    e = getenv("ALBW_PERF_INTERVAL");
    long iv = ps_env_long(e, 1, 3600, 10, &bad);
    if (bad) perf_env_notice("ALBW_PERF_INTERVAL", e, "whole seconds 1..3600");
    bad = 0;
    e = getenv("ALBW_FRAME_MS");
    long fm = ps_env_long(e, 0, 100000, -1, &bad);
    if (bad) perf_env_notice("ALBW_FRAME_MS", e, "milliseconds 0..100000");
    memset(&g_perf, 0, sizeof g_perf);
    memset(&g_pad_timing, 0, sizeof g_pad_timing);
    g_perf.summary = mode != 0;
    g_perf.every = mode == 2;
    g_perf.frame_ms_lim = fm;
    g_perf.interval_ns = (uint64_t)iv * 1000000000ull;
    g_perf.on = g_perf.summary || fm >= 0;
    g_perf.tid = pthread_self();
    g_perf.t_init = plat_ticks_ns();
    const char *rnd = (const char *)glGetString(GL_RENDERER);
    g_perf.gpu_sw = rnd && (strstr(rnd, "llvmpipe") || strstr(rnd, "softpipe"));
    dvr_trace_init();
    ps_frame_init(&g_pf);
    ps_window_reset(&g_pwin);
    memset(&g_ppol, 0, sizeof g_ppol);
    memset(&g_psess, 0, sizeof g_psess);
    ps_self_init(&g_pself, g_perf.on ? perf_hook_ns() : 0.0);
    const char *pad_trace = getenv("ALBW_DVR_NATIVE_LATENCY_TRACE");
    if (dvr_trace && pad_trace && !strcmp(pad_trace, "1") && albw_input_set_pad_observer) {
        g_pad_timing.enabled = 1;
        albw_input_set_pad_observer(dvr_pad_observe);
        perf_note("DVR_TRACE: pad sample/swap observation enabled (not physical scanout)");
    }
    if (!g_perf.summary) perf_note("platform: perf: summary off (ALBW_PERF=0)");
    else if (g_perf.every) perf_note("platform: perf: every summary window printed (ALBW_PERF=2)");
    if (g_perf.summary && iv != 10) perf_note("platform: perf: summary window %ld s (ALBW_PERF_INTERVAL)", iv);
    if (fm >= 0) perf_note("platform: perf: slow-frame breakdown over %ld ms (ALBW_FRAME_MS)", fm);
}

/* plat_end_frame, before albw_sched_block_begin: the main thread still holds the app core, so no other game
 * thread runs. The counters and the area at the present boundary: worker RomFS reads / texpack lookups done
 * during the swap belong to the next frame, and a course change on a game thread during the swap can neither
 * land in this frame nor tear the {course, scene} read */
static void perf_present_snap(void) {
    if (!g_perf.on) return;
    uint64_t t = plat_ticks_ns();
    perf_counters(&g_perf.c_snap);
    g_perf.area_snap = perf_area();
    if (g_pad_timing.enabled) {
        g_pad_timing.snap_seq = g_pad_timing.seq;
        g_pad_timing.snap_ns = g_pad_timing.sample_ns;
        g_pad_timing.snap_frame = g_pad_timing.sample_frame;
    }
    dvr_gpu_end();
    ps_self_add(&g_pself, plat_ticks_ns() - t);
}
/* immediately before the primary swap: only the stamp t_pres. Frame n's record is built after the swap returns
 * (perf_present_end), so formatting, printing and a window close's sorting never delay the swap itself */
static void perf_present_begin(void) {
    if (!g_perf.on) return;
    ps_self_event(&g_pself);
    g_perf.t_pres = plat_ticks_ns();
}
/* after the primary swap returned at t (plat_end_frame's stamp, which the pacer's fast-swap test also reads, so
 * this hook's own work never delays it): frame n's record (it ends at t_pres) from perf_present_snap's
 * counters and area, the swap's duration, the slow-frame line, the summary window. This work falls in frame
 * n+1's wait part, ahead of the pacer's sleep */
static void perf_present_end(uint64_t t) {
    if (!g_perf.on) return;
    PsIn in;
    memset(&in, 0, sizeof in);
    in.frame = g_plat_frames;
    ps_counters_in(&g_perf.c_snap, &g_perf.c_pres, &g_perf.c_start, &in);
    g_perf.c_pres = g_perf.c_snap;
    in.period_ns = perf_period_ns();   /* used only when no frame_pace ran since the last present */
    in.speed = g_dbg_speed;
    in.area = g_perf.area_snap;
    PsFrame fr;
    ps_frame_present(&g_pf, g_perf.t_pres, &in, &fr);
    ps_frame_swapped(&g_pf, t);
    if (g_pad_timing.enabled && g_pad_timing.snap_seq)
        dvr_trace_write("V\t%ld\t%llu\t%ld\t%llu\t%llu\t%llu\n", g_plat_frames,
            (unsigned long long)g_pad_timing.snap_seq, g_pad_timing.snap_frame,
            (unsigned long long)g_pad_timing.snap_ns, (unsigned long long)g_perf.t_pres,
            (unsigned long long)t);
    dvr_trace_frame(&fr);
    char line[PS_LINE_MAX];
    if (fr.flags & PF_A) {   /* every area change, whatever the frame time: a suite windows the frames after it */
        ps_format_area_marker(PERF_FMT(line), &fr);
        perf_emit(line, sizeof line);
    }
    if (g_perf.frame_ms_lim >= 0 && !(fr.flags & PF_X) && fr.frame_ms > (double)g_perf.frame_ms_lim) {
        if (g_perf.fm_lines < PERF_FRAME_MS_LINES) {
            ps_format_frame_ms(PERF_FMT(line), &fr);
            perf_emit(line, sizeof line);
        } else if (g_perf.fm_lines == PERF_FRAME_MS_LINES) {
            snprintf(PERF_FMT(line), "frame-ms: further lines suppressed");
            perf_emit(line, sizeof line);
        }
        g_perf.fm_lines++;
    }
    if (g_perf.summary) {
        PsStats st;
        ps_session_add(&g_psess, &fr);
        if (ps_window_add(&g_pwin, &fr, g_perf.interval_ns, &st) &&
            ps_policy_print(&g_ppol, &st, g_perf.t_pres, g_perf.every)) {
            ps_format_summary(PERF_FMT(line), (long)((g_perf.t_pres - g_perf.t_init) / 1000000000ull), &st, perf_mode(),
                              g_dbg_speed, g_perf.gpu_sw);
            perf_emit(line, sizeof line);
        }
    }
    /* perf.c's own cost this frame: this hook and the frame-start hook measured, every other hook call priced */
    ps_self_add(&g_pself, plat_ticks_ns() - t);
    ps_self_frame(&g_pself);
}
/* around frame_pace (the pacer's sleep, spin and late-start delay). At its end, the period and speed it paced
 * with (g_pace.locked as pace_frame_after saw it): the interval ending at the next present is judged by them */
static void perf_pace_begin(void) {
    if (!g_perf.on) return;
    ps_self_event(&g_pself);
    g_perf.pace_t0 = plat_ticks_ns();
}
static void perf_pace_end(void) {
    if (!g_perf.on) return;
    ps_self_event(&g_pself);
    uint64_t t = plat_ticks_ns();
    ps_frame_paced(&g_pf, t > g_perf.pace_t0 ? t - g_perf.pace_t0 : 0, perf_period_ns(), g_dbg_speed);
}
/* immediately before albw_sched_block_end: the wait to get the app core back starts (core_wait) */
static void perf_core_wait_begin(void) {
    if (!g_perf.on) return;
    ps_self_event(&g_pself);
    g_perf.core_t0 = plat_ticks_ns();
}
/* the last statement of plat_end_frame, after albw_sched_block_end: the next frame's work starts */
static void perf_frame_start(void) {
    if (!g_perf.on) return;
    uint64_t t = plat_ticks_ns();
    ps_frame_core_waited(&g_pf, g_perf.core_t0 && t > g_perf.core_t0 ? t - g_perf.core_t0 : 0);
    g_perf.core_t0 = 0;
    ps_frame_start(&g_pf, t);
    dvr_gpu_begin();
    albw_os_main_waits(g_perf.c_start.mw);
    albw_fs_romfs_stats(g_perf.c_start.rfs);
    ps_self_add(&g_pself, plat_ticks_ns() - t);
}
/* plat_ss_loaded: the loading process's open scopes are gone; the frame is excluded */
static void perf_ss_loaded(void) {
    if (g_perf.on) ps_frame_loaded(&g_pf);
}
/* plat_shutdown (window close, quit, ALBW_ROUTE ...;quit, the update handoff, Reset game): the session */
static void perf_shutdown(void) {
    if (g_pad_timing.enabled && albw_input_set_pad_observer) {
        albw_input_set_pad_observer(NULL);
        g_pad_timing.enabled = 0;
    }
    dvr_gpu_collect();
    dvr_trace_close();
    if (!g_perf.summary || g_perf.done) return;
    g_perf.done = 1;
    PsStats st;
    ps_session_stats(&g_psess, &st);
    char line[PS_LINE_MAX];
    ps_format_total(PERF_FMT(line), (long)((plat_ticks_ns() - g_perf.t_init) / 1000000000ull), &st, perf_mode(),
                    ps_self_mean_us(&g_pself), ps_self_max_us(&g_pself));
    perf_emit(line, sizeof line);
}
