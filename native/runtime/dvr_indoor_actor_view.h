#ifndef DVR_INDOOR_ACTOR_VIEW_H
#define DVR_INDOOR_ACTOR_VIEW_H

/* A packet is useful only in the same live scene/room-table lifetime.
 * Course numbers and limits are the original registered debug course table.
 * Demo, battle, attraction and overworld courses retain their own policy. */
#include <stdint.h>
#include <string.h>

typedef struct {
    uint32_t scene_manager, map, rooms;
    int32_t course, scene;
    unsigned generation;
} DvrIndoorScope;

static inline int dvr_indoor_scope_valid(DvrIndoorScope s,int pending){
    static const unsigned counts[]={0,0,21,16,30,15,0,0,0,3,3,1,7,3,3,2,1,1,3,3,1,1};
    return pending==-1&&s.scene_manager&&s.map&&s.rooms&&s.generation<=1&&
        s.course>=0&&(unsigned)s.course<sizeof(counts)/sizeof(counts[0])&&
        s.scene>=0&&(unsigned)s.scene<counts[s.course];
}
static inline int dvr_indoor_scope_same(DvrIndoorScope a,DvrIndoorScope b){
    return a.scene_manager==b.scene_manager&&a.map==b.map&&a.rooms==b.rooms&&
        a.course==b.course&&a.scene==b.scene&&a.generation==b.generation;
}
typedef struct { DvrIndoorScope scope; long frame; int valid; } DvrIndoorPacket;
static inline int dvr_indoor_packet_current(DvrIndoorPacket p,DvrIndoorScope s,long frame){
    return p.valid&&frame>=p.frame&&frame-p.frame<=1&&dvr_indoor_scope_same(p.scope,s);
}

/* Only models observed in the common actor gate can be recovered. In
 * particular this is not an admission rule for MapDungeon or room shells.
 * No saved native pointer is dereferenced; compare a fresh owner/model key. */
typedef struct { uint32_t actor,handle,model,owner,context,holder,resource; } DvrIndoorModelKey;
typedef struct {
    DvrIndoorModelKey key;
    DvrIndoorScope scope;
    long frame;
    unsigned admitted, recovered;
} DvrIndoorModel;
/* Registration belongs to the actor/model pair; optical admission also
 * requires the currently bound resource. A changed resource cannot inherit
 * admission, but must not strand a registration we previously recovered. */
static inline int dvr_indoor_registration_same(DvrIndoorModelKey a,DvrIndoorModelKey b){
    return a.actor&&a.handle&&a.model&&a.owner&&a.context&&
        a.actor==b.actor&&a.handle==b.handle&&a.model==b.model&&a.owner==b.owner&&
        a.context==b.context;
}
static inline int dvr_indoor_model_same(DvrIndoorModelKey a,DvrIndoorModelKey b){
    return dvr_indoor_registration_same(a,b)&&a.holder&&a.resource&&
        a.holder==b.holder&&a.resource==b.resource;
}
/* No packet means no optical recovery. A model we actually re-enabled
 * must not draw on the one frame between pose loss and its next actor gate. */
static inline int dvr_indoor_draw_policy(DvrIndoorModel r,DvrIndoorModelKey k,
        DvrIndoorScope scope,long frame,int optical,int live_room){
    if(!dvr_indoor_registration_same(r.key,k))return 0;
    if(dvr_indoor_model_same(r.key,k)&&optical&&live_room&&r.admitted&&frame>=r.frame&&frame-r.frame<=1&&
       dvr_indoor_scope_same(r.scope,scope))return 1;
    return r.recovered?-1:0;
}

int albw_dvr_indoor_actor_packet(int have_optical);
int albw_dvr_indoor_actor_draw(uint32_t model,int optical);
/* World-model selection shares the live indoor scope, not actor admission. */
int albw_dvr_indoor_scope_active(void);
#endif
