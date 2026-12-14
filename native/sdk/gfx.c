/* Native replacement of the 3DS graphics SDK bottom layers (Tier A of native/GRAPHICS_STACK.md):
 * the GSP client (gsp::Gpu IPC wrappers + GX command builders, USA 0x003E31E4-0x003E3F20 and the
 * IPC stubs 0x0010AE3C-0x0010AED0) and libnngx (USA 0x005FE800-0x00602A00), on SDL3 + OpenGL 3.3
 * through native/platform/platform.h.
 *
 * Every func_<USA ADDR> below is a STRONG definition replacing the weak decompiled one. Nothing is
 * emulated: no PICA200 command word is ever read, no GSP shared memory / GX queue / GPU register
 * exists. Each function is reimplemented by its API meaning:
 *
 *   command lists   nngxGen/Bind/Storage/Clear/Delete/Run/Stop/Wait..., GetCmdlistParameteri,
 *                   MoveCommandbufferPointer: bookkeeping only. Each list owns a host scratch buffer
 *                   the game writes PICA words into (CURRENT_BUFADDR = 0x208 + Move...). The words
 *                   are DISCARDED, never interpreted. Used size, request counts, top address etc.
 *                   stay consistent so the game's writers and its sub-list logic (002FE7B4/002FE918)
 *                   work unchanged.
 *   requests        DMA, MemoryFill, DisplayTransfer (B2L / L2B), TextureCopy, 3D chunks are stored
 *                   in a native request array per list and executed when the list runs (RunCmdlist,
 *                   or immediately if appended to the running list), like nngx's dispatcher 0060226C
 *                   but synchronously: the "GPU" is never busy, so Wait/IsRunning return at once.
 *                   Execution meaning:
 *                     DMA            memmove(dst, src, size) on host memory (texture uploads)
 *                     MemoryFill     remember {range, value, width}; nothing is written
 *                     B2L / TexCopy  if the destination is a display buffer: that buffer now holds
 *                                    "the frame"; its colour = the fill that covered the source
 *                                    render target, decoded with the transfer's source format
 *                     3D chunk       discarded (Tier B replaces the producers)
 *                     L2B            no-op (HOME-menu capture conversion)
 *                   The list-completion callback (00601450 / 005FFBDC) is called after a run, with
 *                   the completed request count, as the GSP interrupt thread did.
 *   display         Gen/Bind/DisplaybufferStorage allocate host memory; ActiveDisplay selects the
 *                   slot (0x400 top, 0x401 bottom, 0x410 top right eye). SwapBuffers(0x400/0x401/
 *                   0x402) shows each screen's bound display buffer from the next vblank on
 *                   (it does not block): the next CheckVSync / WaitVSync on the GL thread presents
 *                   it: the screen render target is cleared with that frame's colour (plat_begin_screen
 *                   + glClearColor/glClear) and plat_end_frame() composites, swaps and paces 60 Hz;
 *                   plat_poll() pumps SDL every present (quit -> clean exit).
 *   vsync           a host 60 Hz counter (CheckVSync / WaitVSync): sead's vblank-interval logic
 *                   (os.c 00496238 / 0049ABAC) runs unchanged on it.
 *   VRAM            6 MiB of host memory. It is mapped at the 3DS address 0x1F000000 when that
 *                   host range is free (the values fit the int fields of the decompiled code on
 *                   both -m32 and -m64); otherwise anywhere low. The converted code that hard-coded
 *                   the 3DS range (compilefix 00103D30 VRAM heap, 001339A4, 002FF8A4, 00504ED0)
 *                   asks albw_vram_base() instead, so either place works (GitHub #31).
 *                   nngxGetVramStartAddr (00600660) / GetVramEndAddr (0010BB14) return that range.
 *   addresses       GetPhysicalAddr (001139F8/001139FC) is the IDENTITY: physical addresses only
 *                   end up in PICA words, which are discarded; host pointers must never get the
 *                   3DS FCRAM/VRAM offsets (+0x0C000000 / -0x07000000) applied.
 *   GSP             every IPC wrapper returns success without IPC; GX builders execute their
 *                   command natively (same executors as the nngx requests); the framebuffer-info
 *                   write (003E34D8) selects what a screen shows.
 *
 * Tier B (native/render): requests are also executed on real GL render targets when a GL context
 * is current on the executing thread. 3D chunks run the native ops recorded by the replaced
 * producers (sdk/gr.c, render_exec_cmds); MemoryFill = glClear of the surface at that address
 * (render_fill); B2L / TextureCopy = blit from the surface into the display image / surface at the
 * destination (render_transfer, render_block_copy); DMA marks cached textures dirty; SwapBuffers
 * scans each screen's display image out into the platform screen target (render_scanout). The
 * Tier A colour tracking above stays as the fallback for a display buffer with no GL image.
 *
 * 64-bit: the decompiled callers keep command-buffer addresses in 32-bit ints (0x206/0x208 outputs,
 * 0041F7CC/0041F7DC, 002FE7B4 fields). All memory this file hands out (scratch buffers, display
 * buffers, VRAM) is therefore mapped below 2 GiB (MAP_32BIT on x86-64), so the 32-bit value
 * round-trips (zero- or sign-extended). Out-parameters that the callers declare as int are written
 * as 32-bit values. When those callers are retyped, use the typed accessors at the end of this file
 * (albw_gfx_cmdbuf_current etc.) instead.
 *
 * Threading: every entry point takes one recursive mutex (game loader threads use the explicit-list
 * DMA path 00504ED0). OpenGL is only touched on the thread where the GL context is current (the
 * main thread: entry.c calls plat_init there and the sead frame loop runs on it). If SwapBuffers is
 * called from another thread, the frame is only recorded (and a warning printed once); the GL
 * thread presents it the next time it enters this file (CheckVSync/WaitVSync) or calls
 * albw_gfx_service().
 */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <SDL3/SDL.h>

#include "../platform/platform.h"
#include "../platform/pacing.h"   /* the 60 Hz master clock (vcount / wait_vblank_paced) */
#include "../platform/perf.h"     /* perf metrics scopes (render.c has the weak defaults; main thread only) */
#include "../render/render.h"
#include "../render/interp.h"
#include "../render/dvr_scene_packet.h"
#include "../render/dvr_projection.h"
#include "../render/dvr_adapt.h"
#include "../render/dvr_camera.h"
#include "../render/dvr_world_scale.h"
#include "../../windows/diorama/spatial.h"
#include "../../windows/diorama/gl_ring.h"
#include "../render/dvr_visibility.h"
void plat_dvr_spatial_snapshot(DvrGlSpatial *out);
const float *albw_debug_player_pos(void);
static void dvr_spatial_probe(uint64_t present) {
    static int enabled=-1;
    if (enabled<0) { const char *e=getenv("ALBW_DVR_SPATIAL_PROBE"); enabled=e && *e && strcmp(e,"0"); }
    if (!enabled) return;
    InterpDvrCamera c;
    if (!interp_dvr_source_camera(&c)) { fprintf(stderr,"DVR_SPATIAL: no coherent main camera\n"); return; }
    const float *pos=albw_debug_player_pos();
    float anchor[3]={0,0,0};
    if (pos && dvr_finite_floats(pos,3) && !(pos[0]==1000 && pos[1]==1000 && pos[2]==1000)) memcpy(anchor,pos,sizeof anchor);
    DvrGlSpatial settings; plat_dvr_spatial_snapshot(&settings);
    static const float metre_per_unit=.02f; /* diagnostic, pending actual world calibration */
    int w=400*render_get_scale(),h=240*render_get_scale();
    for (unsigned eye=0; eye<2; ++eye) {
        float target[16]; InterpDvrOutput o={0}; InterpFallback why=INTERP_FB_NONE;
        if (!dvr_probe_target(c.view,c.projection,anchor,settings.world_pitch_rad,
                -(settings.world_distance_m-1.35f)/metre_per_unit,
                (eye ? .032f : -.032f)/metre_per_unit,target)) return;
        int ok=interp_replay_dvr_view(target,w,h,&o,&why);
        fprintf(stderr,"DVR_SPATIAL: present=%llu eye=%u ok=%d world=%u hud=%u draws=%u/%u dist=%g pitch=%g why=%s\n",
            (unsigned long long)present,eye,ok,o.world_tex,o.hud_tex,o.h3d_draws,o.hud_draws,
            settings.world_distance_m,settings.world_pitch_rad,interp_fallback_name(why));
        if (!ok) return;
        /* Bounded capture: overwrite only the isolated diagnostic files. */
        char file[96]; snprintf(file,sizeof file,"dvr-world-%u.pam",eye);
        if (!render_dvr_dump_rgba(o.world_tex,o.world_w,o.world_h,file))
            fprintf(stderr,"DVR_SPATIAL: world pixel capture failed\n");
        if (!eye && o.hud_tex && !render_dvr_dump_rgba(o.hud_tex,o.hud_w,o.hud_h,"dvr-hud-raw.pam"))
            fprintf(stderr,"DVR_SPATIAL: HUD pixel capture failed\n");
    }
}
#include "../runtime/runtime.h"
#include "../runtime/dvr_visual_capture.h"
#include "../include/gptr.h" /* ALBW_GP: game pointer words (x86-64 low-4GB build) */
#include "gfx_early.h"       /* render-then-present helpers (sdk/render_early.c) */

#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif

/* ================================================================== constants */

/* nngx display ids (from the game's own calls, e.g. 0032259C / 00322CF4) */
#define NN_GX_DISPLAY0      0x400 /* top LCD (left eye) */
#define NN_GX_DISPLAY1      0x401 /* bottom LCD */
#define NN_GX_DISPLAY_BOTH  0x402
#define NN_GX_DISPLAY0_EXT  0x410 /* top LCD right eye */

/* nngx GL-style pixel formats (literal pools of 00601AF0 / 005FFAF0 / 004964F8) */
#define FMT_RGBA8   0x8058
#define FMT_RGB8    0x8051
#define FMT_RGB5_A1 0x8057
#define FMT_RGBA4   0x8056
#define FMT_RGB565  0x8D62

/* PICA framebuffer format codes (what a DisplayTransfer / MemoryFill means) */
enum { PICA_RGBA8 = 0, PICA_RGB8 = 1, PICA_RGB565 = 2, PICA_RGB5A1 = 3, PICA_RGBA4 = 4 };

/* nngx memory areas (allocator / DisplaybufferStorage / GetVramStartAddr) */
#define AREA_FCRAM 0x10000
#define AREA_VRAMA 0x20000
#define AREA_VRAMB 0x30000

/* VRAM: 3DS virtual layout 0x1F000000..0x1F5FFFFF, VRAM-A = first half, VRAM-B = second half */
#define VRAM_3DS_BASE 0x1F000000u
#define VRAM_SIZE     0x600000u
#define VRAM_HALF     0x300000u

#define VBLANK_NS 16666667ull       /* ALBW_PACING_LEGACY=1: the old host vblank, a 60 Hz grid of its own */
#define VCOUNT_WRAP 0x7FFFFFFFu     /* the SDK counter wraps like 006020AC (mod 0x7FFFFFFF) */
#define KEEPALIVE_NS 100000000ull   /* re-present at least every 100 ms while the game swaps */
#define PUMP_NS 4000000ull          /* SDL pump interval while the game spins on CheckVSync */

#define REQ_RECORD_SIZE 0x1C        /* nngx request record size (006005B0) */

/* ================================================================== small helpers */

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

void albw_sched_block_begin(void);  /* native/sdk/os.c: other game threads run meanwhile */
void albw_sched_block_end(void);

static void sleep_ns(uint64_t ns) {
    struct timespec req = {(time_t)(ns / 1000000000ull), (long)(ns % 1000000000ull)}, rem;
    albw_sched_block_begin();
    while (nanosleep(&req, &rem) != 0 && errno == EINTR) req = rem;
    albw_sched_block_end();
}

static bool g_trace;

static void gfx_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void gfx_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fputs("gfx: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}
#define WARN_ONCE(...) do { static bool once_; if (!once_) { once_ = true; gfx_log(__VA_ARGS__); } } while (0)

/* Host memory the game may keep in a 32-bit int: below 2 GiB on x86-64, anywhere on i386. */
static void *low_map(size_t size) {
    int flags = MAP_PRIVATE | MAP_ANONYMOUS;
#if defined(__x86_64__)
    flags |= MAP_32BIT;
#endif
    void *p = mmap(NULL, size, PROT_READ | PROT_WRITE, flags, -1, 0);
    if (p == MAP_FAILED) runtime_fatal("gfx: mmap of %zu bytes failed (%s)", size, strerror(errno));
    return p;
}

static size_t page_round(size_t n) {
    size_t pg = (size_t)sysconf(_SC_PAGESIZE);
    return (n + pg - 1) & ~(pg - 1);
}

/* address as the 32-bit value the decompiled callers store (see the 64-bit note above) */
static uint32_t addr32(const void *p) {
    uintptr_t v = (uintptr_t)p;
#if UINTPTR_MAX > 0xFFFFFFFFu
    if (v >> 32) WARN_ONCE("address %p does not fit a 32-bit game field", p);
#endif
    return (uint32_t)v;
}

/* game objects with the 3DS layout: 32-bit fields at fixed offsets */
#define OBJ_U32(p, o) (*(uint32_t *)((uint8_t *)(p) + (o)))

/* ================================================================== state */

typedef enum { RQ_DMA, RQ_CMD3D, RQ_FILL, RQ_B2L, RQ_L2B, RQ_COPY } ReqType;

typedef struct {
    uint8_t type;
    uint8_t irq; /* per-request completion callback (005FFBDC(n)) */
    union {
        struct { const uint8_t *src; uint8_t *dst; uint32_t size; } dma;
        struct { uintptr_t addr; uint32_t size; } cmd;
        struct { uintptr_t start[2]; uint32_t size[2], value[2]; uint8_t bits[2]; } fill;
        struct { uintptr_t src, dst; uint16_t sw, sh, dw, dh; uint8_t sfmt, dfmt, flip, aa; } xfer;
        struct { uintptr_t src, dst; uint32_t size, sw, sgap, dw, dgap; } copy;
    } u;
} Request;

typedef struct CmdList {
    uint32_t id;            /* nngx object id (0 for game-owned explicit objects) */
    void *game_obj;         /* explicit object (005FF938), else NULL */
    uint8_t *buf;           /* scratch command buffer (host, below 2 GiB) */
    uint32_t buf_size;      /* NN max bufsize */
    uint8_t *req_rec;       /* 0x1C-byte request records (only reported by param 0x20B) */
    size_t map_size;        /* 0: buffer not owned by us */
    uint32_t used;          /* write offset saved while not bound */
    uint32_t flushed;       /* end offset of the last closed 3D chunk */
    Request *req;
    uint32_t req_max, req_used, req_run;
    uint32_t run_bytes;     /* bytes of 3D chunks executed (param 0x209) */
    void (*callback)(int32_t);
    uint8_t irq_on_done;    /* 005FFBDC(-1) */
    /* render-then-present: the early 00601390 of this tick already fired the irq_on_done
     * callback; the post-wait 00601390 (00322460) must not fire it again. In the struct's tail
     * padding (sizeof unchanged, checked below) so it is saved and restored with the list;
     * pmem_calloc zeroes it, so older states read 0. */
    uint8_t early_cb_fired;
} CmdList;

/* layout without early_cb_fired: the field must live in existing tail padding */
typedef struct {
    uint32_t id; void *game_obj; uint8_t *buf; uint32_t buf_size; uint8_t *req_rec; size_t map_size;
    uint32_t used, flushed; Request *req; uint32_t req_max, req_used, req_run, run_bytes;
    void (*callback)(int32_t); uint8_t irq_on_done;
} CmdListBase;
_Static_assert(sizeof(CmdList) == sizeof(CmdListBase), "CmdList.early_cb_fired must not grow CmdList");

typedef struct {
    uint32_t id;
    uint8_t *mem;
    size_t map_size;
    uint32_t format, width, height, area, bytes;
    bool written;
    uint64_t serial;        /* bumped by every transfer into this buffer */
    float rgba[4];          /* colour of the frame it holds (Tier A) */
} DisplayBuffer;

typedef struct {
    uintptr_t start, end;
    uint32_t value;
    uint8_t bits;
} FillRec;

#define FILL_RING 32
#define MAX_EXPLICIT 32

static pthread_mutex_t g_lock = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;

static struct {
    bool initialized;
    void *alloc_fn, *free_fn;        /* the game's allocator pair from nngxInitialize */

    CmdList **lists; size_t nlists, caplists;
    uint32_t next_list_id;
    CmdList *bound;                  /* nngx +0x9C */
    uint8_t *cur, *end;              /* the global write pointer (0x00715480) and its end */
    CmdList *running;                /* nngx +0xA0 */
    bool run_enabled;                /* nngx +0x12 */

    struct { void *obj; CmdList *list; } explicit_lists[MAX_EXPLICIT];

    DisplayBuffer **dbufs; size_t ndbufs, capdbufs;
    uint32_t next_dbuf_id;
    int active_slot;                 /* 0 top, 1 bottom, 2 top right */
    DisplayBuffer *slot_buf[3];
    uint32_t display_mode;           /* 001060C0 (0x700 2D / 0x701 800px / 0x702 3D) */

    FillRec fills[FILL_RING]; unsigned fill_next;
    uint64_t serial;

    /* presentation */
    float shown[2][4];               /* colour each screen shows */
    const void *shown_mem[2];        /* display buffer memory each screen shows (GL image) */
    uint64_t shown_serial[2];
    bool dirty;                      /* a screen got a new frame since the last present */
    uint64_t last_present, last_pump;
    uint64_t presents, swaps, b2l_count, fill_count;
    bool warned_thread;
} G = {.next_list_id = 1, .next_dbuf_id = 1, .shown = {{0, 0, 0, 1}, {0, 0, 0, 1}}};

/* Host-side provenance, never part of the saved GFX1 layout. Stamp only
 * actual transfer serials, then look up the serial selected for scanout. */
typedef struct {
    uint64_t serial,scene;
    const void *mem;
    unsigned mode,pose_epoch,pose_serial;
} DvrDesktopProvenance;
static DvrDesktopProvenance g_desktop_provenance[64];
extern void albw_perf_dvr_desktop(unsigned long long,unsigned long long,unsigned,
    unsigned,unsigned,unsigned long long) __attribute__((weak));

static uint8_t *g_vram;              /* VRAM_SIZE bytes */
static uint64_t g_t0;                /* ALBW_PACING_LEGACY=1: the legacy vblank grid's start (now_ns) */
static pthread_once_t g_once = PTHREAD_ONCE_INIT;
/* The vblank counter (nngxCheckVSync / WaitVSync) is the platform's 60 Hz master clock (pacing.h,
 * plat_vblank_count / plat_vblank_until: the pacer's grid, on plat_ticks_ns()). Weak: a platform layer
 * without them gets a free-running exact 60 Hz grid here, on the same plat_ticks_ns(). Kept out of
 * struct G (the "GFX1" save-state section is sizeof G). */
__attribute__((weak)) uint64_t plat_vblank_count(void);
__attribute__((weak)) uint64_t plat_vblank_until(uint64_t n);
static int g_vbl_legacy;             /* ALBW_PACING_LEGACY=1 */
static PaceClock g_vbl_clk = {0, 0, 100};   /* no plat_vblank_*: epoch at init */

static void init_once(void) {
    g_trace = getenv("ALBW_GFX_TRACE") != NULL;
    g_t0 = now_ns();
    g_vbl_legacy = pace_vr_legacy(pace_env_flag(getenv("ALBW_DVR_VR"), 0),
                                 pace_env_flag(getenv("ALBW_PACING_LEGACY"), 0));
    if (!g_vbl_legacy && !plat_vblank_count) g_vbl_clk.epoch_ns = plat_ticks_ns();
    /* VRAM at its 3DS address if free (see header), else anywhere low */
    void *want = (void *)(uintptr_t)VRAM_3DS_BASE;
    void *p = MAP_FAILED;
    const char *rel = getenv("ALBW_VRAM_RELOCATE");   /* debug: put VRAM elsewhere, as when the range is taken */
    if (rel && *rel && *rel != '0')
        ;
    else if (getenv("ALBW_VRAM_RESERVED"))   /* Android: reserved for us at load (packaging/android/boot.c, #31) */
        p = mmap(want, VRAM_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    else
        p = mmap(want, VRAM_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (p != MAP_FAILED && p != want) {
        munmap(p, VRAM_SIZE); /* old kernel treated NOREPLACE as a hint */
        p = MAP_FAILED;
    }
    g_vram = p != MAP_FAILED ? p : low_map(VRAM_SIZE);
    gfx_log("VRAM %p..%p%s", (void *)g_vram, (void *)(g_vram + VRAM_SIZE - 1),
            g_vram == want ? " (3DS address)" : " (relocated)");
    const char *busy = getenv("ALBW_VRAM_BUSY");   /* Android: what held 0x1F000000 (packaging/android/boot.c) */
    if (busy && g_vram != want) gfx_log("VRAM: the 3DS range is held by %s", busy);
}
static void ensure_init(void) { pthread_once(&g_once, init_once); }

/* where VRAM really is: the converted game code that hard-coded the 3DS address 0x1F000000
 * (compilefix 00103D30, 001339A4, 002FF8A4, 00504ED0) and the renderer (render/h3d.c) ask here,
 * so the game also works when VRAM had to go elsewhere (Android devices where the range is taken,
 * GitHub #31) */
uint32_t albw_vram_base(void) {
    ensure_init();
    return (uint32_t)(uintptr_t)g_vram;
}

static void lock(void) { ensure_init(); pthread_mutex_lock(&g_lock); }
static void unlock(void) { pthread_mutex_unlock(&g_lock); }

/* ================================================================== presentation (GL thread) */

static bool on_gl_thread(void) { return SDL_GL_GetCurrentContext() != NULL; }

static _Noreturn void quit_now(void) {
    gfx_log("window closed: exiting");
    fflush(NULL);
    plat_shutdown();
    _exit(0);
}

/* SDL event pump: every present, and every PUMP_NS while the game spins on the vblank counter.
 * GL thread only; never called with g_lock held across plat_* calls that sleep. */
static void pump(bool force) {
    if (!on_gl_thread()) return;
    uint64_t t = now_ns();
    if (!force && t - G.last_pump < PUMP_NS) return;
    G.last_pump = t;
    if (!plat_poll()) quit_now();
}

/* GL thread, lock NOT held (plat_end_frame sleeps for the 60 Hz pacing) */
static void present_now(float shown[2][4], const void *const shown_mem[2],
                        const uint64_t shown_serial[2],DvrDesktopProvenance provenance) {
    albw_perf_scope_begin(PS_SCANOUT);
    for (int s = 0; s < 2; s++) {
        plat_begin_screen(s);
        if (render_scanout(s, shown_mem[s])) continue; /* the GL image of the display buffer */
        if(!s)provenance=(DvrDesktopProvenance){.mode=4};
        glDisable(GL_SCISSOR_TEST);
        glDepthMask(GL_TRUE);
        glClearColor(shown[s][0], shown[s][1], shown[s][2], 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    }
    albw_perf_scope_end(PS_SCANOUT);
    /* Sparse diagnostic replay only. Do not impose a second full renderer on
       every canonical frame, and never add an XR wait to the game thread. */
    static int dvr_probe = -1;
    if (dvr_probe < 0) {
        const char *v = getenv("ALBW_DVR_CAPTURE_PROBE");
        dvr_probe = v ? atoi(v) : 0;
    }
    if (dvr_probe > 0 && interp_enabled() && (G.presents % (unsigned)dvr_probe) == 0) {
        InterpFallback why = INTERP_FB_NONE;
        InterpStatus status = interp_replay_frame(1.f, 400, 240, &why);
        fprintf(stderr, "DVR_CAPTURE_REPLAY: present=%llu ok=%d tex=%u reason=%s\n",
            (unsigned long long)G.presents, status == INTERP_REPLAYED,
            interp_replay_output_tex(), interp_fallback_name(why));
        dvr_spatial_probe(G.presents);
    }
    if(albw_perf_dvr_desktop)albw_perf_dvr_desktop(shown_serial[0],shown_serial[1],
        provenance.mode,provenance.pose_epoch,provenance.pose_serial,provenance.scene);
    plat_end_frame();
    albw_perf_scope_begin(PS_FRAME_END);   /* runs after the swap and pacing: part of the next frame */
    render_frame_end();
    albw_perf_scope_end(PS_FRAME_END);
    G.presents++;
    { /* debug: ALBW_FRAME_TRACE=1: per present, the work since the last one and the shown buffers */
        static int ft = -1;
        static RStats prev;
        if (ft < 0) ft = getenv("ALBW_FRAME_TRACE") != NULL;
        if (ft) {
            RStats rs = render_stats();
            gfx_log("frame %llu: draws %llu fills %llu xfers %llu | top %p bottom %p",
                    (unsigned long long)G.presents, (unsigned long long)(rs.draws - prev.draws),
                    (unsigned long long)(rs.fills - prev.fills), (unsigned long long)(rs.transfers - prev.transfers),
                    shown_mem[0], shown_mem[1]);
            prev = rs;
        }
    }
    G.last_present = now_ns();
    if (G.presents == 1)
        gfx_log("first frame presented (top %.2f %.2f %.2f, bottom %.2f %.2f %.2f)", shown[0][0], shown[0][1],
                shown[0][2], shown[1][0], shown[1][1], shown[1][2]);
    if (g_trace && G.presents % 60 == 0) {
        RStats rs = render_stats();
        gfx_log("render: ops run %llu recorded %llu pooled %llu fills %llu transfers %llu draws %llu tex %llu",
                (unsigned long long)rs.ops_run, (unsigned long long)rs.ops_recorded,
                (unsigned long long)rs.ops_pooled, (unsigned long long)rs.fills,
                (unsigned long long)rs.transfers, (unsigned long long)rs.draws,
                (unsigned long long)rs.tex_uploads);
    }
    if (g_trace && G.presents % 60 == 0)
        gfx_log("presents %llu swaps %llu B2L %llu fills %llu top %.2f %.2f %.2f bottom %.2f %.2f %.2f",
                (unsigned long long)G.presents, (unsigned long long)G.swaps,
                (unsigned long long)G.b2l_count, (unsigned long long)G.fill_count, shown[0][0], shown[0][1],
                shown[0][2], shown[1][0], shown[1][1], shown[1][2]);
    pump(true);
}

/* present if a screen got a new frame (or keep the window alive). Call WITHOUT g_lock held. */
static void present_maybe(void) {
    if (!on_gl_thread()) {
        lock();
        bool first = !G.warned_thread;
        G.warned_thread = true;
        unlock();
        if (first)
            gfx_log("SwapBuffers called from a thread without the GL context: frames are recorded "
                    "and presented by the GL thread (CheckVSync / albw_gfx_service)");
        return;
    }
    float shown[2][4];
    const void *shown_mem[2];
    uint64_t shown_serial[2]={0};
    DvrDesktopProvenance provenance={0};
    lock();
    bool go = G.dirty || now_ns() - G.last_present >= KEEPALIVE_NS;
    if (go) {
        memcpy(shown, G.shown, sizeof shown);
        memcpy(shown_mem, G.shown_mem, sizeof shown_mem);
        memcpy(shown_serial,G.shown_serial,sizeof shown_serial);
        DvrDesktopProvenance p=g_desktop_provenance[shown_serial[0]%64];
        if(p.serial==shown_serial[0]&&p.mem==shown_mem[0])provenance=p;
        G.dirty = false;
    }
    unlock();
    if (go) present_now(shown,shown_mem,shown_serial,provenance);
}

/* a screen now shows display buffer `b` (SwapBuffers / GSP framebuffer info) */
static void screen_show(int screen, const DisplayBuffer *b) {
    if (!b || !b->written) return;
    memcpy(G.shown[screen], b->rgba, sizeof b->rgba);
    G.shown_mem[screen] = b->mem;
    if (b->serial != G.shown_serial[screen]) {
        G.shown_serial[screen] = b->serial;
        G.dirty = true;
    }
}

/* ================================================================== display buffers */

static DisplayBuffer *dbuf_find(uint32_t id) {
    for (size_t i = 0; i < G.ndbufs; i++)
        if (G.dbufs[i]->id == id) return G.dbufs[i];
    return NULL;
}

static DisplayBuffer *dbuf_create(uint32_t id) {
    DisplayBuffer *b = pmem_calloc(1, sizeof *b);   /* fixed arena (persistent save states) */
    if (!b) runtime_fatal("gfx: out of memory");
    b->id = id;
    if (G.ndbufs == G.capdbufs) {
        G.capdbufs = G.capdbufs ? G.capdbufs * 2 : 16;
        G.dbufs = pmem_realloc(G.dbufs, G.capdbufs * sizeof *G.dbufs);
        if (!G.dbufs) runtime_fatal("gfx: out of memory");
    }
    G.dbufs[G.ndbufs++] = b;
    return b;
}

/* display buffer whose memory contains `addr` */
static DisplayBuffer *dbuf_at(uintptr_t addr) {
    for (size_t i = 0; i < G.ndbufs; i++) {
        DisplayBuffer *b = G.dbufs[i];
        if (b->mem && addr >= (uintptr_t)b->mem && addr < (uintptr_t)b->mem + b->bytes) return b;
    }
    return NULL;
}

static int fmt_to_pica(uint32_t gl_fmt) {
    switch (gl_fmt) {
    case FMT_RGBA8: return PICA_RGBA8;
    case FMT_RGB8: return PICA_RGB8;
    case FMT_RGB565: return PICA_RGB565;
    case FMT_RGB5_A1: return PICA_RGB5A1;
    case FMT_RGBA4: return PICA_RGBA4;
    default: return -1;
    }
}

static uint32_t fmt_bytes(uint32_t gl_fmt) {
    switch (gl_fmt) {
    case FMT_RGBA8: return 4;
    case FMT_RGB8: return 3;
    case FMT_RGB565: case FMT_RGB5_A1: case FMT_RGBA4: return 2;
    default: return 0;
    }
}

/* ================================================================== fills and transfers */

static void fill_record(uintptr_t start, uint32_t size, uint32_t value, uint8_t bits) {
    if (!start || !size) return;
    FillRec *f = &G.fills[G.fill_next++ % FILL_RING];
    f->start = start;
    f->end = start + size;
    f->value = value;
    f->bits = bits;
    G.fill_count++;
}

static const FillRec *fill_covering(uintptr_t addr) {
    for (unsigned i = 1; i <= FILL_RING; i++) {
        const FillRec *f = &G.fills[(G.fill_next - i) % FILL_RING];
        if (f->end && addr >= f->start && addr < f->end) return f;
    }
    return NULL;
}

/* MemoryFill value -> colour, given the format of the buffer it was written to.
 * Packings as built by the game's clear code (003CB588 / 003CB5F0). */
static void fill_decode(const FillRec *f, int pica_fmt, float out[4]) {
    uint32_t v = f->value;
    if (pica_fmt < 0) pica_fmt = f->bits == 32 ? PICA_RGBA8 : f->bits == 24 ? PICA_RGB8 : PICA_RGB565;
    float r, g, b;
    switch (pica_fmt) {
    case PICA_RGBA8: r = (v >> 24 & 0xFF) / 255.f; g = (v >> 16 & 0xFF) / 255.f; b = (v >> 8 & 0xFF) / 255.f; break;
    case PICA_RGB8: r = (v >> 16 & 0xFF) / 255.f; g = (v >> 8 & 0xFF) / 255.f; b = (v & 0xFF) / 255.f; break;
    case PICA_RGB565: r = (v >> 11 & 31) / 31.f; g = (v >> 5 & 63) / 63.f; b = (v & 31) / 31.f; break;
    case PICA_RGB5A1: r = (v >> 11 & 31) / 31.f; g = (v >> 6 & 31) / 31.f; b = (v >> 1 & 31) / 31.f; break;
    default: r = (v >> 12 & 15) / 15.f; g = (v >> 8 & 15) / 15.f; b = (v >> 4 & 15) / 15.f; break;
    }
    out[0] = r;
    out[1] = g;
    out[2] = b;
    out[3] = 1.f;
}

/* a transfer from `src` (format `pica_fmt`, -1 = unknown) into display buffer `b` */
static void frame_into(DisplayBuffer *b, uintptr_t src, int pica_fmt) {
    const DisplayBuffer *sb = dbuf_at(src);
    if (sb && sb->written) {
        memcpy(b->rgba, sb->rgba, sizeof b->rgba);
    } else {
        const FillRec *f = fill_covering(src);
        if (f) {
            fill_decode(f, pica_fmt, b->rgba);
        } else {
            static const float black[4] = {0, 0, 0, 1};
            memcpy(b->rgba, black, sizeof black);
        }
    }
    b->written = true;
    b->serial = ++G.serial;
    G.b2l_count++;
}

/* is [p, p+n) inside memory this file owns (VRAM or a display buffer)? */
static bool owned_range(uintptr_t p, uint32_t n) {
    if (p >= (uintptr_t)g_vram && p + n <= (uintptr_t)g_vram + VRAM_SIZE) return true;
    const DisplayBuffer *b = dbuf_at(p);
    return b && p + n <= (uintptr_t)b->mem + b->bytes;
}

/* TextureCopy: copy `size` bytes; lines of sw bytes then sgap skipped (src), dw/dgap (dst) */
static void texture_copy(uintptr_t src, uintptr_t dst, uint32_t size, uint32_t sw, uint32_t sgap,
                         uint32_t dw, uint32_t dgap) {
    DisplayBuffer *db = dbuf_at(dst);
    if (db) frame_into(db, src, fmt_to_pica(db->format));
    if (!size || !src || !dst) return;
    /* real byte copy only between buffers we own: everything else is GPU-side data that does
     * not exist on the host (render targets live in GL) */
    uint64_t sspan = sw ? (uint64_t)size / sw * (sw + sgap) + sw : size;
    uint64_t dspan = dw ? (uint64_t)size / dw * (dw + dgap) + dw : size;
    if (sspan > 0xFFFFFFFFu || dspan > 0xFFFFFFFFu || !owned_range(src, (uint32_t)sspan) ||
        !owned_range(dst, (uint32_t)dspan))
        return;
    if (!sw || !dw) {
        memmove((void *)dst, (const void *)src, size);
        return;
    }
    uint32_t si = 0, di = 0, s = 0, d = 0;
    for (uint32_t n = 0; n < size; n++) {
        ((uint8_t *)dst)[d++] = ((const uint8_t *)src)[s++];
        if (++si == sw) { si = 0; s += sgap; }
        if (++di == dw) { di = 0; d += dgap; }
    }
}

static void exec_request_body(CmdList *l, const Request *r);
/* perf metrics: one render exec scope per request that renders (DMA and L2B are not timed) */
static void exec_request(CmdList *l, const Request *r) {
    if (r->type == RQ_DMA || r->type == RQ_L2B) { exec_request_body(l, r); return; }
    albw_perf_scope_begin(PS_EXEC);
    exec_request_body(l, r);
    albw_perf_scope_end(PS_EXEC);
}
static void exec_request_body(CmdList *l, const Request *r) {
    switch (r->type) {
    case RQ_DMA:
        if (r->u.dma.src && r->u.dma.dst && r->u.dma.size) {
            if(on_gl_thread())interp_temporal_observer(1,(uintptr_t)r->u.dma.src,(uintptr_t)r->u.dma.dst,r->u.dma.size);
            memmove(r->u.dma.dst, r->u.dma.src, r->u.dma.size);
            render_mem_written(r->u.dma.dst, r->u.dma.size);
        }
        break;
    case RQ_CMD3D:
        l->run_bytes += r->u.cmd.size;
        /* PICA words are never read: only the native markers of the replaced producers run */
        { static int ft = -1; if (ft < 0) ft = getenv("ALBW_FRAME_TRACE") != NULL;
          if (ft > 0) fprintf(stderr, "render: dump: CHUNK list %u req %u %#lx +%u\n", l->id, l->req_run,
                              (unsigned long)r->u.cmd.addr, (unsigned)r->u.cmd.size); }
        render_exec_cmds((const void *)r->u.cmd.addr, r->u.cmd.size);
        break;
    case RQ_FILL:
        for (int i = 0; i < 2; i++) {
            fill_record(r->u.fill.start[i], r->u.fill.size[i], r->u.fill.value[i], r->u.fill.bits[i]);
            if (r->u.fill.start[i] && r->u.fill.size[i])
                render_fill((const void *)r->u.fill.start[i], r->u.fill.size[i], r->u.fill.value[i], r->u.fill.bits[i]);
        }
        break;
    case RQ_B2L: {
        DisplayBuffer *b = dbuf_at(r->u.xfer.dst);
        { static int ft = -1; if (ft < 0) ft = getenv("ALBW_FRAME_TRACE") != NULL;
          if (ft) gfx_log("  B2L %#x -> %#x%s (%dx%d)", (unsigned)r->u.xfer.src, (unsigned)r->u.xfer.dst,
                          b ? " [display]" : "", r->u.xfer.dw, r->u.xfer.dh); }
        if (b){if(on_gl_thread())interp_temporal_observer(2,r->u.xfer.src,r->u.xfer.dst,0);frame_into(b, r->u.xfer.src, r->u.xfer.sfmt);}
        render_transfer((const void *)r->u.xfer.src, r->u.xfer.sw, r->u.xfer.sh, r->u.xfer.sfmt,
                        (void *)r->u.xfer.dst, r->u.xfer.dw, r->u.xfer.dh, r->u.xfer.dfmt, r->u.xfer.flip,
                        r->u.xfer.aa);
        break;
    }
    case RQ_L2B:
        break; /* linear -> tiled conversion of a capture: no host-side meaning in Tier A */
    case RQ_COPY:
        { static int ft = -1; if (ft < 0) ft = getenv("ALBW_FRAME_TRACE") != NULL;
          if (ft) gfx_log("  COPY %#lx -> %#lx size %#x (list %u req %u)", (unsigned long)r->u.copy.src,
                          (unsigned long)r->u.copy.dst, (unsigned)r->u.copy.size, l->id, l->req_run); }
        if(on_gl_thread())interp_temporal_observer(3,r->u.copy.src,r->u.copy.dst,r->u.copy.size);
        render_block_copy((const void *)r->u.copy.src, (void *)r->u.copy.dst, r->u.copy.size);
        texture_copy(r->u.copy.src, r->u.copy.dst, r->u.copy.size, r->u.copy.sw, r->u.copy.sgap,
                     r->u.copy.dw, r->u.copy.dgap);
        break;
    }
}

/* ================================================================== command lists */

typedef struct { void (*fn)(int32_t); int32_t arg; } Callback;

static void fire(Callback cb) {
    if (cb.fn) {if(on_gl_thread())interp_temporal_observer(4,0,0,0);cb.fn(cb.arg);}
}

/* run every pending request of the running list (nngx dispatcher + completion interrupt) */
static Callback kick(CmdList *l) {
    Callback cb = {0, 0};
    if (!l || l != G.running || !G.run_enabled) return cb;
    bool early_done = l->early_cb_fired != 0;
    l->early_cb_fired = 0;
    uint32_t done = 0;
    while (l->req_run < l->req_used) {
        Request *r = &l->req[l->req_run];
        exec_request(l, r);
        l->req_run++;
        done++;
        if (r->irq && l->callback) cb = (Callback){l->callback, (int32_t)l->req_run};
    }
    if (done && l->irq_on_done && l->callback && !early_done) cb = (Callback){l->callback, (int32_t)l->req_run};
    return cb;
}

static CmdList *list_new(uint32_t id) {
    CmdList *l = pmem_calloc(1, sizeof *l);
    if (!l) runtime_fatal("gfx: out of memory");
    l->id = id;
    return l;
}

static void list_free_storage(CmdList *l) {
    if (l->map_size) pmem_free(l->buf);
    pmem_free(l->req);
    l->buf = NULL;
    l->req_rec = NULL;
    l->req = NULL;
    l->map_size = 0;
    l->buf_size = l->req_max = 0;
}

static void list_reset(CmdList *l) {
    l->early_cb_fired = 0;
    if (l->req) memset(l->req, 0, l->req_max * sizeof *l->req);
    l->used = l->flushed = 0;
    l->req_used = l->req_run = 0;
    l->run_bytes = 0;
}

static CmdList *list_find(uint32_t id) {
    for (size_t i = 0; i < G.nlists; i++)
        if (G.lists[i]->id == id) return G.lists[i];
    return NULL;
}

static CmdList *list_create(uint32_t id) {
    CmdList *l = list_new(id);
    if (G.nlists == G.caplists) {
        G.caplists = G.caplists ? G.caplists * 2 : 16;
        G.lists = pmem_realloc(G.lists, G.caplists * sizeof *G.lists);
        if (!G.lists) runtime_fatal("gfx: out of memory");
    }
    G.lists[G.nlists++] = l;
    return l;
}

/* game-owned list object (005FF938 layout): its native shadow */
static CmdList *list_explicit(void *obj) {
    if (!obj) return NULL;
    for (int i = 0; i < MAX_EXPLICIT; i++)
        if (G.explicit_lists[i].obj == obj) return G.explicit_lists[i].list;
    for (int i = 0; i < MAX_EXPLICIT; i++)
        if (!G.explicit_lists[i].obj) {
            CmdList *l = list_new(0);
            l->game_obj = obj;
            G.explicit_lists[i].obj = obj;
            G.explicit_lists[i].list = l;
            return l;
        }
    runtime_fatal("gfx: more than %d game-owned command-list objects", MAX_EXPLICIT);
}

static uint32_t cur_offset(const CmdList *l) {
    return l == G.bound && G.cur ? (uint32_t)(G.cur - l->buf) : l->used;
}

/* new request slot on `l` (fill the args, then req_commit) */
static Request *req_add(CmdList *l, uint8_t type) {
    if (!l) { WARN_ONCE("request without a bound command list (dropped)"); return NULL; }
    if (!l->req || l->req_used >= l->req_max) {
        WARN_ONCE("command list %u: request array full (%u) - request dropped", l->id, l->req_max);
        return NULL;
    }
    Request *r = &l->req[l->req_used];
    uint8_t irq = r->irq;
    memset(&r->u, 0, sizeof r->u);
    r->type = type;
    r->irq = irq;
    return r;
}

static Callback req_commit(CmdList *l) {
    l->req_used++;
    return kick(l);
}

/* close the open 3D chunk of the bound list (nngxSplitDrawCmdlist family). The original appends
 * 0x18/0x20 bytes of PICA terminator words; nothing is written here since words are discarded. */
static Callback chunk_close(bool has_size, uint32_t size) {
    Callback none = {0, 0};
    CmdList *l = G.bound;
    if (!l || !l->buf || !G.cur) return none;
    uint32_t off = (uint32_t)(G.cur - l->buf);
    if (off == l->flushed) return none;
    Request *r = req_add(l, RQ_CMD3D);
    uint32_t start = l->flushed;
    l->flushed = off;
    if (!r) return none;
    r->u.cmd.addr = (uintptr_t)(l->buf + start);
    r->u.cmd.size = has_size ? size : off - start;
    return req_commit(l);
}

/* ================================================================== GSP client (L0) */

/* USA 0010AE3C  gsp::Gpu AcquireRight IPC stub (session*, flags, u8) -> Result. Callers: applet
 * code 001088D4. Native: no GPU right to acquire. Confidence: medium (name), high (no-op). */
uint32_t func_0010AE3C(void *session, uint32_t flags, uint32_t arg) { return 0; }
/* USA 0010AE80  gsp::Gpu ReleaseRight IPC stub (session*) -> Result (0010893C). Confidence: medium. */
uint32_t func_0010AE80(void *session) { return 0; }
/* USA 0010AEA8  gsp::Gpu RestoreVramSysArea IPC stub (session*) -> Result (00108A7C). Confidence: medium. */
uint32_t func_0010AEA8(void *session) { return 0; }
/* USA 0010AED0  gsp::Gpu UnregisterInterruptRelayQueue IPC stub (session*) -> Result (00108990).
 * Confidence: medium. */
uint32_t func_0010AED0(void *session) { return 0; }

/* USA 003E31E4 (+4 alias 003E31E8)  GSP client init: AcquireRight + RegisterInterruptRelayQueue,
 * shared-memory mapping; only caller nngxInitialize (replaced). Native: nothing to set up.
 * () -> void. Confidence: high. */
void func_003E31E4(void) { ensure_init(); }
void func_003E31E8(void) { ensure_init(); }

/* USA 003E32EC  GX command 0 RequestDma (dst, src, size, flush_flag, check) -> void. Evidence:
 * request word [2] = param_1 checked against VRAM 0x1F000000..0x1F5FFFFF, [1] = param_2; called
 * by 00601920 for nngx request type 0 (+8 dst, +4 src). Native: the copy itself. Confidence: high. */
void func_003E32EC(void *dst, const void *src, uint32_t size, uint32_t flush, uint32_t check) {
    lock();
    if (dst && src && size) {
        memmove(dst, src, size);
        render_mem_written(dst, size);
    }
    unlock();
}

/* USA 003E336C (+4 alias 003E3370)  wait for the next GSP interrupt (WaitSynchronization on the
 * relay event) () -> void; used by nngx Wait* loops. Native: the only periodic interrupt left is
 * the host vblank, so wait for the next one. Confidence: medium. */
static void wait_vblank_paced(void);
void func_003E336C(void) { wait_vblank_paced(); }
void func_003E3370(void) { wait_vblank_paced(); }

/* USA 003E3380  GX command-queue header init (queue*, shm) -> void. Native: no queue. High. */
void func_003E3380(void *queue, void *shm) {}

/* USA 003E33E0  GX command-queue enqueue (queue*, const u32 cmd[8]) -> Result; TriggerCmdReqQueue
 * when the 15-entry ring was empty. Native: every builder below executes its command directly, so
 * nothing is queued. Confidence: high. */
uint32_t func_003E33E0(void *queue, const uint32_t *cmd) { return 0; }

/* USA 003E34D8  write the framebuffer info of `screen` (0 top, 1 bottom) into GSP shared memory
 * and set its update flag = the actual buffer swap on hardware. Args (screen, active, left addr,
 * right addr, stride, format, select) from the 0x1C-byte entry it fills; caller 00601934 <-
 * nngxSwapBuffers. Native: the screen shows the display buffer containing `left`. High. */
void func_003E34D8(uint32_t screen, uint32_t active, const void *left, const void *right, uint32_t stride,
                   uint32_t format, uint32_t select) {
    if (screen >= 2) return;
    lock();
    screen_show((int)screen, dbuf_at((uintptr_t)left));
    unlock();
}

/* USA 003E356C  GX command 2 MemoryFill (start0, end0, value0, ctl0, start1, end1, value1, ctl1);
 * ctl bit 8 = 24-bit, bit 9 = 32-bit pattern (dispatcher 0060226C builds it as
 * (req >> 15) & 0x300 | 1). Native: remember the fill. Confidence: high. */
static uint8_t ctl_bits(uint32_t ctl) { return ctl & 0x200 ? 32 : ctl & 0x100 ? 24 : 16; }
void func_003E356C(void *start0, void *end0, uint32_t value0, uint16_t ctl0, void *start1, void *end1,
                   uint32_t value1, uint16_t ctl1) {
    lock();
    if (start0 && end0 > start0) {
        fill_record((uintptr_t)start0, (uint32_t)((uintptr_t)end0 - (uintptr_t)start0), value0, ctl_bits(ctl0));
        render_fill(start0, (uint32_t)((uintptr_t)end0 - (uintptr_t)start0), value0, ctl_bits(ctl0));
    }
    if (start1 && end1 > start1) {
        fill_record((uintptr_t)start1, (uint32_t)((uintptr_t)end1 - (uintptr_t)start1), value1, ctl_bits(ctl1));
        render_fill(start1, (uint32_t)((uintptr_t)end1 - (uintptr_t)start1), value1, ctl_bits(ctl1));
    }
    unlock();
}

/* Port: the game cleared render-target memory with the CPU (render-texture clear 002FF4C0 for a
 * buffer outside VRAM, which MemoryFill cannot reach; native/game/func_002FF4C0.c). The caller has
 * written the memory; render targets live in GL, so the GL surface there is filled the same way as
 * for a MemoryFill (value / bits as there: all-ones 32-bit = every byte 0xFF, 0 = every byte 0). */
void gfx_cpu_fill(uint32_t start, uint32_t size, uint32_t value, int bits) {
    if (!start || !size) return;
    lock();
    fill_record((uintptr_t)start, size, value, (uint8_t)bits);
    render_fill((const void *)(uintptr_t)start, size, value, bits);
    unlock();
}

/* USA 003E35DC (+4 alias 003E35E0)  FlushDataCache(addr, size) wrapper (gsp IPC 0x00080082);
 * ~16 game callers before texture/vertex uploads. Native: one coherent address space, nothing to
 * flush (see flush_announce: an experiment to invalidate textures here, off by default).
 * -> Result 0. Confidence: high. */
static void flush_announce(const void *addr, uint32_t size) {
    /* OFF by default: the game flushes ranges that overlap textures every frame, so this forced
     * 6-36 texture re-uploads per frame (frame time up, BOOT_LOG 156) and never fixed anything
     * (the terrain bug was BOOT_LOG 155). ALBW_FLUSH_INVAL=1 turns it on (comparison). */
    static int on = -1;
    if (on < 0) on = getenv("ALBW_FLUSH_INVAL") != NULL;
    if (on) render_mem_written(addr, size);
}
uint32_t func_003E35DC(const void *addr, uint32_t size) { flush_announce(addr, size); return 0; }
uint32_t func_003E35E0(const void *addr, uint32_t size) { flush_announce(addr, size); return 0; }

/* USA 003E3610 (+4 alias 003E3614)  GX command 5 FlushCacheRegions + command 1
 * ProcessCommandList (addr, size, flush, flags) = submit PICA words. Native: discarded (Tier B
 * records native draws instead). Confidence: high. */
void func_003E3610(const void *addr, uint32_t size, uint32_t flush, uint32_t flags) {}
void func_003E3614(const void *addr, uint32_t size, uint32_t flush, uint32_t flags) {}

/* USA 003E36E0  GX command 4 TextureCopy (src, dst, size, src_width, src_gap, dst_width, dst_gap,
 * flags); widths/gaps in 16-byte units (packed width | gap << 16). Native: texture_copy (frame
 * into a display buffer / byte copy between host buffers). Confidence: high. */
void func_003E36E0(const void *src, void *dst, uint32_t size, uint32_t sw, uint32_t sgap, uint32_t dw,
                   uint32_t dgap, uint32_t flags) {
    lock();
    render_block_copy(src, dst, size);
    texture_copy((uintptr_t)src, (uintptr_t)dst, size, sw * 16, sgap * 16, dw * 16, dgap * 16);
    unlock();
}

/* USA 003E3744  SaveVramSysArea wrapper () -> Result (applet sleep/HOME: 003E489C, 003E4DDC,
 * 003E4FBC). Native: no system VRAM area. Confidence: high. */
uint32_t func_003E3744(void) { return 0; }

/* USA 003E376C  RegisterInterruptRelayQueue + interrupt thread setup (int *state) -> void;
 * USA 003E395C  the interrupt relay thread body (int *state);
 * USA 003E3AB4  wait on the interrupt event (int *state).
 * Native: there are no GPU interrupts (requests complete synchronously, vblank is a host timer).
 * Confidence: medium. */
void func_003E376C(int32_t *state) {}
void func_003E395C(int32_t *state) {}
void func_003E3AB4(int32_t *state) { wait_vblank_paced(); }

/* USA 003E3AFC  GX command 3 DisplayTransfer (src, src_w, src_h, dst, dst_w, dst_h, flags);
 * flags bits 8-10 = input format, 12-14 = output format (dispatcher 0060226C). Native: if dst is
 * a display buffer, that buffer receives the frame. Confidence: high. */
void func_003E3AFC(const void *src, uint32_t sw, uint32_t sh, void *dst, uint32_t dw, uint32_t dh,
                   uint32_t flags) {
    lock();
    DisplayBuffer *b = dbuf_at((uintptr_t)dst);
    if (b) frame_into(b, (uintptr_t)src, (int)(flags >> 8 & 7));
    /* flags: bit 0 vertical flip, bits 8-10 input format, 12-14 output format, 24-25 scaling */
    render_transfer(src, (int)sw, (int)sh, (int)(flags >> 8 & 7), dst, (int)dw, (int)dh, (int)(flags >> 12 & 7),
                    (int)(flags & 1), (int)(flags >> 24 & 3));
    unlock();
}

/* USA 003E3B68 (+4 alias 003E3B6C)  WriteHWRegsWithMask wrapper (reg, data*, mask*, size) -> void.
 * USA 003E3D04  WriteHWRegs wrapper (reg, data*, size) -> Result.
 * USA 003E3D2C  IPC WriteHWRegs (session*, reg, data*, size) -> Result.
 * USA 003E3E00  IPC WriteHWRegsWithMask (session*, reg, data*, mask*, size) -> Result.
 * Native: there are no GPU/LCD registers (nngxInitialize used them for LCD setup). High. */
void func_003E3B68(uint32_t reg, const void *data, const void *mask, uint32_t size) {}
void func_003E3B6C(uint32_t reg, const void *data, const void *mask, uint32_t size) {}
uint32_t func_003E3D04(uint32_t reg, const void *data, uint32_t size) { return 0; }
uint32_t func_003E3D2C(void *session, uint32_t reg, const void *data, uint32_t size) { return 0; }
uint32_t func_003E3E00(void *session, uint32_t reg, const void *data, const void *mask, uint32_t size) {
    return 0;
}

/* USA 003E3B9C (+4 alias 003E3BA0)  "GSP first initialisation" flag (byte +0x75 of the GSP
 * state) () -> int; nngxInitialize programs the LCDs when set. Native: 0. Confidence: medium. */
int32_t func_003E3B9C(void) { return 0; }
int32_t func_003E3BA0(void) { return 0; }

/* capture info = 2 x {left addr, right addr, format, stride}; "no capture" = null + format -1 */
static void capture_info_none(int32_t *info) {
    if (!info) return;
    memset(info, 0, 8 * sizeof *info);
    info[2] = -1;
    info[6] = -1;
}

/* USA 003E3BB4  ImportDisplayCaptureInfo wrapper (int32 info[8], ...) -> void (003E4838, HOME menu
 * screenshot). Native: there is no HOME menu; report "no capture" exactly as the original does for
 * null addresses. Confidence: high. */
void func_003E3BB4(int32_t *info) { capture_info_none(info); }

/* USA 003E3C28 (+4 alias 003E3C2C)  set GSP interrupt callback slot (fn, index<7) -> previous.
 * Native: no interrupts; 0. Confidence: medium. */
uint32_t func_003E3C28(uint32_t fn, uint32_t index) { return 0; }
uint32_t func_003E3C2C(uint32_t fn, uint32_t index) { return 0; }

/* USA 003E3C74 (+4 alias 003E3C78)  GSP state field +0xC (interrupt thread id) () -> u32. 0. */
uint32_t func_003E3C74(void) { return 0; }
uint32_t func_003E3C78(void) { return 0; }

/* USA 003E3C88  ReadHWRegs wrapper (reg, out*, size) -> Result; USA 003E3CB0 IPC ReadHWRegs
 * (session*, reg, out*, size). Native: registers read as 0. Confidence: high. */
uint32_t func_003E3C88(uint32_t reg, void *out, uint32_t size) {
    if (out && size) memset(out, 0, size);
    return 0;
}
uint32_t func_003E3CB0(void *session, uint32_t reg, void *out, uint32_t size) {
    if (out && size) memset(out, 0, size);
    return 0;
}

/* USA 003E3D74  IPC FlushDataCache (session*, process, addr, size); USA 003E3DB0 IPC
 * SaveVramSysArea (session*); USA 003E3DD8 IPC TriggerCmdReqQueue (session*). -> Result 0. High. */
uint32_t func_003E3D74(void *session, uint32_t process, const void *addr, uint32_t size) {
    flush_announce(addr, size);   /* see 003E35DC */
    return 0;
}
uint32_t func_003E3DB0(void *session) { return 0; }
uint32_t func_003E3DD8(void *session) { return 0; }

/* USA 003E3E60  IPC ImportDisplayCaptureInfo (session*, int32 info[8]) -> Result. High. */
uint32_t func_003E3E60(void *session, int32_t *info) {
    capture_info_none(info);
    return 0;
}

/* USA 003E3EB0  IPC RegisterInterruptRelayQueue (session*, flags, event, u32 *thread_index,
 * u32 *shm_handle) -> Result. Native: no queue; outputs 0. Confidence: high. */
uint32_t func_003E3EB0(void *session, uint32_t flags, uint32_t event, uint32_t *thread_index,
                       uint32_t *shm_handle) {
    if (thread_index) *thread_index = 0;
    if (shm_handle) *shm_handle = 0;
    return 0;
}

/* USA 003E3F00 / 003E3F10 (+4 aliases 003E3F04 / 003E3F14)  enter / leave the GSP+nngx critical
 * section, paired around every nngx request append. Native: the same lock as this file. High. */
void func_003E3F00(void) { lock(); }
void func_003E3F04(void) { lock(); }
void func_003E3F10(void) { unlock(); }
void func_003E3F14(void) { unlock(); }

/* ================================================================== addresses / VRAM */

/* USA 001139F8 (and its twin 001139FC)  GetPhysicalAddr(va) -> pa: FCRAM 0x14000000.. +0x0C000000,
 * VRAM 0x1F000000.. -0x07000000, else 0. 27 callers, all turning buffer addresses into PICA
 * command words (which are discarded natively). Native: IDENTITY, so a host pointer is never
 * offset; a "physical" address is the host address and round-trips trivially. uintptr_t in/out so
 * it is exact for pointer-typed callers and for int-typed ones (low 32 bits). Confidence: high. */
uintptr_t func_001139F8(uintptr_t va) { return va; }
uintptr_t func_001139FC(uintptr_t va) { return va; }

/* USA 00600660  nngxGetVramStartAddr(area) -> addr: 0x20000 VRAM-A 0x1F000000 (0x1F180000 when
 * the system reserves part of it, flag 0x00715918+1), 0x30000 VRAM-B 0x1F300000 (0x1F380000),
 * else 0. Callers: VRAM manager 00499738 and texture loaders. Native: the host VRAM block; the
 * system-reserved variant does not exist natively. Confidence: high. */
void *func_00600660(uint32_t area) {
    ensure_init();
    if (area == AREA_VRAMA) return g_vram;
    if (area == AREA_VRAMB) return g_vram + VRAM_HALF;
    return NULL;
}

/* USA 0010BB14  GetVramEndAddr(area) -> last byte: 0x20000 -> 0x1F2FFFFF, 0x30000 -> 0x1F5FFFFF,
 * else 0 (EU literal pool). Paired with 00600660 by 00499738, so it must describe the same host
 * block. Confidence: high. */
void *func_0010BB14(uint32_t area) {
    ensure_init();
    if (area == AREA_VRAMA) return g_vram + VRAM_HALF - 1;
    if (area == AREA_VRAMB) return g_vram + VRAM_SIZE - 1;
    return NULL;
}

/* ================================================================== nngx: init, misc */

/* USA 006006B0  nngxInitialize(allocator, deallocator) -> 1 ok / 0 (null args or already done).
 * Sole caller sead 004966A4. Original: GSP init, GL-state backend (00591B0C), LCD register setup,
 * a temporary command list running the init words, then deletes it (nothing stays bound).
 * Native: remember the allocator pair (returned by 006003B4), start the vblank clock. High. */
int32_t func_006006B0(void *alloc_fn, void *free_fn) {
    if (!alloc_fn || !free_fn) return 0;
    lock();
    int32_t ok = 0;
    if (!G.initialized) {
        G.initialized = true;
        G.alloc_fn = alloc_fn;
        G.free_fn = free_fn;
        ok = 1;
        gfx_log("nngxInitialize (native)");
    }
    unlock();
    return ok;
}

/* USA 006003B4  nngxGetAllocator(void **alloc, void **free) (nngx data 0x00714820 {alloc, free});
 * used by 003F3668 / 003F9A00 / 003F9AA4 / 003FDDC0 to free VRAM through the game's allocator.
 * Confidence: high (body). */
void func_006003B4(void *ALBW_GP *alloc_fn, void *ALBW_GP *free_fn) { /* game words */
    lock();
    if (alloc_fn) *alloc_fn = G.alloc_fn;
    if (free_fn) *free_fn = G.free_fn;
    unlock();
}

/* USA 00600614  nngx initialised flag (state byte +0x10) () -> bool. Confidence: high. */
int32_t func_00600614(void) { return G.initialized; }

/* USA 00600624  "GPU busy" byte (+0x11) () -> bool; 00504ED0 spins on it after Stop. Native: the
 * GPU is never busy. Confidence: high. */
int32_t func_00600624(void) { return 0; }

/* USA 00600634  is command list object `obj` running and busy (obj) -> 0/1. Native: 0. High. */
int32_t func_00600634(void *obj) { return 0; }

/* USA 006005B0  request-array bytes for n requests (n * 0x1C); game code sizes the arrays it
 * gives 005FF938. Confidence: high. */
int32_t func_006005B0(int32_t n) { return n * REQ_RECORD_SIZE; }

/* USA 001060C0  nngxSetDisplayMode(0x700 2D / 0x701 800-px / 0x702 3D): writes nngx state +0x164
 * and the top width (+8). Native: recorded; both eyes show the left image. Confidence: medium. */
void func_001060C0(uint32_t mode) {
    if (mode < 0x700 || mode > 0x702) return;
    lock();
    G.display_mode = mode;
    unlock();
}

/* ================================================================== nngx: command lists */

/* USA 00600148  nngxGenCmdlists(n, u32 ids[n]): new unused ids, objects created. Callers sead
 * 00496204, game 002FE7B4. Confidence: medium (name), high (body). */
void func_00600148(int32_t n, uint32_t *ids) {
    lock();
    for (int32_t i = 0; i < n; i++) {
        while (G.next_list_id == 0 || list_find(G.next_list_id)) G.next_list_id++;
        list_create(G.next_list_id);
        ids[i] = G.next_list_id++;
    }
    unlock();
}

/* USA 005FF418  nngxBindCmdlist(id): saves the old list's used size, binds (creating the object
 * for an unknown id, like the original), restores the write pointer. Extra Ghidra args are
 * pass-through registers. ~18 callers (os.c passes the id as a pointer-sized value: the low 32
 * bits are the id). Confidence: high. */
void func_005FF418(uint32_t id) {
    lock();
    if (G.bound && G.cur) G.bound->used = (uint32_t)(G.cur - G.bound->buf);
    CmdList *l = NULL;
    if (id) {
        l = list_find(id);
        if (!l) l = list_create(id);
    }
    G.bound = l;
    if (l && l->buf) {
        G.cur = l->buf + l->used;
        G.end = l->buf + l->buf_size;
    } else {
        G.cur = G.end = NULL;
    }
    unlock();
}

/* USA 005FF850  nngxCmdlistStorage(bufsize, reqcount) on the bound list: (re)allocates the word
 * buffer and the request array, resets it. Callers 00496204, 002FE7B4. Confidence: high. */
void func_005FF850(uint32_t bufsize, uint32_t reqcount) {
    lock();
    CmdList *l = G.bound;
    if (l) {
        list_free_storage(l);
        size_t bufpart = page_round(bufsize + 0x100); /* + slack for a sloppy final word pair */
        l->map_size = bufpart + page_round((size_t)reqcount * REQ_RECORD_SIZE + 1);
        l->buf = pmem_calloc(1, l->map_size);   /* fixed arena: the game keeps the write pointer */
        if (!l->buf) runtime_fatal("gfx: out of memory");
        l->req_rec = l->buf + bufpart;
        l->buf_size = bufsize;
        l->req_max = reqcount;
        l->req = pmem_calloc(reqcount ? reqcount : 1, sizeof *l->req);
        if (!l->req) runtime_fatal("gfx: out of memory");
        list_reset(l);
        G.cur = l->buf;
        G.end = l->buf + bufsize;
    }
    unlock();
}

/* USA 005FF938  init a game-owned command-list object (obj[0x44], bufsize, buf, reqcount,
 * reqarray[reqcount*0x1C]); callers 00231EE4, 0050547C. Writes the 3DS object layout (id 0,
 * +4 buf, +8 size, +0x18 reqs, +0x1C reqcount, +0x2C 0x300) and creates the native shadow that
 * holds its requests. Confidence: high. */
void func_005FF938(void *obj, uint32_t bufsize, void *buf, uint32_t reqcount, void *reqarray) {
    if (!obj) return;
    lock();
    memset(obj, 0, 0x44);
    OBJ_U32(obj, 0x04) = addr32(buf);
    OBJ_U32(obj, 0x08) = bufsize;
    OBJ_U32(obj, 0x18) = addr32(reqarray);
    OBJ_U32(obj, 0x1C) = reqcount;
    OBJ_U32(obj, 0x2C) = 0x300;
    if (reqarray) memset(reqarray, 0, (size_t)reqcount * REQ_RECORD_SIZE);
    CmdList *l = list_explicit(obj);
    pmem_free(l->req);
    l->buf = buf;
    l->buf_size = bufsize;
    l->map_size = 0;
    l->req_rec = reqarray;
    l->req_max = reqcount;
    l->req = pmem_calloc(reqcount ? reqcount : 1, sizeof *l->req);
    if (!l->req) runtime_fatal("gfx: out of memory");
    list_reset(l);
    unlock();
}

/* USA 005FF9AC  nngxDeleteCmdlists(n, const u32 ids[n]); unbinds / stops a deleted list. Caller
 * 002FEAFC. Confidence: high. */
void func_005FF9AC(int32_t n, const uint32_t *ids) {
    lock();
    for (int32_t i = 0; i < n; i++) {
        if (!ids[i]) continue;
        for (size_t k = 0; k < G.nlists; k++) {
            CmdList *l = G.lists[k];
            if (l->id != ids[i]) continue;
            if (G.running == l) { G.running = NULL; G.run_enabled = false; }
            if (G.bound == l) { G.bound = NULL; G.cur = G.end = NULL; }
            if (ids[i] < G.next_list_id) G.next_list_id = ids[i];
            list_free_storage(l);
            pmem_free(l);
            G.lists[k] = G.lists[--G.nlists];
            break;
        }
    }
    unlock();
}

/* USA 005FF760  nngxClearCmdlist() on the bound list: used size, request counts, chunk state = 0;
 * write pointer back to the buffer start. 9 callers (frame end 0032259C / 004961C4 ...). High. */
void func_005FF760(void) {
    lock();
    CmdList *l = G.bound;
    if (l && (l->buf || l->req)) {
        list_reset(l);
        G.cur = l->buf;
        G.end = l->buf ? l->buf + l->buf_size : NULL;
    }
    unlock();
}

/* USA 005FF7F0  clear a game-owned list object (obj). Confidence: high. */
void func_005FF7F0(void *obj) {
    if (!obj) return;
    lock();
    static const int counters[] = {0x0C, 0x10, 0x14, 0x20, 0x24, 0x28, 0x30, 0x34};
    for (size_t i = 0; i < sizeof counters / sizeof *counters; i++) OBJ_U32(obj, counters[i]) = 0;
    list_reset(list_explicit(obj));
    unlock();
}

/* USA 006003D8  nngxGetCmdlistParameteri(pname, out) on the bound list. pnames from the switch:
 * 0x200 run mode (+0x2C, 0x300), 0x201 is running (running list && busy), 0x202 used bufsize,
 * 0x203 used reqcount, 0x204 max bufsize, 0x205 max reqcount, 0x206 top bufaddr, 0x207 bound id,
 * 0x208 CURRENT_BUFADDR (46 game sites), 0x209 executed 3D bytes, 0x20A executed reqcount,
 * 0x20B top request address, 0x20C/0x20D next pending request (none: requests run synchronously,
 * the original writes nothing then), 0x20E a GPU status register (0). Outputs are 32-bit (the
 * callers' slots are ints; addresses are below 2 GiB, see header). Confidence: high. */
void func_006003D8(uint32_t pname, uint32_t *out) {
    if (!out) return;
    lock();
    CmdList *l = G.bound;
    bool have = true;
    uint32_t v = 0;
    switch (pname) {
    case 0x200: v = 0x300; break;
    case 0x201: v = 0; break; /* never busy */
    case 0x202: v = l ? cur_offset(l) : 0; if (l) l->used = v; break;
    case 0x203: v = l ? l->req_used : 0; break;
    case 0x204: v = l ? l->buf_size : 0; break;
    case 0x205: v = l ? l->req_max : 0; break;
    case 0x206: v = l ? addr32(l->buf) : 0; break;
    case 0x207: v = l ? l->id : 0; break;
    case 0x208: v = addr32(G.cur); break;
    case 0x209: v = l ? l->run_bytes : 0; break;
    case 0x20A: v = l ? l->req_run : 0; break;
    case 0x20B: v = l ? addr32(l->req_rec) : 0; break;
    case 0x20E: v = 0; break;
    default: have = false; break; /* 0x20C / 0x20D: nothing pending */
    }
    if (have) *out = v;
    unlock();
}

/* USA 00601378  nngxMoveCommandbufferPointer(bytes): write pointer += bytes (always after the
 * caller wrote raw PICA words at CURRENT_BUFADDR). 26 callers. Confidence: high. */
void func_00601378(int32_t bytes) {
    lock();
    if (G.cur) {
        G.cur += bytes;
        if (G.cur > G.end) WARN_ONCE("command list %u overflowed its %u-byte buffer", G.bound ? G.bound->id : 0,
                                      G.bound ? G.bound->buf_size : 0);
    }
    unlock();
}

/* USA 0041F7CC / 0041F7DC  engine helpers reading / writing the nngx write-pointer global
 * (0x00715480) directly: get () -> u32, set (u32). 17 callers hand it to virtual Draw methods that
 * return the advanced pointer. 32-bit values like the callers' ints. Confidence: high (body). */
uint32_t func_0041F7CC(void) {
    lock();
    uint32_t v = addr32(G.cur);
    unlock();
    return v;
}
void func_0041F7DC(uint32_t p) {
    lock();
    G.cur = (uint8_t *)(uintptr_t)p;
    unlock();
}

/* USA 005FFDC0  nngxSplitDrawCmdlist(): close the open 3D chunk as a request. 15 callers.
 * USA 005FFC18  same without the chunk interrupt flag (Flush3DCommand variant). 5 callers.
 * USA 00601468  internal terminator/flush, also called by 002C30E8 / 003CB5F0.
 * USA 005FFF7C  same with an explicit size for the request (size). 8 callers.
 * Native: request bookkeeping; no terminator words written. Confidence: medium (names). */
void func_005FFDC0(void) { lock(); Callback cb = chunk_close(false, 0); unlock(); fire(cb); }
void func_005FFC18(void) { lock(); Callback cb = chunk_close(false, 0); unlock(); fire(cb); }
void func_00601468(void) { lock(); Callback cb = chunk_close(false, 0); unlock(); fire(cb); }
void func_005FFF7C(uint32_t size) { lock(); Callback cb = chunk_close(true, size); unlock(); fire(cb); }

/* USA 005FEF5C  append an external 3D command buffer (addr, size) as a request (closing the open
 * chunk first). Callers 001321B8, 002FE918 (sub-lists). Confidence: low (name), high (body). */
void func_005FEF5C(uint32_t addr, uint32_t size) {
    lock();
    Callback cb = chunk_close(false, 0);
    Request *r = G.bound && G.cur ? req_add(G.bound, RQ_CMD3D) : NULL;
    if (r) {
        r->u.cmd.addr = addr;
        r->u.cmd.size = size;
        cb = req_commit(G.bound);
    }
    unlock();
    fire(cb);
}

/* USA 005FF104  write a CMDBUF subroutine call to (addr, size) into the bound list and close the
 * chunk. Callers 001321B8, 002FE918 (the double-buffered scene sub-lists: 002FE9CC records a pass
 * into its own list, 002FEA3C ends it, the next frame's 002FE918 calls the finished buffer from the
 * main list; the title's top-screen layouts Mn_TitleT / Mn_TitleLogoT and the other layer-2 2D
 * objects of 0012E048 go this way). Native: ROP_CALL(addr, size) at the write pointer, so the
 * sub-list's markers run in place like the hardware jumping there and returning, followed by a
 * zero return-segment slot (as 003CC230 writes: render_exec_cmds stops there), then the chunk is
 * closed. Before, the target was discarded and those passes never ran (boot: top-screen 2D
 * missing; "(c) 2013 Nintendo", title logo). Confidence: medium (name), high (body). */
void func_005FF104(uint32_t addr, uint32_t size) {
    lock();
    if (G.bound && G.cur && addr && size >= 8 && G.cur + 16 <= G.end) {
        ROp op;
        memset(&op, 0, sizeof op);
        op.type = ROP_CALL;
        op.u.call.addr = (uintptr_t)addr;
        op.u.call.size = size;
        uint32_t *q = render_rec((uint32_t *)(void *)G.cur, &op);
        q[0] = 0;
        q[1] = 0;
        G.cur = (uint8_t *)(q + 2);
    }
    Callback cb = chunk_close(false, 0);
    unlock();
    fire(cb);
}

/* USA 00601450  set the bound list's completion callback (+0x38) (fn). Caller 00322CF4 with
 * 0049AD24 (-> framework vtbl+0x8C, stores the GPU-done tick). Confidence: medium. */
void func_00601450(void (*fn)(int32_t)) {
    lock();
    if (G.bound) G.bound->callback = fn;
    unlock();
}

/* USA 005FFBDC  enable the callback on request n (1-based) or, with -1, on list completion
 * (+0x3C). Callers 00132784, 00322CF4. Confidence: low (name), high (body). */
void func_005FFBDC(int32_t n) {
    lock();
    CmdList *l = G.bound;
    if (l) {
        if (n == -1) l->irq_on_done = 1;
        else if (n >= 1 && (uint32_t)n <= l->req_max) l->req[n - 1].irq = 1;
    }
    unlock();
}

/* USA 00601390  nngxRunCmdlist(): the bound list becomes the running one and its pending
 * requests execute (synchronously here). Callers: sead frame 004960AC / 0049A944, game
 * 00322460 / 0032274C / 00322944 ... Confidence: high. */
void func_00601390(void) {
    lock();
    Callback cb = {0, 0};
    if (G.bound) {
        G.running = G.bound;
        G.run_enabled = true;
        cb = kick(G.bound);
    }
    unlock();
    fire(cb);
}

/* USA 006013F0  run a game-owned list object (obj). Callers 00231C00, 00504ED0. High. */
void func_006013F0(void *obj) {
    if (!obj) return;
    lock();
    CmdList *l = list_explicit(obj);
    G.running = l;
    G.run_enabled = true;
    Callback cb = kick(l);
    unlock();
    fire(cb);
}

/* USA 00601600  nngxStopCmdlist(): requests appended later no longer start. Confidence: high. */
void func_00601600(void) {
    lock();
    if (G.running) G.run_enabled = false;
    unlock();
}

/* USA 006017F0  nngxWaitCmdlistDone(): loops on the GSP event until the running list is idle
 * (with a timeout callback). Native: requests complete synchronously -> returns at once. High. */
void func_006017F0(void) {}

/* ---- requests on the bound list */

/* USA 005FF314  nngxAddVramDmaCommand(src, dst, size) (request type 0). Callers 0023387C,
 * 00233F4C, 003C1C74, 003F3668, 003F9AA4. Confidence: high. */
void func_005FF314(const void *src, void *dst, uint32_t size) {
    lock();
    Callback cb = {0, 0};
    Request *r = req_add(G.bound, RQ_DMA);
    if (r) {
        r->u.dma.src = src;
        r->u.dma.dst = dst;
        r->u.dma.size = size;
        cb = req_commit(G.bound);
    }
    unlock();
    fire(cb);
}

/* USA 005FF398  same on a game-owned list object (obj, src, dst, size). Callers 003F3668,
 * 003F9AA4, 00504ED0. Confidence: high. */
void func_005FF398(void *obj, const void *src, void *dst, uint32_t size) {
    lock();
    Callback cb = {0, 0};
    CmdList *l = list_explicit(obj);
    Request *r = req_add(l, RQ_DMA);
    if (r) {
        r->u.dma.src = src;
        r->u.dma.dst = dst;
        r->u.dma.size = size;
        cb = req_commit(l);
    }
    unlock();
    fire(cb);
}

static Callback add_fill(CmdList *l, void *b0, uint32_t s0, uint32_t v0, uint32_t w0, void *b1, uint32_t s1,
                         uint32_t v1, uint32_t w1) {
    Callback none = {0, 0};
    Request *r = req_add(l, RQ_FILL);
    if (!r) return none;
    r->u.fill.start[0] = (uintptr_t)b0;
    r->u.fill.size[0] = b0 ? s0 & 0x7FFFFF : 0;
    r->u.fill.value[0] = v0;
    r->u.fill.bits[0] = (uint8_t)w0;
    r->u.fill.start[1] = (uintptr_t)b1;
    r->u.fill.size[1] = b1 ? s1 & 0x7FFFFF : 0;
    r->u.fill.value[1] = v1;
    r->u.fill.bits[1] = (uint8_t)w1;
    return req_commit(l);
}

/* USA 005FF2C8  nngxAddMemoryFillCommand(buf0, size0, value0, width0, buf1, size1, value1,
 * width1); widths 0x10/0x18/0x20 bits; buf0 = colour, buf1 = depth (callers 003CB588 / 003CB5F0
 * pack the colour as R<<24|G<<16|B<<8|A, 565, 5551 or 4444). Request type 2. Confidence: high. */
void func_005FF2C8(void *b0, uint32_t s0, uint32_t v0, uint32_t w0, void *b1, uint32_t s1, uint32_t v1,
                   uint32_t w1) {
    lock();
    Callback cb = add_fill(G.bound, b0, s0, v0, w0, b1, s1, v1, w1);
    unlock();
    fire(cb);
}

/* USA 00601F38  the same on an explicit list (list, ...); reached only from 005FF2C8 in the
 * original, kept for any other caller with a game-owned object. Confidence: high. */
void func_00601F38(void *obj, void *b0, uint32_t s0, uint32_t v0, uint32_t w0, void *b1, uint32_t s1,
                   uint32_t v1, uint32_t w1) {
    lock();
    Callback cb = add_fill(list_explicit(obj), b0, s0, v0, w0, b1, s1, v1, w1);
    unlock();
    fire(cb);
}

static Callback add_b2l(CmdList *l, const void *src, uint32_t sw, uint32_t sh, uint32_t sfmt, void *dst,
                        uint32_t dw, uint32_t dh, uint32_t dfmt, uint32_t aa, uint32_t flip) {
    Callback none = {0, 0};
    int in = fmt_to_pica(sfmt), out = fmt_to_pica(dfmt);
    if (aa < 0x500 || aa > 0x502 || in < 0 || out < 0 || !sw || !sh || !dw || !dh) return none;
    Request *r = req_add(l, RQ_B2L);
    if (!r) return none;
    r->u.xfer.src = (uintptr_t)src;
    r->u.xfer.dst = (uintptr_t)dst;
    r->u.xfer.sw = (uint16_t)sw;
    r->u.xfer.sh = (uint16_t)sh;
    r->u.xfer.dw = (uint16_t)dw;
    r->u.xfer.dh = (uint16_t)dh;
    r->u.xfer.sfmt = (uint8_t)in;
    r->u.xfer.dfmt = (uint8_t)out;
    r->u.xfer.flip = flip != 0;
    r->u.xfer.aa = (uint8_t)(aa - 0x500); /* 0 none, 1 2x horizontal, 2 2x2 */
    return req_commit(l);
}

/* USA 005FF018  nngxAddB2LTransferCommand(src, src_w, src_h, src_fmt, dst, dst_w, dst_h, dst_fmt,
 * aa_mode 0x500/0x501/0x502, flip, block 8/32) - render target (tiled) -> display buffer (linear),
 * request type 3. Evidence: 00601AF0 body + caller 004964F8 (dst = GetDisplaybufferParameteri
 * 0x600/0x602/0x603/0x601). Callers 0014B788, 0014C108, 0014C804, 004964F8. Confidence: high. */
void func_005FF018(const void *src, uint32_t sw, uint32_t sh, uint32_t sfmt, void *dst, uint32_t dw,
                   uint32_t dh, uint32_t dfmt, uint32_t aa, uint32_t flip, uint32_t block) {
    lock();
    Callback cb = add_b2l(G.bound, src, sw, sh, sfmt, dst, dw, dh, dfmt, aa, flip);
    unlock();
    fire(cb);
}

/* USA 00601AF0  the same on an explicit list (list, ...). Confidence: high. */
void func_00601AF0(void *obj, const void *src, uint32_t sw, uint32_t sh, uint32_t sfmt, void *dst,
                   uint32_t dw, uint32_t dh, uint32_t dfmt, uint32_t aa, uint32_t flip, uint32_t block) {
    lock();
    Callback cb = add_b2l(list_explicit(obj), src, sw, sh, sfmt, dst, dw, dh, dfmt, aa, flip);
    unlock();
    fire(cb);
}

/* USA 005FF2A8 / 00601D98  linear -> block DisplayTransfer on a game-owned list (obj, src, dst,
 * width, height, format, block 8/32); caller 00231C00 (capture conversion). Native: recorded and
 * executed as a no-op (no host-side tiled data). Confidence: medium (name), high (body). */
static void add_l2b(void *obj, const void *src, void *dst, uint32_t w, uint32_t h, uint32_t fmt) {
    if (!w || !h || fmt_to_pica(fmt) < 0) return;
    lock();
    Callback cb = {0, 0};
    CmdList *l = list_explicit(obj);
    Request *r = req_add(l, RQ_L2B);
    if (r) {
        r->u.xfer.src = (uintptr_t)src;
        r->u.xfer.dst = (uintptr_t)dst;
        r->u.xfer.sw = r->u.xfer.dw = (uint16_t)w;
        r->u.xfer.sh = r->u.xfer.dh = (uint16_t)h;
        cb = req_commit(l);
    }
    unlock();
    fire(cb);
}
void func_005FF2A8(void *obj, const void *src, void *dst, uint32_t w, uint32_t h, uint32_t fmt, uint32_t block) {
    add_l2b(obj, src, dst, w, h, fmt);
}
void func_00601D98(void *obj, const void *src, void *dst, uint32_t w, uint32_t h, uint32_t fmt, uint32_t block) {
    add_l2b(obj, src, dst, w, h, fmt);
}

/* USA 005FF064  nngxAddBlockImageCopyCommand(src, src_width, src_gap, dst, dst_width, dst_gap,
 * size) - bytes (stored >> 4 as GX TextureCopy units), request type 4. Callers 0014B788,
 * 0014C108, 0014C804, 003C1C74. Confidence: medium (name), high (body). */
void func_005FF064(const void *src, uint32_t sw, uint32_t sgap, void *dst, uint32_t dw, uint32_t dgap,
                   uint32_t size) {
    lock();
    Callback cb = {0, 0};
    Request *r = req_add(G.bound, RQ_COPY);
    if (r) {
        r->u.copy.src = (uintptr_t)src;
        r->u.copy.dst = (uintptr_t)dst;
        r->u.copy.size = size;
        r->u.copy.sw = sw & ~15u;
        r->u.copy.sgap = sgap & ~15u;
        r->u.copy.dw = dw & ~15u;
        r->u.copy.dgap = dgap & ~15u;
        cb = req_commit(G.bound);
    }
    unlock();
    fire(cb);
}

/* ================================================================== nngx: display buffers */

/* USA 0060027C  nngxGenDisplaybuffers(n, u32 ids[n]). Caller 00322CF4. Confidence: high. */
void func_0060027C(int32_t n, uint32_t *ids) {
    lock();
    for (int32_t i = 0; i < n; i++) {
        while (G.next_dbuf_id == 0 || dbuf_find(G.next_dbuf_id)) G.next_dbuf_id++;
        dbuf_create(G.next_dbuf_id);
        ids[i] = G.next_dbuf_id++;
    }
    unlock();
}

/* USA 005FEF2C  nngxActiveDisplay(display): 0x400 -> slot 0, 0x401 -> 1, 0x410 -> 2 (+0x124);
 * other values ignored. Extra Ghidra args are pass-through registers. Confidence: high. */
void func_005FEF2C(uint32_t display) {
    lock();
    if (display == NN_GX_DISPLAY0) G.active_slot = 0;
    else if (display == NN_GX_DISPLAY1) G.active_slot = 1;
    else if (display == NN_GX_DISPLAY0_EXT) G.active_slot = 2;
    unlock();
}

/* USA 005FF5DC  nngxBindDisplaybuffer(id) for the active display (creates unknown ids, 0 =
 * unbind). Confidence: high. */
void func_005FF5DC(uint32_t id) {
    lock();
    DisplayBuffer *b = NULL;
    if (id) {
        b = dbuf_find(id);
        if (!b) b = dbuf_create(id);
    }
    G.slot_buf[G.active_slot] = b;
    unlock();
}

/* USA 005FFAF0  nngxDisplaybufferStorage(format, width, height, area 0x10000/0x20000/0x30000)
 * for the bound display buffer of the active display. On hardware the memory comes from the
 * game allocator in VRAM; natively it is host memory below 2 GiB (it only identifies the target of
 * transfers and is never scanned out). Caller 00322CF4. Confidence: high. */
void func_005FFAF0(uint32_t format, uint32_t width, uint32_t height, uint32_t area) {
    uint32_t bpp = fmt_bytes(format);
    if (!bpp || (area != AREA_FCRAM && area != AREA_VRAMA && area != AREA_VRAMB)) return;
    lock();
    DisplayBuffer *b = G.slot_buf[G.active_slot];
    if (b) {
        if (b->map_size) {
            render_display_unregister(b->mem);
            pmem_free(b->mem);
        }
        b->bytes = bpp * width * height;
        b->map_size = page_round(b->bytes ? b->bytes : 1);
        b->mem = pmem_calloc(1, b->map_size);
        if (!b->mem) runtime_fatal("gfx: out of memory");
        render_display_register(b->mem, b->bytes, (int)width, (int)height, fmt_to_pica(format));
        b->format = format;
        b->width = width;
        b->height = height;
        b->area = area;
        b->written = false;
    }
    unlock();
}

/* USA 006005BC  nngxGetDisplaybufferParameteri(pname, out) for the active display's buffer:
 * 0x600 address, 0x601 format, 0x602 width, 0x603 height (as used by 004964F8). Outputs 32-bit.
 * Confidence: high. */
void func_006005BC(uint32_t pname, uint32_t *out) {
    if (!out) return;
    lock();
    DisplayBuffer *b = G.slot_buf[G.active_slot];
    if (b) {
        switch (pname) {
        case 0x600: *out = addr32(b->mem); break;
        case 0x601: *out = b->format; break;
        case 0x602: *out = b->width; break;
        case 0x603: *out = b->height; break;
        default: break;
        }
    }
    unlock();
}

/* USA 005FF580  sead display-buffer method (through a vtable; its code falls through into
 * 005FF5DC and shares its literal pool): ActiveDisplay(0x400); 004964F8(this[0xC4 + 4 *
 * this[0x124]], this + 0xD4, 0, 0, (u64)0x500); ActiveDisplay(0x400); BindDisplaybuffer(same id).
 * Replaced because the decompiled body reads nngx's private state. EU disassembly 005FF558.
 * Confidence: high. */
void func_004964F8(uint32_t dbuf_id, void *render_target, int32_t x, int32_t y, uint64_t aa_flip);
void func_005FF580(void *self) {
    func_005FEF2C(NN_GX_DISPLAY0);
    func_004964F8(OBJ_U32(self, 0xC4 + 4 * OBJ_U32(self, 0x124)), (uint8_t *)self + 0xD4, 0, 0, 0x500);
    func_005FEF2C(NN_GX_DISPLAY0);
    func_005FF5DC(OBJ_U32(self, 0xC4 + 4 * OBJ_U32(self, 0x124)));
}

/* USA 00601658  nngxSwapBuffers(display 0x400 / 0x401 / 0x402 both): for each LCD, the bound
 * display buffer becomes the scanned-out one (003E34D8). Callers: game present 0032259C /
 * 00322BF0, sead pacing 00496238 / 0049ABAC (os.c, several times per frame). Native: each screen
 * shows its bound buffer's frame. As on the 3DS, the swap takes effect at the next vblank and the
 * call does not block: the host present (which swaps and paces to 60 Hz, so it sleeps) is done by
 * the next CheckVSync / WaitVSync on the GL thread. The game's frame (00322460) swaps in
 * vtbl+0x78 while it holds the display lock (*data_00715160) and waits for the vblank in vtbl+0x7C
 * after releasing it; presenting here slept inside the lock, and the prepare thread waiting for
 * that lock never got it (the main thread re-took it first every frame): the title task never
 * loaded, about half the boots (boot stop 85, the stop-73 lock). Confidence: high. */
void func_00601658(uint32_t display) {
    lock();
    G.swaps++;
    for (int s = 0; s < 2; s++)
        if (display == NN_GX_DISPLAY0 + (uint32_t)s || display == NN_GX_DISPLAY_BOTH) screen_show(s, G.slot_buf[s]);
    unlock();
}

/* ================================================================== nngx: vsync */

/* vblanks so far (not wrapped) */
static __attribute__((noinline)) uint64_t vbl_count(void) {
    if (g_vbl_legacy) return (now_ns() - g_t0) / VBLANK_NS;
    if (plat_vblank_count) return plat_vblank_count();
    return pace_clock_count(&g_vbl_clk, plat_ticks_ns());
}

/* ns until the count passes n (0: it has) */
static __attribute__((noinline)) uint64_t vbl_until(uint64_t n) {
    if (g_vbl_legacy) {
        uint64_t t = now_ns() - g_t0, next = (n + 1) * VBLANK_NS;
        return t >= next ? 0 : next - t;
    }
    if (plat_vblank_until) return plat_vblank_until(n);
    uint64_t now = plat_ticks_ns();
    if (pace_clock_count(&g_vbl_clk, now) > n) return 0;
    uint64_t t = pace_clock_time(&g_vbl_clk, n + 1);
    return t > now ? t - now : 1;
}

static uint32_t vcount(void) {
    ensure_init();
    return (uint32_t)(vbl_count() % VCOUNT_WRAP);
}

/* ALBW_PACING_LEGACY=1: the next vblank after the present on gfx.c's own 60 Hz grid. Kept exactly as in
 * the builds before the master clock (body and code): a save state from them can hold a game thread
 * parked here (savestate same_code), so this function never changes; the game reaches the master clock
 * through wait_vblank_paced. */
static __attribute__((used, noinline)) void wait_vblank(void) {
    ensure_init();
    if (on_gl_thread()) present_maybe(); /* a swapped frame is shown at this vblank (SwapBuffers) */
    uint64_t t = now_ns() - g_t0;
    uint64_t next = (t / VBLANK_NS + 1) * VBLANK_NS;
    for (;;) {
        pump(false);   /* outside gfx_wait: an os.c wait it reaches (an ALBW_ROUTE step) is counted once */
        t = now_ns() - g_t0;
        if (t >= next) break;
        uint64_t left = next - t;
        albw_perf_scope_begin(PS_GFX_WAIT);   /* perf: blocked (the main thread's only; others are ignored) */
        sleep_ns(left < PUMP_NS ? left : PUMP_NS);
        albw_perf_scope_end(PS_GFX_WAIT);
    }
}

/* present_maybe, and whether it presented: plat_end_frame ran (and paced the frame). GL thread only
 * (G.presents is the GL thread's); present_maybe itself stays as it was (save states resume in it). */
static inline bool present_maybe_ret(void) {
    uint64_t before = G.presents;
    present_maybe();
    return G.presents != before;
}

/* nngxWaitVSync / the SDK's vblank waits on the master clock: the next vblank after the call. On the GL
 * thread a present already waited for it (plat_end_frame: the pacer's sleep to the vblank, or the locked
 * swap that steps the clock), so the wait ends with the present instead of a vblank later (59.94 Hz,
 * adaptive vsync: no second dropped frame); with nothing to present, or on another thread, it waits
 * until the count passes the one at its entry. ALBW_PACING_LEGACY=1: wait_vblank, as before. */
static __attribute__((noinline)) void wait_vblank_paced(void) {
    ensure_init();
    if (g_vbl_legacy) {
        wait_vblank();
        return;
    }
    if (on_gl_thread() && present_maybe_ret()) return;
    uint64_t n = vbl_count();
    for (;;) {
        pump(false);   /* outside gfx_wait: an os.c wait it reaches (an ALBW_ROUTE step) is counted once */
        uint64_t left = vbl_until(n);
        if (!left) break;
        albw_perf_scope_begin(PS_GFX_WAIT);   /* perf: blocked (the main thread's only; others are ignored) */
        sleep_ns(left < PUMP_NS ? left : PUMP_NS);
        albw_perf_scope_end(PS_GFX_WAIT);
    }
}

/* USA 005FF6E4  nngxCheckVSync(display) -> vblank counter of 0x400 / 0x401 (0x402: the older of
 * the two, with the 0x7FFFFFFE wrap rule); other ids 0. Callers: sead loops (os.c 0049AD58,
 * 004966D4, 00496238, 0049ABAC) and 00322880. Native: one host 60 Hz counter for both LCDs. Also
 * pumps SDL (rate-limited) and, on the GL thread, presents the frame swapped since the last vblank
 * (SwapBuffers does not present itself), since the frame loop spins here. Confidence: high. */
int32_t func_005FF6E4(uint32_t display) {
    if (display < NN_GX_DISPLAY0 || display > NN_GX_DISPLAY_BOTH) return 0;
    if (on_gl_thread()) present_maybe(); /* the frame swapped since the last vblank (keep-alive too) */
    pump(false);
    return (int32_t)vcount();
}

/* USA 0060188C  nngxWaitVSync(display): block until that LCD's vblank counter changes (GSP event
 * wait loop). Caller 0048AE64. Native: sleep to the next host vblank, pumping SDL. Confidence:
 * high (body). */
void func_0060188C(uint32_t display) {
    if (display < NN_GX_DISPLAY0 || display > NN_GX_DISPLAY_BOTH) return;
    wait_vblank_paced();
}

/* ================================================================== native API (typed) */

/* For the GL-owning thread if the game ever presents from another thread (see header): presents
 * a recorded frame and pumps SDL. Safe to call any time on the GL thread. */
void albw_gfx_service(void) {
    ensure_init();
    pump(false);
    present_maybe();
}

/* typed views of the bound command buffer, for retyped (64-bit clean) callers */
void *albw_gfx_cmdbuf_current(void) { return G.cur; }
void albw_gfx_cmdbuf_set(void *p) { lock(); G.cur = p; unlock(); }

/* ================================================================== save states (savestate.c)
 * The command lists, their buffers and requests and the display buffers are in the fixed arena
 * (runtime/pmem.c), saved as a whole by savestate.c; here only the state struct G (which points
 * into the arena). After a load the renderer learns the display buffers again. */
void albw_gfx_vram(uint8_t **base, size_t *size) { ensure_init(); *base = g_vram; *size = VRAM_SIZE; }

void albw_gfx_ss_write(SsBuf *b) {
    lock();
    ss_section(b, 0x31584647u, &G, sizeof G);   /* "GFX1" */
    unlock();
}

int albw_gfx_ss_check(SsBuf *b, char *why, size_t whylen) {
    size_t n;
    if (!ss_get_section(b, 0x31584647u, &n) || n != sizeof G) { snprintf(why, whylen, "damaged state (graphics)"); return -1; }
    return 0;
}

static void early_reset_window(uint64_t presents);

void albw_gfx_ss_load(SsBuf *b) {
    size_t n;
    const void *g = ss_get_section(b, 0x31584647u, &n);
    lock();
    memcpy(&G, g, sizeof G);
    memset(g_desktop_provenance,0,sizeof g_desktop_provenance);
    G.dirty = true;
    early_reset_window(G.presents);
    for (size_t i = 0; i < G.ndbufs; i++) {
        DisplayBuffer *d = G.dbufs[i];
        if (d->mem) render_display_register(d->mem, d->bytes, (int)d->width, (int)d->height, fmt_to_pica(d->format));
    }
    unlock();
}

/* both screens show the game's own image, not present_now's fill colour: after a load, not until
 * the loaded game transfers a frame (platform/qol_plat.c: no save-state picture before that) */
int albw_gfx_screens_shown(void) {
    lock();
    const void *m0 = G.shown_mem[0], *m1 = G.shown_mem[1];
    unlock();
    return render_display_shown(m0) && render_display_shown(m1);
}

/* ================================================================== render-then-present (sdk/render_early.c)
 * The func_0032259C wrapper runs the frame's bound command list before the vblank wait instead of
 * after it (docs/specs/SPEC-frame-interpolation.md section 4). Its switch and telemetry are kept
 * here, out of struct G (the "GFX1" section is sizeof G) and in this host-side object (not saved),
 * since render_early.o is saved and must stay stateless. None of these block. */
static int g_early_on = -1;              /* ALBW_RENDER_EARLY (default 1) */
static int g_early_stats = -1;           /* ALBW_RENDER_EARLY_STATS=1 */
static struct {
    uint64_t seq;                        /* early submissions so far */
    uint64_t last_ns, last_presents;
    uint64_t sum_ns, max_ns, n;          /* intervals between submissions, this report window */
    uint64_t off_cadence;                /* submissions not exactly one present after the previous */
    uint32_t top, bot;                   /* display buffers of the last submission */
} g_early;

static void early_reset_window(uint64_t presents) {
    g_early.last_ns = 0;
    g_early.last_presents = presents;
    g_early.sum_ns = g_early.max_ns = g_early.n = g_early.off_cadence = 0;
}

__attribute__((noinline)) int albw_gfx_render_early_enabled(void) {
    if (g_early_on < 0) {
        const char *e = getenv("ALBW_RENDER_EARLY");
        g_early_on = !(e && e[0] == '0' && e[1] == 0);
    }
    return g_early_on;
}

__attribute__((noinline)) int albw_gfx_bound_has_pending(void) {
    lock();
    int r = G.bound && G.bound->req_run < G.bound->req_used;
    unlock();
    return r;
}

__attribute__((noinline)) uint64_t albw_gfx_dbuf_serial(uint32_t dbuf_id) {
    lock();
    const DisplayBuffer *b = dbuf_find(dbuf_id);
    uint64_t s = b && b->written ? b->serial : 0;
    unlock();
    return s;
}

/* Capture is an opt-in consumer of the native renderer, never a replacement
 * for canonical execution. Resolve the actual display buffer only after the
 * complete list ran; a reused/unchanged buffer is not a new frame. */

/* Read by the model command producer. Store as one atomic word so
 * a worker cannot observe a torn camera factor. Neutral until a camera
 * pair was successfully adapted. */
static uint32_t g_dvr_incline_bits=DVR_INCLINE_NEUTRAL;
uint32_t albw_dvr_incline_state(void){
    return __atomic_load_n(&g_dvr_incline_bits,__ATOMIC_RELAXED);
}
static void dvr_store_incline(float v,int zelda_only){
    __atomic_store_n(&g_dvr_incline_bits,dvr_incline_state(v,zelda_only),__ATOMIC_RELAXED);
}
#ifdef ALBW_WINDOWS
static void dvr_update_incline(const float *vl,const float *vr,float pitch){
    extern void albw_x87_guard(const char *,void *);
    static int init,zelda_only=1;static float strength=1.f;
    if(!init){
        const char *e=getenv("ALBW_DVR_INCLINE_STRENGTH");
        if(e){
            albw_x87_guard("diorama inclination config",__builtin_return_address(0));
            char *end=NULL;float v=strtof(e,&end);
            if(end!=e&&!*end&&isfinite(v)&&v>=0.f&&v<=2.f){strength=v;zelda_only=0;}
        }
        init=1;
    }
    if(pitch==0.f||strength==0.f){dvr_store_incline(1.f,0);return;}
    albw_x87_guard("diorama inclination camera",__builtin_return_address(0));
    dvr_store_incline(dvr_incline_ratio(vl,vr,pitch,strength),zelda_only);
}
extern int albw_dvr_dialogue_camera(DvrDialogueCamera *out);
extern void plat_dvr_pan_snapshot(float*,float*);
extern float plat_dvr_world_scale_snapshot(void);
/* Snapshot once per native frame, before modifying either eye. Ancillary
 * camera constructors see the same player position and dialogue lifetime. */
static long g_dvr_camera_input_frame=-1;
static DvrDialogueState g_dvr_dialogue_state;
static DvrDialogueCamera g_dvr_dialogue_camera;
static float g_dvr_player[3];
static float g_dvr_world_scale=1.f;
static int g_dvr_player_valid,g_dvr_dialogue_active;
static void dvr_camera_inputs(void){
    extern long g_plat_frames;
    if(g_dvr_camera_input_frame==g_plat_frames)return;
    g_dvr_camera_input_frame=g_plat_frames;
    g_dvr_world_scale=plat_dvr_world_scale_snapshot();
    const float *p=albw_debug_player_pos();
    g_dvr_player_valid=dvr_camera_player_valid(p);
    if(g_dvr_player_valid)memcpy(g_dvr_player,p,sizeof g_dvr_player);
    int valid=g_dvr_player_valid && albw_dvr_dialogue_camera(&g_dvr_dialogue_camera);
    if(!valid)memset(&g_dvr_dialogue_camera,0,sizeof g_dvr_dialogue_camera);
    g_dvr_dialogue_active=dvr_dialogue_active(&g_dvr_dialogue_state,
        valid?&g_dvr_dialogue_camera:NULL,g_plat_frames);
}
static float dvr_camera_effective_pitch(const float base[12],float user){
    return dvr_dialogue_pitch(base,user,g_dvr_dialogue_camera.follow_elevation,
                              g_dvr_dialogue_active);
}
static void dvr_camera_trace(const float base[12],const float stage[12],float scale,
                             float pan_x,float pan_y,float distance,float user,float applied,int force){
    extern long g_plat_frames;
    static int mode=-2,last_dialogue=-1;
    static long frame=-1;
    static unsigned lines;
    if(mode==-2)mode=dvr_camera_trace_mode(getenv("ALBW_DVR_CAMERA_TRACE"));
    if(!dvr_camera_trace_requested(mode,force)||frame==g_plat_frames||lines>=4096)return;
    frame=g_plat_frames;
    if(!force && !g_dvr_dialogue_active && last_dialogue==g_dvr_dialogue_active &&
       g_plat_frames%120!=0)return;
    last_dialogue=g_dvr_dialogue_active;++lines;
    double inv[12];float anchor_y=NAN,pivot_error=NAN;
    if(dvr_inv34(base,inv)){
        anchor_y=(float)inv[7];
        if(g_dvr_player_valid){
            double p[3]={inv[3],g_dvr_player[1],inv[11]};
            double offsets[3]={pan_x,pan_y,-distance},err=0;
            for(int r=0;r<3;++r){
                double before=base[4*r+3],after=stage[4*r+3];
                for(int j=0;j<3;++j){
                    before+=base[4*r+j]*p[j];
                    after+=stage[4*r+j]*p[j];
                }
                err=fmax(err,fabs(after-(scale*before+offsets[r])));
            }
            pivot_error=(float)err;
        }
    }
    fprintf(stderr,"DVR_CAMERA_ADAPT: f=%ld player=%d y=%.6f anchor_y=%.6f action=%d follow=%u active=%u blend=%d dialogue=%d authored=%.6f field=%.6f user=%.6f applied=%.6f roll=%.6f pivot_error_m=%.8f\n",
        g_plat_frames,g_dvr_player_valid,g_dvr_player_valid?g_dvr_player[1]:0.f,anchor_y,
        g_dvr_dialogue_camera.controller?g_dvr_dialogue_camera.action:-1,
        g_dvr_dialogue_camera.follow_id,g_dvr_dialogue_camera.active_id,
        g_dvr_dialogue_camera.blending,g_dvr_dialogue_active,
        atan2f(base[9],base[5]),g_dvr_dialogue_camera.follow_elevation,user,applied,base[1],pivot_error);
}
static DvrGlRing *g_dvr_ring;
static DvrGlRingFrame g_dvr_frame;
static int g_dvr_attempted, g_dvr_active, g_dvr_camera_count, g_dvr_ring_fault;
static uint64_t g_dvr_scene;
/* Host-only frame optical data. Validated in the camera hook, then
 * consumed on the same game/render owner before native draw selection. */
static float g_dvr_visibility_n,g_dvr_visibility_f,g_dvr_visibility_pad;
/* Publish the real stereo enclosure from the camera producer. TaskRender
 * may run on a different thread; never use GL-context ownership as a proxy
 * for validity of copied optical data. The authored packet is the fallback. */
static pthread_mutex_t g_dvr_vis_lock=PTHREAD_MUTEX_INITIALIZER;
static DvrVisibility g_dvr_vis_snapshot;
static float g_dvr_vis_views[2][12],g_dvr_vis_tangents[2][4];
static float g_dvr_vis_near,g_dvr_vis_far,g_dvr_vis_pad;

static long g_dvr_vis_frame=-1;
static int g_dvr_vis_capture_scope;
static void dvr_publish_visibility(const float view[2][12],const float tan[2][4],float n,float f,float pad){
    extern long g_plat_frames;
    DvrVisibility b;
    if(!dvr_visibility_build(&b,view,tan,n,f,pad))return;
    pthread_mutex_lock(&g_dvr_vis_lock);
    g_dvr_vis_snapshot=b;g_dvr_vis_frame=g_plat_frames;
    g_dvr_vis_capture_scope=0;
    memcpy(g_dvr_vis_views,view,sizeof g_dvr_vis_views);
    memcpy(g_dvr_vis_tangents,tan,sizeof g_dvr_vis_tangents);
    g_dvr_vis_near=n;g_dvr_vis_far=f;g_dvr_vis_pad=pad;

    pthread_mutex_unlock(&g_dvr_vis_lock);
}
static void dvr_publish_capture_scope(const float *left,const float *right){
    extern long g_plat_frames;
    if(!dvr_vis_rigid(left)||!dvr_vis_rigid(right))return;
    pthread_mutex_lock(&g_dvr_vis_lock);
    g_dvr_vis_capture_scope=1;g_dvr_vis_frame=g_plat_frames;
    memcpy(g_dvr_vis_views[0],left,12*sizeof(float));
    memcpy(g_dvr_vis_views[1],right,12*sizeof(float));
    pthread_mutex_unlock(&g_dvr_vis_lock);
}

static uint64_t g_dvr_pose_sample_ns;
static int g_dvr_has_pose,g_dvr_scene_latched,g_dvr_scene_pose_valid;

static int (*g_dvr_begin)(DvrGlRing*,DvrGlRingFrame*);
static int (*g_dvr_finish)(DvrGlRing*,uint32_t,uint32_t,uint32_t);
static int (*g_dvr_finish_sample)(DvrGlRing*,uint32_t,uint32_t,uint32_t,const DvrWireSample*);
static int (*g_dvr_qpc)(uint64_t*,uint64_t*);
static uint32_t g_dvr_tick,g_dvr_tick_depth,g_dvr_tick_finished;
static uint64_t g_dvr_tick_input,g_dvr_tick_complete,g_dvr_tick_hz;
static int32_t g_dvr_tick_area=-1;
static DvrSceneCamera g_dvr_scene_camera;
static int g_dvr_live_temporal;
static int (*g_dvr_poll)(DvrGlRing*);
static int (*g_dvr_controls)(DvrGlRing*,uint32_t,uint32_t);
void plat_dvr_controls_snapshot(uint32_t*,uint32_t*);
extern int dvr_scene_worker_start(const char*,uint32_t,uint32_t) __attribute__((weak));
extern void dvr_scene_worker_controls(uint32_t,uint32_t) __attribute__((weak));
static SDL_SharedObject *g_dvr_module;
static int dvr_trace_clock(uint64_t *q,uint64_t *hz){
    if(g_dvr_qpc)return g_dvr_qpc(q,hz);
    *q=SDL_GetPerformanceCounter();*hz=SDL_GetPerformanceFrequency();
    return *q&&*hz;
}
static int dvr_game_trace_enabled(void){
    static int enabled=-1;
    if(enabled<0){const char *e=getenv("ALBW_DVR_FRAME_TRACE");enabled=e&&*e&&strcmp(e,"0");}
    return enabled;
}
static void dvr_direct_attach(void) {
    if (g_dvr_attempted || !on_gl_thread()) return;
    g_dvr_attempted=1;
    const char *p=getenv("ALBW_DVR_RING_PID"), *h=getenv("ALBW_DVR_RING_HANDLE");
    if (!p || !h) return;
    /* The host launches the game with its own absolute DLL path. */
    const char *dll=getenv("ALBW_DVR_RING_DLL");
    if (!dll || !*dll) return;
    g_dvr_module=SDL_LoadObject(dll);
    if (!g_dvr_module) { fprintf(stderr,"DVR_DIRECT: DLL load failed: %s\n",SDL_GetError());return; }
    DvrGlRing *(*attach)(uint32_t,uint32_t)=(void*)SDL_LoadFunction(g_dvr_module,"dvr_gl_ring_attach");
    g_dvr_begin=(void*)SDL_LoadFunction(g_dvr_module,"dvr_gl_ring_try_begin");
    g_dvr_finish=(void*)SDL_LoadFunction(g_dvr_module,"dvr_gl_ring_finish");
    g_dvr_finish_sample=(void*)SDL_LoadFunction(g_dvr_module,"dvr_gl_ring_finish_sample");
    g_dvr_qpc=(void*)SDL_LoadFunction(g_dvr_module,"dvr_gl_ring_qpc");
    if(dvr_scene_producer_enabled()){
        /* The independent renderer is the single transport owner.
           The native tick only borrows the DLL's shared clock function. */
        int worker=g_dvr_qpc&&dvr_scene_worker_start&&dvr_scene_worker_start(dll,
            (uint32_t)strtoul(p,NULL,10),(uint32_t)strtoul(h,NULL,10));
        fprintf(stderr,"DVR_SCENE_CLOCK: qpc=%d worker=%d\n",g_dvr_qpc!=NULL,worker);
        return;
    }
    g_dvr_poll=(void*)SDL_LoadFunction(g_dvr_module,"dvr_gl_ring_poll");
    g_dvr_controls=(void*)SDL_LoadFunction(g_dvr_module,"dvr_gl_ring_controls");
    if (!attach || !g_dvr_begin || !g_dvr_finish || !g_dvr_poll || !g_dvr_controls) return;
    if(!g_dvr_finish_sample||!g_dvr_qpc)return;
    const char *temporal=getenv("ALBW_DVR_TEMPORAL_LIVE");
    g_dvr_live_temporal=temporal&&!strcmp(temporal,"1");
    g_dvr_ring=attach((uint32_t)strtoul(p,NULL,10),(uint32_t)strtoul(h,NULL,10));
    fprintf(stderr,"DVR_DIRECT: native GL ring %s\n",g_dvr_ring?"attached":"failed");
}
/* Explicit acceptance fixture only. A single bounded game-thread stall
 * is injected between ticks, before input and native simulation for that
 * tick. Receipt times come from the same QPC clock as scene endpoints. */
static void dvr_scene_fixture_game_stall(uint32_t tick) {
    static int checked;
    static uint32_t at,ms;
    if(!checked){
        checked=1;
        const char *fixture=getenv("ALBW_DVR_XR_TEST_FIXTURE");
        if(fixture&&!strcmp(fixture,"1")){
            const char *s=getenv("ALBW_DVR_XR_TEST_GAME_STALL_AT");
            const char *d=getenv("ALBW_DVR_XR_TEST_GAME_STALL_MS");
            unsigned long a=s?strtoul(s,NULL,10):0;
            unsigned long m=d?strtoul(d,NULL,10):250;
            if(a>0&&a<UINT32_MAX&&m>=100&&m<=2000){at=(uint32_t)a;ms=(uint32_t)m;}
        }
    }
    if(at!=tick||!ms||!g_dvr_qpc)return;
    at=0;
    uint64_t q0=0,q1=0,h0=0,h1=0;
    if(g_dvr_qpc(&q0,&h0)<=0||!h0)return;
    SDL_Delay(ms);
    if(g_dvr_qpc(&q1,&h1)>0&&h0==h1&&q1>=q0)
        fprintf(stderr,"DVR_XR_GAME_STALL: tick=%u start=%llu end=%llu hz=%llu requested_ms=%u\n",
            tick,(unsigned long long)q0,(unsigned long long)q1,(unsigned long long)h0,ms);
}
void albw_gfx_dvr_tick_begin(void){
    if(!on_gl_thread())return;
    dvr_direct_attach();
    if(!g_dvr_ring&&!(dvr_scene_producer_enabled()&&g_dvr_qpc)&&!dvr_game_trace_enabled())return;
    if(g_dvr_tick_depth++==0){
        if(g_dvr_tick!=UINT32_MAX)g_dvr_tick++;
        g_dvr_tick_finished=0;g_dvr_tick_input=0;g_dvr_tick_complete=0;g_dvr_tick_hz=0;g_dvr_tick_area=-1;
        memset(&g_dvr_scene_camera,0,sizeof g_dvr_scene_camera);
        if(dvr_scene_producer_enabled()){
            uint32_t control,reset;
            plat_dvr_controls_snapshot(&control,&reset);
            if(dvr_scene_worker_controls)dvr_scene_worker_controls(control,reset);
            dvr_scene_fixture_game_stall(g_dvr_tick);
        }
    }
}
void albw_gfx_dvr_tick_end(void){
    if(on_gl_thread()&&g_dvr_tick_depth)g_dvr_tick_depth--;
}
void albw_gfx_dvr_input_sample(void){
    if(!on_gl_thread()||!g_dvr_tick_depth)return;
    uint64_t q=0,hz=0;
    if(dvr_trace_clock(&q,&hz)>0&&(!g_dvr_tick_hz||g_dvr_tick_hz==hz)){
        g_dvr_tick_input=q;g_dvr_tick_hz=hz;
    }
}
static void dvr_tick_resolved(void){
    if(!on_gl_thread()||g_dvr_tick_depth!=1||!g_dvr_tick||g_dvr_tick==UINT32_MAX||g_dvr_tick_finished==g_dvr_tick)return;
    uint64_t q=0,hz=0;
    extern int32_t albw_perf_area_key(void) __attribute__((weak));
    if(dvr_trace_clock(&q,&hz)<=0||!hz||(g_dvr_tick_hz&&g_dvr_tick_hz!=hz)||q<g_dvr_tick_input)return;
    g_dvr_tick_finished=g_dvr_tick;g_dvr_tick_complete=q;g_dvr_tick_hz=hz;
    g_dvr_tick_area=albw_perf_area_key?albw_perf_area_key():-1;
    albw_perf_dvr_simulation(g_dvr_tick,g_dvr_tick_area,g_dvr_tick_input,g_dvr_tick_complete,hz);
}
extern void func_003E1E9C(float*,float,float,float,float,float,float);
/* Offline regression camera: same native projection builder and stereo
 * convergence anchor as the live XR path. Never substitutes fake poses in
 * a live ring session. A fixed symmetric 90-degree optical frustum is
 * deliberately used so test images are reproducible without a headset. */
static long g_dvr_sweep_frame=-1;
static int g_dvr_sweep_valid;
static float g_dvr_sweep_tan[2][4];
static int dvr_sweep_pair(float *pl,float *vl,float *pr,float *vr,float convergence){
    extern long g_plat_frames;
    static int initialized,enabled;
    static float pitch,yaw,distance,target[3];
    static int targeted,player_camera;
    static long from;
    if(!initialized){
        const char *e=getenv("ALBW_DVR_SWEEP_CAMERA"),*f=getenv("ALBW_DVR_SWEEP_FROM");
        initialized=1;
        if(e && getenv("ALBW_DVR_NATIVE_STEREO") &&
           sscanf(e,"%f,%f,%f",&pitch,&yaw,&distance)==3 &&
           isfinite(pitch)&&isfinite(yaw)&&isfinite(distance)&&
           fabsf(pitch)<=60.f&&fabsf(yaw)<=180.f&&distance>=.35f&&distance<=3.5f){
            pitch*=.01745329252f;yaw*=.01745329252f;
            from=f?atol(f):0;enabled=1;
            /* Optional world-space inspection point, diagnostic only.
             * Never alter the live XR path or the game's actor position.
             * Refuse malformed targets instead of silently testing a
             * different camera than the evidence describes. */
            const char *t=getenv("ALBW_DVR_SWEEP_TARGET");
            if(t){
                int used=0;
                if(sscanf(t,"%f,%f,%f%n",target,target+1,target+2,&used)!=3||
                   !used||t[used]||!dvr_finite_floats(target,3)||
                   fabsf(target[0])>512.f||fabsf(target[1])>512.f||fabsf(target[2])>512.f){
                    fprintf(stderr,"DVR_SWEEP_TARGET_INVALID: expected finite native world x,y,z within 512 units\n");
                    enabled=0;
                }else targeted=1;
            }
            const char *pc=getenv("ALBW_DVR_SWEEP_PLAYER_CAMERA");
            player_camera=pc&&strcmp(pc,"0");
            if(player_camera&&(targeted||yaw!=0.f)){
                fprintf(stderr,"DVR_SWEEP_PLAYER_CAMERA_INVALID: requires yaw=0 and no fixed target\n");
                enabled=0;
            }
        }
    }
    if(!enabled||g_plat_frames<from||!isfinite(convergence)||convergence<=.01f||
       !dvr_finite_floats(vl,12)||!dvr_finite_floats(vr,12))return 0;
    if(player_camera)dvr_camera_inputs();
    float scale=dvr_world_metres_per_unit(convergence,player_camera?g_dvr_world_scale:1.f);
    if(!isfinite(scale)||scale<.0001f||scale>100.f)return 0;
    float base[12],rot[12],stage[12],view[2][12],proj[2][16];
    for(int i=0;i<12;i++)base[i]=.5f*(vl[i]+vr[i]);
    base[11]+=convergence;
    float applied=pitch;
    float pan_x=0,pan_y=0;
    if(player_camera){
        /* Exercise the same placement as tracked VR with fixed symmetric
         * synthetic eyes. The legacy sweep (including matched performance
         * and target inspection poses) keeps its original camera exactly. */
        applied=dvr_camera_effective_pitch(base,pitch);
        if(!dvr_camera_stage(base,applied,scale,g_dvr_player_valid?g_dvr_player:NULL,stage))return 0;
        plat_dvr_pan_snapshot(&pan_x,&pan_y);
        stage[3]+=pan_x;stage[7]+=pan_y;stage[11]-=distance;
    }else{
        double anchor[3];
        if(targeted){
            for(int i=0;i<3;i++)anchor[i]=target[i];
        }else{
            double inv[12];
            if(!dvr_inv34(base,inv))return 0;
            anchor[0]=inv[3];anchor[1]=inv[7];anchor[2]=inv[11];
        }
        float cy=cosf(yaw),sy=sinf(yaw),cp=cosf(pitch),sp=sinf(pitch);
        for(int row=0;row<3;row++){
            float *a=base+4*row,*b=rot+4*row;
            b[0]=a[0]*cy-a[2]*sy;b[1]=a[1];b[2]=a[0]*sy+a[2]*cy;
            b[3]=(float)-(b[0]*anchor[0]+b[1]*anchor[1]+b[2]*anchor[2]);
        }
        for(int j=0;j<4;j++){
            stage[j]=rot[j];
            stage[4+j]=cp*rot[4+j]-sp*rot[8+j];
            stage[8+j]=sp*rot[4+j]+cp*rot[8+j];
        }
        stage[11]-=distance/scale;
    }
    float n=.025f/scale,f=50.f/scale;
    for(int e=0;e<2;e++){
        if(player_camera){
            const float eye[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, e?-.032f:.032f,0,0,1};
            dvr_camera_eye(stage,eye,scale,view[e]);
        }else{
            memcpy(view[e],stage,sizeof stage);
            view[e][3]+=(e?-.032f:.032f)/scale;
        }
        /* Match the native and live-wire left,right,down,up order.
         * Reversing Y flips face winding in the offline optical raster. */
        func_003E1E9C(proj[e],-n,n,-n,n,n,f);
        if(!dvr_finite_floats(view[e],12)||!dvr_finite_floats(proj[e],16))return 0;
    }
    if(g_dvr_sweep_frame!=g_plat_frames){
        dvr_update_incline(vl,vr,applied);
        if(player_camera)dvr_camera_trace(base,stage,scale,pan_x,pan_y,distance,pitch,applied,1);
        if(player_camera&&(g_plat_frames%120==0||g_dvr_world_scale!=1.f)){
            static float last_scale=-1.f;
            if(last_scale!=g_dvr_world_scale||g_plat_frames%120==0){
                last_scale=g_dvr_world_scale;
                fprintf(stderr,"DVR_WORLD_SCALE: f=%ld multiplier=%.6f metres_per_unit=%.8f distance=%.6f\n",g_plat_frames,g_dvr_world_scale,scale,distance);
            }
        }
        g_dvr_sweep_frame=g_plat_frames;g_dvr_sweep_valid=1;
        g_dvr_visibility_n=n;g_dvr_visibility_f=f;g_dvr_visibility_pad=.15f/scale;
        for(int e=0;e<2;e++){g_dvr_sweep_tan[e][0]=-1;g_dvr_sweep_tan[e][1]=1;g_dvr_sweep_tan[e][2]=-1;g_dvr_sweep_tan[e][3]=1;}
        dvr_publish_visibility(view,g_dvr_sweep_tan,n,f,g_dvr_visibility_pad);
        static int first;
        if(!first||g_plat_frames%120==0){
            first=1;
            uint32_t state=albw_dvr_incline_state(),bits=dvr_incline_selected_bits(state,1);
            float ratio;memcpy(&ratio,&bits,sizeof ratio);
            fprintf(stderr,"DVR_SWEEP_CAMERA: f=%ld pitch=%.3f yaw=%.3f distance=%.3f convergence=%.3f ratio=%.5f zelda_only=%d\n",
                g_plat_frames,pitch*57.2957795f,yaw*57.2957795f,distance,convergence,ratio,(state&DVR_INCLINE_ZELDA_ONLY)!=0);
            fprintf(stderr,"DVR_SWEEP_PROJECTION: f=%ld native_diag=%.6f/%.6f,%.6f/%.6f optical_diag=%.6f/%.6f,%.6f/%.6f near=%.6f far=%.6f\n",g_plat_frames,pl[0],pl[5],pr[0],pr[5],proj[0][0],proj[0][5],proj[1][0],proj[1][5],n,f);
            if(targeted)fprintf(stderr,"DVR_SWEEP_TARGET: f=%ld xyz=%.6f,%.6f,%.6f distance=%.6f\n",
                g_plat_frames,target[0],target[1],target[2],distance);
        }
    }
    memcpy(pl,proj[0],sizeof proj[0]);memcpy(pr,proj[1],sizeof proj[1]);
    memcpy(vl,view[0],sizeof view[0]);memcpy(vr,view[1],sizeof view[1]);
    return 1;
}

/* The original camera routine constructs both eyes at once. We retain
 * the authored default framing and replace only the camera matrices.
 * User pitch rotates at Link's height and dialogue pitch is relative to
 * the underlying follow-camera elevation. Use the native frustum builder.
 * Initial scale preserves the original convergence distance at 1.35 m.
 * No extra simulation or replay pass. */
void albw_dvr_camera_pair(float *pl,float *vl,float *pr,float *vr,float convergence) {
    if (!on_gl_thread()) return;
    dvr_direct_attach();
    if(dvr_scene_producer_enabled()){
        /* Keep authored native camera/desktop untouched. The independent
           renderer applies its own actual headset request to this stage. */
        if(!g_dvr_tick_depth||g_dvr_scene_camera.valid||!isfinite(convergence)||convergence<=.01f||
           !dvr_finite_floats(vl,12)||!dvr_finite_floats(vr,12)||
           !dvr_finite_floats(pl,16)||!dvr_finite_floats(pr,16))return;
        DvrGlSpatial sp;plat_dvr_spatial_snapshot(&sp);dvr_camera_inputs();
        float scale=dvr_world_metres_per_unit(convergence,g_dvr_world_scale);
        if(!isfinite(scale)||scale<.0001f||scale>100.f||
           !isfinite(sp.world_pitch_rad)||!isfinite(sp.world_distance_m)||sp.world_distance_m<=0)return;
        float base[12],stage[12];
        for(int j=0;j<12;j++)base[j]=.5f*(vl[j]+vr[j]);
        base[11]+=convergence;
        float applied=dvr_camera_effective_pitch(base,sp.world_pitch_rad);
        if(!dvr_camera_stage(base,applied,scale,g_dvr_player_valid?g_dvr_player:NULL,stage))return;
        float pan_x=0,pan_y=0;plat_dvr_pan_snapshot(&pan_x,&pan_y);
        stage[3]+=pan_x;stage[7]+=pan_y;stage[11]-=sp.world_distance_m;
        memcpy(g_dvr_scene_camera.authored_view[0],vl,12*sizeof(float));
        memcpy(g_dvr_scene_camera.authored_view[1],vr,12*sizeof(float));
        memcpy(g_dvr_scene_camera.authored_projection[0],pl,16*sizeof(float));
        memcpy(g_dvr_scene_camera.authored_projection[1],pr,16*sizeof(float));
        memcpy(g_dvr_scene_camera.world_to_seated,stage,sizeof stage);
        g_dvr_scene_camera.metres_per_unit=scale;g_dvr_scene_camera.convergence=convergence;
        g_dvr_scene_camera.near_native=.025f/scale;g_dvr_scene_camera.far_native=50.f/scale;
        g_dvr_scene_camera.valid=1;
        dvr_publish_capture_scope(vl,vr);
        return;
    }
    if (!g_dvr_ring || g_dvr_ring_fault){
        if(!g_dvr_ring && dvr_sweep_pair(pl,vl,pr,vr,convergence))return;
        /* Opt-in offline test uses the same authored camera matrices.
         * Never modify the camera or simulate gamepad input here. */
        const char *probe=getenv("ALBW_DVR_INCLINE_PROBE");
        extern long g_plat_frames;
        if(!g_dvr_ring&&probe&&dvr_finite_floats(vl,12)&&dvr_finite_floats(vr,12)){
            static long frame=-1;
            if(frame!=g_plat_frames){
                frame=g_plat_frames;
                extern void albw_x87_guard(const char *,void *);
                albw_x87_guard("diorama inclination probe",__builtin_return_address(0));
                char *end=NULL;float pitch=strtof(probe,&end);
                if(end!=probe&&!*end&&isfinite(pitch))dvr_update_incline(vl,vr,pitch*.01745329252f);
                else dvr_store_incline(1.f,0);
            }
        }else if(g_dvr_ring||g_dvr_sweep_frame!=g_plat_frames)dvr_store_incline(1.f,0);
        return;
    }
    // One prediction per whole native scene. Never claim a new pose
    // halfway through the game's several camera constructions.
    if (!g_dvr_scene_latched) {
        g_dvr_scene_latched=1;g_dvr_scene_pose_valid=0;g_dvr_camera_count=0;
        dvr_store_incline(1.f,0);
        int got=g_dvr_begin(g_dvr_ring,&g_dvr_frame);
        if (got<0) { g_dvr_ring_fault=1;return; }
        if (got) {
            g_dvr_active=1;
            g_dvr_pose_sample_ns=SDL_GetTicksNS();g_dvr_has_pose=1;
        }
        g_dvr_scene_pose_valid=g_dvr_has_pose &&
             SDL_GetTicksNS()-g_dvr_pose_sample_ns<=100000000ull;
    }
    if(!g_dvr_scene_pose_valid)return;
    if (!isfinite(convergence) || convergence<=.01f || !dvr_finite_floats(vl,12) || !dvr_finite_floats(vr,12)) return;
    const DvrWireRequest *q=&g_dvr_frame.request;
    DvrGlSpatial sp;plat_dvr_spatial_snapshot(&sp);
    dvr_camera_inputs();
    float scale=dvr_world_metres_per_unit(convergence,g_dvr_world_scale);
    if (!isfinite(scale) || scale<.0001f || scale>100.f) return;
    float pitch=sp.world_pitch_rad;
    float dist=sp.world_distance_m;
    if (!isfinite(pitch) || !isfinite(dist) || dist<=0) return;
    float base[12],stage[12],view[2][12],proj[2][16];
    for(int j=0;j<12;++j)base[j]=.5f*(vl[j]+vr[j]);
    base[11]+=convergence;
    float applied=dvr_camera_effective_pitch(base,pitch);
    if(!dvr_camera_stage(base,applied,scale,g_dvr_player_valid?g_dvr_player:NULL,stage))return;
    float pan_x=0,pan_y=0;
    plat_dvr_pan_snapshot(&pan_x,&pan_y);
    stage[3]+=pan_x;stage[7]+=pan_y;
    stage[11]-=dist;
    for (int eye=0;eye<2;++eye) {
        if (!dvr_finite_floats(q->view[eye],16) || !dvr_finite_floats(q->fov[eye],4)) return;
        dvr_camera_eye(stage,q->view[eye],scale,view[eye]);
        /* Use the host's exact asymmetric FOV with physical near/far
           converted to native view units. The native caller applies its
           original Z sign and LCD rotation after this boundary. */
        const float *f=q->fov[eye];
        float n=.025f/scale,far_z=50.f/scale;
        func_003E1E9C(proj[eye],n*tanf(f[0]),n*tanf(f[1]),n*tanf(f[2]),n*tanf(f[3]),n,far_z);
        if (!dvr_finite_floats(proj[eye],16)||!dvr_finite_floats(view[eye],12))return;
    }
    if(!g_dvr_camera_count){
        dvr_update_incline(vl,vr,applied);
        dvr_camera_trace(base,stage,scale,pan_x,pan_y,dist,pitch,applied,0);
        static float last_scale=-1.f;
        extern long g_plat_frames;
        if(last_scale!=g_dvr_world_scale){
            last_scale=g_dvr_world_scale;
            fprintf(stderr,"DVR_WORLD_SCALE: f=%ld multiplier=%.6f metres_per_unit=%.8f distance=%.6f\n",g_plat_frames,g_dvr_world_scale,scale,dist);
        }
    }
    memcpy(pl,proj[0],sizeof proj[0]);memcpy(pr,proj[1],sizeof proj[1]);
    memcpy(vl,view[0],sizeof view[0]);memcpy(vr,view[1],sizeof view[1]);
    if(!g_dvr_camera_count){
        g_dvr_visibility_n=.025f/scale;g_dvr_visibility_f=50.f/scale;
        /* Conservative render-only expansion around both current frusta.
           Do not replace the native room submesh traversal. */
        float margin=.15f;
        const char *vm=getenv("ALBW_DVR_CULL_PAD_M");
        if(vm){float x=strtof(vm,NULL);if(isfinite(x)&&x>=.12f&&x<=3.f)margin=x;}
        g_dvr_visibility_pad=margin/scale;
        float tangent[2][4];
        for(int e=0;e<2;e++)for(int j=0;j<4;j++)tangent[e][j]=tanf(q->fov[e][j]);
        dvr_publish_visibility(view,tangent,g_dvr_visibility_n,g_dvr_visibility_f,g_dvr_visibility_pad);
    }
    ++g_dvr_camera_count;
}

/* Called at TaskRender's draw visibility boundary after update_views.
 * The native camera objects supply the MAIN eye transforms (not the
 * last ancillary stereo constructor). Worker sees only the copied
 * native visibility packet, never the live request or GL state. */
/* Native registration and optical terrain submission have DIFFERENT
 * contracts. The local envelope must never depend on head yaw. */
extern int albw_neighbour_local_bounds(float box[6]) __attribute__((weak));
int albw_dvr_draw_visibility(void *packet,const float *left,const float *right,void *optical){
    const char *off=getenv("ALBW_DVR_VISIBILITY");
    if(off&&off[0]=='0'&&!off[1])return 0;
    extern long g_plat_frames;
    DvrVisibility b={0};
    float views[2][12],tan[2][4],n=0,f=0,pad=0;
    long age=-1;
    int capture_scope=0;
    pthread_mutex_lock(&g_dvr_vis_lock);
    age=g_plat_frames-g_dvr_vis_frame;
    int valid=g_dvr_vis_frame>=0&&age>=0&&age<=2;
    if(valid){
        capture_scope=g_dvr_vis_capture_scope;
        b=g_dvr_vis_snapshot;
        memcpy(views,g_dvr_vis_views,sizeof views);
        memcpy(tan,g_dvr_vis_tangents,sizeof tan);
        n=g_dvr_vis_near;f=g_dvr_vis_far;pad=g_dvr_vis_pad;
    }
    pthread_mutex_unlock(&g_dvr_vis_lock);
    float local[6];
    int protect=albw_neighbour_local_bounds&&albw_neighbour_local_bounds(local);
    if(dvr_scene_producer_enabled()){
        int admitted=valid&&capture_scope&&dvr_visibility_capture_scope(&b,views,left,right);
        if(optical)*((DvrVisibility *)optical)=admitted?b:(DvrVisibility){0};
        /* Preserve authored room registration; only the already eligible
           render submission receives the head-independent draw scope. */
        if(protect){
            DvrVisibility local_packet;memcpy(&local_packet,packet,sizeof local_packet);
            if(local_packet.plane_count<=6){dvr_visibility_include_box(&local_packet,local);memcpy(packet,&local_packet,0x7a);}
        }
        static unsigned scope_reports;
        if(scope_reports++%120==0)fprintf(stderr,"DVR_CAPTURE_VISIBILITY: f=%ld matched=%d age=%ld local=%d\n",
            g_plat_frames,admitted,age,protect);
        return admitted;
    }
    float difference=0;
    int matched=0;
    if(valid&&left&&right&&dvr_vis_rigid(left)&&dvr_vis_rigid(right)){
        float direct=0,swap=0;
        for(int j=0;j<12;j++){
            float weight=j%4==3?.1f:1.f;
            direct=fmaxf(direct,weight*fmaxf(fabsf(left[j]-views[0][j]),fabsf(right[j]-views[1][j])));
            swap=fmaxf(swap,weight*fmaxf(fabsf(right[j]-views[0][j]),fabsf(left[j]-views[1][j])));
        }
        difference=fminf(direct,swap);
        /* Use the actual camera objects if they correspond to the optical
         * producer, not the wrong camera or an inverse matrix. */
        if(difference<.02f){
            memcpy(views[0],direct<=swap?left:right,sizeof views[0]);
            memcpy(views[1],direct<=swap?right:left,sizeof views[1]);
            matched=dvr_visibility_build(&b,views,tan,n,f,pad);
        }
    }
    if(optical)memcpy(optical,&b,sizeof b);
    if(!valid){
        /* Never apply a stale or fabricated head frustum. The caller's
         * authored native packet is intact. Protect the local area even
         * when the presenter is paused or the latest pose is missing. */
        if(!protect)return 0;
        memcpy(&b,packet,sizeof b);
        if(b.plane_count>6)return 0;
    }
    if(protect)dvr_visibility_include_box(&b,local);
    memcpy(packet,&b,0x7a);
    static unsigned reports;
    if(reports++%120==0)fprintf(stderr,"DVR_VIEW_VISIBILITY: f=%ld optical=%d age=%ld matched=%d error=%.5f local=%d bounds %.2f %.2f %.2f to %.2f %.2f %.2f planes=%u\n",
        g_plat_frames,valid,age,matched,difference,protect,b.box[0],b.box[1],b.box[2],b.box[3],b.box[4],b.box[5],b.plane_count);
    return valid;
}
void plat_dvr_panel_snapshot(int *bottom,float *x,float *y);
static int dvr_direct_panel_enabled(void){
    const char *e=getenv("ALBW_DVR_PANEL");
    return g_dvr_active && !g_dvr_ring_fault && (!e || strcmp(e,"0"));
}
static int dvr_scene_tick_info(DvrScenePacketInfo *i){
    if(!i||g_dvr_tick_depth!=1||!g_dvr_tick||g_dvr_tick_finished!=g_dvr_tick||
       !g_dvr_tick_input||!g_dvr_tick_complete||!g_dvr_tick_hz||g_dvr_tick_area<0)return 0;
    memset(i,0,sizeof *i);
    i->tick=g_dvr_tick;i->tick_input_qpc=g_dvr_tick_input;i->tick_complete_qpc=g_dvr_tick_complete;
    i->qpc_hz=g_dvr_tick_hz;i->area=g_dvr_tick_area;i->camera=g_dvr_scene_camera;
    const char *e=getenv("ALBW_DVR_PANEL");i->panel_enabled=!e||strcmp(e,"0");
    int bottom=0;float x=160,y=120;plat_dvr_panel_snapshot(&bottom,&x,&y);
    i->panel_bottom=bottom;i->panel_cursor_x=x;i->panel_cursor_y=y;
    return 1;
}
static DvrDesktopProvenance dvr_desktop_provenance(uint64_t serial,const void *mem,uint64_t scene){
    DvrDesktopProvenance p={.serial=serial,.mem=mem,.scene=scene,.mode=1};
    if(dvr_scene_producer_enabled())p.mode=3;
    else if(g_dvr_camera_count&&g_dvr_scene_pose_valid){
        p.mode=2;p.pose_epoch=g_dvr_frame.request.ticket.epoch;p.pose_serial=g_dvr_frame.request.ticket.serial;
    }
    return p;
}
static void dvr_direct_publish(int valid,const unsigned tex[2],unsigned bottom_tex){
    if (!g_dvr_ring || g_dvr_ring_fault) return;
    if (g_dvr_active) {
        int good=valid && g_dvr_camera_count &&
            render_dvr_copy_native_pair(tex,g_dvr_frame.texture,g_dvr_frame.width,g_dvr_frame.height);
        uint32_t flags=good?DVR_PAIR_COMPLETE:0;
        int bottom=0;float x=160,y=120;
        plat_dvr_panel_snapshot(&bottom,&x,&y);
        if(good && dvr_direct_panel_enabled() &&
           render_dvr_copy_panel(g_dvr_frame.texture[2],g_dvr_frame.width[2],g_dvr_frame.height[2],bottom,bottom_tex,x,y))
            flags|=DVR_HUD_VALID|(bottom?DVR_PANEL_BOTTOM:0);
        ++g_dvr_scene;
        if(g_dvr_scene==1 || g_dvr_scene%120==0){
            unsigned counts[3];render_dvr_panel_counts(counts);
            fprintf(stderr,"DVR_PANEL: flags=%u layouts=%u/%u rejected=%u bottom=%d tex=%u\n",
                    flags,counts[0],counts[1],counts[2],bottom,bottom_tex);
        }
        DvrWireSample sample={0};
        /* Current live fallback is the actual native raster. An unproven
           fractional scene is never relabelled with a newer pose ticket. */
        if(good&&g_dvr_tick_depth==1&&g_dvr_tick_finished==g_dvr_tick&&g_dvr_tick&&g_dvr_tick_area>=0){
            sample.prev_tick=sample.curr_tick=g_dvr_tick;sample.alpha_q16=65536;
            sample.area=g_dvr_tick_area;sample.pose=g_dvr_frame.request.ticket;
            sample.mode=g_dvr_live_temporal?DVR_SAMPLE_FALLBACK:DVR_SAMPLE_NATIVE;
        }
        int finish_ok=g_dvr_finish_sample(g_dvr_ring,(uint32_t)g_dvr_scene,(uint32_t)(g_dvr_scene>>32),flags,&sample)>=0;
        if(!finish_ok)g_dvr_ring_fault=1;
        albw_perf_dvr_pair(g_dvr_frame.request.ticket.epoch,g_dvr_frame.request.ticket.serial,
            g_dvr_frame.request.ticket.time_lo,g_dvr_frame.request.ticket.time_hi,
            (unsigned long long)g_dvr_scene,flags,g_dvr_camera_count,finish_ok);
        if(finish_ok&&good&&sample.mode)albw_perf_dvr_sample(sample.pose.epoch,sample.pose.serial,
            sample.prev_tick,sample.curr_tick,sample.alpha_q16,sample.mode==DVR_SAMPLE_FALLBACK?'F':'N',sample.area,
            sample.pose.time_lo,sample.pose.time_hi);
        if(g_dvr_scene==1 || g_dvr_scene%120==0)
            fprintf(stderr,"DVR_DIRECT: scene=%llu ticket=%u cameras=%d complete=%d\n",(unsigned long long)g_dvr_scene,g_dvr_frame.request.ticket.serial,g_dvr_camera_count,good);
        g_dvr_active=0;g_dvr_camera_count=0;
    }
    g_dvr_scene_latched=0;g_dvr_scene_pose_valid=0;g_dvr_camera_count=0;
    uint32_t control,reset;
    plat_dvr_controls_snapshot(&control,&reset);
    if(!g_dvr_ring_fault && g_dvr_controls(g_dvr_ring,control,reset)<0)g_dvr_ring_fault=1;
    if(!g_dvr_ring_fault && g_dvr_poll(g_dvr_ring)<0)g_dvr_ring_fault=1;
}
#else
void albw_gfx_dvr_tick_begin(void){}
void albw_gfx_dvr_tick_end(void){}
void albw_gfx_dvr_input_sample(void){}
static void dvr_tick_resolved(void){}
void albw_dvr_camera_pair(float *pl,float *vl,float *pr,float *vr,float convergence) {
    (void)pl;(void)vl;(void)pr;(void)vr;(void)convergence;
}
int albw_dvr_draw_visibility(void *packet,const float *left,const float *right,void *optical){
    (void)packet;(void)left;(void)right;(void)optical;return 0;
}
static int dvr_direct_panel_enabled(void){return 0;}
static int dvr_scene_tick_info(DvrScenePacketInfo *i){(void)i;return 0;}
static DvrDesktopProvenance dvr_desktop_provenance(uint64_t serial,const void *mem,uint64_t scene){
    return (DvrDesktopProvenance){.serial=serial,.mem=mem,.scene=scene,.mode=1};
}
static void dvr_direct_publish(int valid,const unsigned tex[2],unsigned bottom_tex) {(void)valid;(void)tex;(void)bottom_tex;}
#endif
void albw_gfx_run_early_submission(uint32_t top_dbuf_id, uint32_t right_dbuf_id, uint32_t bottom_dbuf_id) {
    static int native_stereo = -1, dump_at, replay_at, temporal_at, temporal_previous_interp;
    if (native_stereo < 0) {
        const char *e = getenv("ALBW_DVR_NATIVE_STEREO");
        native_stereo = dvr_scene_producer_enabled()||(e && e[0] == '1' && e[1] == '\0');
        e = getenv("ALBW_DVR_NATIVE_DUMP_AT");
        dump_at = e ? atoi(e) : 0;
        e = getenv("ALBW_DVR_REPLAY_PAIR_AT");
        replay_at = e ? atoi(e) : 0;
        e=getenv("ALBW_DVR_TEMPORAL_AT");
        temporal_at=e?atoi(e):0;
        if(temporal_at>1 && native_stereo){interp_temporal_set_probe(temporal_at);replay_at=0;}
    }
    if (!on_gl_thread() || (!native_stereo && !interp_enabled())) {
        func_00601390();
        func_00601600();
        dvr_tick_resolved();
        return;
    }
    if (native_stereo) {
        /* Use the game's ORIGINAL two-eye rendering and display transfers.
           Do not run extra replay or change either native camera here. */
        static uint64_t frames, paired, missing;
        const int scene_mode=dvr_scene_producer_enabled();
        const int capture_pair = !scene_mode&&replay_at > 0 && frames+1 == (uint64_t)replay_at;
        const int temporal_pair=!scene_mode&&temporal_at>1&&(frames+1==(uint64_t)temporal_at-1||frames+1==(uint64_t)temporal_at);
        const int previous_interp = capture_pair ? interp_enabled() : 0;
        uint64_t before_l = albw_gfx_dbuf_serial(top_dbuf_id);
        uint64_t before_r = albw_gfx_dbuf_serial(right_dbuf_id);
        uint64_t before_b = albw_gfx_dbuf_serial(bottom_dbuf_id);
        const int offline_probe=getenv("ALBW_DVR_HUD_OFFLINE_PROBE")!=NULL;
        render_dvr_panel_begin(!scene_mode&&(dvr_direct_panel_enabled()||offline_probe));
        int scene_capture=0;
        if(scene_mode){
            extern long g_plat_frames;
            extern int32_t albw_perf_area_key(void) __attribute__((weak));
            scene_capture=dvr_scene_capture_begin((uint32_t)(frames+1),g_plat_frames,
                albw_perf_area_key?albw_perf_area_key():-1);
        }
        if (capture_pair) { interp_set_enabled(1); interp_submission_begin((uint32_t)(frames+1)); }
        if(temporal_pair){
            extern long g_plat_frames;
            extern int32_t albw_perf_area_key(void) __attribute__((weak));
            if(frames+1==(uint64_t)temporal_at-1)temporal_previous_interp=interp_enabled();
            interp_set_enabled(1);interp_submission_begin((uint32_t)(frames+1));
            interp_temporal_capture_begin(g_plat_frames,albw_perf_area_key?albw_perf_area_key():-1);
        }
        func_00601390();
        func_00601600();
        dvr_tick_resolved();
        render_dvr_panel_end();
        const void *mem[2] = {0},*bottom_mem=NULL;
        uint64_t serial[2] = {0};
        lock();
        const DisplayBuffer *left = dbuf_find(top_dbuf_id);
        const DisplayBuffer *right = dbuf_find(right_dbuf_id);
        if (left && left->written && left->serial != before_l) {
            mem[0] = left->mem; serial[0] = left->serial;
        }
        if (right && right->written && right->serial != before_r) {
            mem[1] = right->mem; serial[1] = right->serial;
        }
        const DisplayBuffer *bot=dbuf_find(bottom_dbuf_id);
        bottom_mem=bot && bot->written && bot->serial!=before_b?bot->mem:G.shown_mem[1];
        unlock();
        ++frames;
        unsigned tex[2] = {0}; int w[2] = {0}, h[2] = {0};
        int ok = mem[0] && mem[1] && mem[0] != mem[1] &&
            render_dvr_display_image(mem[0], &tex[0], &w[0], &h[0]) &&
            render_dvr_display_image(mem[1], &tex[1], &w[1], &h[1]) &&
            tex[0] != tex[1] && w[0] == w[1] && h[0] == h[1];
        if (ok) ++paired; else ++missing;
        uint64_t published_scene=0;
        if(scene_capture){
            DvrScenePacketInfo info;
            if(ok&&dvr_scene_tick_info(&info)){
                if(dvr_scene_capture_seal((uintptr_t)mem[0],(uintptr_t)mem[1],(uintptr_t)bottom_mem,&info))
                    published_scene=dvr_scene_last_published_sequence();
            }
            else interp_submission_abort();
        }
        lock();
        for(unsigned eye=0;eye<2;eye++)if(serial[eye]&&mem[eye])
            g_desktop_provenance[serial[eye]%64]=dvr_desktop_provenance(serial[eye],mem[eye],published_scene);
        unlock();
        {
            extern long g_plat_frames;
            dvr_visual_capture_pair(g_plat_frames,frames,ok,top_dbuf_id,right_dbuf_id,serial,tex,w,h,render_dvr_dump_rgba);
        }
        if (capture_pair) {
            unsigned replay[2]={0,0}; InterpFallback why=INTERP_FB_NO_OUTPUT;
            int sealed=ok && interp_submission_seal_pair((uintptr_t)mem[0],(uintptr_t)mem[1]);
            if (!ok) interp_submission_abort();
            int replayed=sealed && interp_replay_native_pair(replay,&why);
            InterpFrameInfo info={0}; interp_debug_frame_info(0,&info);
            int l=0,r=0;
            if (replayed) {
                l=render_dvr_dump_rgba(replay[0],w[0],h[0],"dvr-replay-left.pam");
                r=render_dvr_dump_rgba(replay[1],w[1],h[1],"dvr-replay-right.pam");
            }
            fprintf(stderr,"DVR_REPLAY_PAIR: frame=%llu seal=%d replay=%d dump=%d/%d kept=%u draws=%u ext=%u arena=%zu vtx=%zu idx=%zu reason=%s\n",
                (unsigned long long)frames,sealed,replayed,l,r,info.kept,info.kept_draws,info.replayed_ext_draws,
                info.arena_bytes,info.vtx_bytes,info.idx_bytes,interp_fallback_name(sealed?why:info.why));
            interp_reset(); interp_set_enabled(previous_interp);
        }
        if(temporal_pair){
            int last=frames==(uint64_t)temporal_at;
            int sealed=ok&&interp_submission_seal_pair((uintptr_t)mem[0],(uintptr_t)mem[1]);
            if(!ok)interp_submission_abort();
            int l=0,r=0;
            if(ok){
                l=render_dvr_dump_rgba(tex[0],w[0],h[0],last?"dvr-temporal-curr-left.pam":"dvr-temporal-prev-left.pam");
                r=render_dvr_dump_rgba(tex[1],w[1],h[1],last?"dvr-temporal-curr-right.pam":"dvr-temporal-prev-right.pam");
            }
            fprintf(stderr,"DVR_TEMPORAL_ENDPOINT: pair=%llu seal=%d dump=%d/%d\n",(unsigned long long)frames,sealed,l,r);
            InterpFrameInfo info={0};interp_debug_frame_info(0,&info);
            fprintf(stderr,"DVR_TEMPORAL_CAPTURE: pair=%llu arena=%zu vtx=%zu idx=%zu raw_omitted=%llu ranges=%llu hits=%llu reused=%llu copied=%llu capture_ms=%.3f closure_ms=%.3f upload_ms=%.3f\n",
                (unsigned long long)frames,info.arena_bytes,info.vtx_bytes,info.idx_bytes,
                (unsigned long long)info.raw_bytes_omitted,(unsigned long long)info.range_requests,(unsigned long long)info.range_hits,
                (unsigned long long)info.range_reused,(unsigned long long)info.range_copied,info.capture_ns/1e6,info.closure_ns/1e6,info.upload_ns/1e6);
            if(last){
                InterpTemporalReport report={0};InterpFallback why=INTERP_FB_NO_FRAME;
                unsigned identity[2]={0};
                int identity_ok=sealed&&interp_replay_native_pair(identity,&why);
                l=r=0;
                if(identity_ok){
                    l=render_dvr_dump_rgba(identity[0],w[0],h[0],"dvr-temporal-identity-left.pam");
                    r=render_dvr_dump_rgba(identity[1],w[1],h[1],"dvr-temporal-identity-right.pam");
                }
                fprintf(stderr,"DVR_TEMPORAL_IDENTITY: pair=%llu replay=%d dump=%d/%d\n",(unsigned long long)frames,identity_ok,l,r);
                unsigned mid[2]={0};uint64_t start=SDL_GetTicksNS();
                int replayed=identity_ok&&l&&r&&interp_replay_temporal_pair(.5f,mid,&report,&why);
                double ms=(SDL_GetTicksNS()-start)/1e6;
                l=r=0;
                if(replayed){
                    l=render_dvr_dump_rgba(mid[0],w[0],h[0],"dvr-temporal-mid-left.pam");
                    r=render_dvr_dump_rgba(mid[1],w[1],h[1],"dvr-temporal-mid-right.pam");
                }
                fprintf(stderr,"DVR_TEMPORAL_PAIR: prev=%u curr=%u alpha=.5 replay=%d dump=%d/%d tagged=%u matched=%u moving=%u unmatched=%u rejected=%u max_offset=%.6f cpu_ms=%.3f reason=%s\n",
                    report.previous,report.current,replayed,l,r,report.tagged,report.matched,report.moving,report.unmatched,report.rejected,report.max_offset,ms,interp_fallback_name(why));
                fprintf(stderr,"DVR_TEMPORAL_COST: candidates=%llu compare_requested=%llu compare_actual=%llu moving_eye=%u/%u match_ms=%.3f replay_ms=%.3f\n",
                    (unsigned long long)report.candidate_visits,(unsigned long long)report.compare_requested,(unsigned long long)report.compare_actual,
                    report.moving_eye[0],report.moving_eye[1],report.match_ns/1e6,report.replay_ns/1e6);
                fprintf(stderr,"DVR_TEMPORAL_ADMISSION: rigid_ok=%u rigid_moving=%u rigid_rejected=%u shared_moving=%u unproven_command=%u live=0\n",
                    report.rigid_ok,report.rigid_moving,report.rigid_rejected,report.shared_moving,report.unproven_command);
                fprintf(stderr,"DVR_TEMPORAL_GEOMETRY: vertex_proven=%llu index_proven=%llu index_compared=%llu index_scanned=%llu\n",
                    (unsigned long long)report.vertex_proven,(unsigned long long)report.index_proven,
                    (unsigned long long)report.index_compared,(unsigned long long)report.index_scanned);
                fprintf(stderr,"DVR_TEMPORAL_CORRESPONDENCE: matched=%u ambiguous=%u missing=%u invalid=%u\n",
                    report.explicit_matched,report.explicit_ambiguous,report.explicit_missing,report.explicit_invalid);
                interp_reset();interp_set_enabled(temporal_previous_interp);interp_temporal_set_probe(0);
            }
        }
        unsigned bottom_tex=0;int bw=0,bh=0;
        if(bottom_mem)render_dvr_display_image(bottom_mem,&bottom_tex,&bw,&bh);
        if(!scene_mode&&offline_probe && ok && (frames%60==0 || frames==1)){
            extern void plat_dvr_panel_snapshot(int*,float*,float*);
            int bottom=0;float x=160,y=120;
            plat_dvr_panel_snapshot(&bottom,&x,&y);
            int probe_ok=render_dvr_probe_panel(bottom,bottom_tex,x,y);
            unsigned counts[3];render_dvr_panel_counts(counts);
            fprintf(stderr,"DVR_HUD_OFFLINE: frame=%llu ok=%d layouts=%u/%u rejected=%u\n",
                (unsigned long long)frames,probe_ok,counts[0],counts[1],counts[2]);
        }
        if(!scene_mode)dvr_direct_publish(ok,tex,bottom_tex);
        if (frames == 1 || frames % 120 == 0)
            fprintf(stderr, "DVR_NATIVE_STEREO: frame=%llu pairs=%llu missing=%llu ids=%u/%u serial=%llu/%llu tex=%u/%u size=%dx%d\n",
                (unsigned long long)frames, (unsigned long long)paired, (unsigned long long)missing,
                top_dbuf_id, right_dbuf_id, (unsigned long long)serial[0], (unsigned long long)serial[1],
                tex[0], tex[1], w[0], h[0]);
        if (ok && dump_at > 0 && frames == (uint64_t)dump_at) {
            int l = render_dvr_dump_rgba(tex[0],w[0],h[0],"dvr-native-left.pam");
            int r = render_dvr_dump_rgba(tex[1],w[1],h[1],"dvr-native-right.pam");
            fprintf(stderr,"DVR_NATIVE_STEREO: diagnostic dump %d/%d\n",l,r);
        }
        return;
    }
    static uint32_t next_submission;
    static uint64_t captured, accepted, aborted;
    uint64_t before = albw_gfx_dbuf_serial(top_dbuf_id);
    interp_submission_begin(++next_submission);
    func_00601390();
    func_00601600();
    dvr_tick_resolved();
    uintptr_t output = 0;
    lock();
    const DisplayBuffer *b = dbuf_find(top_dbuf_id);
    if (b && b->written && b->serial != before) output = (uintptr_t)b->mem;
    unlock();
    if (!output) {
        interp_submission_abort();
        ++aborted;
        return;
    }
    ++captured;
    accepted += interp_submission_seal(output) != 0;
    if (captured == 1 || captured % 120 == 0) {
        InterpFrameInfo info = {0};
        interp_debug_frame_info(0, &info);
        fprintf(stderr, "DVR_CAPTURE: submissions=%llu accepted=%llu aborted=%llu id=%u kept=%u draws=%u reason=%s\n",
            (unsigned long long)captured, (unsigned long long)accepted,
            (unsigned long long)aborted, info.submission_id, info.kept,
            info.kept_draws, interp_fallback_name(info.why));
        InterpDvrClasses classes;
        if (interp_dvr_classes(&classes))
            fprintf(stderr, "DVR_CLASSES: raw=%ux%u world=%u/%u layout=%u/%u other=%u/%u\\n",
                classes.top_width, classes.top_height,
                classes.direct_world, classes.world, classes.direct_layout, classes.layout,
                classes.direct_other, classes.other);
    }
}

__attribute__((noinline)) void albw_gfx_mark_early_submission(uint32_t top_dbuf_id, uint32_t bot_dbuf_id) {
    if (g_early_stats < 0) {
        const char *e = getenv("ALBW_RENDER_EARLY_STATS");
        g_early_stats = e && e[0] == '1';
    }
    uint64_t t = now_ns();
    uint64_t r_seq = 0, r_sum = 0, r_max = 0, r_off = 0, r_n = 0;
    int report = 0;
    bool gl = on_gl_thread();
    lock();
    /* recorded on the list (saved with it) only when the early 00601390 fired irq_on_done: as in
     * kick(), that needs a completion callback too (irq_on_done with no callback fires nothing) */
    if (G.bound) G.bound->early_cb_fired = G.bound->req_run > 0 && G.bound->irq_on_done && G.bound->callback;
    uint64_t presents = gl ? G.presents : 0;
    g_early.seq++;
    g_early.top = top_dbuf_id;
    g_early.bot = bot_dbuf_id;
    if (g_early_stats > 0 && g_early.last_ns) {
        uint64_t d = t - g_early.last_ns;
        g_early.sum_ns += d;
        if (d > g_early.max_ns) g_early.max_ns = d;
        g_early.n++;
        /* G.presents is maintained unlocked on the GL thread; only read/compare when called on it */
        if (gl && presents - g_early.last_presents != 1) g_early.off_cadence++;
        if (g_early.n >= 600) {
            r_seq = g_early.seq;
            r_sum = g_early.sum_ns;
            r_max = g_early.max_ns;
            r_off = g_early.off_cadence;
            r_n = g_early.n;
            g_early.sum_ns = g_early.max_ns = g_early.n = g_early.off_cadence = 0;
            report = 1;
        }
    }
    g_early.last_ns = t;
    if (gl) g_early.last_presents = presents;
    unlock();
    if (report) {
        fprintf(stderr, "gfx: render-early: %llu submissions, interval avg %.3f ms max %.3f ms, "
                        "%llu of the last %llu not one present apart (top %#x bottom %#x)\n",
                (unsigned long long)r_seq, (double)r_sum / (double)r_n / 1e6,
                (double)r_max / 1e6, (unsigned long long)r_off,
                (unsigned long long)r_n, (unsigned)top_dbuf_id, (unsigned)bot_dbuf_id);
    }
}
