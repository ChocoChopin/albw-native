/* Host prototype for an owned two-bone gravestone visual. No guest pointers
 * survive capture. No actor lifetime, gameplay, or rendering is changed.
 * The caller must eventually prove the live evidence gates; this file does
 * not infer them from a resource declaration or native generation bit. */
#ifndef DVR_TOMB_POSE_POLICY_H
#define DVR_TOMB_POSE_POLICY_H
#include <stdint.h>
#include <string.h>
#include <math.h>

typedef struct {
    uint64_t world_lifetime, scene_lifetime;
    uint16_t course, scene, unq, profile, model_slot;
} DvrTombKey;

typedef struct {
    uint64_t world_lifetime, latest_scene_lifetime, condition_epoch;
    uint64_t retired_scene_lifetime, owned_resource;
    uint16_t course, scene;
    uint8_t asset[32];
    int native_scene_live, condition_verified, resource_verified;
} DvrTombTicket;

typedef struct {
    DvrTombKey key;
    uint64_t condition_epoch, owned_resource;
    uint8_t asset[32];
    float world[12], bones[2][12];
    uint8_t nodes, pass_mask;
    int valid;
} DvrTombPose;

static inline int dvr_tomb_placement(DvrTombKey k){
    if(k.course!=0 || k.scene!=11 || !k.world_lifetime || !k.scene_lifetime || k.model_slot!=0)return 0;
    if(k.profile==245)return k.unq==82 || k.unq==85 || k.unq==87;
    if(k.profile==246)return k.unq==78 || k.unq==81 || k.unq==83 || k.unq==84 || k.unq==129 || k.unq==130;
    return k.profile==247 && k.unq==72;
}

static inline int dvr_tomb_finite(const float *p,unsigned n){
    if(!p)return 0;
    for(unsigned i=0;i<n;i++)if(!isfinite(p[i]))return 0;
    return 1;
}

static inline int dvr_tomb_ticket(DvrTombKey k,const DvrTombTicket *t){
    /* Original FieldLight12 BCH member SHA256 by verified profile. */
    static const uint8_t asset[3][32]={
        {0xd9,0x7b,0x36,0x24,0xad,0xa1,0x02,0xe3,0xd6,0x5c,0xef,0x57,0xd7,0x58,0x80,0xb7,0x4f,0x47,0x25,0x90,0x9a,0x2d,0x65,0x52,0x8e,0xed,0xec,0x2a,0x53,0x3f,0x77,0x8a},
        {0x05,0xc1,0xd7,0x65,0xf2,0x8a,0x7b,0x5d,0x90,0x42,0x94,0xf4,0xfb,0xdc,0x8f,0x21,0x0e,0x06,0x53,0x67,0xf5,0x89,0xce,0x89,0xfb,0xe9,0x36,0x8c,0x2b,0x8c,0x04,0xe1},
        {0xe6,0xd5,0x8f,0xfe,0xce,0x24,0xbf,0x2b,0xa9,0x33,0xc3,0x1a,0x2e,0x24,0xd5,0x80,0x6f,0x1e,0x72,0x4d,0x66,0x59,0x2e,0x2e,0xee,0xe6,0x70,0xbc,0xc4,0x31,0x60,0x99},
    };
    if(!t || !dvr_tomb_placement(k) || t->course!=k.course || t->scene!=k.scene ||
       t->world_lifetime!=k.world_lifetime || t->latest_scene_lifetime!=k.scene_lifetime ||
       !t->condition_verified || !t->condition_epoch || !t->resource_verified || !t->owned_resource)return 0;
    return !memcmp(t->asset,asset[k.profile-245],32);
}

/* `live_identity` requires exact UNQ/profile/model owner, not name/location.
 * `complete_pose` requires a coherent model/bone frame. `material_exact`
 * requires proof that the independently owned material reproduces the live
 * state, not merely the static BCH digest. On a failed capture discard the
 * prior snapshot: failure may mean the object was hidden or mutated. */
static inline int dvr_tomb_capture(DvrTombPose *out,DvrTombKey k,
    const DvrTombTicket *t,const uint8_t observed_asset[32],const float world[12],
    const float *bone_world,unsigned bone_count,unsigned nodes,unsigned passes,
    int live_identity,int submitted,int complete_pose,int material_exact){
    if(!out)return 0;
    if(!dvr_tomb_ticket(k,t) || !t->native_scene_live || t->retired_scene_lifetime==k.scene_lifetime ||
       !observed_asset || memcmp(observed_asset,t->asset,32) || !live_identity || submitted<=0 ||
       !complete_pose || !material_exact || bone_count!=2 || !dvr_tomb_finite(world,12) ||
       !dvr_tomb_finite(bone_world,24) || !nodes || (nodes&~3u) || !passes || (passes&~0xffu)){
        memset(out,0,sizeof(*out));return 0;
    }
    DvrTombPose value={0};value.key=k;value.condition_epoch=t->condition_epoch;
    value.owned_resource=t->owned_resource;memcpy(value.asset,t->asset,32);
    memcpy(value.world,world,sizeof(value.world));memcpy(value.bones,bone_world,sizeof(value.bones));
    value.nodes=(uint8_t)nodes;value.pass_mask=(uint8_t)passes;value.valid=1;*out=value;
    return 1;
}

/* `latest_scene_lifetime` records the last native load even after unload.
 * Consequently re-entry then another exit cannot resurrect old evidence.
 * Never infer retirement from absence in the draw queue. Both eyes consume
 * the same value snapshot and independently owned resource. */
static inline int dvr_tomb_draw(const DvrTombPose *p,const DvrTombTicket *t){
    return p && p->valid && dvr_tomb_ticket(p->key,t) && !t->native_scene_live &&
           t->retired_scene_lifetime==p->key.scene_lifetime &&
           t->condition_epoch==p->condition_epoch && t->owned_resource==p->owned_resource &&
           !memcmp(t->asset,p->asset,32);
}
#endif
