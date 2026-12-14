/* Independent consumer. The backend is owned by one renderer thread and
 * receives immutable scene data only. No operation here calls game code. */
#ifndef DVR_SCENE_EXECUTOR_H
#define DVR_SCENE_EXECUTOR_H
#include "dvr_scene_packet.h"

typedef struct {
    float view[2][16],projection[2][16]; /* host column-major, seated metres, [0,1] depth */
    float fov[2][4];
    uint32_t texture[3],width[3],height[3];
    uint64_t target_world_qpc,qpc_hz;
} DvrSceneRenderRequest;
typedef struct {
    uint64_t epoch,scene_sequence,sample_qpc,previous_tick,current_tick;
    float alpha;
    int32_t area;
    uint32_t mode,flags,draws,optical_draws;
} DvrSceneRenderResult;
enum { DVR_SCENE_RENDER_PAIR=1u,DVR_SCENE_RENDER_PANEL=2u,DVR_SCENE_RENDER_BOTTOM=4u };

typedef struct {
    int (*begin)(void *,const DvrScenePacketInfo *,const DvrScenePacketView *);
    int (*surface)(void *,uint32_t,const DvrSceneSurface *,const DvrSceneResource *seed);
    int (*draw)(void *,const InterpDraw *,const DvrSceneState *,const DvrSceneVsf *,
                const DvrSceneDrawResources *,unsigned eye_mask,const float *affine,const float *target_clip);
    int (*fill)(void *,const InterpFill *);
    int (*blit)(void *,const InterpBlit *);
    int (*clear)(void *,const InterpClear *);
    int (*output)(void *,const DvrScenePacketInfo *,const DvrSceneRenderRequest *,uint32_t *flags);
    int (*end)(void *,int success); /* all commands for this attempt enqueued */
} DvrSceneRenderOps;
typedef struct DvrSceneExecutor DvrSceneExecutor;
DvrSceneExecutor *dvr_scene_executor_create(const DvrSceneRenderOps *,void *backend);
/* Render once for the optical request, even when retaining the previous
 * world. After any attempted backend work, retire is mandatory after the
 * caller's GPU completion fence. 0 means no complete pair; never publish it. */
int dvr_scene_executor_render(DvrSceneExecutor *,const DvrSceneRenderRequest *,DvrSceneRenderResult *);
int dvr_scene_executor_busy(const DvrSceneExecutor *);
/* Check again after GPU retirement and before publishing READY. */
int dvr_scene_executor_pending_admissible(const DvrSceneExecutor *);
void dvr_scene_executor_retire(DvrSceneExecutor *,int gpu_success);
/* Consumer has retired all GPU work before destroying the executor. */
int dvr_scene_executor_destroy(DvrSceneExecutor *);
/* Pure optical transform, used by the actual replay and fixture. */
int dvr_scene_optical_clip(const DvrSceneCamera *,const DvrSceneRenderRequest *,unsigned eye,float out[16]);
#endif
