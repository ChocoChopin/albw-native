/* Host test for native/platform/pacing.h (the 60 Hz master clock and the frame pacer's arithmetic):
 *   clang -m32|-m64 -std=gnu11 -O2 -Wall -Wextra -Werror native/platform/test/pacing_test.c -o pacing_test
 * No SDL, no GL: time is simulated. */
#include <stdio.h>
#include <stdint.h>
#include <string.h>

#include "../pacing.h"

#define VCOUNT_WRAP 0x7FFFFFFFu   /* sdk/gfx.c: the SDK counter wraps like 006020AC */

static int g_fail, g_checks;
#define CHECK(c, ...) do { g_checks++; if (!(c)) { g_fail++; fprintf(stderr, "FAIL %s:%d: %s: ", __FILE__, __LINE__, #c); \
    fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)

static uint64_t u64abs_diff(uint64_t a, uint64_t b) { return a > b ? a - b : b - a; }

/* ------------------------------------------------------------------ grid */
static void test_grid(void) {
    static const int speeds[] = {1, 25, 50, 100, 200, 333, 10000};
    for (unsigned s = 0; s < sizeof speeds / sizeof *speeds; s++) {
        int sp = speeds[s];
        uint64_t prev = 0;
        for (uint64_t n = 0; n < 5000; n++) {
            uint64_t t = pace_grid_ns(n, sp);
            CHECK(pace_grid_index(t, sp) == n, "speed %d n %llu", sp, (unsigned long long)n);
            if (n) {
                CHECK(pace_grid_index(t - 1, sp) == n - 1, "speed %d n %llu (t-1)", sp, (unsigned long long)n);
                CHECK(t > prev, "speed %d not increasing at %llu", sp, (unsigned long long)n);
            }
            prev = t;
        }
    }
    /* exact: 60 frames are exactly 1 s at 100 %, 30 at 50 %, 120 at 200 % */
    CHECK(pace_grid_ns(60, 100) == PACE_NS_PER_S, "60 frames");
    CHECK(pace_grid_ns(30, 50) == PACE_NS_PER_S, "50 %%");
    CHECK(pace_grid_ns(120, 200) == PACE_NS_PER_S, "200 %%");
    CHECK(pace_grid_ns(15, 25) == PACE_NS_PER_S, "25 %%");
    CHECK(pace_grid_ns(1, 0) == pace_grid_ns(1, 100), "unlimited counts as 100");
    CHECK(pace_grid_ns(1, -7) == pace_grid_ns(1, 100), "negative counts as 100");
    /* one hour (216,000 frames), one day, a century: no drift at all */
    CHECK(pace_grid_ns(216000, 100) == 3600ull * PACE_NS_PER_S, "1 h: %llu", (unsigned long long)pace_grid_ns(216000, 100));
    CHECK(pace_grid_ns(5184000, 100) == 86400ull * PACE_NS_PER_S, "1 day");
    uint64_t century = 60ull * 86400ull * 36525ull;
    CHECK(pace_grid_ns(century, 100) == 86400ull * 36525ull * PACE_NS_PER_S, "100 years");
    CHECK(pace_grid_index(86400ull * 36525ull * PACE_NS_PER_S, 100) == century, "100 years index");
    /* the old 16,666,667 ns step drifted 72 us an hour (a frame every ~2.6 days); this one does not */
    CHECK(216000ull * 16666667ull - pace_grid_ns(216000, 100) == 72000ull, "legacy drift reference");
    /* frame by frame over an hour: every interval is 16,666,666 or 16,666,667 ns */
    uint64_t lo = UINT64_MAX, hi = 0;
    for (uint64_t n = 1; n <= 216000; n++) {
        uint64_t d = pace_grid_ns(n, 100) - pace_grid_ns(n - 1, 100);
        if (d < lo) lo = d;
        if (d > hi) hi = d;
    }
    CHECK(lo == 16666666ull && hi == 16666667ull, "interval %llu..%llu", (unsigned long long)lo, (unsigned long long)hi);
    /* overflow safety: saturates, index of the largest time is finite and consistent */
    CHECK(pace_grid_ns(UINT64_MAX, 100) == UINT64_MAX, "saturate");
    CHECK(pace_grid_ns(UINT64_MAX / 2, 1) == UINT64_MAX, "saturate slow");
    uint64_t big = pace_grid_index(UINT64_MAX, 10000);
    CHECK(big > 0 && pace_grid_ns(big, 10000) <= UINT64_MAX, "index of max");
    uint64_t n9 = 1000000000000ull;   /* 10^12 frames (~528 years) */
    CHECK(pace_grid_index(pace_grid_ns(n9, 100), 100) == n9, "10^12 frames");
}

/* ------------------------------------------------------------------ clock */
static void test_clock(void) {
    PaceClock c = {1000, 0, 100};
    CHECK(pace_clock_count(&c, 0) == 0, "before epoch");
    CHECK(pace_clock_count(&c, 1000) == 0, "at epoch");
    CHECK(pace_clock_time(&c, 1) == 1000 + 16666667ull, "time 1");
    CHECK(pace_clock_count(&c, 1000 + 16666666ull) == 0 && pace_clock_count(&c, 1000 + 16666667ull) == 1, "tick 1");
    /* snap: the nearer vblank moves to now, the count never goes back */
    uint64_t now = 1000 + pace_grid_ns(10, 100) + 3000000;   /* 3 ms after vblank 10 */
    uint64_t before = pace_clock_count(&c, now);
    uint64_t n = pace_clock_snap(&c, now, 100);
    CHECK(n == 10 && before == 10 && c.epoch_ns == now, "snap back %llu", (unsigned long long)n);
    CHECK(pace_clock_time(&c, 11) == now + 16666667ull, "snap next");
    now += 14000000;   /* 2.67 ms before vblank 11: snaps forward */
    n = pace_clock_snap(&c, now, 100);
    CHECK(n == 11 && pace_clock_count(&c, now) == 11, "snap forward %llu", (unsigned long long)n);
    /* anchor never lowers the count */
    n = pace_clock_anchor(&c, now, 3, 100);
    CHECK(n == 11, "anchor raise");
    /* step */
    n = pace_clock_step(&c, now + 1, 100);
    CHECK(n == 12 && pace_clock_count(&c, now + 1) == 12, "step");
    /* a stale `now` before the epoch keeps the count */
    CHECK(pace_clock_count(&c, 5) == 12, "before epoch after anchor");
    /* the vcount wraps like the SDK's (mod 0x7FFFFFFF) and stays monotonic modulo the wrap */
    PaceClock w = {0, VCOUNT_WRAP - 3ull, 100};
    uint32_t prev = (uint32_t)(pace_clock_count(&w, 0) % VCOUNT_WRAP);
    int wraps = 0;
    for (uint64_t f = 1; f <= 8; f++) {
        uint32_t v = (uint32_t)(pace_clock_count(&w, pace_grid_ns(f, 100)) % VCOUNT_WRAP);
        uint32_t el = prev > v ? (uint32_t)(0x7FFFFFFE - prev + v) : v - prev;   /* os.c vcount_elapsed */
        if (v < prev) wraps++;
        CHECK(v < VCOUNT_WRAP, "wrap range");
        CHECK(el == 1 || (v < prev && el == 0), "elapsed %u at %llu", el, (unsigned long long)f);
        prev = v;
    }
    CHECK(wraps == 1, "one wrap, got %d", wraps);
}

/* ------------------------------------------------------------------ software pacing */

/* the game on the unified clock: gfx.c wait_vblank takes the count at its entry, presents (the pacer
 * sleeps to its target), then waits until the count passes the entry count. Returns frame starts. */
typedef struct Sim { PaceClock c; uint64_t frame, now; } Sim;

static uint64_t sim_frame(Sim *s, uint64_t work, int speed, int *ev) {
    s->now += work;
    uint64_t entry = pace_clock_count(&s->c, s->now);      /* wait_vblank: the vblank it waits past */
    uint64_t t = pace_soft_step(&s->c, &s->frame, s->now, speed, ev);
    if (t) {
        CHECK(t > s->now, "target in the future");
        s->now = t;                                         /* the two-stage wake lands on the target */
    }
    if (pace_clock_count(&s->c, s->now) <= entry) s->now = pace_clock_time(&s->c, entry + 1);
    return s->now;
}

static void test_soft(void) {
    /* 60 Hz, constant work: the game starts exactly on the grid for an hour (no drift, no 30 fps) */
    Sim s = {{0, 0, 100}, 0, 0};
    int ev;
    uint64_t start = sim_frame(&s, 1000, 100, &ev);
    uint64_t epoch = s.c.epoch_ns, base = s.c.base;
    for (uint64_t f = 1; f <= 216000; f++) {
        uint64_t t = sim_frame(&s, 4000000 + (f % 7) * 1000000, 100, &ev);   /* 4..10 ms work */
        if (t != epoch + pace_grid_ns(f + 1, 100)) {
            CHECK(0, "frame %llu off grid: %llu", (unsigned long long)f, (unsigned long long)t);
            break;
        }
        if (ev != PACE_SOFT_WAIT) { CHECK(0, "frame %llu event %d", (unsigned long long)f, ev); break; }
    }
    CHECK(s.c.epoch_ns == epoch && s.c.base == base, "the grid kept its phase for an hour");
    CHECK(start == epoch + PACE_PERIOD_NS && s.now - start == 3600ull * PACE_NS_PER_S, "1 h of frames = 1 h exactly (%llu)",
          (unsigned long long)(s.now - start));

    /* a late frame (work over the period) waits for the next vblank: no burst, phase unchanged */
    uint64_t t0 = s.now, e0 = s.c.epoch_ns;
    uint64_t t1 = sim_frame(&s, 20000000, 100, &ev);
    CHECK(ev == PACE_SOFT_LATE, "late event %d", ev);
    CHECK(t1 - t0 == pace_grid_ns(2, 100) || t1 - t0 == pace_grid_ns(2, 100) + 1 || t1 - t0 == pace_grid_ns(2, 100) - 1,
          "late frame takes two vblanks (%llu)", (unsigned long long)(t1 - t0));
    uint64_t t2 = sim_frame(&s, 2000000, 100, &ev);
    CHECK(ev == PACE_SOFT_WAIT && u64abs_diff(t2 - t1, PACE_PERIOD_NS) <= 1, "back on the grid (%llu)", (unsigned long long)(t2 - t1));
    CHECK(s.c.epoch_ns == e0, "late frame kept the phase");

    /* > 100 ms over: re-phased at now, no sleep, the count steps (the waiting game goes on) */
    uint64_t cnt = pace_clock_count(&s.c, s.now);
    uint64_t t3 = sim_frame(&s, 250000000, 100, &ev);
    CHECK(ev == PACE_SOFT_REPHASE, "rephase event %d", ev);
    CHECK(s.c.epoch_ns == t3 && pace_clock_count(&s.c, t3) > cnt, "rephased at now");
    uint64_t t4 = sim_frame(&s, 1000000, 100, &ev);
    CHECK(ev == PACE_SOFT_WAIT && t4 - t3 == PACE_PERIOD_NS, "a period after the re-phase (%llu)", (unsigned long long)(t4 - t3));
}

/* ALBW_PACE_LATE_NOW (platform.c pace_soft, the Android default since #126): pace_soft_step, then
 * pace_soft_late_now. The game's next frame starts when the pacer returns (gfx.c wait_vblank_paced: on the GL
 * thread the wait ends with the present). Returns the frame's start. */
static uint64_t sim_frame_late_now(Sim *s, uint64_t work, int speed, int late_now, int *ev) {
    s->now += work;
    uint64_t t = pace_soft_step(&s->c, &s->frame, s->now, speed, ev);
    if (late_now) t = pace_soft_late_now(&s->c, &s->frame, s->now, *ev, t);
    if (t) {
        CHECK(t > s->now, "target in the future");
        s->now = t;
    }
    return s->now;
}

static void test_late_now(void) {
    int ev;
    /* frames that make the deadline: exactly as without it (on the grid, same starts) */
    Sim a = {{0, 0, 100}, 0, 0}, b = {{0, 0, 100}, 0, 0};
    for (uint64_t f = 0; f < 5000; f++) {
        uint64_t w = 4000000 + (f % 7) * 1000000;   /* 4..10 ms */
        uint64_t ta = sim_frame_late_now(&a, w, 100, 0, &ev);
        int eva = ev;
        uint64_t tb = sim_frame_late_now(&b, w, 100, 1, &ev);
        if (ta != tb || eva != ev || a.frame != b.frame) {
            CHECK(0, "on-time frame %llu differs with late-now (%llu / %llu, event %d / %d)", (unsigned long long)f,
                  (unsigned long long)ta, (unsigned long long)tb, eva, ev);
            break;
        }
    }
    CHECK(a.c.epoch_ns == b.c.epoch_ns && a.c.base == b.c.base, "same grid");

    /* alternating slow (20 ms) and fast (5 ms) frames. Without late-now the slow frame waits for the vblank
       after next: 3 periods a pair. With it the slow frame is shown at once (20 ms after its start) and the fast
       one lands on the next grid vblank: 2 periods a pair, the grid's phase unchanged, nothing re-phased */
    for (int late_now = 0; late_now <= 1; late_now++) {
        Sim s = {{0, 0, 100}, 0, 0};
        uint64_t start = sim_frame_late_now(&s, 1000, 100, late_now, &ev);   /* onto the grid */
        uint64_t epoch = s.c.epoch_ns, base = s.c.base, prev = start;
        int ok = 1;
        for (int p = 0; p < 600 && ok; p++) {
            uint64_t t1 = sim_frame_late_now(&s, 20000000, 100, late_now, &ev);
            if (ev != PACE_SOFT_LATE) { CHECK(0, "pair %d: slow frame event %d (late-now %d)", p, ev, late_now); ok = 0; }
            if (late_now) {
                if (t1 != prev + 20000000) { CHECK(0, "pair %d: a late frame waited (%llu)", p, (unsigned long long)(t1 - prev)); ok = 0; }
                if (s.frame != pace_clock_count(&s.c, t1)) { CHECK(0, "pair %d: the late frame's vblank is not the one that passed", p); ok = 0; }
            } else if (t1 != pace_clock_time(&s.c, s.frame) || u64abs_diff(t1 - prev, 2 * PACE_PERIOD_NS) > 1) {
                CHECK(0, "pair %d: a late frame takes two vblanks without late-now (%llu)", p, (unsigned long long)(t1 - prev));
                ok = 0;
            }
            uint64_t t2 = sim_frame_late_now(&s, 5000000, 100, late_now, &ev);
            if (ev != PACE_SOFT_WAIT) { CHECK(0, "pair %d: fast frame event %d (late-now %d)", p, ev, late_now); ok = 0; }
            if (t2 != pace_clock_time(&s.c, s.frame)) { CHECK(0, "pair %d: the fast frame is off the grid", p); ok = 0; }
            if (t2 <= t1) { CHECK(0, "pair %d: time went back", p); ok = 0; }
            prev = t2;
        }
        uint64_t periods = late_now ? 1200 : 1800;
        CHECK(s.now - start == pace_grid_ns(periods, 100), "late-now %d: 600 slow/fast pairs take %llu periods (%llu ns)", late_now,
              (unsigned long long)periods, (unsigned long long)(s.now - start));
        CHECK(s.c.epoch_ns == epoch && s.c.base == base, "late-now %d: the grid kept its phase", late_now);
    }

    /* every frame late (20 ms of work): never a sleep, 50 fps instead of a locked 30; the vblank count still
       advances with the clock and nothing is re-phased */
    Sim s = {{0, 0, 100}, 0, 0};
    uint64_t start = sim_frame_late_now(&s, 1000, 100, 1, &ev);
    uint64_t epoch = s.c.epoch_ns, last = s.frame;
    for (int f = 0; f < 3000; f++) {
        uint64_t t = sim_frame_late_now(&s, 20000000, 100, 1, &ev);
        if (ev != PACE_SOFT_LATE || s.frame <= last || s.frame != pace_clock_count(&s.c, t)) {
            CHECK(0, "late frame %d: event %d frame %llu", f, ev, (unsigned long long)s.frame);
            break;
        }
        last = s.frame;
    }
    CHECK(s.now - start == 3000ull * 20000000ull, "always-late frames never wait (%llu)", (unsigned long long)(s.now - start));
    CHECK(s.c.epoch_ns == epoch, "always late: the grid kept its phase");
    /* far too late is still a re-phase (late-now leaves every event but LATE alone) */
    sim_frame_late_now(&s, 250000000, 100, 1, &ev);
    CHECK(ev == PACE_SOFT_REPHASE && s.c.epoch_ns == s.now, "re-phase with late-now (event %d)", ev);
}

static void test_speed(void) {
    static const int speeds[] = {25, 50, 100, 200};
    Sim s = {{0, 0, 100}, 0, 0};
    int ev;
    sim_frame(&s, 1000, 100, &ev);
    for (unsigned i = 0; i < sizeof speeds / sizeof *speeds; i++) {
        int sp = speeds[i];
        uint64_t c0 = pace_clock_count(&s.c, s.now);
        uint64_t t = sim_frame(&s, 1000000, sp, &ev);
        CHECK(ev == PACE_SOFT_SPEED || sp == 100, "speed %d change event %d", sp, ev);
        CHECK(pace_clock_count(&s.c, t) >= c0, "monotonic across the speed change");
        uint64_t first = t;
        for (int f = 0; f < 600; f++) t = sim_frame(&s, 1000000, sp, &ev);
        uint64_t want = pace_grid_ns(600, sp);
        CHECK(t - first == want, "speed %d: 600 frames in %llu, want %llu", sp, (unsigned long long)(t - first),
              (unsigned long long)want);
    }
    /* unlimited: no sleep, the count steps every frame */
    uint64_t c0 = pace_clock_count(&s.c, s.now), t0 = s.now;
    for (int f = 0; f < 1000; f++) {
        uint64_t before = pace_clock_count(&s.c, s.now + 2000000);
        sim_frame(&s, 2000000, 0, &ev);
        CHECK(ev == PACE_SOFT_UNLIMITED, "unlimited event");
        CHECK(pace_clock_count(&s.c, s.now) == before + 1 || pace_clock_count(&s.c, s.now) == before + 2, "steps");
    }
    CHECK(s.now - t0 == 1000ull * 2000000ull, "unlimited never sleeps (%llu)", (unsigned long long)(s.now - t0));
    CHECK(pace_clock_count(&s.c, s.now) - c0 >= 1000, "a vblank per frame");
    /* back to 100 % */
    uint64_t t = sim_frame(&s, 1000000, 100, &ev);
    CHECK(ev == PACE_SOFT_WAIT || ev == PACE_SOFT_SPEED, "back to 100 event %d", ev);
    uint64_t u = sim_frame(&s, 1000000, 100, &ev);
    CHECK(u - t == PACE_PERIOD_NS || u - t == PACE_PERIOD_NS - 1, "60 Hz again (%llu)", (unsigned long long)(u - t));
}

/* pace_restart after a pause: the grid restarts at now, the next frame a period later */
static void test_restart(void) {
    Sim s = {{0, 0, 100}, 0, 0};
    int ev;
    for (int f = 0; f < 10; f++) sim_frame(&s, 3000000, 100, &ev);
    uint64_t c0 = pace_clock_count(&s.c, s.now);
    s.now += 5 * PACE_NS_PER_S + 1234567;   /* the Esc menu was open (its frames kept the clock running) */
    uint64_t c1 = pace_clock_count(&s.c, s.now);
    s.frame = pace_clock_snap(&s.c, s.now, s.c.speed);
    CHECK(s.frame >= c1 && c1 > c0, "restart monotonic");
    uint64_t r = s.now;
    uint64_t t = sim_frame(&s, 3000000, 100, &ev);
    CHECK(ev == PACE_SOFT_WAIT && t == r + PACE_PERIOD_NS, "a period after the restart (%llu)", (unsigned long long)(t - r));
}

/* ------------------------------------------------------------------ vsync lock */
static void test_vsync_multiple(void) {
    CHECK(pace_vsync_multiple(60.0f) == 1, "60");
    CHECK(pace_vsync_multiple(59.94f) == 1, "59.94");
    CHECK(pace_vsync_multiple(120.0f) == 2, "120");
    CHECK(pace_vsync_multiple(119.88f) == 2, "119.88");
    CHECK(pace_vsync_multiple(180.0f) == 3, "180");
    CHECK(pace_vsync_multiple(240.0f) == 4, "240");
    CHECK(pace_vsync_multiple(480.0f) == 8, "480");
    CHECK(pace_vsync_multiple(540.0f) == 0, "540: k 9");
    CHECK(pace_vsync_multiple(144.0f) == 0, "144");
    CHECK(pace_vsync_multiple(165.0f) == 0, "165");
    CHECK(pace_vsync_multiple(75.0f) == 0, "75");
    CHECK(pace_vsync_multiple(50.0f) == 0, "50");
    CHECK(pace_vsync_multiple(0.0f) == 1, "unknown");
    CHECK(pace_vsync_lockable(1, 1, 60.0f), "60 locks");
    CHECK(pace_vsync_lockable(2, 2, 120.0f), "120 k2 locks");
    CHECK(pace_vsync_lockable(4, 4, 240.0f), "240 k4 locks");
    CHECK(!pace_vsync_lockable(1, 2, 120.0f), "driver clamped k 2 -> 1: software pacer");
    CHECK(!pace_vsync_lockable(1, 1, 144.0f), "144 Hz vsync on: software pacer on top");
    CHECK(!pace_vsync_lockable(1, 1, 165.0f), "165");
    CHECK(!pace_vsync_lockable(0, 0, 60.0f), "vsync off");
    CHECK(pace_vsync_lockable(1, 1, 0.0f), "unknown rate counts as 60");
    CHECK(pace_lock_period(2, 120.0f) == 16666666ull || pace_lock_period(2, 120.0f) == 16666667ull, "120 k2 period");
    CHECK(pace_lock_period(1, 0.0f) == PACE_PERIOD_NS, "unknown period");
}

static void test_lock_machine(void) {
    PaceLock p;
    memset(&p, 0, sizeof p);
    const uint64_t T = pace_lock_period(2, 120.0f);
    uint64_t now = 1000, d;
    int ev = pace_lock_step(&p, now, T, 0, &d);
    CHECK(ev == PACE_LOCK_TRY && p.locked, "first frame tries the lock");
    for (int i = 0; i < 100; i++) {
        now += T;
        ev = pace_lock_step(&p, now, T, 0, &d);
        CHECK(ev == PACE_LOCK_HOLD && p.locked && d == T, "holds at the panel period");
    }
    /* one or two fast frames (timer jitter, a queued frame draining) keep it */
    now += T / 2; pace_lock_step(&p, now, T, 0, &d);
    now += T / 2; pace_lock_step(&p, now, T, 0, &d);
    now += T; pace_lock_step(&p, now, T, 0, &d);
    CHECK(p.locked && p.fast == 0, "two fast frames keep the lock");
    /* backoff: 3 fast frames lose it, retried after 60 << fails frames, capped at 60 << 6 */
    long expect[] = {60, 120, 240, 480, 960, 1920, 3840, 3840};
    for (int round = 0; round < 8; round++) {
        for (int i = 0; i < 3; i++) {
            now += T / 3;
            ev = pace_lock_step(&p, now, T, 0, &d);
        }
        CHECK(ev == PACE_LOCK_LOST && !p.locked && p.fails == round + 1, "round %d lost (ev %d fails %d)", round, ev, p.fails);
        CHECK(p.wait == expect[round], "round %d wait %ld", round, p.wait);
        long frames = 0;
        do { now += T; ev = pace_lock_step(&p, now, T, 0, &d); frames++; } while (ev != PACE_LOCK_TRY && frames < 100000);
        CHECK(frames == expect[round] + 1, "round %d retried after %ld frames", round, frames);
    }
    /* 10 s on the panel's clock (600 frames) forgives the failures */
    for (int i = 0; i < 600; i++) { now += T; pace_lock_step(&p, now, T, 0, &d); }
    CHECK(p.fails == 0 && p.locked, "10 s recovery (fails %d)", p.fails);
    for (int i = 0; i < 3; i++) { now += T / 3; ev = pace_lock_step(&p, now, T, 0, &d); }
    CHECK(ev == PACE_LOCK_LOST && p.wait == 60, "after recovery the backoff starts again at 1 s (%ld)", p.wait);
    /* last = 0 (a pause / pace_restart): the next frame measures nothing */
    p.last = 0;
    ev = pace_lock_step(&p, now + 1, T, 0, &d);
    CHECK(d == 0, "no measurement after a restart");
}

/* the clock follows the swap while locked */
static void test_clock_lock(void) {
    static const double hz[] = {59.94, 60.0, 60.06, 119.88, 120.0, 240.0};
    static const int ks[] = {1, 1, 1, 2, 2, 4};
    for (unsigned i = 0; i < sizeof hz / sizeof *hz; i++) {
        PaceClock c = {0, 0, 100};
        uint64_t P = (uint64_t)(ks[i] * 1e9 / hz[i]);
        uint64_t now = 5000000, frame = 0;   /* the grid starts 5 ms off the panel: the first swap syncs it */
        uint64_t last = pace_clock_lock(&c, &frame, now);
        CHECK(c.epoch_ns == now, "%.2f Hz: synced on the first swap", hz[i]);
        int bad = 0;
        for (int f = 0; f < 36000; f++) {   /* 10 min */
            uint64_t entry = pace_clock_count(&c, now + P / 3);   /* the game waits past this one */
            now += P;
            uint64_t n = pace_clock_lock(&c, &frame, now);
            if (n != last + 1 || frame != n || pace_clock_count(&c, now) <= entry || c.epoch_ns != now) bad++;
            last = n;
        }
        CHECK(!bad, "%.2f Hz: %d frames off the swap", hz[i], bad);
        /* a missed refresh: two vblanks */
        now += 2 * P;
        uint64_t n = pace_clock_lock(&c, &frame, now);
        CHECK(n == last + 2 && frame == n, "%.2f Hz missed refresh: %llu", hz[i], (unsigned long long)(n - last));
        /* a swap that did not wait (a third of a period later): it is a vblank all the same (the count
         * steps past the last swap's), so the game goes on at once and pace_lock_step sees the short
         * frame (F1); the next vblank a period on */
        uint64_t n2 = pace_clock_lock(&c, &frame, now + P / 3);
        CHECK(n2 == n + 1 && frame == n2 && pace_clock_count(&c, now + P / 3) == n2 &&
              pace_clock_time(&c, n2 + 1) == now + P / 3 + PACE_PERIOD_NS, "%.2f Hz: non-waiting swap", hz[i]);
        /* a *frame ahead of the count (the software pacer's target): the count goes past it */
        frame = n2 + 5;
        uint64_t n3 = pace_clock_lock(&c, &frame, now + P / 3 + P);
        CHECK(n3 == n2 + 6 && frame == n3, "%.2f Hz: past the pacer's frame", hz[i]);
    }
}

/* ------------------------------------------------------------------ two-stage wake */
static void test_sleep_split(void) {
    const uint64_t spin = (uint64_t)pace_parse_spin_us(NULL) * 1000;
    CHECK(spin == 1200000ull, "default spin %llu", (unsigned long long)spin);
    CHECK(pace_coarse_ns(0, 16666667, spin) == 16666667ull - 1200000ull, "coarse");
    CHECK(pace_coarse_ns(0, 1000000, spin) == 0, "short wait: spin only");
    CHECK(pace_coarse_ns(10, 5, spin) == 0, "past target");
    CHECK(pace_coarse_ns(0, 16666667, 0) == 16666667ull, "spin 0: one sleep");
    CHECK(pace_parse_spin_us("") == PACE_SPIN_US_DEFAULT, "empty");
    CHECK(pace_parse_spin_us("0") == 0, "0 disables");
    CHECK(pace_parse_spin_us("500") == 500, "500");
    CHECK(pace_parse_spin_us("99999999999999999999") == PACE_SPIN_US_MAX, "clamped");
    CHECK(pace_parse_spin_us("4001") == PACE_SPIN_US_MAX, "4001");
    CHECK(pace_parse_spin_us("-3") == PACE_SPIN_US_DEFAULT, "negative");
    CHECK(pace_parse_spin_us("1.5") == PACE_SPIN_US_DEFAULT, "junk");
}

/* ------------------------------------------------------------------ late start */
static void test_late(void) {
    const uint64_t T = PACE_PERIOD_NS, H = PACE_HEADROOM_NS;
    PaceLate l;
    memset(&l, 0, sizeof l);
    int f;
    for (f = 0; f < PACE_WARMUP - 1; f++) {
        pace_late_sample(&l, 4000000, 0);
        CHECK(pace_late_delay(&l, T, H) == 0, "warming up %d", f);
    }
    pace_late_sample(&l, 4000000, 0);
    CHECK(pace_late_delay(&l, T, H) == T - 4000000 - H, "delay %llu", (unsigned long long)pace_late_delay(&l, T, H));
    /* Optional desktop interpolation changes only the phase. The same
     * native period and work estimate target the earlier refresh. */
    PaceLate early = l, normal = l;
    uint64_t early_delay = pace_late_delay(&early, T, pace_phase_headroom(T, 1));
    uint64_t native_delay = pace_late_delay(&normal, T, pace_phase_headroom(T, 0));
    CHECK(pace_phase_headroom(T, 0) == H, "native reserve unchanged");
    CHECK(native_delay - early_delay == T/2, "advance one display refresh");
    CHECK(early_delay + l.est + H == T - T/2, "target midpoint with original reserve");
    pace_late_sample(&early, 9000000, 0);
    CHECK(!pace_late_delay(&early, T, pace_phase_headroom(T, 1)), "slow work never adds delay");
    /* a smaller frame lowers the estimate slowly */
    pace_late_sample(&l, 2000000, 0);
    CHECK(l.est == 4000000 - 2000000 / 32, "slow decay %llu", (unsigned long long)l.est);
    /* a larger one raises it at once (a small rise is no spike) */
    pace_late_sample(&l, 4300000, 0);
    CHECK(l.est == 4300000 && l.hold == 0, "fast attack");
    /* a spike: no delay right away, for PACE_SPIKE_HOLD frames */
    pace_late_sample(&l, 9000000, 0);
    CHECK(l.est == 9000000 && l.spikes == 1, "spike");
    for (f = 0; f < PACE_SPIKE_HOLD; f++) {
        CHECK(pace_late_delay(&l, T, H) == 0, "spike hold %d", f);
        pace_late_sample(&l, 4000000, 0);
    }
    uint64_t d = pace_late_delay(&l, T, H);
    CHECK(d > 0 && d < T - 4000000 - H, "back, still conservative (%llu)", (unsigned long long)d);
    /* a missed frame: no delay for PACE_MISS_HOLD frames */
    pace_late_sample(&l, 4000000, 1);
    for (f = 0; f < PACE_MISS_HOLD; f++) {
        CHECK(pace_late_delay(&l, T, H) == 0, "miss hold %d", f);
        pace_late_sample(&l, 4000000, 0);
    }
    CHECK(pace_late_delay(&l, T, H) > 0 && l.misses == 1, "after the miss hold");
    pace_late_miss(&l);
    CHECK(pace_late_delay(&l, T, H) == 0 && l.misses == 2, "miss without a sample");
    /* no room: work + headroom >= period */
    PaceLate h;
    memset(&h, 0, sizeof h);
    for (f = 0; f < 60; f++) pace_late_sample(&h, 14500000, 0);
    CHECK(pace_late_delay(&h, T, H) == 0, "no room");
    /* tiny work: the floor and the 3/4 cap */
    memset(&h, 0, sizeof h);
    for (f = 0; f < 60; f++) pace_late_sample(&h, 100000, 0);
    CHECK(pace_late_delay(&h, T, H) == T / 4 * 3, "cap %llu", (unsigned long long)pace_late_delay(&h, T, H));
    /* below the minimum worth taking */
    memset(&h, 0, sizeof h);
    for (f = 0; f < 60; f++) pace_late_sample(&h, T - H - 300000, 0);
    CHECK(pace_late_delay(&h, T, H) == 0, "under the minimum");
    /* 120 Hz k 2 and 240 Hz k 4 periods work the same */
    memset(&h, 0, sizeof h);
    for (f = 0; f < 60; f++) pace_late_sample(&h, 5000000, 0);
    CHECK(pace_late_delay(&h, pace_lock_period(4, 240.0f), H) == pace_lock_period(4, 240.0f) - 5000000 - H, "240 Hz");
    /* reset (speed change) starts the warm-up again */
    pace_late_reset(&h);
    pace_late_sample(&h, 5000000, 0);
    CHECK(pace_late_delay(&h, T, H) == 0, "reset warms up again");

    /* pause immunity: a paused frame measures nothing, the next one does */
    PaceWork w = {1000, 0, 0};
    uint64_t s = 0;
    w.end = 5001000;
    CHECK(pace_work_take(&w, &s) && s == 5000000, "work sample");
    w.start = 6000000; w.end = 900000000; w.skip = 1;   /* the Esc menu was open */
    CHECK(!pace_work_take(&w, &s), "paused frame skipped");
    w.start = 900000000; w.end = 904000000;
    CHECK(pace_work_take(&w, &s) && s == 4000000 && !w.skip, "after the pause");
    w.start = 950000000;   /* no composite since: no sample */
    CHECK(!pace_work_take(&w, &s), "no end mark");
    w.start = 0; w.end = 5;
    CHECK(!pace_work_take(&w, &s), "no start mark");

    /* switches: ALBW_LOW_LATENCY=0 turns only the late start off, ALBW_PACING_LEGACY=1 all of it */
    int ll = pace_env_flag("0", 1), legacy = pace_env_flag("1", 0);
    CHECK(!ll && legacy, "flags");
    CHECK(pace_env_flag(NULL, 1) && pace_env_flag("", 1) && !pace_env_flag(NULL, 0) && pace_env_flag("yes", 0), "flag defaults");
    CHECK(pace_late_allowed(0, 1, 1, 100), "allowed when locked at 100 %%");
    CHECK(!pace_late_allowed(0, ll, 1, 100), "ALBW_LOW_LATENCY=0");
    CHECK(!pace_late_allowed(legacy, 1, 1, 100), "ALBW_PACING_LEGACY=1");
    CHECK(!pace_late_allowed(0, 1, 0, 100), "software paced (144 / 165 Hz, VRR, clamped k, vsync off)");
    static const int sp[] = {0, 25, 50, 200};
    for (unsigned i = 0; i < sizeof sp / sizeof *sp; i++) CHECK(!pace_late_allowed(0, 1, 1, sp[i]), "speed %d", sp[i]);
}

/* the locked game with the late start: the frame still makes the next refresh, and starts later */
static void test_late_locked_sim(void) {
    const uint64_t P = pace_lock_period(1, 59.94f), W = 4000000;
    PaceClock c = {0, 0, 100};
    PaceLate l;
    memset(&l, 0, sizeof l);
    uint64_t vblank = 100000000, start = vblank, missed = 0, lat_sum = 0, frames = 0, cf = 0;
    for (int f = 0; f < 3600; f++) {
        uint64_t submit = start + W + (uint64_t)(f % 5) * 200000;   /* 4..4.8 ms of work */
        uint64_t next = vblank + P;
        if (submit + 1000000 > next) { missed++; next += P; }        /* 1 ms of GPU after the submit */
        uint64_t entry = pace_clock_count(&c, submit);
        pace_clock_lock(&c, &cf, next);
        CHECK(pace_clock_count(&c, next) > entry, "the game's vblank wait passes at the swap");
        uint64_t d = next - vblank;
        pace_late_sample(&l, submit - start, d * 2 > P * 3);
        uint64_t delay = pace_late_delay(&l, P, PACE_HEADROOM_NS);
        if (f >= 200) { lat_sum += next + P - (next + delay); frames++; }   /* input read -> next refresh */
        vblank = next;
        start = next + delay;
    }
    CHECK(missed == 0, "no missed refresh (%llu)", (unsigned long long)missed);
    uint64_t avg = lat_sum / frames;
    CHECK(avg < 8000000, "input to refresh %.2f ms (16.7 without the late start)", avg / 1e6);
}

/* ------------------------------------------------------------------ review fixes (F1..F7) */

/* sdk/gfx.c wait_vblank_paced (F2): on the GL thread a present already paced the frame (plat_end_frame:
 * the pacer's sleep or the locked swap), so the wait ends with it; otherwise (another thread, nothing
 * to present) it waits until the count passes the one at its entry. Returns when it returns. */
static uint64_t sim_wait_vblank_paced(const PaceClock *c, uint64_t now, int presented) {
    if (presented) return now;
    return pace_clock_time(c, pace_clock_count(c, now) + 1);
}

/* the game spinning on CheckVSync (os.c sead loops; also the W3-A wait_vblank before F2): the count at
 * its entry, the present, then on once the count passes the entry count */
static uint64_t sim_spin_vcount(const PaceClock *c, uint64_t now, uint64_t entry) {
    return pace_clock_count(c, now) > entry ? now : pace_clock_time(c, entry + 1);
}

/* F1: a locked swap that does not wait steps the count at once (no extra period in the game's vblank
 * wait), so the frames come at the work's rate and pace_lock_step drops the lock within 3 frames */
static void test_f1_nonwaiting_lock(void) {
    static const float hz[] = {60.0f, 59.94f, 120.0f};
    static const int ks[] = {1, 1, 2};
    for (unsigned i = 0; i < sizeof hz / sizeof *hz; i++) {
        const uint64_t P = pace_lock_period(ks[i], hz[i]);
        PaceClock c = {0, 0, 100};
        PaceLock p;
        memset(&p, 0, sizeof p);
        uint64_t now = 1000000, frame = 0, d = 0;
        /* 20 frames on the panel's clock: locked, the game's wait passes at each swap */
        for (int f = 0; f < 20; f++) {
            uint64_t entry = pace_clock_count(&c, now + 5000000);
            now += P;   /* the swap waited for the refresh */
            pace_lock_step(&p, now, P, 0, &d);
            if (p.locked) pace_clock_lock(&c, &frame, now);
            CHECK(p.locked, "%.2f Hz: locked at frame %d", (double)hz[i], f);
            CHECK(sim_spin_vcount(&c, now, entry) == now, "%.2f Hz: the game's wait ends at the swap (%d)", (double)hz[i], f);
        }
        /* the swap stops waiting (a compositor, a hidden window): 6 ms of work, 0.2 ms swaps */
        int lost_at = -1;
        for (int f = 0; f < 10 && lost_at < 0; f++) {
            uint64_t start = now;
            now += 6000000;
            uint64_t entry = pace_clock_count(&c, now);
            now += 200000;   /* the swap returns at once */
            int ev = pace_lock_step(&p, now, P, 0, &d);
            if (ev == PACE_LOCK_LOST) lost_at = f;
            if (!p.locked) break;   /* lost: the software pacer takes this frame (pace_soft) */
            pace_clock_lock(&c, &frame, now);
            uint64_t back = sim_spin_vcount(&c, now, entry);
            CHECK(back == now, "%.2f Hz frame %d: the non-waiting swap is a vblank (%.2f ms more)", (double)hz[i], f,
                  (back - now) / 1e6);
            now = back;
            CHECK(now - start < P / 2, "%.2f Hz frame %d: no extra period", (double)hz[i], f);
        }
        CHECK(lost_at >= 0 && lost_at <= 2, "%.2f Hz: lock lost at frame %d (want within 3)", (double)hz[i], lost_at);
    }
}

/* F2: 59.94 Hz with adaptive vsync, a late frame tears (the swap returns at once, off the grid): the GL
 * thread's wait ends with the present, and the count has stepped past the game's entry, so the next
 * frame is not dropped too; the lock stays */
static void test_f2_adaptive_double_drop(void) {
    const uint64_t P = pace_lock_period(1, 59.94f);
    PaceClock c = {0, 0, 100};
    PaceLock p;
    memset(&p, 0, sizeof p);
    uint64_t now = 3000000, frame = 0, d = 0, prev_swap = now;
    int late = 0;
    for (int f = 0; f < 600; f++) {
        uint64_t work = f % 97 == 50 ? P + 3000000 : 7000000;   /* now and then a frame over the period */
        uint64_t end = now + work, swap = end;
        uint64_t entry = pace_clock_count(&c, end);
        if (swap < prev_swap + P) swap = prev_swap + P;           /* on time: waits for the refresh */
        else swap += 100000, late++;                              /* late: adaptive vsync tears at once */
        int ev = pace_lock_step(&p, swap, P, pace_swap_fast(end, swap), &d);
        CHECK(ev != PACE_LOCK_LOST, "frame %d: adaptive vsync keeps the lock", f);
        pace_clock_lock(&c, &frame, swap);
        uint64_t back = sim_wait_vblank_paced(&c, swap, 1);
        CHECK(back == swap, "frame %d: the GL thread's wait ends with the present", f);
        CHECK(sim_spin_vcount(&c, swap, entry) == swap || work >= P, "frame %d: a CheckVSync spinner goes on at the swap", f);
        prev_swap = swap;
        now = back;
    }
    CHECK(late >= 5 && p.locked, "late frames %d, locked %d", late, p.locked);
    /* another thread waiting (no present): the next vblank after its call */
    uint64_t t = now + 4000000;
    uint64_t w = sim_wait_vblank_paced(&c, t, 0);
    CHECK(w > t && w - t <= PACE_PERIOD_NS && pace_clock_count(&c, w) == pace_clock_count(&c, t) + 1,
          "a secondary thread waits a vblank");
}

/* F4: the late start's delay plus a wake overshoot add up to about a period, so a swap that stopped
 * waiting would look like a panel-period frame (over 92 %) for ever. The swap returning within 0.5 ms
 * of the submit after a delayed frame ends the late start (a miss: the next frames show the raw work)
 * and counts as fast under 96 %: the lock drops within 3 frames. */
static void test_f4_late_masks_nonwaiting(void) {
    const uint64_t P = pace_lock_period(1, 60.0f), W = 4000000, OVERSHOOT = 1500000, S = 200000;
    PaceLock p;
    PaceLate l;
    PaceClock c = {0, 0, 100};
    memset(&p, 0, sizeof p);
    memset(&l, 0, sizeof l);
    uint64_t now = 2000000, frame = 0, d = 0, delay = 0, prev_delay = 0;
    for (int f = 0; f < 200; f++) {   /* locked, the late start warmed up */
        uint64_t end = now + delay + W;
        now += P;
        int fast = pace_swap_fast(end, now);
        CHECK(!fast, "frame %d: a waiting swap is not fast", f);
        pace_late_check_swap(&l, prev_delay, fast);
        pace_lock_step(&p, now, P, fast, &d);
        pace_clock_lock(&c, &frame, now);
        pace_late_sample(&l, W, 0);
        prev_delay = delay = pace_late_delay(&l, P, PACE_HEADROOM_NS);
    }
    CHECK(p.locked && delay > 0 && delay == P - W - PACE_HEADROOM_NS, "late start active (%llu)", (unsigned long long)delay);
    unsigned misses0 = l.misses;
    int lost_at = -1;
    uint64_t d_first = 0;
    for (int f = 0; f < 10 && lost_at < 0; f++) {   /* the swap stops waiting */
        uint64_t end = now + delay + OVERSHOOT + W;
        now = end + S;
        int fast = pace_swap_fast(end, now);
        CHECK(fast, "frame %d: a swap %llu ns after the submit is fast", f, (unsigned long long)S);
        pace_late_check_swap(&l, prev_delay, fast);
        if (pace_lock_step(&p, now, P, fast, &d) == PACE_LOCK_LOST) lost_at = f;
        if (f == 0) d_first = d;
        pace_late_sample(&l, W, 0);
        prev_delay = delay = pace_late_delay(&l, P, PACE_HEADROOM_NS);
        CHECK(delay == 0, "frame %d: no late start after a non-waiting swap", f);
    }
    CHECK(d_first * 100 >= P * 92 && d_first * 100 < P * 96, "the first frame looks like the panel's (%.2f ms)",
          d_first / 1e6);
    CHECK(l.misses == misses0 + 1, "one miss: the late start stops (%u)", l.misses - misses0);
    CHECK(lost_at >= 0 && lost_at <= 2, "lock lost at frame %d (want within 3)", lost_at);
    /* a fast swap after an undelayed frame is no miss; a waiting swap after a delayed one neither */
    PaceLate q;
    memset(&q, 0, sizeof q);
    CHECK(!pace_late_check_swap(&q, 0, 1) && !pace_late_check_swap(&q, 5000000, 0) && q.misses == 0, "no false miss");
    CHECK(pace_late_check_swap(&q, 5000000, 1) && q.misses == 1 && q.hold == PACE_MISS_HOLD, "the miss");
    CHECK(!pace_swap_fast(0, 100) && pace_swap_fast(100, 100) && pace_swap_fast(100, 100 + 499999) &&
          !pace_swap_fast(100, 100 + 500000) && !pace_swap_fast(200, 100), "pace_swap_fast edges");
    /* the 96 % rule only with the hint: 94 % alone is a panel frame */
    PaceLock r;
    memset(&r, 0, sizeof r);
    uint64_t t = 1000;
    pace_lock_step(&r, t, P, 0, &d);
    for (int i = 0; i < 5; i++) { t += P * 94 / 100; pace_lock_step(&r, t, P, 0, &d); }
    CHECK(r.locked && r.fast == 0, "94 %% frames without the hint keep the lock");
    for (int i = 0; i < 3; i++) { t += P * 94 / 100; pace_lock_step(&r, t, P, 1, &d); }
    CHECK(!r.locked, "94 %% frames with a non-waiting swap lose it");
}

/* a locked game with GPU time after the submit: a frame misses its refresh when submit + gpu passes it */
static int sim_gpu_bound(PaceLate *l, int frames, uint64_t gpu, int *min_gap_after) {
    const uint64_t P = PACE_PERIOD_NS, W = 4000000;
    uint64_t vblank = 0, start = 0;
    int misses = 0, last = -1, gap = 1 << 30;
    for (int f = 0; f < frames; f++) {
        uint64_t next = vblank + P;
        int missed = start + W + gpu > next;
        if (missed) {
            next += P;
            if (last >= 600 && f - last < gap) gap = f - last;
            last = f;
            misses++;
        }
        pace_late_sample(l, W, missed);
        uint64_t delay = pace_late_delay(l, P, PACE_HEADROOM_NS);
        vblank = next;
        start = next + delay;
    }
    if (min_gap_after) *min_gap_after = gap;
    return misses;
}

/* F6: a GPU-bound frame (5 ms of GPU after the submit) misses with the fixed 2.5 ms headroom, holds
 * 120 frames, then misses again: a stutter every 2 s. Each miss widens the headroom by 2 ms, so the
 * misses stop; 1800 clean frames (30 s) narrow it by 0.5 ms. */
static void test_f6_headroom_adapts(void) {
    PaceLate l;
    memset(&l, 0, sizeof l);
    int gap;
    int misses = sim_gpu_bound(&l, 36000, 5000000, &gap);   /* 10 minutes */
    CHECK(misses <= 12, "GPU-bound: %d misses in 10 min (the fixed headroom: one every 2 s, ~290)", misses);
    CHECK(gap >= 1800, "after the first 10 s the misses are 30 s apart or more (%d frames)", gap);
    CHECK(l.headroom_extra <= PACE_PERIOD_NS, "bounded (%llu)", (unsigned long long)l.headroom_extra);
    /* a miss widens by 2 ms (capped at a period) and restarts the clean count */
    PaceLate m;
    memset(&m, 0, sizeof m);
    m.clean_frames = 77;
    pace_late_miss(&m);
    CHECK(m.headroom_extra == 2000000ull && m.clean_frames == 0 && m.hold == PACE_MISS_HOLD, "a miss widens 2 ms");
    for (int i = 0; i < 20; i++) pace_late_miss(&m);
    CHECK(m.headroom_extra == PACE_PERIOD_NS, "capped at a period (%llu)", (unsigned long long)m.headroom_extra);
    /* 1800 clean frames narrow it by 0.5 ms */
    PaceLate k;
    memset(&k, 0, sizeof k);
    for (int i = 0; i < 60; i++) pace_late_sample(&k, 4000000, 0);
    pace_late_miss(&k);
    pace_late_miss(&k);   /* 4 ms more */
    for (int i = 0; i < PACE_MISS_HOLD; i++) CHECK(pace_late_delay(&k, PACE_PERIOD_NS, PACE_HEADROOM_NS) == 0, "hold %d", i);
    uint64_t d0 = pace_late_delay(&k, PACE_PERIOD_NS, PACE_HEADROOM_NS);
    CHECK(d0 == PACE_PERIOD_NS - 4000000 - PACE_HEADROOM_NS - 4000000, "the delay keeps the extra headroom (%llu)",
          (unsigned long long)d0);
    for (int i = 1; i < 1799; i++) pace_late_delay(&k, PACE_PERIOD_NS, PACE_HEADROOM_NS);
    CHECK(k.headroom_extra == 4000000ull && k.clean_frames == 1799, "1799 clean frames: unchanged (%u)", k.clean_frames);
    pace_late_delay(&k, PACE_PERIOD_NS, PACE_HEADROOM_NS);
    CHECK(k.headroom_extra == 3500000ull && k.clean_frames == 0, "1800 clean frames: -0.5 ms (%llu)",
          (unsigned long long)k.headroom_extra);
    for (int i = 0; i < 1800 * 8; i++) pace_late_delay(&k, PACE_PERIOD_NS, PACE_HEADROOM_NS);
    CHECK(k.headroom_extra == 0 && pace_late_delay(&k, PACE_PERIOD_NS, PACE_HEADROOM_NS) ==
          PACE_PERIOD_NS - 4000000 - PACE_HEADROOM_NS, "decays to none (%llu)", (unsigned long long)k.headroom_extra);
    /* no room with the extra headroom (no delay) still counts as clean, so the extra cannot stick */
    PaceLate n;
    memset(&n, 0, sizeof n);
    for (int i = 0; i < 60; i++) pace_late_sample(&n, 9000000, 0);
    for (int i = 0; i < 3; i++) pace_late_miss(&n);   /* 6 ms more: 9 + 2.5 + 6 > 16.7 */
    for (int i = 0; i < PACE_MISS_HOLD; i++) pace_late_delay(&n, PACE_PERIOD_NS, PACE_HEADROOM_NS);
    for (int i = 0; i < 1800; i++) CHECK(pace_late_delay(&n, PACE_PERIOD_NS, PACE_HEADROOM_NS) == 0, "no room %d", i);
    CHECK(n.headroom_extra == 5500000ull, "no-room frames narrow it too (%llu)", (unsigned long long)n.headroom_extra);
    /* warming up counts nothing; reset clears both */
    PaceLate z;
    memset(&z, 0, sizeof z);
    pace_late_miss(&z);
    z.hold = 0;
    for (int i = 0; i < 2000; i++) pace_late_delay(&z, PACE_PERIOD_NS, PACE_HEADROOM_NS);
    CHECK(z.headroom_extra == 2000000ull && z.clean_frames == 0, "no samples: no decay");
    pace_late_reset(&n);
    CHECK(n.headroom_extra == 0 && n.clean_frames == 0, "reset");
}

/* F7: a multi-second frame (a window drag, a keepalive) is a spike but feeds at most a period into the
 * estimate, so the late start comes back after the hold instead of seconds later */
static void test_f7_work_clamp(void) {
    PaceLate l;
    memset(&l, 0, sizeof l);
    for (int i = 0; i < 60; i++) pace_late_sample(&l, 4000000, 0);
    pace_late_sample(&l, 3ull * PACE_NS_PER_S, 0);
    CHECK(l.spikes == 1 && l.hold == PACE_SPIKE_HOLD, "the raw sample is a spike");
    CHECK(l.est == PACE_PERIOD_NS, "the estimate is clamped to a period (%llu)", (unsigned long long)l.est);
    for (int i = 0; i < 150; i++) pace_late_sample(&l, 4000000, 0);
    CHECK(l.est < 4500000, "back near the work in 150 frames (%.2f ms)", l.est / 1e6);
    /* the first sample is clamped too, and a raw miss still counts */
    PaceLate f;
    memset(&f, 0, sizeof f);
    pace_late_sample(&f, 2ull * PACE_NS_PER_S, 0);
    CHECK(f.est == PACE_PERIOD_NS, "first sample clamped");
    pace_late_sample(&f, 5ull * PACE_NS_PER_S, 1);
    CHECK(f.misses == 1 && f.est == PACE_PERIOD_NS, "a miss with a clamped sample");
}


static void test_vr_timing_policy(void) {
    for (int interval = -8; interval <= 8; ++interval) {
        CHECK(pace_vr_swap_interval(0, interval) == interval, "desktop setting preserved");
        CHECK(pace_vr_swap_interval(1, interval) == 0, "VR never requests desktop vsync");
    }
    for (int flag = 0; flag <= 1; ++flag) {
        CHECK(pace_vr_legacy(0, flag) == flag, "desktop legacy setting");
        CHECK(pace_vr_late_now(0, flag) == flag, "desktop late policy");
        CHECK(!pace_vr_legacy(1, flag), "VR must use shared clock");
        CHECK(pace_vr_late_now(1, flag), "VR must not add a full frame sleep on miss");
    }
    CHECK(!pace_vsync_lockable(1, pace_vr_swap_interval(1,1), 60), "no VR lock even if a driver reports vsync");
    PaceClock c = {0,0,100};
    uint64_t frame = 0;
    int ev = -1;
    uint64_t now = pace_grid_ns(1,100) + 2000000ull;
    uint64_t target = pace_soft_step(&c,&frame,now,100,&ev);
    CHECK(ev == PACE_SOFT_LATE && target == pace_grid_ns(2,100), "stock late deadline");
    if (pace_vr_late_now(1,0)) target = pace_soft_late_now(&c,&frame,now,ev,target);
    CHECK(target == 0 && frame == 1, "VR avoids waiting another refresh on miss");
    CHECK(pace_soft_step(&c,&frame,now+1000000ull,100,&ev)==pace_grid_ns(2,100),
          "subsequent frame retains original grid");
}

int main(void) {
    test_vr_timing_policy();
    test_grid();
    test_clock();
    test_soft();
    test_speed();
    test_late_now();
    test_restart();
    test_vsync_multiple();
    test_lock_machine();
    test_clock_lock();
    test_sleep_split();
    test_late();
    test_late_locked_sim();
    test_f1_nonwaiting_lock();
    test_f2_adaptive_double_drop();
    test_f4_late_masks_nonwaiting();
    test_f6_headroom_adapts();
    test_f7_work_clamp();
    if (g_fail) {
        fprintf(stderr, "pacing_test: %d of %d checks failed\n", g_fail, g_checks);
        return 1;
    }
    printf("pacing_test: %d checks passed (%d-bit)\n", g_checks, (int)(sizeof(void *) * 8));
    return 0;
}
