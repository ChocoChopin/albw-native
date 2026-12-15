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
    uint32_t resource; /* original ResModel, optional for legacy receipts */
} DvrCmdAuthoredCall;
enum { DVR_CMD_AUTHOR_SHADOW_VOLUME=4 };
static inline int dvr_cmd_authored_call_owner_valid(const DvrCmdAuthoredCall *a){
    return a&&a->owner&&a->node&&a->lifetime&&
        (a->kind!=DVR_CMD_AUTHOR_SHADOW_VOLUME||a->owner==a->node);
}
/* A real room visibility range, selected by the original model/mesh owner.
 * The index word includes the original width bit. Neither its offset nor
 * the resource address alone proves immutable geometry or correspondence. */
typedef struct {
    uint64_t lifetime;
    uint32_t owner,node,mesh,material,resource,shape,index_word,index_count;
    uint32_t skeleton,first_register,bone,flags,branch;
} DvrCmdAuthoredRange;

/* Original uniform writer provenance. The values themselves are the existing
 * ROP_VS_FLOAT payload; no duplicate matrix capture. A palette may span
 * several existing 16-row markers, including a split bone. The full mapping
 * and the exact chunk offset describe those rows without using draw order.
 * This identifies the source writer, not independent-use/camera closure. */
enum { DVR_CMD_WRITER_MODEL=1,DVR_CMD_WRITER_BONE_WORLD,DVR_CMD_WRITER_BONE_BIND,DVR_CMD_WRITER_SHADOW };
/* Original common actor registration relation. Each listed model has an
 * actual registration generation; the listed shadow volume has its original
 * construction generation. A guest address is never a generation.
 * This is membership evidence, not proof that all dependent operations
 * have been accounted for. */
typedef struct {
    uint64_t primary_lifetime,secondary_lifetime,shadow_lifetime;
    uint32_t actor,handle,primary,secondary,shadow,volume;
    uint32_t primary_node,secondary_node;
} DvrCmdWriterGroup;
static inline int dvr_cmd_writer_group_valid(const DvrCmdWriterGroup *g){
    return g&&g->actor&&g->handle&&g->primary&&g->primary_node&&g->primary_lifetime&&
        (!!g->secondary==!!g->secondary_lifetime)&&
        (!!g->secondary==!!g->secondary_node)&&
        (!!g->shadow==!!g->volume)&&(!!g->shadow==!!g->shadow_lifetime)&&
        (!g->secondary||g->secondary!=g->primary)&&
        (!g->shadow||(g->shadow!=g->primary&&g->shadow!=g->secondary&&
          g->volume!=g->shadow&&g->volume!=g->primary&&g->volume!=g->secondary));
}
static inline int dvr_cmd_writer_group_empty(const DvrCmdWriterGroup *g){
    return !g->primary_lifetime&&!g->secondary_lifetime&&!g->shadow_lifetime&&
        !g->actor&&!g->handle&&!g->primary&&!g->secondary&&!g->shadow&&!g->volume&&!g->primary_node&&!g->secondary_node;
}
static inline int dvr_cmd_writer_group_equal(const DvrCmdWriterGroup *a,const DvrCmdWriterGroup *b){
    return a->primary_lifetime==b->primary_lifetime&&a->secondary_lifetime==b->secondary_lifetime&&
        a->shadow_lifetime==b->shadow_lifetime&&a->actor==b->actor&&a->handle==b->handle&&
        a->primary==b->primary&&a->secondary==b->secondary&&a->shadow==b->shadow&&a->volume==b->volume&&
        a->primary_node==b->primary_node&&a->secondary_node==b->secondary_node;
}
typedef struct {
    uint64_t lifetime;
    uint32_t owner,node,resource,skeleton,kind;
    uint32_t base_register,row_offset,row_count,palette_count;
    uint16_t bone[20];
    DvrCmdWriterGroup group;
} DvrCmdTransformWriter;
/* Original operands of the smooth skinning matrix load. Bind bytes are
 * recorded at the actual resource read, never recovered from W*B. The
 * source address is scoped by the model resource and registration lifetime. */
typedef struct {
    uint64_t lifetime;
    uint32_t owner,node,resource,skeleton,bone,bind_source;
    float world[12],inverse_bind[12];
} DvrCmdBoneOperands;
static inline int dvr_cmd_bone_operands_match(const DvrCmdTransformWriter *w,const DvrCmdBoneOperands *b){
    if(!w||!b||w->kind!=DVR_CMD_WRITER_BONE_BIND||!b->bind_source||
       w->lifetime!=b->lifetime||w->owner!=b->owner||w->node!=b->node||
       w->resource!=b->resource||w->skeleton!=b->skeleton||!w->row_count)return 0;
    unsigned first=w->row_offset/3,last=(w->row_offset+w->row_count-1)/3;
    if(last>=w->palette_count)return 0;
    for(unsigned i=first;i<=last;i++)if(w->bone[i]==b->bone)return 1;
    return 0;
}
/* ALBW's original affine composition (005683D0 / 00114E74). */
static inline void dvr_cmd_compose34(const float *a,const float *b,float *o){
    for(unsigned i=0;i<3;i++){
        for(unsigned j=0;j<4;j++)o[4*i+j]=a[4*i]*b[j]+a[4*i+1]*b[4+j]+a[4*i+2]*b[8+j];
        o[4*i+3]+=a[4*i+3];
    }
}
static inline int dvr_cmd_transform_writer_valid(const DvrCmdTransformWriter *w){
    if(!w||!w->lifetime||!w->owner||!w->node||!w->resource||
       !w->row_count||w->row_count>16||w->base_register>=96||
       w->row_offset>=96-w->base_register||w->row_count>96-w->base_register-w->row_offset)return 0;
    if(w->kind==DVR_CMD_WRITER_MODEL||w->kind==DVR_CMD_WRITER_SHADOW){
        if(w->skeleton||w->palette_count||w->row_offset||w->row_count!=3)return 0;
        /* A volume's construction registration is (volume,volume).
         * The separately allocated actor wrapper is dependency evidence,
         * never the lifetime owner of a volume's actual matrix writer. */
        if(w->kind==DVR_CMD_WRITER_SHADOW&&w->owner!=w->node)return 0;
    }else if(w->kind==DVR_CMD_WRITER_BONE_WORLD||w->kind==DVR_CMD_WRITER_BONE_BIND){
        if(!w->skeleton||!w->palette_count||w->palette_count>20||
           w->palette_count*3>96-w->base_register||w->row_offset>=w->palette_count*3||
           w->row_count>w->palette_count*3-w->row_offset)return 0;
    }else return 0;
    for(unsigned i=w->palette_count;i<20;i++)if(w->bone[i])return 0;
    if(!dvr_cmd_writer_group_empty(&w->group)){
        const DvrCmdWriterGroup *g=&w->group;
        if(!dvr_cmd_writer_group_valid(g))return 0;
        if(w->kind==DVR_CMD_WRITER_SHADOW){
            if(w->owner!=g->volume||w->node!=g->volume||w->lifetime!=g->shadow_lifetime)return 0;
        }else if(!((w->owner==g->primary&&w->node==g->primary_node&&w->lifetime==g->primary_lifetime)||
                  (w->owner==g->secondary&&w->node==g->secondary_node&&w->lifetime==g->secondary_lifetime)))return 0;
    }
    return 1;
}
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
