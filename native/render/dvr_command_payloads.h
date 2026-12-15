/* Typed source-operation payloads for the display-independent journal.
 * No GL names, guest writes, callbacks, resolved draw state or live pointers.
 * Addresses embedded in the original ROp/H3dAttr vocabulary are opaque
 * logical keys; the independent consumer must resolve retained versions. */
#ifndef DVR_COMMAND_PAYLOADS_H
#define DVR_COMMAND_PAYLOADS_H
#include "dvr_command_journal.h"
#include "dvr_command_authored.h"
#include "render.h"
#include "h3d.h"
#include "texdecode.h"
#include <string.h>
#include <math.h>

/* Prior depth/stencil values cannot affect this draw. This is only an
 * eligibility predicate: the independent GL executor must still prove
 * complete raster coverage before any endpoint can be used. */
static inline int dvr_cmd_depth_overwrite(const RFragState *f) {
    return f->depth_test==1&&f->depth_func==1&&f->depth_write==1&&
        f->stencil_test==1&&f->stencil_func==1&&f->stencil_write==255&&
        f->stencil_fail==1&&f->stencil_zfail==1&&f->stencil_zpass==1;
}

/* FS_TEV samples only enabled units, and unit 2 may select tc1. The
 * RectDrawer computes other varyings too, but none of their values can
 * influence a surviving fragment. Keep every selected coordinate's
 * actual row proof; do not require dead varying inputs. */
static inline unsigned dvr_cmd_font_texcoord_mask(unsigned enabled,unsigned tex2_tc1) {
    return (enabled&3u)|((enabled&4u)?(tex2_tc1?2u:4u):0u);
}

enum DvrCmdRequestKind {
    DVR_CMD_REQ_COMMAND=1, DVR_CMD_REQ_FILL, DVR_CMD_REQ_TRANSFER,
    DVR_CMD_REQ_COPY, DVR_CMD_REQ_DISPLAY_REGISTER, DVR_CMD_REQ_DISPLAY_UNREGISTER
};
typedef struct {
    uint32_t kind;
    union {
        struct { uint64_t addr; uint32_t size; } command;
        struct { uint64_t start[2]; uint32_t size[2],value[2]; uint8_t bits[2]; } fill;
        struct { uint64_t src,dst; uint16_t sw,sh,dw,dh; uint8_t sfmt,dfmt,flip,aa; } transfer;
        struct { uint64_t src,dst; uint32_t size,sw,sgap,dw,dgap; } copy;
        struct { uint64_t addr,bytes; uint32_t w,h,fmt; } display;
    } u;
} DvrCmdGraphicsRequest;
/* DVR_CMD_REQUEST inline payload. COPY describes render_block_copy only;
 * native texture_copy/DMA/callback effects must never be replayed. Display
 * registration is an ordered graphics lifetime operation. */

/* DVR_CMD_PRESENT inline payload. valid_mask records actual successful
 * native scanout; the remaining screens use the original fallback clear. */
typedef struct {
    uint64_t display[2];
    float clear[2][4];
    uint32_t valid_mask;
} DvrCmdPresent;

enum DvrCmdResourceKind {
    DVR_CMD_RES_H3D_LAYOUT=1, DVR_CMD_RES_VERTEX, DVR_CMD_RES_INDEX,
    DVR_CMD_RES_STREAM, DVR_CMD_RES_INSTANCE, DVR_CMD_RES_TEXTURE_LEVEL,
    DVR_CMD_RES_PROGRAM_ALIAS, DVR_CMD_RES_FOG_LUT, DVR_CMD_RES_LIGHT_LUT
};
enum DvrCmdTextureEncoding { DVR_CMD_TEX_TILED=1, DVR_CMD_TEX_RGBA8 };

/* H3D_VTX resource payload (not H3dVtx's mutable GL fields). Source layout
 * identity is the original ext.ptr key; no dereference in the consumer. */
typedef struct {
    uint32_t base,addr;
    uint16_t stride;
    uint8_t nattr,nbuffers,dynamic;
    H3dAttr attr[RENDER_MAX_ATTRIBS];
    uint32_t baddr[H3D_MAX_VBUF];
    uint16_t bstride[H3D_MAX_VBUF];
} DvrCmdH3dLayout;
typedef struct { uint32_t program,variant; } DvrCmdProgramAlias;

/* Version payload bytes are exactly one uploaded source span or texture
 * level, not reconstructed per-draw geometry. `source` is its original
 * address. The typed consumer dictionary uses resource kind and the
 * complete descriptor, never a hash or address alone as equality proof. */
typedef struct {
    uint32_t kind,flags;
    uint64_t source,bytes; /* exact immutable payload size */
    union {
        struct {
            uint64_t layout; /* H3D layout identity; 0 for generic stream */
            uint32_t buffer,element_count,stride,dst_offset;
            uint8_t index_u16;
        } buffer;
        struct {
            uint64_t base,faces[6]; /* exact native texture cache tuple */
            uint16_t w,h,level_w,level_h;
            uint8_t fmt,cube,face,level,levels,encoding;
            /* Actual native uploaded and selected clamp counts. Both zero
             * on an upload definition; selected bindings carry both. */
            uint8_t uploaded_levels,selected_levels;
        } texture;
    } u;
} DvrCmdResourceBinding;

/* Exact native operation outcomes. No GL handles or pixel readback.
 * The initial registry declares identity/shape only, never contents.
 * A surface generation is process-monotonic within the observer lifetime;
 * a display registration is distinct from its allocated image.
 * CLEAR declares the actual issued whole-surface operation, not a claim
 * that the GPU succeeded. The interpreter must still prove contents/reads.
 * Original root requests remain descriptors in observation candidates. */
enum DvrCmdSurfaceKind {
    DVR_CMD_SURF_COLOR=1,DVR_CMD_SURF_DEPTH,DVR_CMD_SURF_DISPLAY_REG,DVR_CMD_SURF_DISPLAY_IMAGE
};
enum { DVR_CMD_SURF_READY=1u,DVR_CMD_SURF_VALID=2u };
typedef struct {
    uint64_t key,generation,bytes;
    uint32_t w,h,physical_h,fmt,scale,kind,flags;
} DvrCmdSurfaceDesc;
enum DvrCmdObservationKind {
    DVR_CMD_OBS_REGISTRY_BEGIN=1,DVR_CMD_OBS_SURFACE,DVR_CMD_OBS_PENDING_SLOT,DVR_CMD_OBS_REGISTRY_END,
    DVR_CMD_OBS_ALLOC,DVR_CMD_OBS_RETIRE,DVR_CMD_OBS_TARGET,DVR_CMD_OBS_CLEAR,
    DVR_CMD_OBS_FILL_PENDING,DVR_CMD_OBS_FILL_END,DVR_CMD_OBS_TRANSFER,DVR_CMD_OBS_COPY,
    DVR_CMD_OBS_DISPLAY_REGISTER,DVR_CMD_OBS_DISPLAY_UNREGISTER,DVR_CMD_OBS_SCANOUT,
    DVR_CMD_OBS_RTT,DVR_CMD_OBS_MISSING,DVR_CMD_OBS_REQUEST_END,
    DVR_CMD_OBS_AUTHORED_CALL,DVR_CMD_OBS_CONTINUITY,DVR_CMD_OBS_DRAW_ISSUED,
    DVR_CMD_OBS_RETAINED_RANGE,DVR_CMD_OBS_RETAINED_CLEAR,
    DVR_CMD_OBS_CAMERA_WRITER,DVR_CMD_OBS_PASS_END,DVR_CMD_OBS_AUTHORED_RANGE,DVR_CMD_OBS_TRANSFORM_WRITER,
    DVR_CMD_OBS_BONE_OPERANDS
};
enum {
    DVR_CMD_OBS_EXECUTED=1u,DVR_CMD_OBS_FULL_DST=2u,DVR_CMD_OBS_POST_CLEAR=4u,
    DVR_CMD_OBS_LINEAR=8u,DVR_CMD_OBS_DEPTH_ATTACHED=16u,
    DVR_CMD_OBS_CLEAR_DEFAULT=32u,DVR_CMD_OBS_CLEAR_PENDING=64u,
    DVR_CMD_OBS_CLEAR_RANGE=128u,DVR_CMD_OBS_CLEAR_CONTAINING=256u,
    DVR_CMD_OBS_SKIPPED=512u,DVR_CMD_OBS_CONTINUITY_COVERED=1024u,
    /* Original command and resource inputs at the native draw submission.
     * Not a claim of native execution or completion. The producer still
     * accounts for the actual issued call before sealing the frame. */
    DVR_CMD_OBS_SUBMITTED=2048u
};
enum { DVR_CMD_MISSING_OTHER=1,DVR_CMD_MISSING_SELECTED_RESOURCE };
/* One original logical draw, not one GL call per software instance.
 * Generation identifies the actual retained INSTANCE upload, never a
 * guest pointer alone. Ordinary issued draws have all three batch fields
 * zero. The enclosing invocation base and cursor live in DvrCmdLocation. */
typedef struct {
    uint64_t instance_key,instance_generation;
    uint32_t count,instances,primitive,indexed,index_u16,ext;
    /* Actual frame-local camera writer group and exact authored CALL
     * ancestor or direct raw range. Zero is unknown; none is cross-frame correspondence. */
    uint64_t camera_writer,author_occurrence;
    DvrCmdCursor author_at;
    uint32_t branch;
    /* Direct, 1-based event references written at the actual producer
     * invocation. Zero means absent, never an inferred relationship. */
    uint32_t author_event,camera_event;
    /* Original native closure already proves the precise selected palette
     * read set. Publish it once, not a second per-draw geometry scan. Zero
     * is absent (legacy fixtures/non-H3D), never proof of an empty palette. */
    uint32_t palette_mask,domain;
} DvrCmdDrawIssued;
enum { DVR_CMD_DRAW_UNKNOWN=0, DVR_CMD_DRAW_RECT_LAYOUT=1 };
_Static_assert(sizeof(DvrCmdDrawIssued)==88,"draw receipt ABI");
_Static_assert(sizeof(DvrCmdCameraWriter)==80,"camera writer ABI");
_Static_assert(sizeof(DvrCmdPassEnd)==56,"pass end ABI");
/* Explicit initial writers, not default state inferred from absent commands.
 * Both are root-registry-only receipts, independently validated by the
 * consumer before the first original request. */
enum { DVR_CMD_RANGE_RESET=1,DVR_CMD_RANGE_FRAG,DVR_CMD_RANGE_DEPTHMAP };
typedef struct {
    uint64_t generation;
    uint32_t writer,wbuffer;
    float near_value,far_value;
} DvrCmdRetainedRange;
_Static_assert(sizeof(DvrCmdRetainedRange)==24,"range writer receipt ABI");
static inline int dvr_cmd_retained_range_valid(const DvrCmdRetainedRange *r) {
    return r&&r->generation&&r->writer>=DVR_CMD_RANGE_RESET&&r->writer<=DVR_CMD_RANGE_DEPTHMAP&&
        r->wbuffer<=1&&isfinite(r->near_value)&&isfinite(r->far_value)&&
        (r->writer!=DVR_CMD_RANGE_RESET||(!r->wbuffer&&r->near_value==0.f&&r->far_value==1.f));
}
/* COMPOSED is the same literal RGBA zero as POST_TRANSFER, proved by a
 * prior whole writer plus exact later clears of every potentially dirty
 * pixel. It never denotes a raster draw presumed to cover a rectangle. */
enum { DVR_CMD_CLEAR_FILL=1,DVR_CMD_CLEAR_POST_TRANSFER,DVR_CMD_CLEAR_POST_TRANSFER_COMPOSED };
typedef struct {
    DvrCmdSurfaceDesc surface;
    uint64_t epoch,writer_generation;
    uint32_t writer,value,bits,reserved;
} DvrCmdRetainedClear;
static inline int dvr_cmd_retained_clear_valid(const DvrCmdRetainedClear *r) {
    if(!r||!r->epoch||!r->writer_generation||r->reserved||!r->surface.key||!r->surface.generation||
       !r->surface.bytes||!r->surface.w||!r->surface.h||!r->surface.physical_h||!r->surface.scale||
       r->surface.flags!=DVR_CMD_SURF_READY)return 0;
    if(r->surface.kind!=DVR_CMD_SURF_COLOR&&r->surface.kind!=DVR_CMD_SURF_DEPTH)return 0;
    if(r->surface.kind==DVR_CMD_SURF_COLOR&&r->surface.fmt>RFMT_RGBA4)return 0;
    if(r->surface.kind==DVR_CMD_SURF_DEPTH&&r->surface.fmt!=RDEPTH_D16&&r->surface.fmt!=RDEPTH_D24&&r->surface.fmt!=RDEPTH_D24S8)return 0;
    return (r->writer==DVR_CMD_CLEAR_FILL&&(r->bits==16||r->bits==24||r->bits==32))||
        ((r->writer==DVR_CMD_CLEAR_POST_TRANSFER||r->writer==DVR_CMD_CLEAR_POST_TRANSFER_COMPOSED)&&
         r->surface.kind==DVR_CMD_SURF_COLOR&&!r->value&&r->bits==32);
}
static inline DvrCmdDrawIssued dvr_cmd_draw_shape(const ROp *op) {
    DvrCmdDrawIssued d={0};
    if(op->type==ROP_DRAW){
        d.count=op->u.draw.count;d.primitive=op->u.draw.prim%3;
        d.indexed=!!op->u.draw.indexed;d.index_u16=d.indexed&&op->u.draw.index_u16;
        if(op->flags==R_DRAW_RECT_LAYOUT&&!op->u.draw.indexed&&!op->u.draw.first&&
           op->u.draw.prim==RPRIM_TRIANGLES&&d.count&&!(d.count%6))d.domain=DVR_CMD_DRAW_RECT_LAYOUT;
    }else if(op->type==ROP_EXT&&op->u.ext.kind==H3D_DRAW){
        d.ext=d.indexed=1;d.count=op->u.ext.b;d.primitive=op->u.ext.c%3;
        d.index_u16=!!((op->flags&1)?op->unit:op->u.ext.a>>31);
    }
    return d;
}
static inline int dvr_cmd_draw_matches(DvrCmdDrawIssued expected,DvrCmdDrawIssued actual) {
    return expected.count&&expected.count<=0x7fffffffu&&actual.count==expected.count&&actual.primitive==expected.primitive&&
        actual.indexed==expected.indexed&&actual.index_u16==expected.index_u16&&actual.ext==expected.ext&&
        actual.domain==expected.domain&&actual.domain<=DVR_CMD_DRAW_RECT_LAYOUT&&
        !(actual.palette_mask>>20)&&(!actual.palette_mask||actual.ext)&&
        ((!actual.instances&&!actual.instance_key&&!actual.instance_generation)||
        (actual.ext&&actual.instances>=2&&actual.instances<=0x7fffffffu&&actual.instance_key&&actual.instance_generation));
}
static inline int dvr_cmd_authored_range_matches(const DvrCmdAuthoredRange *a,const ROp *op) {
    return dvr_cmd_authored_range_valid(a)&&op&&op->type==ROP_EXT&&op->u.ext.kind==H3D_DRAW&&
        !op->flags&&!op->unit&&op->u.ext.c==RPRIM_TRIANGLES&&
        op->u.ext.a==a->index_word&&op->u.ext.b==a->index_count;
}
static inline int dvr_cmd_transform_writer_matches(const DvrCmdTransformWriter *w,const ROp *op){
    return dvr_cmd_transform_writer_valid(w)&&op&&op->type==ROP_VS_FLOAT&&
        op->u.vsf.reg==w->base_register+w->row_offset&&op->unit==w->row_count;
}
typedef struct {
    uint32_t kind,flags;
    /* Exact originating REQUEST occurrence, or zero for a direct operation.
     * REQUEST_END closes this association; it does not execute a request. */
    uint64_t request;
    /* Original matrix load's immutable token definition, one-based in this
     * recording. Set by the source at the actual writer, not discovered by
     * searching the rendered draw list. Zero for other observations. */
    uint32_t writer_token_event;
    uint32_t writer_reserved;
    union {
        struct {
            DvrCmdSurfaceDesc src,dst;
            uint64_t start,end;
            uint32_t value,bits,slot,count;
            /* Actual physical GL endpoint rectangles (x0,y0,x1,y1).
             * Transfer: source/dest; copy likewise. */
            int32_t src_rect[4],dst_rect[4];
            /* Exact issued post-transfer GL scissor (x,y,width,height).
             * Meaningful only with DVR_CMD_OBS_POST_CLEAR; fractional
             * wide scaling rounds its height independently of endpoints. */
            int32_t post_clear_rect[4];
        } surface;
        struct { uint32_t reason; DvrCmdResourceBinding binding; } missing;
        DvrCmdAuthoredCall authored;
        DvrCmdAuthoredRange range_author;
        DvrCmdDrawIssued draw;
        DvrCmdRetainedRange range;
        DvrCmdRetainedClear retained_clear;
        DvrCmdCameraWriter camera_writer;
        DvrCmdTransformWriter transform_writer;
        DvrCmdBoneOperands bone_operands;
        DvrCmdPassEnd pass_end;
        /* First root event of a linked diagnostic candidate (both base=0)
         * or strict observed normal delta (current.base_tick=previous.tick,
         * previous may itself be a normal delta). Never cross the modes.
         * The producer must independently prove the complete interval from
         * the actual previous seal to this tick begin has no unrepresented
         * mutations. A nonzero epoch names that proof, not a surface content
         * version. Exact adjacency alone never authorizes this receipt. */
        struct {
            DvrCmdTick previous,current;
            uint64_t previous_seal_ns,mutation_epoch;
        } continuity;
    } u;
} DvrCmdObservation;
/* DVR_CMD_UNBIND uses this same descriptor and no version. flags=0 means
 * remove precisely the complete typed binding key. No range wildcard or
 * address-only deletion; namespace discontinuities require a journal cut. */
enum { DVR_CMD_UNBIND_EXACT=0 };
/* DVR_CMD_RESOURCE inline DvrCmdResourceBinding plus exact V_RESOURCE:
 * H3D_LAYOUT: DvrCmdH3dLayout; PROGRAM_ALIAS: DvrCmdProgramAlias (original
 * program key; logical program+variant); FOG_LUT: float[128][2] (fog key);
 * LIGHT_LUT: float[256][2] (native LUT handle); VERTEX/INDEX/STREAM/
 * INSTANCE: actual upload bytes; TEXTURE_LEVEL: original PICA tiled bytes
 * (TEXFMT_*) or replacement RGBA8, exact native level dimensions. No GL
 * sampler or resolved draw snapshots. Unsupported encoding fails closed. */

/* Match native render.c op_len: meaningful prefix of an already recorded
 * ROp. Use full sizeof(ROp) for FL and NONE. Never transmit an unknown type.
 * Move the native op_len definition to this shared helper when integrating;
 * the native source is intentionally untouched in this ownership prototype. */
#define DVR_OP_LEN(m) (offsetof(ROp,u)+sizeof(((ROp *)0)->u.m))
static inline size_t dvr_cmd_token_size(const ROp *op) {
    switch (op->type) {
    case ROP_TARGET: return DVR_OP_LEN(target);
    case ROP_VIEWPORT: case ROP_SCISSOR: return DVR_OP_LEN(rect);
    case ROP_FRAG: case ROP_BLEND: case ROP_LOGICOP: case ROP_ALPHATEST: case ROP_STENCIL:
    case ROP_DEPTH: case ROP_COLORMASK: case ROP_CULL: case ROP_DEPTHMAP: return DVR_OP_LEN(frag);
    case ROP_TEXUNIT: return DVR_OP_LEN(tex);
    case ROP_TEXCONFIG: return DVR_OP_LEN(texcfg);
    case ROP_TEV: case ROP_TEV_STAGES: return DVR_OP_LEN(tev);
    case ROP_TEV_CONST: return DVR_OP_LEN(tev_const);
    case ROP_PROGRAM: return DVR_OP_LEN(program);
    case ROP_VS_FLOAT:
        return op->unit<=16 ? offsetof(ROp,u.vsf.v)+op->unit*4*sizeof(float):0;
    case ROP_VS_BOOL: return DVR_OP_LEN(vsb);
    case ROP_ATTRIB: return DVR_OP_LEN(attrib);
    case ROP_DRAW: return DVR_OP_LEN(draw);
    case ROP_CALL: return DVR_OP_LEN(call);
    case ROP_EXT: return DVR_OP_LEN(ext);
    case ROP_FOG: return DVR_OP_LEN(fog);
    case ROP_FL: case ROP_NONE: return sizeof *op;
    default: return 0;
    }
}
#undef DVR_OP_LEN
static inline int dvr_cmd_token_decode(const DvrCmdVersion *v,ROp *out) {
    if (!v || v->kind!=DVR_CMD_V_TOKEN || !v->data ||
        v->size<offsetof(ROp,u) || v->size>sizeof *out) return 0;
    ROp op={0}; memcpy(&op,v->data,v->size);
    size_t n=dvr_cmd_token_size(&op);
    if (!n || (v->size!=n && v->size!=sizeof op)) return 0;
    /* Full-size legacy test payloads are accepted only through the same
     * meaningful prefix, never through uninitialized union tail bytes. */
    memset(out,0,sizeof *out); memcpy(out,&op,n); return 1;
}

static inline int dvr_cmd_resource_size_valid(const DvrCmdResourceBinding *b,
                                               const DvrCmdVersion *v) {
    if (!b || !v || v->kind!=DVR_CMD_V_RESOURCE || !v->data || !v->size || b->bytes!=v->size) return 0;
    switch (b->kind) {
    case DVR_CMD_RES_H3D_LAYOUT: return v->size==sizeof(DvrCmdH3dLayout);
    case DVR_CMD_RES_PROGRAM_ALIAS: return v->size==sizeof(DvrCmdProgramAlias);
    case DVR_CMD_RES_FOG_LUT: return v->size==128*2*sizeof(float);
    case DVR_CMD_RES_LIGHT_LUT: return v->size==256*2*sizeof(float);
    case DVR_CMD_RES_VERTEX: case DVR_CMD_RES_INDEX: case DVR_CMD_RES_INSTANCE:
        return b->u.buffer.element_count && b->u.buffer.stride &&
            (uint64_t)b->u.buffer.element_count*b->u.buffer.stride==v->size &&
            (b->kind!=DVR_CMD_RES_INDEX ||
             b->u.buffer.stride==(b->u.buffer.index_u16?2u:1u)) &&
            (b->kind!=DVR_CMD_RES_INSTANCE || b->u.buffer.stride==3*sizeof(float));
    case DVR_CMD_RES_STREAM: return b->source!=0; /* exact generic stream span */
    case DVR_CMD_RES_TEXTURE_LEVEL: {
        uint32_t w=b->u.texture.level_w,h=b->u.texture.level_h;
        if (!w || !h || !b->u.texture.w || !b->u.texture.h || !b->u.texture.levels ||
            b->u.texture.level>=b->u.texture.levels || b->u.texture.face>=(b->u.texture.cube?6:1)) return 0;
        if ((b->u.texture.uploaded_levels||b->u.texture.selected_levels) &&
            (!b->u.texture.selected_levels||b->u.texture.selected_levels>b->u.texture.uploaded_levels||
             b->u.texture.uploaded_levels>b->u.texture.levels||b->u.texture.level>=b->u.texture.selected_levels)) return 0;
        if (b->u.texture.encoding==DVR_CMD_TEX_RGBA8) return (uint64_t)w*h*4==v->size;
        if (b->u.texture.encoding!=DVR_CMD_TEX_TILED || (w&7) || (h&7) ||
            b->u.texture.fmt>=TEXFMT_COUNT || b->u.texture.level>=16 ||
            w!=((uint32_t)b->u.texture.w>>b->u.texture.level) || h!=((uint32_t)b->u.texture.h>>b->u.texture.level) ||
            (uint64_t)w*h*4>SIZE_MAX) return 0;
        return texfmt_size(b->u.texture.fmt,(int)w,(int)h)==v->size;
    }
    default: return 0;
    }
}
#endif
