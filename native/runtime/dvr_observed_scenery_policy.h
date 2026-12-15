#ifndef DVR_OBSERVED_SCENERY_POLICY_H
#define DVR_OBSERVED_SCENERY_POLICY_H

/* The native group owns gameplay, current transform, and node state. This
 * table can only restrict an already observed render-only copy. */
#include <math.h>
#include <stddef.h>
#include <stdint.h>

enum { DVR_OBS_GRASS=51, DVR_OBS_ROCK=69, DVR_OBS_LAWN=118 };
typedef struct {
    int scene,family,unq,group;
    float home[3];
} DvrObservedScenery;
static const DvrObservedScenery dvr_observed_scenery[]={
#include "dvr_observed_scenery_placements.inc"
};
enum { DVR_OBS_SCENERY_COUNT=sizeof dvr_observed_scenery/sizeof *dvr_observed_scenery };
_Static_assert(DVR_OBS_SCENERY_COUNT==72,"original conditional scenery count");

static inline const DvrObservedScenery *dvr_observed_scenery_get(unsigned key){
    return key&&key<=DVR_OBS_SCENERY_COUNT?dvr_observed_scenery+key-1:NULL;
}
/* Generated table is in original scene order: 31 + 4 + 37 placements. */
static inline unsigned dvr_observed_scenery_begin(int scene){
    return scene==1?0:scene==5?31:scene==13?35:DVR_OBS_SCENERY_COUNT;
}
static inline unsigned dvr_observed_scenery_end(int scene){
    return scene==1?31:scene==5?35:DVR_OBS_SCENERY_COUNT;
}
static inline unsigned dvr_observed_scenery_match(int course,int scene,int family,const float w[12]){
    if(course!=0||(scene!=1&&scene!=5&&scene!=13)||
       (family!=DVR_OBS_GRASS&&family!=DVR_OBS_ROCK&&family!=DVR_OBS_LAWN)||!w)return 0;
    if(scene!=13&&family!=DVR_OBS_ROCK)return 0;
    unsigned key=0;
    for(unsigned i=dvr_observed_scenery_begin(scene);i<dvr_observed_scenery_end(scene);i++){
        const DvrObservedScenery *p=dvr_observed_scenery+i;
        if(p->scene!=scene||p->family!=family||
           !(fabsf(p->home[0]-w[3])<.12f&&fabsf(p->home[1]-w[7])<.2f&&fabsf(p->home[2]-w[11])<.12f))continue;
        if(key)return 0;
        key=i+1;
    }
    return key;
}
/* The original FLG conjunction is on the Objs group. Both the group and
 * each exact System child have the same flags. Missing samples fail closed;
 * this function alone never enables a record. */
static inline int dvr_observed_scenery_allowed(unsigned key,const uint8_t *events,const uint8_t *course){
    const DvrObservedScenery *p=dvr_observed_scenery_get(key);
    if(!p||!events)return 0;
    if(p->scene==1)return course&&(events[173/8]&(1u<<(173%8)))&&!(course[138/8]&(1u<<(138%8)));
    if(p->scene==5)return !(events[269/8]&(1u<<(269%8)));
    if(p->scene==13)return !(events[685/8]&(1u<<(685%8)));
    return 0;
}
#endif
