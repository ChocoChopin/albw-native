/* The 60 Hz master clock and the frame pacer's arithmetic: pure C (no SDL, no GL, no clock reads,
 * no sleeps), so native/platform/test/pacing_test.c runs it on the host, 32- and 64-bit.
 *
 * One clock for the whole frame: platform.c's pacer (plat_end_frame, the Esc menu / name entry loops)
 * and sdk/gfx.c's vblank counter (nngxCheckVSync / WaitVSync, through plat_vblank_count /
 * plat_vblank_until) read the same PaceClock on the plat_ticks_ns() timeline, so the game's vblank
 * steps exactly where the pacer wakes (software pacing) or where the swap returns (vsync lock).
 *
 * The grid is exact: vblank n of a segment is at epoch + ceil(n * 1e9 / 60) ns (speed 100), computed
 * by quotient / remainder so it neither drifts (no 16.667 ms truncation) nor overflows 64 bits.
 * Debug > Speed scales the rate (percent of 60 Hz); a segment starts again (epoch, base) when the
 * pacer re-anchors it, and the count never goes back.
 *
 * Callers pass `now`; nothing here allocates or blocks. */
#pragma once
#include <stdint.h>

#define PACE_NS_PER_S      1000000000ull
#define PACE_PERIOD_NS     16666667ull     /* one 60 Hz frame, rounded up (the default lock period) */
#define PACE_SPEED_MAX     10000           /* Debug > Speed: percent of 60 Hz, clamped for the grid */
#define PACE_CATCHUP_NS    100000000ull    /* a frame later than this re-phases the grid at now */
#define PACE_SPIN_US_DEFAULT 1200          /* ALBW_PACE_SPIN_US: the spin tail before a wake */
#define PACE_SPIN_US_MAX   4000
#define PACE_HEADROOM_NS   2500000ull      /* late start: kept free before the vblank */
#define PACE_WORK_FLOOR_NS 1000000ull      /* late start: the work estimate is never below 1 ms */
#define PACE_LATE_MIN_NS   500000ull       /* late start: a shorter delay is not worth taking */
#define PACE_WARMUP        30              /* late start: frames measured before any delay */
#define PACE_SPIKE_HOLD    30              /* late start: frames without delay after a work spike */
#define PACE_MISS_HOLD     120             /* ... after a missed / late frame */
#define PACE_MISS_WIDEN_NS 2000000ull      /* late start: a miss widens the headroom by 2 ms (at most a period) */
#define PACE_CLEAN_FRAMES  1800            /* ... and 30 s without one narrow it again */
#define PACE_CLEAN_NARROW_NS 500000ull     /* ... by 0.5 ms */
#define PACE_SWAP_FAST_NS  500000ull       /* a swap back within 0.5 ms of the submit did not wait */

/* Desktop interpolation targets the first refresh of an existing 2:1
 * native period. The normal adaptive reserve is retained before that
 * earlier refresh. No change to the simulation period or native mode. */
static inline uint64_t pace_phase_headroom(uint64_t period, int early_phase) {
    return PACE_HEADROOM_NS + (early_phase ? period/2 : 0);
}

/* ------------------------------------------------------------------ the exact grid */

/* the grid rate: Debug > Speed percent, unlimited (0) and nonsense counted as 100 */
static inline int pace_speed_grid(int speed) {
    return speed <= 0 ? 100 : speed > PACE_SPEED_MAX ? PACE_SPEED_MAX : speed;
}

/* offset of grid point n: ceil(n * 1e9 * 100 / (60 * speed)) = ceil(n * 5e9 / (3 * speed)) ns;
 * saturates instead of wrapping (n beyond ~10^14 frames) */
static inline uint64_t pace_grid_ns(uint64_t n, int speed) {
    const uint64_t num = 5000000000ull, den = 3ull * (uint64_t)pace_speed_grid(speed);
    uint64_t q = n / den, r = n % den;
    if (q >= UINT64_MAX / num - 1) return UINT64_MAX;
    return q * num + (r * num + den - 1) / den;
}

/* grid points passed after dt ns: the largest n with pace_grid_ns(n) <= dt (its exact inverse) */
static inline uint64_t pace_grid_index(uint64_t dt, int speed) {
    const uint64_t num = 5000000000ull, den = 3ull * (uint64_t)pace_speed_grid(speed);
    return (dt / num) * den + (dt % num) * den / num;
}

/* ------------------------------------------------------------------ the clock */

typedef struct PaceClock {
    uint64_t epoch_ns;   /* the time of vblank `base` (the segment's start) */
    uint64_t base;       /* the vblank count at epoch_ns */
    int speed;           /* the segment's rate (pace_speed_grid) */
} PaceClock;

/* vblanks so far at `now` (monotonic in now) */
static inline uint64_t pace_clock_count(const PaceClock *c, uint64_t now) {
    return now <= c->epoch_ns ? c->base : c->base + pace_grid_index(now - c->epoch_ns, c->speed);
}

/* when the count reaches n (n <= base: the segment's start) */
static inline uint64_t pace_clock_time(const PaceClock *c, uint64_t n) {
    if (n <= c->base) return c->epoch_ns;
    uint64_t off = pace_grid_ns(n - c->base, c->speed);
    return off > UINT64_MAX - c->epoch_ns ? UINT64_MAX : c->epoch_ns + off;
}

/* a new segment: vblank n at `now`, at `speed`; n below the count at now is raised to it, so the count
 * never goes back */
static inline uint64_t pace_clock_anchor(PaceClock *c, uint64_t now, uint64_t n, int speed) {
    uint64_t cur = pace_clock_count(c, now);
    if (n < cur) n = cur;
    c->epoch_ns = now;
    c->base = n;
    c->speed = pace_speed_grid(speed);
    return n;
}

/* the grid restarts at now (Debug > Speed changed, a pause ended): the nearer of the last and the next
 * vblank moves to now; returns the count at now */
static inline uint64_t pace_clock_snap(PaceClock *c, uint64_t now, int speed) {
    uint64_t n = pace_clock_count(c, now);
    uint64_t tp = pace_clock_time(c, n), tn = pace_clock_time(c, n + 1);
    if (tp > now) tp = now;
    if (tn > now && tn - now < now - tp) n++;
    return pace_clock_anchor(c, now, n, speed);
}

/* a vblank now (unlimited speed: every frame; a frame over PACE_CATCHUP_NS late): the count steps */
static inline uint64_t pace_clock_step(PaceClock *c, uint64_t now, int speed) {
    return pace_clock_anchor(c, now, pace_clock_count(c, now) + 1, speed);
}

/* vsync lock: the swap returned at now, at the panel's vblank. The nearer grid vblank moves to now (the
 * next one steps now, a missed refresh two), so the grid follows the panel and the game's vblank is the
 * panel's (within about 1 %: the lock needs the panel at k x 60 Hz). Every locked swap is a vblank past
 * the last one's (*frame): a swap that did not wait, nearer the last vblank, still steps the count, so
 * the game's vblank wait ends with it (not a period later) and pace_lock_step sees the short frames and
 * drops the lock within 3. *frame = the swap's vblank; returns it (the count at now). */
static inline uint64_t pace_clock_lock(PaceClock *c, uint64_t *frame, uint64_t now) {
    uint64_t n = pace_clock_count(c, now);
    uint64_t tp = pace_clock_time(c, n), tn = pace_clock_time(c, n + 1);
    if (tp > now) tp = now;
    if (tn > now && tn - now < now - tp) n++;
    if (n <= *frame) n = *frame + 1;
    *frame = pace_clock_anchor(c, now, n, 100);
    return *frame;
}

/* ------------------------------------------------------------------ software pacing */

enum { PACE_SOFT_WAIT = 0, PACE_SOFT_LATE = 1, PACE_SOFT_REPHASE = 2, PACE_SOFT_UNLIMITED = 3, PACE_SOFT_SPEED = 4 };

/* one frame of the software pacer at `now` (Debug > Speed `speed`, 0 = unlimited). *frame is the
 * vblank of its last frame. Returns the time to sleep until (0: none) and *ev what happened:
 *   WAIT       the next vblank after the last frame's, on the grid
 *   LATE       that vblank passed: the next one after now (a late frame waits for the next vblank, as
 *              on the console; nothing bursts to catch up and the grid's phase stays)
 *   REPHASE    more than PACE_CATCHUP_NS late: a vblank now, the grid starts again here, no sleep
 *   UNLIMITED  speed 0: a vblank every frame, no sleep (the game's vblank waits pass at once)
 *   SPEED      Debug > Speed changed: the grid restarts at now at the new rate (then as WAIT) */
static inline uint64_t pace_soft_step(PaceClock *c, uint64_t *frame, uint64_t now, int speed, int *ev) {
    int e = PACE_SOFT_WAIT;
    if (speed <= 0) {
        *frame = pace_clock_step(c, now, 100);
        if (ev) *ev = PACE_SOFT_UNLIMITED;
        return 0;
    }
    if (pace_speed_grid(speed) != c->speed) {
        *frame = pace_clock_snap(c, now, speed);
        e = PACE_SOFT_SPEED;
    }
    uint64_t n = *frame + 1, t = pace_clock_time(c, n);
    if (t <= now) {
        if (now - t > PACE_CATCHUP_NS) {
            *frame = pace_clock_step(c, now, speed);
            if (ev) *ev = PACE_SOFT_REPHASE;
            return 0;
        }
        n = pace_clock_count(c, now) + 1;
        t = pace_clock_time(c, n);
        e = PACE_SOFT_LATE;
    }
    *frame = n;
    if (ev) *ev = e;
    return t;
}

/* ALBW_PACE_LATE_NOW (platform.c pace_soft; on by default on Android): a LATE frame is shown at once instead of
 * waiting for the vblank after now - the vblank that just passed is this frame's. Applied to pace_soft_step's
 * result: for a LATE event *frame becomes the vblank count at now and there is no sleep (0); every other event
 * keeps its target, so frames that make the deadline stay on the grid and the grid keeps its phase. */
static inline uint64_t pace_soft_late_now(const PaceClock *c, uint64_t *frame, uint64_t now, int ev, uint64_t target) {
    if (ev != PACE_SOFT_LATE) return target;
    *frame = pace_clock_count(c, now);
    return 0;
}

/* two-stage wake: the coarse sleep that ends spin_ns before target (all of it with spin_ns 0) */
static inline uint64_t pace_coarse_ns(uint64_t now, uint64_t target, uint64_t spin_ns) {
    if (target <= now) return 0;
    uint64_t left = target - now;
    return left > spin_ns ? left - spin_ns : 0;
}

static inline void pace_cpu_relax(void) {
#if defined(__i386__) || defined(__x86_64__)
    __builtin_ia32_pause();
#elif defined(__aarch64__) || (defined(__arm__) && defined(__ARM_ARCH) && __ARM_ARCH >= 7)
    __asm__ volatile("yield");
#endif
}

/* ------------------------------------------------------------------ vsync lock */

/* k >= 1 with |hz / k - 60| < 0.75 (the game's speed within about 1 % of 60 Hz when the swap paces
 * it), 1 for an unknown rate, 0 for none (144, 165, 75, 50 Hz ...) */
static inline int pace_vsync_multiple(float hz) {
    if (hz <= 0) return 1;
    int k = (int)(hz / 60.0f + 0.5f);
    if (k < 1 || k > 8) return 0;
    float d = hz / (float)k - 60.0f;
    return d < 0.75f && d > -0.75f ? k : 0;
}

/* the swap alone can pace 60 Hz: the driver runs the interval asked for (not a clamped one) and it is
 * a 60 Hz multiple of the panel */
static inline int pace_vsync_lockable(int got, int want, float hz) {
    return got >= 1 && got == want && (hz <= 0 || pace_vsync_multiple(hz) == got);
}

/* one locked swap: k refreshes */
static inline uint64_t pace_lock_period(int k, float hz) {
    return hz > 0 && k > 0 ? (uint64_t)(k * 1e9 / hz) : PACE_PERIOD_NS;
}

/* the lock's state: last = the previous frame's time (0: none, the next frame measures nothing);
 * fast = frames in a row faster than the panel; ok = frames on the panel's clock since the last
 * failure; wait = frames before the next try */
typedef struct PaceLock { uint64_t last; int locked, fails, ok, fast; long wait; } PaceLock;

enum { PACE_LOCK_HOLD = 0, PACE_LOCK_LOST = 1, PACE_LOCK_TRY = 2 };

/* one frame at `now` while the lock is possible (speed 100, the swap interval a 60 Hz multiple): the
 * lock stays while frames come at the panel's period or slower, ends after 3 in a row shorter than
 * 92 % of it (LOST: retried after 60 << fails frames, fails reset by 600 frames = 10 s on the panel's
 * clock), and is tried again when the wait ends (TRY). fast_swap: this swap came back without waiting
 * (pace_swap_fast); then a frame under 96 % is short too (the late start's delay and a late wake can
 * pad a non-waiting frame to over 92 %). *d = the frame time measured (0: none). */
static inline int pace_lock_step(PaceLock *p, uint64_t now, uint64_t period, int fast_swap, uint64_t *d_out) {
    uint64_t d = p->last && now > p->last ? now - p->last : 0;
    int ev = PACE_LOCK_HOLD;
    p->last = now;
    if (p->locked && d) {
        int fast = d * 100 < period * 92 || (fast_swap && d * 100 < period * 96);
        if (fast) p->fast++;
        else p->fast = 0;
        if (!fast && d * 100 <= period * 108 && ++p->ok == 600) p->fails = 0;
    }
    if (p->locked && p->fast >= 3) {
        p->locked = 0;
        p->ok = p->fast = 0;
        p->wait = 60l << (p->fails < 6 ? p->fails : 6);
        p->fails++;
        ev = PACE_LOCK_LOST;
    } else if (!p->locked) {
        if (p->wait > 0) p->wait--;
        else p->locked = 1, p->fast = 0, ev = PACE_LOCK_TRY;
    }
    if (d_out) *d_out = d;
    return ev;
}

/* ------------------------------------------------------------------ adaptive late start */

/* the game's work per frame: start = when the pacer returned to the game, end = its frame submitted
 * (the last composite before the swap); skip = this frame paused (Esc menu, name entry, prewarm),
 * so it measures nothing */
typedef struct PaceWork { uint64_t start, end; int skip; } PaceWork;

/* this frame's work sample (1) or none (0); starts the next frame's measurement empty */
static inline int pace_work_take(PaceWork *w, uint64_t *work) {
    int ok = !w->skip && w->start && w->end > w->start;
    if (ok) *work = w->end - w->start;
    w->skip = 0;
    w->end = 0;
    return ok;
}

/* the smoothed work estimate: rises at once to a longer frame, falls by 1/32 of the gap per frame;
 * hold = frames left without any delay (after a spike or a missed frame); headroom_extra = headroom
 * added by misses (a GPU-bound game: its frame needs more than the work the CPU measures), narrowed
 * again by clean_frames = frames without a miss */
typedef struct PaceLate {
    uint64_t est, headroom_extra;
    int samples, hold;
    unsigned spikes, misses, clean_frames;
} PaceLate;

static inline void pace_late_reset(PaceLate *l) {
    l->est = 0;
    l->samples = 0;
    l->hold = 0;
    l->headroom_extra = 0;
    l->clean_frames = 0;
}

/* a missed or late frame (the swap came a refresh late): no delay for PACE_MISS_HOLD frames, and 2 ms
 * more headroom from then on (at most a period), so a GPU-bound frame does not miss again every
 * PACE_MISS_HOLD frames (a stutter every 2 s) */
static inline void pace_late_miss(PaceLate *l) {
    l->misses++;
    if (l->hold < PACE_MISS_HOLD) l->hold = PACE_MISS_HOLD;
    l->headroom_extra += PACE_MISS_WIDEN_NS;
    if (l->headroom_extra > PACE_PERIOD_NS) l->headroom_extra = PACE_PERIOD_NS;
    l->clean_frames = 0;
}

/* one frame's work; spike = over the estimate by a quarter + 0.5 ms (no delay for PACE_SPIKE_HOLD).
 * The spike sees the raw work; the estimate takes at most a period of it, so a multi-second frame (a
 * window drag, a keepalive present) does not keep the late start off for seconds after the hold. */
static inline void pace_late_sample(PaceLate *l, uint64_t work, int missed) {
    uint64_t w = work > PACE_PERIOD_NS ? PACE_PERIOD_NS : work;
    if (!l->samples) {
        l->est = w;
    } else if (work > l->est) {
        if (work > l->est + l->est / 4 + PACE_LATE_MIN_NS) {
            l->spikes++;
            if (l->hold < PACE_SPIKE_HOLD) l->hold = PACE_SPIKE_HOLD;
        }
        l->est = w;
    } else {
        l->est -= (l->est - w) / 32;
    }
    if (l->samples < 1000000) l->samples++;
    if (missed) pace_late_miss(l);
}

/* the delay before the next frame starts (after the swap returned): period - (work + headroom +
 * headroom_extra), 0 while warming up, holding off, or without room; at most 3/4 of the period. Call
 * once per frame. Every frame past the hold and the warm-up is a clean one (with or without room for a
 * delay, so a wide headroom cannot stick); PACE_CLEAN_FRAMES of them narrow headroom_extra by
 * PACE_CLEAN_NARROW_NS. */
static inline uint64_t pace_late_delay(PaceLate *l, uint64_t period, uint64_t headroom) {
    if (l->hold > 0) {
        l->hold--;
        return 0;
    }
    if (l->samples < PACE_WARMUP) return 0;
    if (l->headroom_extra && ++l->clean_frames >= PACE_CLEAN_FRAMES) {
        l->headroom_extra = l->headroom_extra > PACE_CLEAN_NARROW_NS ? l->headroom_extra - PACE_CLEAN_NARROW_NS : 0;
        l->clean_frames = 0;
    }
    headroom += l->headroom_extra;
    uint64_t est = l->est < PACE_WORK_FLOOR_NS ? PACE_WORK_FLOOR_NS : l->est;
    if (period <= est + headroom) return 0;
    uint64_t d = period - est - headroom, cap = period / 4 * 3;
    if (d > cap) d = cap;
    return d < PACE_LATE_MIN_NS ? 0 : d;
}

/* the swap came back within PACE_SWAP_FAST_NS of the frame's submit (work_end, 0: none): it did not
 * wait for a refresh */
static inline int pace_swap_fast(uint64_t work_end, uint64_t now) {
    return work_end && now >= work_end && now - work_end < PACE_SWAP_FAST_NS;
}

/* a swap after a late-started frame (prev_delay: the delay that frame took) came back without waiting:
 * the delay hides it from pace_lock_step (delay + work + a late wake is about a period), so the late
 * start stops (a miss: PACE_MISS_HOLD frames without delay, which show the raw frame time). Returns 1
 * for that miss. */
static inline int pace_late_check_swap(PaceLate *l, uint64_t prev_delay, int fast_swap) {
    if (!prev_delay || !fast_swap) return 0;
    pace_late_miss(l);
    return 1;
}

/* the late start runs only on the unified pacer (not ALBW_PACING_LEGACY=1), with ALBW_LOW_LATENCY on,
 * while the swap paces the game (vsync lock) at 100 % speed */
static inline int pace_late_allowed(int legacy, int low_latency, int locked, int speed) {
    return !legacy && low_latency && locked && speed == 100;
}

/* ------------------------------------------------------------------ settings */

/* an on/off environment switch: unset or empty = dflt, "0..." = off, anything else = on */
static inline int pace_env_flag(const char *v, int dflt) {
    if (!v || !*v) return dflt;
    return *v != '0';
}

/* Opt-in VR policy: desktop refresh is not a simulation clock.
 * Do not revive the legacy, independent vblank grid or quantize missed
 * software deadlines to a second refresh. Stock settings remain unchanged.
 * Disabling swap interval is a request to the driver, not a guarantee that
 * a mirror swap cannot block; the presentation adapter must measure it. */
static inline int pace_vr_swap_interval(int vr, int interval) { return vr ? 0 : interval; }
static inline int pace_vr_legacy(int vr, int legacy) { return !vr && legacy; }
static inline int pace_vr_late_now(int vr, int late_now) { return vr || late_now; }

/* ALBW_PACE_SPIN_US: microseconds, default PACE_SPIN_US_DEFAULT, at most PACE_SPIN_US_MAX, 0 = no spin;
 * anything but digits gives the default */
static inline int pace_parse_spin_us(const char *v) {
    if (!v || !*v) return PACE_SPIN_US_DEFAULT;
    long n = 0;
    for (const char *p = v; *p; p++) {
        if (*p < '0' || *p > '9') return PACE_SPIN_US_DEFAULT;
        if (n <= PACE_SPIN_US_MAX) n = n * 10 + (*p - '0');
    }
    return n > PACE_SPIN_US_MAX ? PACE_SPIN_US_MAX : (int)n;
}
