/* USA/EU 00170328: original plain-material draw item.
 * Verified against EU 00170328..00170374 and the cached translated object:
 * optional virtual layer predicate (+0x10), material setup (norm=1),
 * then the ordinary H3D draw. The original draw call has only two arguments;
 * 00170558's x is unused and its y is forwarded to original 005681C0,
 * which likewise has only two semantic arguments. Preserve all native
 * visibility and material behavior. This exact caller authors OTHER_WORLD,
 * not opaque, pass independence, or any interpolation eligibility. */
#include "../include/gptr.h"
#include "../sdk/dvr_h3d_draw_origin.h"

extern void func_001708A0(uint32_t elem,uint32_t *ctx,uint32_t norm);

uint32_t func_00170328(uint32_t elem,uint32_t layer,uint32_t *ctx) {
    if(layer) {
        uint32_t vt=*GPTR_TO(uint32_t,elem);
        typedef uint32_t (*Visible)(uint32_t,uint32_t);
        if(!GFN(Visible,*GPTR_TO(uint32_t,vt+0x10))(elem,layer))return 0;
    }
    func_001708A0(elem,ctx,1);
    dvr_h3d_draw_item(elem,ctx,0,0,DVR_H3D_DRAW_OTHER_WORLD);
    return 1;
}
