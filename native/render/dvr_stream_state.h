/* Private consumer interpretation of the existing ROp pipeline state.
 * Opaque addresses are keys only. Nothing in this state is native-owned;
 * it is updated as commands execute, not captured per draw. */
#ifndef DVR_STREAM_STATE_H
#define DVR_STREAM_STATE_H
#include "dvr_stream_journal.h"
#include "h3d.h"
#include "fraglight.h"

typedef struct { uintptr_t key; uint16_t w,h; uint8_t fmt; } DvrStreamTarget;
typedef struct { uintptr_t key; uint16_t stride; uint8_t type,count,array; float k[4]; } DvrStreamAttr;
typedef struct {
    DvrStreamTarget color,depth;
    int32_t vp[4],sc[4];
    int scissor,program,variant,material_variant;
    RFragState frag;
    RTexUnit unit[3];
    RTev tev;
    uint8_t tex_enable,tex2_tc1;
    float vsf[RENDER_VS_FLOATS*4];
    uint32_t known_rows[3];
    uint16_t bools;
    DvrStreamAttr attr[RENDER_MAX_ATTRIBS];
    uintptr_t h3d_layout,batch;
    uint32_t batch_count;
    uint8_t h3d_layout_flags;
    struct { uint8_t mode,flip; float rgb[3]; uint32_t key; } fog;
} DvrStreamState;

typedef struct {
    /* Resolve against the retained alias table, or explicitly prove the
     * canonical default id/variant was selected. Never consult live R. */
    int (*alias)(void *, uintptr_t key, int *program, int *variant);
    int (*lighting)(void *,const DvrCmdLocation *,const ROp *);
    /* State is borrowed only for this draw; private GL/resource resolver
     * handles the actual geometry, material and target semantics. */
    int (*draw)(void *,const DvrCmdLocation *,const DvrStreamState *,const ROp *);
} DvrStreamStateOps;

void dvr_stream_state_reset(DvrStreamState *);
int dvr_stream_state_op(DvrStreamState *,const DvrCmdLocation *,const ROp *,
    const DvrStreamStateOps *,void *);
#endif
