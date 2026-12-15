/* USA 003308E0 (EU 003308BC): opaque model draw item, pass 2 (the fading model's colour pass).
 * Pair of 00330B40 (pass 1, native/game/func_00330B40.c, which describes the item).
 *
 *   hidden in this layer, alpha <= 0, or an opaque item (+0xB0 clear) at alpha >= 1: nothing
 *   the scene's "previous element" (scene +0x1C, lets 001708A0 skip a repeated material) is
 *   cleared unless it is an element of the same type with this item's material state
 *   material 001708A0
 *   opaque item fading (+0xB0 clear): if +0xB1, alpha test off (raw 0x104 = 0); the block at scene
 *       +0x2BE8 (00132A20: blend on, rgb CONST_ALPHA / 1-CONST_ALPHA, alpha ZERO / ZERO, blend
 *       colour ff ff ff ff; depth EQUAL, no write, colour mask f) is CALLed; then the blend colour
 *       (raw 0x103) = alpha * 255 << 24
 *   draw 00170558
 *
 * Port fix (boss arena black frames, see native/game/func_00330B40.c): the block's ops had been
 * collected by the render pool GC, so the CALL ran nothing, and the two raw register writes are
 * never interpreted by the renderer. The three states are recorded as fresh ops instead
 * (sdk/gr.c gr_rec_alphatest / gr_rec_blend_fade / gr_rec_depth), so the model fades as on the 3DS.
 * Everything else follows the decompiled code (ghidra_analyzed5_v4/003/func_003308E0.c). */
#include "ghidra_types.h"
#include "../sdk/dvr_h3d_draw_origin.h"

extern int func_00100174(int *param_1);
extern int func_001708A0(int param_1, int *param_2, int param_3);
extern int func_005234B8(int param_1, uint param_2);
extern uint DAT_00330b00;   /* address of the scene pointer */
extern uint DAT_00330b04;   /* address of a guard word (bit 0: initialised) */
extern uint DAT_00330b08;   /* address of the type descriptor the IsA call takes */
extern uint DAT_00330b0c;   /* its value */
uint gr_rec_depth(uint cmd, int test, int write, int func, int color_mask);
uint gr_rec_alphatest(uint cmd, int enable, int func, int ref);
uint gr_rec_blend_fade(uint cmd, uint alpha);

#define W32(a) (*(uint *)(uintptr_t)(uint)(a))
#define F32(a) (*(float *)(uintptr_t)(uint)(a))
#define U8(a) (*(byte *)(uintptr_t)(uint)(a))
#define U16(a) (*(ushort *)(uintptr_t)(uint)(a))

undefined4 func_003308E0(int param_1, uint param_2, int *param_3, uint param_4) {
    uint model = W32(param_1 + 0x8C);
    if (param_2 != 0 && (func_005234B8(param_1, param_2) == 0 || F32(model + 0x154) <= 0.0f ||
                         (U8(param_1 + 0xB0) == 0 && 0x3F7FFFFF < (int)W32(model + 0x154))))
        return 0;
    uint scene = W32(DAT_00330b00);
    uint prev = W32(scene + 0x1C);
    if (prev != 0) {
        int clear = 1;
        if (prev != W32(param_1 + 0xAC)) {
            if ((W32(DAT_00330b04) & 1) == 0 && func_00100174((int *)(uintptr_t)DAT_00330b04) != 0)
                W32(DAT_00330b08) = DAT_00330b0c;
            int (*is_a)(void *, void *) = GFN(int (*)(void *, void *), W32(W32(prev)));
            uint same = is_a((void *)(uintptr_t)prev, (void *)(uintptr_t)DAT_00330b08) ? prev : 0;
            if (same == 0 || W32(W32(W32(same + 0x8C) + 0x20)) + (uint)U16(W32(same + 0x90)) * 0x154 !=
                                 W32(W32(model + 0x20)) + (uint)U16(W32(param_1 + 0x90)) * 0x154)
                clear = 0;
        }
        if (clear) W32(scene + 0x1C) = 0;
    }
    uint arg = 1;
    enum DvrH3dDrawOrigin origin = DVR_H3D_DRAW_UNKNOWN;
    func_001708A0(param_1, param_3, 1);
    if (U8(param_1 + 0xB0) == 0) {
        if (param_2 != 0 || (F32(model + 0x154) > 0.0f && F32(model + 0x154) < 1.0f))
            origin = DVR_H3D_DRAW_FADE_COLOR;
        scene = W32(DAT_00330b00);
        if (U8(param_1 + 0xB1) != 0) {
            *param_3 = (int)gr_rec_alphatest((uint)*param_3, 0, 0, 0);
            arg = 0x00030104;   /* as the original: the header word it wrote */
        }
        if (W32(scene + 0x2BE8) != 0) {
            *param_3 = (int)gr_rec_blend_fade((uint)*param_3,
                                              VectorFloatToUnsigned(F32(model + 0x154) * 255.0f, 3));
            *param_3 = (int)gr_rec_depth((uint)*param_3, 1, 0, 2 /* equal */, 15);
        }
    } else if (param_2 != 0 || F32(model + 0x154) > 0.0f) origin = DVR_H3D_DRAW_TRANSLUCENT;
    dvr_h3d_draw_item((uint)param_1, (uint *)param_3, arg, param_4, origin);
    return 1;
}
