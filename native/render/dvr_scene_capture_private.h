/* Shared between the two producer capture translation units only. */
#ifndef DVR_SCENE_CAPTURE_PRIVATE_H
#define DVR_SCENE_CAPTURE_PRIVATE_H
#include "dvr_scene_packet.h"
typedef struct { uint64_t lifetime; uint32_t owner,mesh,material,kind; } DvrSceneCommandIdentity;
int dvr_scene_command_identity(DvrSceneCommandIdentity *out);
void dvr_scene_record_command(uintptr_t address,uint32_t token,int proven);
/* Cache lookup and insertion return a packet-local resource index. A miss
 * returns NO_RESOURCE; store takes ownership of allocated program strings
 * or the independent immutable GL texture, even on failure. */
uint32_t dvr_scene_resource_find(uint32_t type,uint32_t source,uint32_t variant);
uint32_t dvr_scene_resource_store(uint32_t type,uint32_t source,uint32_t variant,
                                  DvrSceneResource *res,size_t bytes);
int dvr_scene_resource_budget(size_t bytes);
int dvr_scene_seed_budget(size_t width,size_t height);
void dvr_scene_resource_texture_changed(uint32_t source);
int render_scene_capture_resources(const InterpDraw *draw,DvrSceneDrawResources *out);
int render_scene_seed_desc(uintptr_t seed,DvrSceneTextureDesc *out);
uint32_t render_scene_bottom_resource(uintptr_t bottom,uint64_t serial);
#endif
