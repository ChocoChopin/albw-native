/* Host-only original-source registry; no native draw or simulation mutation.
 * Main owns lifetime callbacks and the transactional consumer. Source
 * recognition is NOT proof of authored placement or current live geometry.
 */
#ifndef DVR_WALL_REGISTRY_H
#define DVR_WALL_REGISTRY_H
#include "dvr_wall_asset.h"

typedef struct {
    uint64_t epoch, generation;
    uint32_t resource, resfile, source;
    unsigned spec_id;
    uint32_t model_resource, mesh_resource, material_resource;
} DvrWallSourceId;
/* A native archive mount and the actual selected member load, recorded
 * independently of the recognized BCH bytes. */
typedef struct {
    uint32_t archive, member;
    uint64_t generation;
} DvrWallArchiveId;
typedef struct {
    DvrWallSourceId source;
    uint64_t generation, instance_generation, room_generation;
    uint32_t instance;
    DvrWallKey shell;
} DvrWallBindingId;
typedef struct {
    DvrWallBindingId id;
    unsigned relocation_count;
    DvrWallRelocation relocations[6];
    DvrWallOwnedAsset asset;
} DvrWallBinding;

/* The native hook uses the known DirectResource owner layout to establish
 * the actual allocation size. prepare_raw is also the fixture-test entry.
 * Each successful prepare must be finished exactly once, including failure.
 */
void *dvr_wall_source_prepare(uint32_t *out,const uint32_t *hdr,const uint32_t *sec);
void *dvr_wall_source_prepare_raw(uint32_t resource,uint32_t resfile,uint32_t source,
    const void *bytes,size_t size,const uint32_t sections[6]);
int dvr_wall_source_finish(void *ticket,int native_success);
int dvr_wall_source_lookup(uint32_t resfile,DvrWallSourceId *out);
/* Exact relocated model resource table address, not a name-based search. */
int dvr_wall_source_lookup_model(uint32_t model_resource,DvrWallSourceId *out);
/* Canonical shell mesh/material must match the actual native draw. */
int dvr_wall_source_shell_draw(DvrWallSourceId id,uint32_t model_resource,
    uint32_t mesh_resource,uint32_t material_resource);
void dvr_wall_archive_mount(uint32_t archive,const char *path);
int dvr_wall_source_observe_member(uint32_t resource,uint32_t archive,const char *path);
int dvr_wall_source_archive(DvrWallSourceId source,DvrWallArchiveId *out);

/* These must be wired to real lifetime invalidation BEFORE using attach.
 * A source match may be logged before then, but never modifies rendering.
 * Retire overlaps with [address,address+bytes), or an exact instance.
 */
void dvr_wall_registry_forget(uint32_t address,size_t bytes);
void dvr_wall_registry_retire(uint32_t instance,uint64_t instance_generation);
void dvr_wall_registry_restore(void);
void dvr_wall_registry_enable_lifetime(void);

/* The caller independently verifies active authored placement, actual model
 * ownership and current room/instance lifetimes. An independently observed
 * native archive/member association is also mandatory inside this function.
 */
int dvr_wall_registry_attach(DvrWallSourceId source,uint32_t instance,
    uint64_t instance_generation,uint64_t room_generation,const char *scene,
    uint32_t member,uint32_t placement,int placement_verified,DvrWallBindingId *out);
int dvr_wall_registry_copy(DvrWallBindingId id,DvrWallBinding *out);
int dvr_wall_registry_current(DvrWallBindingId id);
/* Current live pose/placement and paired actual view matrices must be
 * verified by the caller. No guest pointers are retained by this API.
 * Copies of source assets and frame snapshots remain owned by the consumer;
 * current() must be checked at commit under its lifetime synchronization.
 */
int dvr_wall_registry_frame(DvrWallBindingId id,uint64_t frame,int live_verified,
    const float world[12],const float view[2][12],const DvrWallSample *samples,
    size_t count,float dt,DvrWallTuning tune,DvrWallFrame *out);
#endif
