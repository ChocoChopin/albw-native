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
enum DvrCmdDrawBranch {
    DVR_CMD_BRANCH_UNKNOWN=0,DVR_CMD_BRANCH_OPAQUE=1,DVR_CMD_BRANCH_ZSURFACE=2,
    DVR_CMD_BRANCH_DEPTH_ONLY=3,DVR_CMD_BRANCH_FADE_COLOR=4,
    DVR_CMD_BRANCH_TRANSLUCENT=5,DVR_CMD_BRANCH_OTHER_WORLD=6
};
typedef struct {
    uint64_t lifetime,pass,camera;
    uint32_t owner,node,mesh,material,submesh,submesh_key,kind,flags;
    uint32_t skeleton,blob,bytes,skin_mode,palette_count,first_register;
    uint16_t bone[20];
    uint32_t branch;
} DvrCmdAuthoredCall;
/* A real room visibility range, selected by the original model/mesh owner.
 * The index word includes the original width bit. Neither its offset nor
 * the resource address alone proves immutable geometry or correspondence. */
typedef struct {
    uint64_t lifetime;
    uint32_t owner,node,mesh,material,resource,shape,index_word,index_count;
    uint32_t skeleton,first_register,bone,flags,branch;
} DvrCmdAuthoredRange;
static inline int dvr_cmd_authored_range_valid(const DvrCmdAuthoredRange *a) {
    return a&&a->lifetime&&a->owner&&a->node&&a->mesh&&a->resource&&
        a->index_count&&a->index_count<=0x7fffffffu&&a->first_register<=93&&
        a->branch<=DVR_CMD_BRANCH_OTHER_WORLD&&
        !(a->flags&~(DVR_CMD_AUTHOR_SKINNED|DVR_CMD_AUTHOR_CORRECTED))&&
        ((a->flags&DVR_CMD_AUTHOR_SKINNED)?a->skeleton!=0:(!a->skeleton&&!a->bone));
}
/* Exact original layer selector and the two actual camera writer markers.
 * generation is the synchronous original pass token, local to this tick;
 * guest objects and role/eye identify the selector, never stable lifetimes. */
enum { DVR_CMD_CAMERA_PROJECTION=1,DVR_CMD_CAMERA_VIEW=2 };
typedef struct {
    uint64_t generation;
    uint32_t renderer,camera,view_object,projection_object,role,eye,part,reg,count,reserved;
    /* Optional original registry evidence; zero tuple is frame-local only. */
    uint64_t renderer_lifetime,pass_lifetime,camera_lifetime,projection_lifetime;
} DvrCmdCameraWriter;
typedef struct {
    uint64_t generation;
    uint32_t renderer,role,eye,draws;
    uint64_t renderer_lifetime,pass_lifetime,camera_lifetime,projection_lifetime;
} DvrCmdPassEnd;
static inline int dvr_cmd_lifetime_tuple_valid(uint64_t renderer,uint64_t pass,uint64_t camera,uint64_t projection) {
    return (!renderer&&!pass&&!camera&&!projection)||(renderer&&pass&&camera&&projection);
}
static inline int dvr_cmd_camera_writer_valid(const DvrCmdCameraWriter *w) {
    return w&&w->generation&&w->renderer&&w->camera&&w->view_object&&w->projection_object&&
        w->role<=2&&w->eye<=2&&!w->reserved&&dvr_cmd_lifetime_tuple_valid(w->renderer_lifetime,
            w->pass_lifetime,w->camera_lifetime,w->projection_lifetime)&&
        ((w->part==DVR_CMD_CAMERA_PROJECTION&&w->reg==86&&w->count==4)||
         (w->part==DVR_CMD_CAMERA_VIEW&&w->reg==90&&w->count==3));
}
static inline int dvr_cmd_camera_same_group(const DvrCmdCameraWriter *a,const DvrCmdCameraWriter *b) {
    return a->generation==b->generation&&a->renderer==b->renderer&&a->camera==b->camera&&
        a->view_object==b->view_object&&a->projection_object==b->projection_object&&
        a->role==b->role&&a->eye==b->eye&&a->renderer_lifetime==b->renderer_lifetime&&
        a->pass_lifetime==b->pass_lifetime&&a->camera_lifetime==b->camera_lifetime&&
        a->projection_lifetime==b->projection_lifetime;
}
static inline int dvr_cmd_pass_lifetime_matches(const DvrCmdPassEnd *p,const DvrCmdCameraWriter *w) {
    return p->renderer_lifetime==w->renderer_lifetime&&p->pass_lifetime==w->pass_lifetime&&
        p->camera_lifetime==w->camera_lifetime&&p->projection_lifetime==w->projection_lifetime;
}
#endif
