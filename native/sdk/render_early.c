/* Render-then-present at 60 Hz (docs/specs/SPEC-frame-interpolation.md section 4, Pre-Phase).
 *
 * The game's frame (USA 00322460) records Calc + Draw into cmdlist[cur] for display slot
 * i = self[0x49], calls vtbl+0x78 (0032259C: swaps the previous frame's slot (i + 2) % 3 and
 * re-binds cmdlist[cur]) with the display lock held, releases the lock, waits for the vblank in
 * vtbl+0x7C (00322880 -> present_maybe: present + 60 Hz pace), and only then runs cmdlist[cur]
 * (00601390, nngxRunCmdlist). So what a present shows is the frame recorded one tick earlier.
 *
 * The decompiled 0032259C stays as it is (native/wraps.txt exports it as func_0032259C__decomp).
 * After it, while the display lock is still held, this wrapper runs the bound list now - the
 * original, whole 00601390 (every request in order, then the completion callback 0049AD24) - stops
 * the dispatcher again with 00601600 so background loader appends during the unlocked vblank wait
 * stay queued until the main thread's post-wait 00601390, and swaps slot i the way the game's
 * render-then-swap path does (00322BF0: 0x400 = self[i + 0x4C], 0x410 = self[i + 0x57], and
 * 0x401 = self[i + 0x4F] only when this tick's draw gate +0x189 (00323180, NOT the lagged
 * previous-slot byte +0x18A copied in 00322880) was open and 00601390 freshly wrote that buffer).
 * The present after the wait then shows this tick's frame, and 00322460's own 00601390 after the
 * wait finds no prior requests left (any loader DMA appended mid-wait runs on the main thread then).
 *
 * Not run: on frame 0 (self[0x53] < 1, 0032259C returns early and the original order stands), when
 * the bound list has nothing pending (the HOME / sleep / software-keyboard paths 00322944 / 0032274C
 * ran it already via 00322BF0), for a slot index outside 0..2, and with ALBW_RENDER_EARLY=0.
 *
 * This object is saved in save states (tools/gen_ssmap.py excludes only sdk/{os,gfx,fs,memory,snd,
 * light}.o): it must keep no static or global state. The switch and the telemetry live in sdk/gfx.c.
 * Because 0032274C -> 00322BF0 -> vtbl+0x7C can park a live frame inside func_0032259C /
 * func_0032259C__decomp (e.g. during player-name keyboard entry), neither function is in ss_convert
 * never_blocks[]; only the brief gfx.c helpers below are listed. */
#include <stdint.h>

#include "gfx_early.h"

uint32_t func_0032259C__decomp(int32_t *param_1, uint32_t param_2, uint32_t param_3);

/* native definitions (sdk/memory.c, sdk/gfx.c) */
void *func_0010EE40(void);                                  /* device memory base */
uint32_t func_001022F4(void);                               /* device memory size */
uint32_t func_003E35DC(const void *addr, uint32_t size);    /* GSP FlushDataCache */
void func_00601390(void);                                   /* nngxRunCmdlist */
void func_00601600(void);                                   /* nngxStopCmdlist */
void func_005FEF2C(uint32_t display);                       /* nngxActiveDisplay */
void func_005FF5DC(uint32_t id);                            /* nngxBindDisplaybuffer */
void func_00601658(uint32_t display);                       /* nngxSwapBuffers */

#define SELF_SLOT      0x49    /* display buffer slot of the frame being recorded (0..2) */
#define SELF_TOP       0x4C    /* +i: top (left eye) display buffer ids */
#define SELF_BOTTOM    0x4F    /* +i: bottom display buffer ids */
#define SELF_FRAMES    0x53    /* frames run (saturates at 3); < 1 on the first frame */
#define SELF_TOP_EXT   0x57    /* +i: top right-eye display buffer ids */
#define SELF_BOT_GATE  0x189   /* byte: draw-time 30 Hz bottom gate (00323180), before 00322880 latch to +0x18A */

/* (framework, pass-through register words) */
uint32_t func_0032259C(int32_t *param_1, uint32_t param_2, uint32_t param_3) {
    uint32_t ret = func_0032259C__decomp(param_1, param_2, param_3);
    if (!albw_gfx_render_early_enabled() || param_1[SELF_FRAMES] < 1) return ret;
    uint32_t i = (uint32_t)param_1[SELF_SLOT];
    if (i >= 3u || !albw_gfx_bound_has_pending()) return ret;

    uint32_t top_id = (uint32_t)param_1[i + SELF_TOP];
    uint32_t ext_id = (uint32_t)param_1[i + SELF_TOP_EXT];
    uint32_t cand_bot = (uint32_t)param_1[i + SELF_BOTTOM];
    int want_bot = *((const uint8_t *)param_1 + SELF_BOT_GATE) == 0;
    uint64_t bot_ser0 = want_bot ? albw_gfx_dbuf_serial(cand_bot) : 0;

    func_003E35DC(func_0010EE40(), func_001022F4());
    albw_gfx_run_early_submission(top_id, ext_id, cand_bot);   /* preserve stopped dispatcher across the unlocked 00322880 wait */

    func_005FEF2C(0x400);
    func_005FF5DC(top_id);
    func_005FEF2C(0x410);
    func_005FF5DC(ext_id);
    uint32_t bot_id = 0;
    if (want_bot && albw_gfx_dbuf_serial(cand_bot) != bot_ser0) {
        bot_id = cand_bot;
        func_005FEF2C(0x401);
        func_005FF5DC(bot_id);
        func_00601658(0x402);
    } else {
        func_00601658(0x400);
    }
    albw_gfx_mark_early_submission(top_id, bot_id);
    return ret;
}
