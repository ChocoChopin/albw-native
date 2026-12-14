#ifndef DVR_COMMAND_AUTHORED_H
#define DVR_COMMAND_AUTHORED_H
#include <stdint.h>

/* Author-side evidence, not a correspondence certificate. The CALL marker
 * was recorded in this observer tick at the same address, token and pool
 * generation subsequently executed. Raw guest copies are not fully tracked;
 * pass/camera identity is not established here. Neither an address nor this
 * receipt alone authorizes interpolation. Palette rows remain original ROp
 * uniform commands; only their exact authored bone-slot mapping is retained. */
enum { DVR_CMD_AUTHOR_SKINNED=1u,DVR_CMD_AUTHOR_CORRECTED=2u,
       DVR_CMD_AUTHOR_PALETTE_CLAMPED=4u };
typedef struct {
    uint64_t lifetime,pass,camera;
    uint32_t owner,node,mesh,material,submesh,submesh_key,kind,flags;
    uint32_t skeleton,blob,bytes,skin_mode,palette_count,first_register;
    uint16_t bone[20];
} DvrCmdAuthoredCall;
#endif
