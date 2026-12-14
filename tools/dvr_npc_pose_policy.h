/* Host-only reference admission for a detached phase on an existing native
 * draw. Not a live actor registry or an animation/renderer hook. A caller
 * would need independent evidence for every observation bit and lifetime.
 * No native calls, guest pointers, new draw, root movement or material edit. */
#ifndef DVR_NPC_POSE_POLICY_H
#define DVR_NPC_POSE_POLICY_H
#include <stdint.h>
#include <string.h>

typedef struct {
    uint64_t world, scene_epoch, actor, model, resource;
    uint16_t course, scene, profile, unq, ser;
} DvrNpcPoseKey;

enum {
    DVR_NPC_LIVE=1u, DVR_NPC_DRAW=2u, DVR_NPC_CONDITION=4u,
    DVR_NPC_FROZEN=8u, DVR_NPC_WAIT_BOUND=16u, DVR_NPC_SINGLE_LAYER=32u,
    DVR_NPC_UNIT_LOOP=64u, DVR_NPC_NO_PENDING_BLEND_SECONDARY=128u,
    DVR_NPC_MATERIAL_EXACT=256u, DVR_NPC_PALETTE_MATCH=512u,
    DVR_NPC_ALL=1023u
};

typedef struct {
    DvrNpcPoseKey key;
    uint64_t tick, condition_epoch, material_epoch, native_pose_epoch, binding_epoch;
    uint8_t source[32];
    uint16_t native_phase;
    unsigned verified;
} DvrNpcObservation;

typedef struct {
    DvrNpcObservation anchor;
    uint64_t last_tick;
    unsigned duration, phase;
    int valid;
} DvrNpcPoseState;

static inline unsigned dvr_npc_source(DvrNpcPoseKey k,const uint8_t hash[32]){
    static const uint8_t sha[3][32]={
        {0x0f,0x17,0x87,0xda,0x5d,0xea,0x71,0x1a,0x47,0xfc,0x98,0x09,0x2d,0x38,0x8c,0x5c,0x38,0x41,0x75,0x1f,0x04,0x8d,0xe9,0xfd,0x53,0x0c,0xdb,0x14,0x74,0x33,0x71,0x73},
        {0x09,0x33,0xd6,0x9f,0x34,0xed,0xea,0x0b,0xc7,0xf9,0xa1,0x0e,0xfe,0xaf,0x3c,0xa3,0xf5,0xaa,0xd7,0xce,0x6f,0xfb,0x45,0xf6,0xad,0x56,0xa4,0x93,0xe9,0x7b,0x76,0x32},
        {0xe5,0x08,0x3d,0x14,0x26,0xa5,0x21,0x4b,0x43,0xb8,0x3e,0xe2,0x60,0x39,0xbf,0x91,0x6b,0xe1,0x21,0x52,0x44,0x1f,0x7c,0xa3,0xeb,0x4f,0x0b,0x9c,0xb1,0xa1,0xa8,0x1b},
    };
    if(!k.world||!k.scene_epoch||!k.actor||!k.model||!k.resource||k.course||k.scene!=15||!hash)return 0;
    if(k.profile==442 && ((k.unq==260&&k.ser==55)||(k.unq==288&&k.ser==70)||(k.unq==415&&k.ser==105)))
        return !memcmp(hash,sha[0],32)?59u:0u;
    if(k.profile==443&&k.unq==255&&k.ser==51)return !memcmp(hash,sha[1],32)?100u:0u;
    if(k.profile==403&&k.unq==286&&k.ser==68)return !memcmp(hash,sha[2],32)?72u:0u;
    return 0;
}

static inline int dvr_npc_same_key(DvrNpcPoseKey a,DvrNpcPoseKey b){
    return a.world==b.world&&a.scene_epoch==b.scene_epoch&&a.actor==b.actor&&a.model==b.model&&a.resource==b.resource&&
           a.course==b.course&&a.scene==b.scene&&a.profile==b.profile&&a.unq==b.unq&&a.ser==b.ser;
}

static inline unsigned dvr_npc_verified(const DvrNpcObservation *o){
    if(!o||o->verified!=DVR_NPC_ALL||!o->condition_epoch||!o->material_epoch||!o->native_pose_epoch||!o->binding_epoch)return 0;
    unsigned duration=dvr_npc_source(o->key,o->source);
    return duration&&o->native_phase<=duration?duration:0;
}

static inline int dvr_npc_pose_begin(DvrNpcPoseState *s,const DvrNpcObservation *o){
    if(!s)return 0;
    unsigned duration=dvr_npc_verified(o);
    if(!duration){memset(s,0,sizeof *s);return 0;}
    DvrNpcPoseState value={0};value.anchor=*o;value.last_tick=o->tick;
    value.duration=duration;value.phase=o->native_phase;value.valid=1;*s=value;return 1;
}

static inline int dvr_npc_anchor_matches(const DvrNpcPoseState *s,const DvrNpcObservation *o){
    return s&&s->valid&&dvr_npc_verified(o)==s->duration&&dvr_npc_same_key(s->anchor.key,o->key)&&
           s->anchor.condition_epoch==o->condition_epoch&&s->anchor.material_epoch==o->material_epoch&&
           s->anchor.native_pose_epoch==o->native_pose_epoch&&s->anchor.binding_epoch==o->binding_epoch&&
           s->anchor.native_phase==o->native_phase&&!memcmp(s->anchor.source,o->source,32);
}

/* One consecutive verified guest tick, not a wall-clock delta or eye call.
 * Missed evidence, resumed native update or changed material/lifetime makes
 * this anchor unusable. Require a fresh observed capture before re-entry. */
static inline int dvr_npc_pose_step(DvrNpcPoseState *s,const DvrNpcObservation *o){
    if(!s)return 0;
    if(!dvr_npc_anchor_matches(s,o)||s->last_tick==UINT64_MAX||o->tick!=s->last_tick+1u){
        memset(s,0,sizeof *s);return 0;
    }
    s->last_tick=o->tick;
    s->phase=s->phase==s->duration?1u:s->phase+1u;return 1;
}

/* Pure query for the current already-selected native draw; a failed query
 * returns native palette fallback. No extra model or eye-dependent advance. */
static inline int dvr_npc_pose_phase(const DvrNpcPoseState *s,const DvrNpcObservation *draw,unsigned *phase){
    if(!phase||!dvr_npc_anchor_matches(s,draw)||draw->tick!=s->last_tick)return 0;
    *phase=s->phase;return 1;
}
#endif
