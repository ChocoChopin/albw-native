/* Host test of the render-then-present wrapper (native/sdk/render_early.c): the decompiled body,
 * the GSP / nngx calls and the sdk/gfx.c helpers are mocks that log each call and model multi-tick
 * buffer serials + stopped-dispatcher semantics, verifying:
 *   - frame 0 boot gate, slot 0..2 ordering, +0x189 draw gate + fresh-write serial check,
 *   - func_00601600 stopped dispatcher after early run so prepare-thread DMA waits for main thread,
 *   - multi-tick 3-slot rotation across 30 Hz +0x189 / +0x18A gate transitions (no stale k-2 read).
 *
 *   clang -std=gnu11 -O1 -Wall -Wextra -Werror native/sdk/render_early.c \
 *         native/sdk/test/render_early_test.c -o render_early_test && ./render_early_test */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../gfx_early.h"

uint32_t func_0032259C(int32_t *param_1, uint32_t param_2, uint32_t param_3);
void func_005FEF2C(uint32_t display);
void func_005FF5DC(uint32_t id);
void func_00601658(uint32_t display);

/* ------------------------------------------------------------------ mocks & state models */

enum { C_DECOMP = 1, C_FLUSH, C_RUN, C_STOP, C_ACTIVE, C_BIND, C_SWAP, C_MARK };
typedef struct { int kind; uint32_t a, b; } Call;
static Call g_log[64];
static int g_n;
static int g_enabled = 1, g_pending = 1;
static uint32_t g_decomp_ret;
static int32_t *g_decomp_self;
static uint32_t g_decomp_p2, g_decomp_p3;
static char g_devmem[16];

/* simulated display-buffer serials (id = 0x100..0x102 top, 0x200..0x202 bottom, 0x300..0x302 ext) */
static uint64_t g_dbuf_ser[3][3];
static int g_pending_top_slot, g_pending_bot_slot;   /* -1 if current list has no write for that screen */
static uint64_t g_next_ser;

/* simulated nngx command-list + dispatcher model (for loader-append and multi-tick tests) */
typedef struct {
    uint32_t req_used, req_run;
    int irq_on_done;
    int callback;              /* nonzero: the list has a completion callback (CmdList.callback) */
    int req_is_dma[16];
} SimList;
static struct {
    int active;                /* nonzero in dispatcher / multi-tick simulation */
    int sim_decomp;            /* nonzero when __decomp also drives SwapBuffers on (i+2)%3 + 0x18A */
    SimList list;
    int run_enabled, running;
    uint32_t active_disp;
    uint32_t bound[3];         /* 0: 0x400, 1: 0x401, 2: 0x410 */
    uint32_t shown[3];
    uint64_t shown_ser[2];
    int cur_thread;            /* 1 = main/GL thread, 2 = prepare thread */
    int early_cb_fired;        /* suppresses second irq_on_done callback on post-wait kick */
    int main_cbs, prep_cbs;
    int main_dma_exec, prep_dma_exec;
} g_sim;

static void log_call(int kind, uint32_t a, uint32_t b) {
    if (g_n < (int)(sizeof g_log / sizeof g_log[0])) g_log[g_n] = (Call){kind, a, b};
    g_n++;
}

static uint64_t *ser_slot(uint32_t id) {
    if (id >= 0x100u && id < 0x103u) return &g_dbuf_ser[0][id - 0x100u];
    if (id >= 0x200u && id < 0x203u) return &g_dbuf_ser[1][id - 0x200u];
    if (id >= 0x300u && id < 0x303u) return &g_dbuf_ser[2][id - 0x300u];
    return NULL;
}

static void sim_kick(void) {
    if (!g_sim.running || !g_sim.run_enabled) return;
    int early_done = g_sim.early_cb_fired;
    if (early_done) g_sim.early_cb_fired = 0;
    uint32_t done = 0;
    while (g_sim.list.req_run < g_sim.list.req_used) {
        uint32_t idx = g_sim.list.req_run++;
        done++;
        if (g_sim.list.req_is_dma[idx]) {
            if (g_sim.cur_thread == 1) g_sim.main_dma_exec++;
            else g_sim.prep_dma_exec++;
        }
    }
    if (done && g_sim.list.irq_on_done && g_sim.list.callback && !early_done) {
        if (g_sim.cur_thread == 1) g_sim.main_cbs++;
        else g_sim.prep_cbs++;
    }
}

uint32_t func_0032259C__decomp(int32_t *param_1, uint32_t param_2, uint32_t param_3) {
    g_decomp_self = param_1, g_decomp_p2 = param_2, g_decomp_p3 = param_3;
    log_call(C_DECOMP, param_2, param_3);
    if (g_sim.active && g_sim.sim_decomp && param_1 && param_1[0x53] >= 1) {
        g_sim.running = 1;
        g_sim.run_enabled = 0;   /* 0032259C -> func_00601600 stops dispatcher before swap */
        uint32_t prev_i = (uint32_t)(param_1[0x49] + 2) % 3u;
        func_005FEF2C(0x400);
        func_005FF5DC((uint32_t)param_1[prev_i + 0x4C]);
        func_005FEF2C(0x410);
        func_005FF5DC((uint32_t)param_1[prev_i + 0x57]);
        if (*((const uint8_t *)param_1 + 0x18A) == 0) {
            func_005FEF2C(0x401);
            func_005FF5DC((uint32_t)param_1[prev_i + 0x4F]);
            func_00601658(0x402);
        } else {
            func_00601658(0x400);
        }
    }
    return g_decomp_ret;
}

void *func_0010EE40(void) { return g_devmem; }
uint32_t func_001022F4(void) { return sizeof g_devmem; }
uint32_t func_003E35DC(const void *addr, uint32_t size) {
    log_call(C_FLUSH, addr == g_devmem, size);
    return 0;
}
void func_00601390(void) {
    log_call(C_RUN, 0, 0);
    if (g_pending_top_slot >= 0 && g_pending_top_slot < 3) {
        g_dbuf_ser[0][g_pending_top_slot] = ++g_next_ser;
        g_dbuf_ser[2][g_pending_top_slot] = g_next_ser;
        g_pending_top_slot = -1;
    }
    if (g_pending_bot_slot >= 0 && g_pending_bot_slot < 3) {
        g_dbuf_ser[1][g_pending_bot_slot] = ++g_next_ser;
        g_pending_bot_slot = -1;
    }
    if (g_sim.active) {
        g_sim.running = 1;
        g_sim.run_enabled = 1;
        sim_kick();
    }
}
void func_00601600(void) {
    log_call(C_STOP, 0, 0);
    if (g_sim.active && g_sim.running) g_sim.run_enabled = 0;
}
void func_005FEF2C(uint32_t display) {
    log_call(C_ACTIVE, display, 0);
    if (g_sim.active) g_sim.active_disp = display;
}
void func_005FF5DC(uint32_t id) {
    log_call(C_BIND, id, 0);
    if (g_sim.active) {
        int s = g_sim.active_disp == 0x401u ? 1 : g_sim.active_disp == 0x410u ? 2 : 0;
        g_sim.bound[s] = id;
    }
}
void func_00601658(uint32_t display) {
    log_call(C_SWAP, display, 0);
    if (g_sim.active) {
        for (int s = 0; s < 2; s++) {
            if (display == 0x400u + (uint32_t)s || display == 0x402u) {
                uint32_t id = g_sim.bound[s];
                uint64_t *ps = ser_slot(id);
                if (id && ps && *ps) {
                    g_sim.shown[s] = id;
                    g_sim.shown_ser[s] = *ps;
                }
            }
        }
    }
}
int albw_gfx_render_early_enabled(void) { return g_enabled; }
void albw_gfx_run_early_submission(uint32_t top_dbuf_id, uint32_t right_dbuf_id, uint32_t bottom_dbuf_id) {
    (void)top_dbuf_id;
    (void)right_dbuf_id;
    (void)bottom_dbuf_id;
    func_00601390();
    func_00601600();
}
int albw_gfx_bound_has_pending(void) {
    return g_sim.active ? (g_sim.list.req_run < g_sim.list.req_used) : g_pending;
}
uint64_t albw_gfx_dbuf_serial(uint32_t dbuf_id) {
    uint64_t *ps = ser_slot(dbuf_id);
    return ps ? *ps : 0;
}
void albw_gfx_mark_early_submission(uint32_t top, uint32_t bot) {
    log_call(C_MARK, top, bot);
    /* mirrors sdk/gfx.c: marked only when the early run fired irq_on_done (which needs a callback) */
    if (g_sim.active)
        g_sim.early_cb_fired = g_sim.list.req_run > 0 && g_sim.list.irq_on_done && g_sim.list.callback;
}

/* ------------------------------------------------------------------ helpers */

static int g_fail;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

static int32_t g_self[0x70];   /* framework object, 0x1C0 bytes (fields up to 0x59, gates at +0x189/+0x18A) */

static void reset(void) {
    memset(g_log, 0, sizeof g_log);
    memset(g_dbuf_ser, 0, sizeof g_dbuf_ser);
    memset(&g_sim, 0, sizeof g_sim);
    g_n = 0;
    g_enabled = 1, g_pending = 1, g_decomp_ret = 0;
    g_decomp_self = NULL;
    g_pending_top_slot = g_pending_bot_slot = -1;
    g_next_ser = 0;
    memset(g_self, 0, sizeof g_self);
    for (int i = 0; i < 3; i++) {
        g_self[0x4C + i] = 0x100 + i;   /* top */
        g_self[0x4F + i] = 0x200 + i;   /* bottom */
        g_self[0x57 + i] = 0x300 + i;   /* top right eye */
    }
    g_self[0x53] = 1;
}

static void set_draw_gate(uint8_t v) { ((uint8_t *)g_self)[0x189] = v; }
static void set_prev_gate(uint8_t v) { ((uint8_t *)g_self)[0x18A] = v; }

static int is(int k, int kind, uint32_t a, uint32_t b) {
    return k < g_n && g_log[k].kind == kind && g_log[k].a == a && g_log[k].b == b;
}

static void expect_passthrough(const char *what) {
    if (g_n != 1 || !is(0, C_DECOMP, 0x11, 0x22)) {
        fprintf(stderr, "FAIL %s: expected only the decompiled call, got %d calls\n", what, g_n);
        g_fail++;
    }
}

/* ------------------------------------------------------------------ tests */

static void test_boot_frame(void) {
    reset();
    g_self[0x53] = 0;
    g_decomp_ret = 0;
    CHECK(func_0032259C(g_self, 0x11, 0x22) == 0);
    expect_passthrough("frame 0");
    g_self[0x53] = -1;
    g_n = 0;
    func_0032259C(g_self, 0x11, 0x22);
    expect_passthrough("frames < 0");
}

static void test_normal_tick(void) {
    for (uint32_t i = 0; i < 3; i++) {
        reset();
        g_self[0x49] = (int32_t)i;
        g_self[0x53] = 3;
        g_pending_top_slot = (int)i;
        g_pending_bot_slot = (int)i;
        g_decomp_ret = 0xABCD0000u + i;
        CHECK(func_0032259C(g_self, 0x11, 0x22) == 0xABCD0000u + i);
        CHECK(g_decomp_self == g_self && g_decomp_p2 == 0x11 && g_decomp_p3 == 0x22);
        CHECK(g_n == 12);
        CHECK(is(0, C_DECOMP, 0x11, 0x22));
        CHECK(is(1, C_FLUSH, 1, sizeof g_devmem));
        CHECK(is(2, C_RUN, 0, 0));
        CHECK(is(3, C_STOP, 0, 0));
        CHECK(is(4, C_ACTIVE, 0x400, 0));
        CHECK(is(5, C_BIND, 0x100 + i, 0));
        CHECK(is(6, C_ACTIVE, 0x410, 0));
        CHECK(is(7, C_BIND, 0x300 + i, 0));
        CHECK(is(8, C_ACTIVE, 0x401, 0));
        CHECK(is(9, C_BIND, 0x200 + i, 0));
        CHECK(is(10, C_SWAP, 0x402, 0));
        CHECK(is(11, C_MARK, 0x100 + i, 0x200 + i));
    }
}

static void test_bottom_gate(void) {
    for (uint32_t i = 0; i < 3; i++) {
        reset();
        g_self[0x49] = (int32_t)i;
        g_pending_top_slot = (int)i;
        set_draw_gate(1);   /* 00323180 skipped bottom transfer this tick */
        set_prev_gate(0);   /* even when previous tick was open, early swap follows +0x189 */
        g_decomp_ret = 7;
        CHECK(func_0032259C(g_self, 0x11, 0x22) == 7);
        CHECK(g_n == 10);
        CHECK(is(0, C_DECOMP, 0x11, 0x22));
        CHECK(is(1, C_FLUSH, 1, sizeof g_devmem));
        CHECK(is(2, C_RUN, 0, 0));
        CHECK(is(3, C_STOP, 0, 0));
        CHECK(is(4, C_ACTIVE, 0x400, 0));
        CHECK(is(5, C_BIND, 0x100 + i, 0));
        CHECK(is(6, C_ACTIVE, 0x410, 0));
        CHECK(is(7, C_BIND, 0x300 + i, 0));
        CHECK(is(8, C_SWAP, 0x400, 0));
        CHECK(is(9, C_MARK, 0x100 + i, 0));
        for (int k = 0; k < g_n; k++) CHECK(!(g_log[k].kind == C_ACTIVE && g_log[k].a == 0x401));
    }
    /* only the byte at +0x189 gates: its neighbours in the same word (+0x188/+0x18A/+0x18B) do not */
    reset();
    g_pending_top_slot = 0;
    g_pending_bot_slot = 0;
    ((uint8_t *)g_self)[0x188] = 1;
    ((uint8_t *)g_self)[0x18A] = 1;
    ((uint8_t *)g_self)[0x18B] = 1;
    func_0032259C(g_self, 0x11, 0x22);
    CHECK(g_n == 12 && is(10, C_SWAP, 0x402, 0) && is(11, C_MARK, 0x100, 0x200));
}

static void test_unwritten_bottom(void) {
    /* +0x189 == 0 and slot 1 holds a stale bottom serial from k-3, but this tick did NOT write it */
    reset();
    g_self[0x49] = 1;
    g_dbuf_ser[1][1] = 42;
    g_pending_top_slot = 1;
    g_pending_bot_slot = -1;
    func_0032259C(g_self, 0x11, 0x22);
    CHECK(g_n == 10 && is(8, C_SWAP, 0x400, 0) && is(9, C_MARK, 0x101, 0));
    for (int k = 0; k < g_n; k++) CHECK(!(g_log[k].kind == C_ACTIVE && g_log[k].a == 0x401));
}

static void test_already_drained(void) {
    reset();
    g_pending = 0;   /* HOME / sleep / software-keyboard: 00322944 / 0032274C ran via 00322BF0 */
    g_decomp_ret = 3;
    CHECK(func_0032259C(g_self, 0x11, 0x22) == 3);
    expect_passthrough("drained");
}

static void test_disabled(void) {
    reset();
    g_enabled = 0;
    g_decomp_ret = 9;
    CHECK(func_0032259C(g_self, 0x11, 0x22) == 9);
    expect_passthrough("ALBW_RENDER_EARLY=0");
}

static void test_guards(void) {
    static const int32_t bad[] = {3, 4, 0x7FFFFFFF, -1, (int32_t)0x80000000};
    for (unsigned k = 0; k < sizeof bad / sizeof bad[0]; k++) {
        reset();
        g_self[0x49] = bad[k];
        g_decomp_ret = 5;
        CHECK(func_0032259C(g_self, 0x11, 0x22) == 5);
        expect_passthrough("slot out of range");
    }
}

/* Multi-tick 3-slot rotation with 30 Hz +0x189 draw gating and 00322880's +0x18A latch:
 * ensures the k (gated) -> k+1 (ungated) transition never swaps slot k+1's stale k-2 bottom buffer. */
static void test_multitick_rotation(void) {
    static const uint8_t gate_seq[8] = {0, 0, 1, 0, 1, 1, 0, 0};
    reset();
    g_sim.active = 1;
    g_sim.sim_decomp = 1;
    g_sim.cur_thread = 1;

    uint64_t expected_bot_ser = 0;
    uint64_t prev_shown_top = 0, prev_shown_bot = 0;
    for (int tick = 0; tick < 8; tick++) {
        uint32_t i = (uint32_t)g_self[0x49];
        set_draw_gate(gate_seq[tick]);
        /* Calc + Draw records into cmdlist[cur] */
        g_pending_top_slot = (int)i;
        g_sim.list.req_used = 1;
        g_sim.list.req_run = 0;
        if (gate_seq[tick] == 0) g_pending_bot_slot = (int)i;
        else g_pending_bot_slot = -1;

        g_n = 0;
        func_0032259C(g_self, 0x11, 0x22);
        if (tick == 0) {
            /* boot frame: post-wait 00601390 runs */
            func_00601390();
            expected_bot_ser = g_dbuf_ser[1][i];
        } else {
            uint64_t expect_top = g_dbuf_ser[0][i];
            if (gate_seq[tick] == 0) expected_bot_ser = g_dbuf_ser[1][i];
            /* verify present_maybe scans out exact fresh top & monotonic latest bottom */
            CHECK(g_sim.shown[0] == (uint32_t)(0x100u + i));
            CHECK(g_sim.shown_ser[0] == expect_top);
            CHECK(g_sim.shown_ser[0] > prev_shown_top);
            CHECK(g_sim.shown_ser[1] == expected_bot_ser);
            CHECK(g_sim.shown_ser[1] >= prev_shown_bot);
            prev_shown_top = g_sim.shown_ser[0];
            prev_shown_bot = g_sim.shown_ser[1];
            /* post-wait 00601390 finds req_run == req_used */
            CHECK(g_sim.list.req_run == g_sim.list.req_used);
            func_00601390();
        }
        /* 00322880 latches +0x18A = +0x189 and 00322460 advances slot + frame counter */
        set_prev_gate(gate_seq[tick]);
        g_self[0x49] = (int32_t)((i + 1u) % 3u);
        if (g_self[0x53] < 3) g_self[0x53]++;
    }
}

/* Stopped dispatcher across unlocked 00322880 wait: a prepare-thread DMA appended via
 * nngxAddVramDmaCommand queues without executing or firing callbacks until main post-wait 00601390. */
static void test_loader_append_stopped(void) {
    reset();
    g_sim.active = 1;
    g_sim.sim_decomp = 1;
    g_sim.cur_thread = 1;
    g_self[0x49] = 1;
    g_self[0x53] = 2;
    g_pending_top_slot = 1;
    g_pending_bot_slot = 1;
    g_sim.list.irq_on_done = 1;
    g_sim.list.callback = 1;
    g_sim.list.req_used = 2;
    g_sim.list.req_run = 0;

    func_0032259C(g_self, 0x11, 0x22);
    CHECK(g_sim.run_enabled == 0);
    CHECK(g_sim.list.req_run == 2);
    CHECK(g_sim.main_cbs == 1);
    CHECK(g_sim.prep_cbs == 0);

    /* prepare thread locks and calls nngxAddVramDmaCommand -> req_commit -> sim_kick while wait runs */
    g_sim.cur_thread = 2;
    uint32_t idx = g_sim.list.req_used++;
    g_sim.list.req_is_dma[idx] = 1;
    sim_kick();
    CHECK(g_sim.list.req_run == 2);   /* stayed queued */
    CHECK(g_sim.prep_dma_exec == 0);
    CHECK(g_sim.prep_cbs == 0);

    /* post-wait main thread runs func_00322460's original func_00601390(): executes the queued
     * loader DMA on the main thread WITHOUT firing a duplicate completion callback for this tick */
    g_sim.cur_thread = 1;
    func_00601390();
    CHECK(g_sim.list.req_run == 3);
    CHECK(g_sim.main_dma_exec == 1);
    CHECK(g_sim.main_cbs == 1);
    CHECK(g_sim.prep_cbs == 0);

    /* next tick after list_reset fires completion callback once more */
    g_sim.early_cb_fired = 0;
    g_sim.list.req_used = 1;
    g_sim.list.req_run = 0;
    g_sim.list.req_is_dma[0] = 0;
    g_pending_top_slot = 2;
    g_pending_bot_slot = 2;
    g_self[0x49] = 2;
    func_0032259C(g_self, 0x11, 0x22);
    CHECK(g_sim.main_cbs == 2);

    /* save-state restore while stopped mid-wait: the flag is a CmdList field (sdk/gfx.c), restored
     * with the list as recorded by the early run, so loader DMA queued after load fires no duplicate */
    g_sim.running = 1;
    g_sim.run_enabled = 0;
    g_sim.list.req_used = 2;
    g_sim.list.req_run = 2;
    g_sim.early_cb_fired = 1;   /* as saved */
    g_sim.cur_thread = 2;
    idx = g_sim.list.req_used++;
    g_sim.list.req_is_dma[idx] = 1;
    sim_kick();
    CHECK(g_sim.list.req_run == 2);
    g_sim.cur_thread = 1;
    func_00601390();
    CHECK(g_sim.list.req_run == 3);
    CHECK(g_sim.main_dma_exec == 2);
    CHECK(g_sim.main_cbs == 2);

    /* a non-early / legacy state: the zeroed padding byte reads 0 */
    g_sim.list.req_used = 1;
    g_sim.list.req_run = 0;
    g_sim.list.req_is_dma[0] = 0;
    g_sim.running = 1;
    g_sim.run_enabled = 0;
    g_sim.early_cb_fired = 0;
    func_00601390();
    CHECK(g_sim.main_cbs == 3);
}

/* irq_on_done off during the early run, enabled during the unlocked wait: the early run fired no
 * completion callback, so the post-wait run must fire it once - live, and after restoring a state
 * saved before or after the enable (the recorded flag travels with the list). */
static void test_irq_enabled_during_wait(void) {
    for (int restored = 0; restored < 3; restored++) {
        reset();
        g_sim.active = 1;
        g_sim.sim_decomp = 1;
        g_sim.cur_thread = 1;
        g_self[0x49] = 1;
        g_self[0x53] = 2;
        g_pending_top_slot = 1;
        g_pending_bot_slot = 1;
        g_sim.list.irq_on_done = 0;
        g_sim.list.callback = 1;
        g_sim.list.req_used = 2;
        g_sim.list.req_run = 0;
        func_0032259C(g_self, 0x11, 0x22);
        CHECK(g_sim.list.req_run == 2);
        CHECK(g_sim.main_cbs == 0);
        CHECK(g_sim.early_cb_fired == 0);
        int saved = g_sim.early_cb_fired;
        if (restored == 1) g_sim.early_cb_fired = saved;   /* saved before the enable */
        g_sim.list.irq_on_done = 1;
        if (restored == 2) g_sim.early_cb_fired = saved;   /* saved after the enable */
        g_sim.cur_thread = 2;
        uint32_t idx = g_sim.list.req_used++;
        g_sim.list.req_is_dma[idx] = 1;
        sim_kick();
        CHECK(g_sim.prep_cbs == 0);
        g_sim.cur_thread = 1;
        func_00601390();
        CHECK(g_sim.list.req_run == 3);
        CHECK(g_sim.main_cbs == 1);
    }
}

/* irq_on_done on but no completion callback during the early run (kick() fires nothing), one
 * registered during the unlocked wait: the early run must not be recorded as having fired, so the
 * post-wait run fires the callback once - live and after restoring a state saved in the wait. */
static void test_callback_set_during_wait(void) {
    for (int restored = 0; restored < 2; restored++) {
        reset();
        g_sim.active = 1;
        g_sim.sim_decomp = 1;
        g_sim.cur_thread = 1;
        g_self[0x49] = 1;
        g_self[0x53] = 2;
        g_pending_top_slot = 1;
        g_pending_bot_slot = 1;
        g_sim.list.irq_on_done = 1;
        g_sim.list.callback = 0;
        g_sim.list.req_used = 2;
        g_sim.list.req_run = 0;
        func_0032259C(g_self, 0x11, 0x22);
        CHECK(g_sim.list.req_run == 2);
        CHECK(g_sim.main_cbs == 0);
        CHECK(g_sim.early_cb_fired == 0);   /* nothing fired: nothing to suppress */
        int saved = g_sim.early_cb_fired;
        g_sim.list.callback = 1;
        if (restored) g_sim.early_cb_fired = saved;
        g_sim.cur_thread = 2;
        uint32_t idx = g_sim.list.req_used++;
        g_sim.list.req_is_dma[idx] = 1;
        sim_kick();
        CHECK(g_sim.prep_cbs == 0);
        g_sim.cur_thread = 1;
        func_00601390();
        CHECK(g_sim.list.req_run == 3);
        CHECK(g_sim.main_cbs == 1);
    }
}

int main(void) {
    test_boot_frame();
    test_normal_tick();
    test_bottom_gate();
    test_unwritten_bottom();
    test_already_drained();
    test_disabled();
    test_guards();
    test_multitick_rotation();
    test_loader_append_stopped();
    test_irq_enabled_during_wait();
    test_callback_set_during_wait();
    if (g_fail) {
        fprintf(stderr, "render_early_test: %d failure(s)\n", g_fail);
        return 1;
    }
    printf("render_early_test: OK\n");
    return 0;
}
