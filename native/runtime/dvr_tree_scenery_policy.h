/* Pure policy for persistent, render-only tree snapshots.
 * No game pointers, model resources or simulation state are accessed here. */
#ifndef DVR_TREE_SCENERY_POLICY_H
#define DVR_TREE_SCENERY_POLICY_H
#include <stdint.h>
#include <math.h>

static inline int dvr_tree_scenery_keep_area(uint32_t source,uint32_t seen,
                                            uint32_t epoch,uint32_t model,
                                            int same_kind,int inside_old_area,
                                            const float home[3],const float world[12]){
    /* A continuously observed stationary tree must not migrate between
     * overlapping tile rectangles merely because the current scene changes.
     * Epoch zero is reserved; the registry skips it on rollover. */
    uint32_t previous=epoch==1?UINT32_MAX:epoch-1;
    return source&&source==model&&same_kind&&epoch&&
           (seen==epoch||seen==previous)&&inside_old_area&&
           fabsf(home[0]-world[3])<.12f&&
           fabsf(home[1]-world[7])<.2f&&
           fabsf(home[2]-world[11])<.12f;
}

static inline int dvr_tree_scenery_seed(int enabled,int submitted,
                                        int tree_compat,int optical_rejected,
                                        int current_area,int node_enabled){
    /* New offscreen records are only for active, initialized tree actors
     * that the optical frustum rejected, not for an arbitrary model
     * that happened to append no draw elements. */
    return enabled&&(submitted>0||
        (submitted==0&&tree_compat&&optical_rejected&&current_area&&node_enabled));
}

/* Shared field key -2 is valid only for a successful resource. Failures
 * in that lookup mode belong to the particular spatial source area. */
static inline int dvr_scenery_miss_area(int key,int local_area){
    return key==-2?local_area:key;
}
static inline int dvr_scenery_resource_match(int key,int local_area,
                                              int cached_area,uint32_t mres){
    if(mres)return cached_area==key?1:0;
    return cached_area==dvr_scenery_miss_area(key,local_area)?-1:0;
}
#endif
