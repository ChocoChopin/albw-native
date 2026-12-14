/* Independent XR scene ABI v1; in-process only. All borrowed bytes and GL
 * names are immutable for the lifetime of the owning lease. No game pointer
 * may be dereferenced by an independent executor. */
#ifndef DVR_SCENE_PACKET_H
#define DVR_SCENE_PACKET_H
#include "interp.h"
#include "dvr_capture_slots.h"
#ifdef __cplusplus
extern "C" {
#endif

enum { DVR_SCENE_ABI_VERSION=1, DVR_SCENE_NO_RESOURCE=UINT32_MAX };
enum { DVR_SCENE_COMPLETE=1u, DVR_SCENE_ELIGIBLE=2u, DVR_SCENE_DISCONTINUITY=4u,
       DVR_SCENE_CAMERA_VALID=8u, DVR_SCENE_BOTTOM_VALID=16u,
       DVR_SCENE_PANEL_VALID=32u };
/* Matches the existing capture arena record kinds. */
enum { DVR_SCENE_REC_DRAW=6, DVR_SCENE_REC_FILL=7, DVR_SCENE_REC_BLIT=8, DVR_SCENE_REC_CLEAR=9 };
enum { DVR_SCENE_EYE_LEFT=1, DVR_SCENE_EYE_RIGHT=2, DVR_SCENE_EYE_BOTTOM=4 };
typedef struct DvrScenePacket DvrScenePacket;
typedef struct {
    const DvrScenePacket *previous,*current;
    DvrCaptureLease token;
} DvrSceneLease;
/* A zero-initialized public lease is empty; internal token is initialized on acquire. */

typedef struct {
    /* Authored camera matrices before the optical adaptation, and stage
     * mapping before applying either predicted eye. Native row-major layout. */
    float authored_view[2][12], authored_projection[2][16];
    float world_to_seated[12];
    float metres_per_unit, convergence, near_native, far_native;
    uint32_t valid;
} DvrSceneCamera;

typedef struct {
    uint64_t world_epoch,scene_sequence,tick,tick_input_qpc,tick_complete_qpc,qpc_hz;
    int32_t area;
    uint32_t cfg_gen,inval_gen,flags,node_count,surface_count;
    int32_t left_output,right_output,bottom_output;
    uint32_t rejection;
    DvrSceneCamera camera;
    /* Panel is a coherent tick snapshot. The ordinary HUD is reconstructed
       from layout draws flagged below, preserving native desktop color.
       A bottom image that did not update this tick is retained via an
       immutable raw display texture (resource index or NO_RESOURCE). */
    uint32_t bottom_resource,panel_bottom,panel_enabled;
    float panel_cursor_x,panel_cursor_y;
} DvrScenePacketInfo;
typedef struct { int32_t surf; uint32_t ver; uint8_t load; } DvrSceneNodeWrite;
typedef struct { int32_t surf; uint32_t ver; } DvrSceneNodeRead;
typedef struct {
    uint8_t type,nw,nr,keep,eye_mask;
    uint32_t rec;
    DvrSceneNodeWrite w[2];
    DvrSceneNodeRead r[6];
} DvrSceneNode;
typedef struct {
    InterpSurfDesc d; /* key/addr are identity only */
    uint32_t seed_resource; /* DVR_SCENE_NO_RESOURCE when no inherited content */
    uint32_t seed_version, final_version;
    uint8_t used,eye_mask;
} DvrSceneSurface;

/* These are the actual resolved blocks stored in InterpDraw.blk[]. No
 * canonical state or pointer lookup is needed to decode them. */
typedef struct {
    int32_t vp[4],sc[4];
    int32_t scissor,tex_enable,tex2_tc1,prog_id,prog_variant;
    RFragState frag;
    RTev tev;
    RTexUnit unit[3];
    struct { uint8_t mode,flip,pad[2]; float rgb[3]; uint32_t key; } fog;
} DvrSceneState;
typedef struct { float vsf[RENDER_VS_FLOATS*4]; uint32_t vsb; } DvrSceneVsf;

enum { DVR_SCENE_RESOURCE_PROGRAM=1,DVR_SCENE_RESOURCE_TEXTURE,DVR_SCENE_RESOURCE_SEED };
typedef struct {
    /* Exact generated desktop GLSL, NUL-terminated; explicit attribute
     * locations are embedded in the source, as in canonical gl_program_start.
     * Consumer links its own program (never shares the uniform object). */
    const char *vertex_source,*fragment_source;
    size_t vertex_bytes,fragment_bytes; /* excludes terminator */
    int32_t base_id;
    uint32_t fragment_lighting;
} DvrSceneProgramRecipe;
typedef struct {
    uint32_t target,internal_format,width,height,levels,base_level,max_level;
    /* Shared texture name owns immutable content and fixed base/max levels.
     * Sampling state is captured per draw in InterpUnit; consumer must use
     * private sampler objects, never change shared texture parameters. */
    uint32_t gl_name;
    uint32_t swizzle[4],min_filter,mag_filter,wrap_s,wrap_t,wrap_r;
    float min_lod,max_lod,lod_bias,border_color[4];
} DvrSceneTextureDesc;
typedef struct {
    uint32_t type;
    uint64_t producer_id,lifetime,version;
    DvrSceneTextureDesc texture;
    DvrSceneProgramRecipe program;
} DvrSceneResource;
enum { DVR_SCENE_DRAW_OPTICAL=1u,DVR_SCENE_DRAW_LAYOUT=2u,DVR_SCENE_DRAW_FOG=4u };
typedef struct {
    uint32_t program,texture[3],paired_texture[3];
    uint32_t fog_offset; /* 128x2 float, arena offset; 0 if no resolved LUT */
    uint32_t flags;
    uint32_t optical_eye; /* 1=left, 2=right; independent of closure eye_mask */
    /* Paired 2D binding has no InterpUnit sampler of its own. Its exact
       object state at this draw is captured here, independently of the
       immutable texture content resource. */
    DvrSceneTextureDesc paired_state[3];
} DvrSceneDrawResources;
typedef struct {
    const uint8_t *arena,*vertices,*indices;
    size_t arena_bytes,vertex_bytes,index_bytes;
    const DvrSceneNode *nodes;
    const DvrSceneSurface *surfaces;
    const DvrSceneResource *resources;
    uint32_t node_count,surface_count,resource_count;
} DvrScenePacketView;
enum { DVR_SCENE_ENDPOINT=1,DVR_SCENE_INTERPOLATED,DVR_SCENE_HELD_WORLD };
enum { DVR_SCENE_DRAW_DISCRETE=1u,DVR_SCENE_DRAW_AFFINE=2u,DVR_SCENE_DRAW_UNSUPPORTED=4u };
typedef struct {
    const DvrScenePacket *previous,*current;
    uint64_t epoch,sample_qpc,previous_tick,current_tick;
    float alpha;
    uint32_t mode;
} DvrSceneSample;

int dvr_scene_try_acquire(DvrSceneLease *out);
void dvr_scene_release(DvrSceneLease *lease); /* after CPU reads AND consumer GPU retirement */
const DvrScenePacketInfo *dvr_scene_packet_info(const DvrScenePacket *packet);
int dvr_scene_packet_view(const DvrScenePacket *packet,DvrScenePacketView *out);
int dvr_scene_draw_resources(const DvrScenePacket *packet,uint32_t node_index,DvrSceneDrawResources *out);
int dvr_scene_packet_ready(const DvrScenePacket *packet); /* consumer, zero-timeout only */
int dvr_scene_packet_admissible(const DvrScenePacket *packet); /* no GL; epoch/config admission */
int dvr_scene_sample(const DvrSceneLease *lease,uint64_t target_world_qpc,DvrSceneSample *out);
int dvr_scene_sample_draw(const DvrSceneSample *sample,uint32_t current_node_index,float out_affine[12],uint32_t *flags);

/* Producer-only integration. Continuous mode is configured before any
 * native command recording. Camera/tick metadata must correspond to the
 * same authoritative tick as the native submission, never a present. */
int dvr_scene_producer_enabled(void);
int dvr_scene_capture_begin(uint32_t submission_id,long platform_frame,int32_t area);
int dvr_scene_capture_seal(uintptr_t left,uintptr_t right,uintptr_t bottom,const DvrScenePacketInfo *info);
/* Canonical producer thread only, immediately following a successful seal. */
uint64_t dvr_scene_last_published_sequence(void);
void dvr_scene_capture_discontinuity(void);
int dvr_scene_capturing(void);
int dvr_scene_temporal_recording(void);

#ifdef __cplusplus
}
#endif
#endif
