/* USA 00330B40 (EU 00330B1C): opaque model draw item, pass 1 (depth / ZSurface pre-pass).
 * Pair of 003308E0 (pass 2, native/game/func_003308E0.c). Item = draw element of a model (model at
 * +0x8C, material index at *(+0x90), flags +0xB0 / +0xB1, model alpha float at model +0x154).
 *
 *   hidden in this layer, translucent item (+0xB0) or alpha <= 0: nothing
 *   alpha == 1.0: plain draw (material 001708A0 + draw 00170558)
 *   alpha < 1, +0xB1 clear: ZSurface path (00170378, the Actor_ZSurface material, draw)
 *   alpha < 1, +0xB1 set: depth-only pre-pass: the material is bound with its "lit" bit (state
 *       bit 0) cleared for the call, then the block at scene +0x2BF0 (00132A20: depth LESS, write
 *       on, colour mask 0) is CALLed and the mesh drawn; pass 2 then draws it with depth EQUAL and
 *       constant-alpha blending, so the fading model shows its front faces only, once.
 *
 * Port fix (boss arena black frames, course 1 scene 30 intro): the block was built once at scene
 * creation with unpinned native ops; the render pool GC had dropped them long before a model fades,
 * so the CALL ran nothing and the pre-pass drew the unlit material (fragment colours 0 with lighting
 * off) with colour writes on: the fading room mesh came out black and pass 2 failed the depth test
 * over it. Here the block's state is recorded as a fresh op (sdk/gr.c gr_rec_depth) instead of the
 * CALL; save states that already hold the dead block are fixed too. Everything else follows the
 * decompiled code (ghidra_analyzed5_v4/003/func_00330B40.c). */
#include "ghidra_types.h"
#include "../sdk/dvr_h3d_draw_origin.h"

extern int func_00170378(int param_1, int *param_2, int *param_3, undefined4 *param_4);
extern int func_001708A0(int param_1, int *param_2, int param_3);
extern int func_005234B8(int param_1, uint param_2);
extern uint DAT_00330d58;   /* address of the scene pointer */
uint gr_rec_depth(uint cmd, int test, int write, int func, int color_mask);

#define W32(a) (*(uint *)(uintptr_t)(uint)(a))
#define F32(a) (*(float *)(uintptr_t)(uint)(a))
#define U8(a) (*(byte *)(uintptr_t)(uint)(a))
#define U16(a) (*(ushort *)(uintptr_t)(uint)(a))

undefined4 func_00330B40(int param_1, uint param_2, int *param_3, uint param_4) {
    uint model = W32(param_1 + 0x8C);
    if (param_2 != 0 && (func_005234B8(param_1, param_2) == 0 || U8(param_1 + 0xB0) != 0 ||
                         F32(model + 0x154) <= 0.0f))
        return 0;
    uint scene_slot = DAT_00330d58;
    uint arg = 1;
    enum DvrH3dDrawOrigin origin = DVR_H3D_DRAW_UNKNOWN;
    if (W32(model + 0x154) == 0x3F800000) {   /* alpha exactly 1.0 */
        func_001708A0(param_1, param_3, 1);
        /* Original sorted layer 0 (0013066C -> 001309A4 -> 00130160)
         * deliberately bypasses the layer predicate. The actual opaque
         * material branch is still known when the element is nontranslucent.
         * This is role evidence, not independent substitution authority. */
        if (param_2 != 0 || U8(param_1 + 0xB0) == 0) origin = DVR_H3D_DRAW_OPAQUE;
    } else if (U8(param_1 + 0xB1) == 0) {
        /* ZSurface path (unchanged) */
        uint scene = W32(scene_slot);
        uint zs_ctx = W32(scene + 0x20);
        func_00170378(param_1, param_3, (int *)(uintptr_t)(scene + 0x14), (undefined4 *)(uintptr_t)zs_ctx);
        uint zs = W32(W32(scene_slot) + 0x2BE4);   /* Actor_ZSurface model */
        func_001708A0(W32(zs + 0x5C) == 0 ? 0 : (int)W32(W32(zs + 100)), param_3, 0);
        if (param_2 != 0 || (U8(param_1 + 0xB0) == 0 &&
                             F32(model + 0x154) > 0.0f && F32(model + 0x154) < 1.0f))
            origin = DVR_H3D_DRAW_ZSURFACE;
        dvr_h3d_draw_item((uint)param_1, (uint *)param_3, 0, zs_ctx, origin);
        zs = W32(W32(scene_slot) + 0x2BE4);
        W32(scene + 0x1C) = W32(zs + 0x5C) == 0 ? 0 : W32(W32(zs + 100));
        return 0;
    } else {
        /* material without its lit bit, then the depth-only state of block scene +0x2BF0 */
        uint state = W32(W32(model + 0x20)) + (uint)U16(W32(param_1 + 0x90)) * 0x154;
        ushort old = U16(state);
        U16(state) = old & 0xFFFE;
        func_001708A0(param_1, param_3, 1);
        if (old & 1) U16(state) |= 1;
        if (old & 0x100) U16(state) |= 0x100;
        if (W32(W32(scene_slot) + 0x2BF0) != 0)
            *param_3 = (int)gr_rec_depth((uint)*param_3, 1, 1, 4 /* less */, 0);
        if (param_2 != 0 || (U8(param_1 + 0xB0) == 0 &&
                             F32(model + 0x154) > 0.0f && F32(model + 0x154) < 1.0f))
            origin = DVR_H3D_DRAW_DEPTH_ONLY;
    }
    dvr_h3d_draw_item((uint)param_1, (uint *)param_3, arg, param_4, origin);
    return 1;
}
